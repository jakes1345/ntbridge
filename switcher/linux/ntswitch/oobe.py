"""First-Boot Setup Wizard (OOBE) for NTBridge OS — GUI (Tkinter) + CLI fallback."""

from __future__ import annotations

import getpass
import json
import os
import platform
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

from .efi import (
    find_esp_mount,
    find_windows_entry,
    handoff_dir_for_esp,
    read_efi_state,
    validate_boot_id,
)
from .library import load_library, save_library, sync_libraries
from .models import SwitcherConfig, default_config_dir

FLATPAK_APPS: list[tuple[str, str, str]] = [
    ("com.valvesoftware.Steam", "Steam", "PC game library + Proton (Forza Horizon 6, etc.)"),
    ("com.heroicgameslauncher.hgl", "Heroic Games Launcher", "Epic Games, GOG, and Amazon Games"),
    ("net.davidotek.pupgui2", "ProtonUp-Qt", "Manage GE-Proton and compatibility tools"),
    ("net.lutris.Lutris", "Lutris", "Unified Linux game runner and launchers"),
]


@dataclass
class SystemCheck:
    username: str
    hostname: str
    kernel: str
    arch: str
    ntsync_available: bool
    esp_mount: str
    windows_boot_id: str
    windows_boot_label: str
    gpu_summary: str
    flatpak_available: bool


@dataclass
class OobeChoices:
    efi_mount: str = ""
    windows_boot_id: str = ""
    countdown_sec: int = 5
    handoff_ttl_sec: int = 300
    install_flatpaks: list[str] = field(default_factory=list)
    export_kit_dir: str = ""
    run_sync: bool = True
    normal_login_only: bool = True


def oobe_marker_path(config: SwitcherConfig) -> Path:
    return config.resolved_config_path().parent / "oobe_done"


def is_oobe_done(config: SwitcherConfig) -> bool:
    return oobe_marker_path(config).is_file()


def _detect_gpu_summary() -> str:
    try:
        res = subprocess.run(["lspci"], capture_output=True, text=True, check=False)
        if res.returncode == 0:
            gpus = [
                line.split(": ", 1)[1].strip()
                for line in res.stdout.splitlines()
                if any(k in line.lower() for k in ("vga", "3d controller", "display controller"))
                and ": " in line
            ]
            if gpus:
                return "; ".join(gpus[:2])
    except OSError:
        pass
    return "Not detected (or running inside container/VM)"


def collect_system_check(config: SwitcherConfig) -> SystemCheck:
    esp = find_esp_mount(config.efi_mount or None)
    win_id = config.windows_boot_id.strip().upper()
    win_label = "Configured manually" if win_id else "Not detected"
    if not win_id:
        try:
            win = find_windows_entry(read_efi_state())
            if win:
                win_id = win.boot_id
                win_label = win.label
        except Exception:
            win_label = "efibootmgr unavailable"

    return SystemCheck(
        username=getpass.getuser(),
        hostname=platform.node() or "ntbridge",
        kernel=f"{platform.system()} {platform.release()}",
        arch=platform.machine(),
        ntsync_available=Path("/dev/ntsync").exists(),
        esp_mount=str(esp) if esp else "",
        windows_boot_id=win_id,
        windows_boot_label=win_label,
        gpu_summary=_detect_gpu_summary(),
        flatpak_available=shutil.which("flatpak") is not None,
    )


def _locate_windows_assets() -> tuple[Path | None, Path | None]:
    """Find ntbridge-win-runner.exe and the PowerShell scripts directory."""
    repo_root = Path(__file__).resolve().parents[3]
    runner_candidates = [
        Path("/usr/share/ntbridge/ntbridge-win-runner.exe"),
        Path("/usr/local/share/ntbridge/ntbridge-win-runner.exe"),
        repo_root / "build" / "ntbridge-win-runner.exe",
    ]
    scripts_candidates = [
        Path("/usr/share/ntbridge/windows-scripts"),
        Path("/usr/local/share/ntbridge/windows-scripts"),
        repo_root / "switcher" / "windows" / "scripts",
    ]
    runner = next((p for p in runner_candidates if p.is_file()), None)
    scripts = next((p for p in scripts_candidates if p.is_dir()), None)
    return runner, scripts


def export_windows_kit(dest_dir: Path) -> list[str]:
    """Copy ntbridge-win-runner.exe, PowerShell scripts, and quickstart instructions to dest_dir."""
    dest_dir.mkdir(parents=True, exist_ok=True)
    runner, scripts = _locate_windows_assets()
    copied: list[str] = []

    if runner is not None:
        shutil.copy2(runner, dest_dir / "ntbridge-win-runner.exe")
        copied.append("ntbridge-win-runner.exe")

    if scripts is not None:
        for ps1 in sorted(scripts.glob("*.ps1")):
            shutil.copy2(ps1, dest_dir / ps1.name)
            copied.append(ps1.name)

    readme = dest_dir / "README-WINDOWS.txt"
    readme.write_text(
        "NTBridge Windows Gaming Partition Setup Kit\n"
        "===========================================\n\n"
        "1. Boot into your Windows gaming partition and sign in normally.\n"
        "2. Open an Administrator PowerShell window in this folder.\n"
        "3. Install the console-mode runner (keeps normal Windows login):\n"
        "       .\\install-runner.ps1\n"
        "4. (Optional) Safe debloat that keeps Xbox Game Pass, Store, TPM & anti-cheat:\n"
        "       .\\debloat-console.ps1\n"
        "5. Scan your installed Steam / Xbox Game Pass / Riot / Epic games:\n"
        "       .\\scan-games.ps1\n"
        "6. Reboot back into Linux and run: ntswitch sync\n\n"
        "Safety Escape Hatches:\n"
        "  - Hold Left Shift or F8 at sign-in to open normal Windows Desktop.\n"
        "  - Run .\\uninstall-runner.ps1 anytime to restore explorer.exe.\n",
        encoding="utf-8",
    )
    copied.append("README-WINDOWS.txt")
    return copied


def apply_oobe_choices(
    config: SwitcherConfig,
    choices: OobeChoices,
    *,
    install_runner=None,
) -> dict[str, object]:
    """Persist config, optionally export Windows kit, sync library, install Flatpaks, and mark OOBE done."""
    win_id = choices.windows_boot_id.strip()
    if win_id:
        win_id = validate_boot_id(win_id)
    config.efi_mount = choices.efi_mount.strip()
    config.windows_boot_id = win_id
    config.countdown_sec = max(0, min(60, int(choices.countdown_sec)))
    config.handoff_ttl_sec = max(60, min(3600, int(choices.handoff_ttl_sec)))
    cfg_path = config.save()

    exported: list[str] = []
    if choices.export_kit_dir.strip():
        exported = export_windows_kit(Path(choices.export_kit_dir.strip()).expanduser())

    lib_path = config.resolved_library_path()
    games = load_library(lib_path)
    added = 0
    updated = 0
    if choices.run_sync:
        esp = find_esp_mount(config.efi_mount or None)
        win_json = (handoff_dir_for_esp(esp) / "win_library.json") if esp else None
        games, added, updated = sync_libraries(games, win_library_json=win_json)
    save_library(lib_path, games)

    installed_apps: list[str] = []
    if choices.install_flatpaks and (install_runner is not None or shutil.which("flatpak")):
        runner = install_runner or (lambda cmd: subprocess.run(cmd, check=False))
        runner(
            [
                "flatpak",
                "remote-add",
                "--if-not-exists",
                "--user",
                "flathub",
                "https://dl.flathub.org/repo/flathub.flatpakrepo",
            ]
        )
        for app_id in choices.install_flatpaks:
            res = runner(["flatpak", "install", "--user", "-y", "flathub", app_id])
            if getattr(res, "returncode", 0) == 0:
                installed_apps.append(app_id)

    marker = oobe_marker_path(config)
    marker.parent.mkdir(parents=True, exist_ok=True)
    marker.write_text(
        json.dumps(
            {
                "completed_at": int(time.time()),
                "normal_login_only": choices.normal_login_only,
                "config_path": str(cfg_path),
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    return {
        "config_path": str(cfg_path),
        "library_path": str(lib_path),
        "games_total": len(games),
        "added": added,
        "updated": updated,
        "exported": exported,
        "installed_apps": installed_apps,
        "marker": str(marker),
    }


def run_oobe_cli(config: SwitcherConfig, *, non_interactive: bool = False) -> int:
    check = collect_system_check(config)
    print("============================================================")
    print("  NTBridge First-Boot Setup Wizard")
    print("============================================================")
    print(f"  User:      {check.username}@{check.hostname}")
    print(f"  Kernel:    {check.kernel} ({check.arch})")
    print(f"  GPU:       {check.gpu_summary}")
    print(f"  ntsync:    {'active' if check.ntsync_available else 'not present'}")
    print(f"  ESP:       {check.esp_mount or 'not detected'}")
    print(f"  Windows:   {check.windows_boot_id or 'not detected'} ({check.windows_boot_label})")
    print("  Login:     Normal username & password login (SDDM + standard Windows sign-in)")
    print("------------------------------------------------------------")

    choices = OobeChoices(
        efi_mount=check.esp_mount,
        windows_boot_id=check.windows_boot_id,
        countdown_sec=config.countdown_sec,
        handoff_ttl_sec=config.handoff_ttl_sec,
        run_sync=True,
        normal_login_only=True,
    )

    if not non_interactive:
        try:
            efi = input(f"EFI System Partition mount [{choices.efi_mount or 'auto'}]: ").strip()
            if efi and efi != "auto":
                choices.efi_mount = efi
            wid = input(f"Windows Boot Manager UEFI ID [{choices.windows_boot_id or 'auto'}]: ").strip()
            if wid and wid != "auto":
                choices.windows_boot_id = wid
            cd = input(f"Return-to-Linux countdown seconds [{choices.countdown_sec}]: ").strip()
            if cd.isdigit():
                choices.countdown_sec = int(cd)
            exp = input("Export Windows Setup Kit folder (blank to skip, e.g. ~/NTBridge-Windows-Kit): ").strip()
            if exp:
                choices.export_kit_dir = exp
            if check.flatpak_available:
                ans = input("Install Steam, Heroic, ProtonUp-Qt, and Lutris via Flathub? [y/N]: ").strip()
                if ans.lower() in ("y", "yes"):
                    choices.install_flatpaks = [app_id for app_id, _, _ in FLATPAK_APPS]
        except EOFError:
            pass

    summary = apply_oobe_choices(config, choices)
    print("\nSetup complete!")
    print(f"  Config saved:  {summary['config_path']}")
    print(f"  Library saved: {summary['library_path']} ({summary['games_total']} games)")
    if summary["exported"]:
        print(f"  Windows Kit:   exported {len(summary['exported'])} file(s)")
    if summary["installed_apps"]:
        print(f"  Flatpaks:      {', '.join(summary['installed_apps'])}")
    print("  Next: run `ntswitch gui` (desktop) or `ntswitch ui` (terminal).")
    return 0


def _has_display() -> bool:
    return bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))


def run_oobe_gui(config: SwitcherConfig, *, parent=None) -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox

    check = collect_system_check(config)

    BG = "#0f1117"
    PANEL = "#171b24"
    CARD = "#1e2432"
    FG = "#e6edf3"
    MUTED = "#9ba7b4"
    ACCENT = "#4f8cff"
    GREEN = "#3fb950"

    embedded = parent is not None
    root = tk.Toplevel(parent) if embedded else tk.Tk()
    if embedded:
        root.transient(parent)
        root.grab_set()
    root.title("NTBridge Setup Wizard")
    root.geometry("760x540")
    root.minsize(700, 480)
    root.configure(bg=BG)

    step_var = tk.IntVar(master=root, value=0)
    efi_var = tk.StringVar(master=root, value=check.esp_mount)
    win_id_var = tk.StringVar(master=root, value=check.windows_boot_id)
    countdown_var = tk.IntVar(master=root, value=config.countdown_sec)
    ttl_var = tk.IntVar(master=root, value=config.handoff_ttl_sec)
    export_var = tk.StringVar(master=root, value=str(Path.home() / "NTBridge-Windows-Kit"))
    do_export_var = tk.BooleanVar(master=root, value=False)
    sync_var = tk.BooleanVar(master=root, value=True)
    launch_gui_var = tk.BooleanVar(master=root, value=not embedded)
    app_vars = {
        app_id: tk.BooleanVar(master=root, value=(app_id == "com.valvesoftware.Steam"))
        for app_id, _, _ in FLATPAK_APPS
    }

    # Header
    header = tk.Frame(root, bg=PANEL, padx=24, pady=16)
    header.pack(fill="x")
    tk.Label(header, text="NTBridge OS // First-Boot Setup", bg=PANEL, fg=FG,
             font=("Sans", 16, "bold")).pack(anchor="w")
    subtitle = tk.Label(header, text="", bg=PANEL, fg=MUTED, font=("Sans", 10))
    subtitle.pack(anchor="w", pady=(2, 0))

    body = tk.Frame(root, bg=BG, padx=28, pady=20)
    body.pack(fill="both", expand=True)

    footer = tk.Frame(root, bg=PANEL, padx=24, pady=14)
    footer.pack(fill="x")
    back_btn = tk.Button(footer, text="Back", bg=CARD, fg=FG, relief="flat", padx=16, pady=6)
    back_btn.pack(side="left")
    skip_btn = tk.Button(footer, text="Close", bg=PANEL, fg=MUTED, relief="flat", padx=12, pady=6, command=root.destroy)
    skip_btn.pack(side="left", padx=(8, 0))
    next_btn = tk.Button(footer, text="Next", bg=ACCENT, fg="#ffffff", relief="flat", padx=20, pady=6, font=("Sans", 10, "bold"))
    next_btn.pack(side="right")

    launch_after = {"gui": False}

    def clear_body() -> None:
        for w in body.winfo_children():
            w.destroy()

    def kv_row(parent_w: tk.Widget, label: str, val: str, color: str = FG) -> None:
        row = tk.Frame(parent_w, bg=CARD, padx=12, pady=6)
        row.pack(fill="x", pady=3)
        tk.Label(row, text=label, width=22, anchor="w", bg=CARD, fg=MUTED, font=("Sans", 10, "bold")).pack(side="left")
        tk.Label(row, text=val, anchor="w", bg=CARD, fg=color, font=("Sans", 10)).pack(side="left", fill="x", expand=True)

    def render_step() -> None:
        clear_body()
        idx = step_var.get()
        titles = [
            "Step 1 of 5 — Welcome & Hardware Check",
            "Step 2 of 5 — Login & Session Preferences",
            "Step 3 of 5 — Gaming Stores & Launchers",
            "Step 4 of 5 — Pair Windows Gaming Partition",
            "Step 5 of 5 — Review & Finish",
        ]
        subtitle.config(text=titles[idx])
        back_btn.config(state="normal" if idx > 0 else "disabled")
        next_btn.config(text="Finish & Apply" if idx == 4 else "Next")

        if idx == 0:
            tk.Label(
                body,
                text=f"Welcome, {check.username}! Let's get your hybrid Linux + Windows gaming setup ready.",
                bg=BG, fg=FG, font=("Sans", 12, "bold"), anchor="w", justify="left",
            ).pack(fill="x", pady=(0, 12))
            kv_row(body, "Account", f"{check.username}@{check.hostname}")
            kv_row(body, "Kernel / Arch", f"{check.kernel} ({check.arch})")
            kv_row(body, "GPU", check.gpu_summary)
            kv_row(body, "Linux ntsync", "Active (/dev/ntsync)" if check.ntsync_available else "Fallback (pthread/futex)",
                   GREEN if check.ntsync_available else MUTED)
            kv_row(body, "EFI Partition", check.esp_mount or "Not detected (configure in Step 4)",
                   GREEN if check.esp_mount else MUTED)
            kv_row(body, "Windows Boot Entry",
                   f"Boot{check.windows_boot_id} ({check.windows_boot_label})" if check.windows_boot_id else check.windows_boot_label,
                   GREEN if check.windows_boot_id else MUTED)

        elif idx == 1:
            tk.Label(body, text="Normal Login Security & Switcher Timing", bg=BG, fg=FG,
                     font=("Sans", 12, "bold")).pack(anchor="w", pady=(0, 10))
            card = tk.Frame(body, bg=CARD, padx=14, pady=12)
            card.pack(fill="x", pady=(0, 14))
            tk.Label(
                card,
                text=(
                    "• Linux Login: Normal SDDM username & password screen (auto-login OFF).\n"
                    "  You can switch between 'Plasma (Wayland)' and 'NTBridge Gaming Mode' right on the login screen.\n"
                    "• Windows Login: Normal Windows sign-in is preserved when installing ntbridge-win-runner.exe.\n"
                    "• Safety: Hold Left Shift or F8 at Windows sign-in to always drop into normal explorer.exe."
                ),
                bg=CARD, fg=FG, justify="left", anchor="w", font=("Sans", 10),
            ).pack(fill="x")

            row1 = tk.Frame(body, bg=BG)
            row1.pack(fill="x", pady=6)
            tk.Label(row1, text="Return-to-Linux countdown (seconds):", width=34, anchor="w", bg=BG, fg=FG).pack(side="left")
            tk.Spinbox(row1, from_=0, to=60, textvariable=countdown_var, width=8, bg=CARD, fg=FG, relief="flat").pack(side="left")

            row2 = tk.Frame(body, bg=BG)
            row2.pack(fill="x", pady=6)
            tk.Label(row2, text="One-shot handoff TTL (seconds):", width=34, anchor="w", bg=BG, fg=FG).pack(side="left")
            tk.Spinbox(row2, from_=60, to=3600, increment=60, textvariable=ttl_var, width=8, bg=CARD, fg=FG, relief="flat").pack(side="left")

        elif idx == 2:
            tk.Label(body, text="Choose Gaming Apps to Install (Flathub)", bg=BG, fg=FG,
                     font=("Sans", 12, "bold")).pack(anchor="w", pady=(0, 10))
            if not check.flatpak_available:
                tk.Label(body, text="Flatpak is not installed on this system; app installs will be skipped.",
                         bg=BG, fg=MUTED).pack(anchor="w", pady=(0, 8))
            for app_id, name, desc in FLATPAK_APPS:
                row = tk.Frame(body, bg=CARD, padx=12, pady=8)
                row.pack(fill="x", pady=4)
                cb = tk.Checkbutton(
                    row, text=f"{name}  —  {desc}", variable=app_vars[app_id],
                    bg=CARD, fg=FG, selectcolor=BG, activebackground=CARD, activeforeground=FG,
                    state="normal" if check.flatpak_available else "disabled",
                )
                cb.pack(anchor="w")
            tk.Label(body, text="Xbox Game Pass (Cloud) shortcut is preinstalled (`ntbridge-gamepass`).",
                     bg=BG, fg=MUTED, font=("Sans", 9)).pack(anchor="w", pady=(10, 0))

        elif idx == 3:
            tk.Label(body, text="Windows Kernel Switcher Pairing", bg=BG, fg=FG,
                     font=("Sans", 12, "bold")).pack(anchor="w", pady=(0, 10))
            for label, var in (("EFI System Partition mount:", efi_var), ("Windows Boot Manager ID (4 hex):", win_id_var)):
                row = tk.Frame(body, bg=BG)
                row.pack(fill="x", pady=5)
                tk.Label(row, text=label, width=32, anchor="w", bg=BG, fg=FG).pack(side="left")
                tk.Entry(row, textvariable=var, bg=CARD, fg=FG, insertbackground=FG, relief="flat").pack(side="left", fill="x", expand=True, ipady=4)

            exp_box = tk.Frame(body, bg=CARD, padx=12, pady=10)
            exp_box.pack(fill="x", pady=(14, 0))
            tk.Checkbutton(
                exp_box,
                text="Export Windows Setup Kit (ntbridge-win-runner.exe + PowerShell scripts)",
                variable=do_export_var, bg=CARD, fg=FG, selectcolor=BG, activebackground=CARD, activeforeground=FG,
            ).pack(anchor="w")
            prow = tk.Frame(exp_box, bg=CARD)
            prow.pack(fill="x", pady=(6, 0))
            tk.Entry(prow, textvariable=export_var, bg=BG, fg=FG, insertbackground=FG, relief="flat").pack(side="left", fill="x", expand=True, ipady=4)

            def browse_dir() -> None:
                chosen = filedialog.askdirectory(initialdir=str(Path.home()), parent=root)
                if chosen:
                    export_var.set(chosen)
                    do_export_var.set(True)

            tk.Button(prow, text="Browse...", bg=PANEL, fg=FG, relief="flat", padx=10, command=browse_dir).pack(side="left", padx=(8, 0))

        elif idx == 4:
            tk.Label(body, text="Ready to Finish Setup", bg=BG, fg=FG,
                     font=("Sans", 12, "bold")).pack(anchor="w", pady=(0, 10))
            kv_row(body, "Login Mode", "Normal SDDM + Windows Sign-In")
            kv_row(body, "ESP Mount", efi_var.get().strip() or "(auto-detect)")
            kv_row(body, "Windows Boot ID", win_id_var.get().strip().upper() or "(auto-detect)")
            kv_row(body, "Return Countdown", f"{countdown_var.get()}s (TTL {ttl_var.get()}s)")
            chosen_apps = [name for app_id, name, _ in FLATPAK_APPS if app_vars[app_id].get()] if check.flatpak_available else []
            kv_row(body, "Apps to Install", ", ".join(chosen_apps) if chosen_apps else "None")
            if do_export_var.get():
                kv_row(body, "Windows Kit Export", export_var.get().strip())

            tk.Checkbutton(
                body, text="Sync Steam & Windows game libraries now",
                variable=sync_var, bg=BG, fg=FG, selectcolor=CARD, activebackground=BG, activeforeground=FG,
            ).pack(anchor="w", pady=(12, 2))
            if not embedded:
                tk.Checkbutton(
                    body, text="Open NTBridge Game Launcher when setup finishes",
                    variable=launch_gui_var, bg=BG, fg=FG, selectcolor=CARD, activebackground=BG, activeforeground=FG,
                ).pack(anchor="w")

    def on_back() -> None:
        if step_var.get() > 0:
            step_var.set(step_var.get() - 1)
            render_step()

    def on_next() -> None:
        idx = step_var.get()
        if idx < 4:
            step_var.set(idx + 1)
            render_step()
            return

        choices = OobeChoices(
            efi_mount=efi_var.get().strip(),
            windows_boot_id=win_id_var.get().strip().upper(),
            countdown_sec=countdown_var.get(),
            handoff_ttl_sec=ttl_var.get(),
            install_flatpaks=[app_id for app_id, _, _ in FLATPAK_APPS if app_vars[app_id].get()] if check.flatpak_available else [],
            export_kit_dir=export_var.get().strip() if do_export_var.get() else "",
            run_sync=sync_var.get(),
            normal_login_only=True,
        )
        try:
            summary = apply_oobe_choices(config, choices)
        except Exception as exc:
            messagebox.showerror("NTBridge Setup Error", str(exc), parent=root)
            return

        messagebox.showinfo(
            "NTBridge Setup Complete",
            f"Saved config and {summary['games_total']} game(s) to your unified library.",
            parent=root,
        )
        launch_after["gui"] = (not embedded) and launch_gui_var.get()
        root.destroy()

    back_btn.config(command=on_back)
    next_btn.config(command=on_next)
    render_step()
    if embedded:
        parent.wait_window(root)
    else:
        root.mainloop()

    if launch_after["gui"]:
        from .gui import run_gui
        return run_gui(config)
    return 0


def run_oobe(
    config: SwitcherConfig,
    *,
    force_cli: bool = False,
    first_boot_only: bool = False,
    non_interactive: bool = False,
) -> int:
    if first_boot_only and is_oobe_done(config):
        return 0
    if not force_cli and not non_interactive and _has_display():
        try:
            return run_oobe_gui(config)
        except Exception as exc:
            print(f"GUI unavailable ({exc}); falling back to terminal setup.", file=sys.stderr)
    return run_oobe_cli(config, non_interactive=non_interactive)
