"""Dark-mode Desktop GUI Game Launcher for NTBridge (zero-dependency Tkinter)."""

from __future__ import annotations

import os
import sys

from .efi import find_esp_mount, handoff_dir_for_esp
from .gamepad import GamepadPoller
from .handoff import read_last_run
from .launcher import launch_game, launch_windows_desktop
from .library import load_library, save_library, sync_libraries
from .models import GameEntry, SwitcherConfig, VALID_LAUNCHERS, VALID_RUNTIMES
from .oobe import collect_system_check, run_oobe_gui

FILTER_ORDER = ("all", "win-kernel", "steam-proton", "xbox-cloud", "ntrun", "linux-native")

RUNTIME_LABELS = {
    "all": "All Games",
    "win-kernel": "Windows Kernel",
    "steam-proton": "Steam / Proton",
    "xbox-cloud": "Xbox Cloud",
    "ntrun": "NTBridge Native",
    "linux-native": "Linux Native",
}

RUNTIME_COLORS = {
    "win-kernel": "#f78166",
    "steam-proton": "#58a6ff",
    "xbox-cloud": "#3fb950",
    "ntrun": "#d2a8ff",
    "linux-native": "#e3b341",
}


def run_gui(config: SwitcherConfig) -> int:
    if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        print("No graphical display detected ($DISPLAY / $WAYLAND_DISPLAY); launching terminal UI.", file=sys.stderr)
        from .tui import run_tui
        return run_tui(config)

    import tkinter as tk
    from tkinter import messagebox, ttk

    BG = "#0f1117"
    PANEL = "#171b24"
    CARD = "#1e2432"
    FG = "#e6edf3"
    MUTED = "#9ba7b4"
    ACCENT = "#4f8cff"

    root = tk.Tk()
    root.title("NTBridge // Unified Game Launcher")
    root.geometry("980x620")
    root.minsize(820, 520)
    root.configure(bg=BG)

    check = collect_system_check(config)
    games: list[GameEntry] = load_library(config.resolved_library_path())
    filtered: list[GameEntry] = []
    active_filter = tk.StringVar(value="all")
    search_var = tk.StringVar(value="")
    status_var = tk.StringVar(value=f"Signed in as {check.username}@{check.hostname} — {len(games)} game(s) ready.")
    gamepad = GamepadPoller()

    # Top bar
    top = tk.Frame(root, bg=PANEL, padx=18, pady=12)
    top.pack(fill="x")
    left_hdr = tk.Frame(top, bg=PANEL)
    left_hdr.pack(side="left")
    tk.Label(left_hdr, text="NTBridge", bg=PANEL, fg=FG, font=("Sans", 16, "bold")).pack(side="left")
    hdr_info = tk.Label(
        left_hdr,
        text=f"  |  {check.username}  |  ESP: {check.esp_mount or 'unset'}  |  WinBoot: {check.windows_boot_id or 'auto'}",
        bg=PANEL, fg=MUTED, font=("Sans", 9),
    )
    hdr_info.pack(side="left", pady=(3, 0))
    pad_badge = tk.Label(left_hdr, text="  [KB/Mouse]", bg=PANEL, fg=MUTED, font=("Sans", 9, "bold"))
    pad_badge.pack(side="left", pady=(3, 0))

    right_hdr = tk.Frame(top, bg=PANEL)
    right_hdr.pack(side="right")

    def open_setup() -> None:
        run_oobe_gui(config, parent=root)
        updated_check = collect_system_check(config)
        hdr_info.config(
            text=f"  |  {updated_check.username}  |  ESP: {updated_check.esp_mount or 'unset'}  |  WinBoot: {updated_check.windows_boot_id or 'auto'}"
        )
        reload_games()

    def do_sync() -> None:
        nonlocal games
        esp = find_esp_mount(config.efi_mount or None)
        win_json = (handoff_dir_for_esp(esp) / "win_library.json") if esp else None
        games, added, updated = sync_libraries(games, win_library_json=win_json)
        save_library(config.resolved_library_path(), games)
        refresh_list()
        status_var.set(f"Synced library: +{added} added, {updated} updated ({len(games)} total).")

    def do_win_desktop() -> None:
        if not messagebox.askyesno(
            "Boot Windows Desktop Once",
            "Reboot once into normal Windows Desktop (explorer.exe)?\n\n"
            "One-shot UEFI BootNext will automatically return to Linux on the next restart.",
        ):
            return
        try:
            rep = launch_windows_desktop(config, dry_run=False)
            status_var.set(rep.message)
        except Exception as exc:
            messagebox.showerror("Windows Desktop Boot Failed", str(exc))

    def open_add_dialog() -> None:
        dlg = tk.Toplevel(root)
        dlg.title("Add Game to NTBridge")
        dlg.geometry("500x360")
        dlg.configure(bg=BG)
        dlg.transient(root)
        dlg.grab_set()

        fields = {
            "id": tk.StringVar(),
            "name": tk.StringVar(),
            "runtime": tk.StringVar(value="win-kernel"),
            "launcher": tk.StringVar(value="steam"),
            "target": tk.StringVar(),
            "watch": tk.StringVar(),
            "notes": tk.StringVar(),
        }

        frm = tk.Frame(dlg, bg=BG, padx=18, pady=14)
        frm.pack(fill="both", expand=True)

        def add_row(r: int, lbl: str, key: str, choices: tuple[str, ...] | None = None) -> None:
            tk.Label(frm, text=lbl, bg=BG, fg=FG, anchor="w").grid(row=r, column=0, sticky="w", pady=5)
            if choices:
                box = ttk.Combobox(frm, textvariable=fields[key], values=choices, state="readonly")
                box.grid(row=r, column=1, sticky="ew", padx=(10, 0), pady=5)
            else:
                tk.Entry(frm, textvariable=fields[key], bg=CARD, fg=FG, insertbackground=FG, relief="flat").grid(
                    row=r, column=1, sticky="ew", padx=(10, 0), pady=5, ipady=4
                )

        frm.columnconfigure(1, weight=1)
        add_row(0, "Game ID (slug):", "id")
        add_row(1, "Display Name:", "name")
        add_row(2, "Runtime:", "runtime", VALID_RUNTIMES)
        add_row(3, "Launcher:", "launcher", VALID_LAUNCHERS)
        add_row(4, "Target (URI/path):", "target")
        add_row(5, "Watch Process(es):", "watch")
        add_row(6, "Notes:", "notes")

        def save_new() -> None:
            gid = fields["id"].get().strip()
            target = fields["target"].get().strip()
            if not gid or not target:
                messagebox.showerror("Missing Fields", "Game ID and Target are required.", parent=dlg)
                return
            entry = GameEntry(
                id=gid,
                name=fields["name"].get().strip() or gid,
                runtime=fields["runtime"].get(),
                launcher=fields["launcher"].get(),
                target=target,
                watch_process=fields["watch"].get().strip(),
                notes=fields["notes"].get().strip(),
                source="manual",
            )
            nonlocal games
            games = [g for g in games if g.id != gid]
            games.append(entry)
            save_library(config.resolved_library_path(), games)
            refresh_list()
            status_var.set(f"Added '{entry.name}' ({entry.runtime}).")
            dlg.destroy()

        btns = tk.Frame(dlg, bg=PANEL, padx=16, pady=10)
        btns.pack(fill="x")
        tk.Button(btns, text="Cancel", bg=CARD, fg=FG, relief="flat", padx=14, command=dlg.destroy).pack(side="left")
        tk.Button(btns, text="Save Game", bg=ACCENT, fg="#ffffff", relief="flat", padx=16, command=save_new).pack(side="right")

    for text, cmd in (
        ("Sync", do_sync),
        ("Add Game", open_add_dialog),
        ("Win Desktop", do_win_desktop),
        ("Setup Wizard", open_setup),
    ):
        tk.Button(right_hdr, text=text, bg=CARD, fg=FG, relief="flat", padx=10, pady=4, command=cmd).pack(side="left", padx=4)

    # Filter bar
    fbar = tk.Frame(root, bg=BG, padx=18, pady=10)
    fbar.pack(fill="x")
    filter_btns: dict[str, tk.Button] = {}

    def set_filter(key: str) -> None:
        active_filter.set(key)
        for k, b in filter_btns.items():
            b.config(bg=ACCENT if k == key else CARD, fg="#ffffff" if k == key else FG)
        refresh_list()

    for key in ("all", "win-kernel", "steam-proton", "xbox-cloud", "ntrun", "linux-native"):
        btn = tk.Button(fbar, text=RUNTIME_LABELS[key], bg=CARD, fg=FG, relief="flat", padx=10, pady=4,
                        command=lambda k=key: set_filter(k))
        btn.pack(side="left", padx=(0, 6))
        filter_btns[key] = btn

    search_entry = tk.Entry(fbar, textvariable=search_var, bg=CARD, fg=FG, insertbackground=FG, relief="flat", width=22)
    search_entry.pack(side="right", ipady=4)
    tk.Label(fbar, text="Search:", bg=BG, fg=MUTED).pack(side="right", padx=(0, 6))

    # Split content
    main = tk.Frame(root, bg=BG, padx=18, pady=6)
    main.pack(fill="both", expand=True)

    list_frame = tk.Frame(main, bg=PANEL)
    list_frame.pack(side="left", fill="both", expand=False)
    listbox = tk.Listbox(
        list_frame, width=38, bg=PANEL, fg=FG, selectbackground=ACCENT, selectforeground="#ffffff",
        highlightthickness=0, borderwidth=0, activestyle="none", font=("Sans", 11),
    )
    listbox.pack(fill="both", expand=True, padx=6, pady=6)

    detail = tk.Frame(main, bg=CARD, padx=22, pady=18)
    detail.pack(side="left", fill="both", expand=True, padx=(14, 0))

    d_title = tk.Label(detail, text="Select a game", bg=CARD, fg=FG, font=("Sans", 18, "bold"), anchor="w")
    d_title.pack(fill="x")
    d_badge = tk.Label(detail, text="", bg=CARD, fg=ACCENT, font=("Sans", 10, "bold"), anchor="w")
    d_badge.pack(fill="x", pady=(4, 14))
    d_meta = tk.Label(detail, text="", bg=CARD, fg=FG, font=("Monospace", 10), justify="left", anchor="nw")
    d_meta.pack(fill="x")
    d_notes = tk.Label(detail, text="", bg=CARD, fg=MUTED, font=("Sans", 10), justify="left", anchor="nw", wraplength=480)
    d_notes.pack(fill="x", pady=(14, 0))

    esp_cur = find_esp_mount(config.efi_mount or None)
    last_run = read_last_run(handoff_dir_for_esp(esp_cur)) if esp_cur else None
    last_txt = (
        f"Last Windows run: {last_run.name or last_run.id} — status={last_run.status} ({last_run.duration_sec}s)"
        if last_run else "Last Windows run: none recorded yet"
    )
    tk.Label(detail, text=last_txt, bg=CARD, fg=MUTED, font=("Sans", 9), anchor="w").pack(side="bottom", fill="x", pady=(12, 0))

    actions = tk.Frame(detail, bg=CARD)
    actions.pack(side="bottom", fill="x", pady=(16, 0))

    def selected_game() -> GameEntry | None:
        sel = listbox.curselection()
        if not sel:
            return None
        idx = sel[0]
        return filtered[idx] if 0 <= idx < len(filtered) else None

    def on_launch(dry_run: bool) -> None:
        g = selected_game()
        if g is None:
            return
        if not dry_run and g.runtime == "win-kernel":
            if not messagebox.askyesno(
                f"Switch Kernel for {g.name}",
                f"Write one-shot handoff and reboot into Windows Console Mode for {g.name}?\n\n"
                "You will return to Linux automatically when you quit the game.",
            ):
                return
        try:
            rep = launch_game(g, config, dry_run=dry_run, detached=True)
            status_var.set(rep.message)
            if dry_run:
                messagebox.showinfo("Dry-Run Preview", rep.message)
        except Exception as exc:
            messagebox.showerror("Launch Error", str(exc))

    def on_remove() -> None:
        nonlocal games
        g = selected_game()
        if g is None:
            return
        if not messagebox.askyesno("Remove Game", f"Remove '{g.name}' from your library?"):
            return
        games = [x for x in games if x.id != g.id]
        save_library(config.resolved_library_path(), games)
        refresh_list()
        status_var.set(f"Removed '{g.name}'.")

    tk.Button(actions, text="Launch Game", bg=ACCENT, fg="#ffffff", relief="flat", padx=20, pady=8,
              font=("Sans", 11, "bold"), command=lambda: on_launch(False)).pack(side="left")
    tk.Button(actions, text="Dry-Run Preview", bg=PANEL, fg=FG, relief="flat", padx=14, pady=8,
              command=lambda: on_launch(True)).pack(side="left", padx=(8, 0))
    tk.Button(actions, text="Remove", bg=PANEL, fg="#f85149", relief="flat", padx=12, pady=8,
              command=on_remove).pack(side="right")

    def show_detail(_evt=None) -> None:
        g = selected_game()
        if g is None:
            d_title.config(text="No game selected")
            d_badge.config(text="")
            d_meta.config(text="")
            d_notes.config(text="")
            return
        d_title.config(text=g.name)
        d_badge.config(
            text=RUNTIME_LABELS.get(g.runtime, g.runtime).upper(),
            fg=RUNTIME_COLORS.get(g.runtime, ACCENT),
        )
        d_meta.config(
            text=(
                f"ID:        {g.id}\n"
                f"Runtime:   {g.runtime}\n"
                f"Launcher:  {g.launcher}\n"
                f"Target:    {g.target or '(none)'}\n"
                f"Watch:     {g.watch_process or '(none)'}\n"
                f"Source:    {g.source}"
            )
        )
        d_notes.config(text=g.notes or "Ready to launch.")

    def refresh_list() -> None:
        nonlocal filtered
        q = search_var.get().strip().lower()
        flt = active_filter.get()
        filtered = [
            g for g in games
            if (flt == "all" or g.runtime == flt)
            and (not q or q in g.name.lower() or q in g.id.lower())
        ]
        listbox.delete(0, "end")
        for g in filtered:
            tag = "WIN" if g.runtime == "win-kernel" else g.runtime.split("-")[0].upper()
            listbox.insert("end", f" [{tag:<5}] {g.name}")
        if filtered:
            listbox.selection_set(0)
        show_detail()

    def reload_games() -> None:
        nonlocal games
        games = load_library(config.resolved_library_path())
        refresh_list()

    def move_selection(delta: int) -> None:
        if not filtered:
            return
        sel = listbox.curselection()
        cur = sel[0] if sel else 0
        nxt = (cur + delta) % len(filtered)
        listbox.selection_clear(0, "end")
        listbox.selection_set(nxt)
        listbox.see(nxt)
        show_detail()

    def cycle_filter(delta: int) -> None:
        cur = active_filter.get()
        idx = FILTER_ORDER.index(cur) if cur in FILTER_ORDER else 0
        set_filter(FILTER_ORDER[(idx + delta) % len(FILTER_ORDER)])

    def handle_action(action: str) -> None:
        if action == "up":
            move_selection(-1)
        elif action == "down":
            move_selection(1)
        elif action == "prev_filter":
            cycle_filter(-1)
        elif action == "next_filter":
            cycle_filter(1)
        elif action == "confirm":
            on_launch(False)
        elif action == "dry_run":
            on_launch(True)
        elif action == "sync":
            do_sync()
        elif action == "setup":
            open_setup()
        elif action == "back":
            status_var.set("Controls: D-Pad/Arrows Move | LB/RB Filter | A/Enter Launch | X Dry-Run | Y Sync | Start Setup")

    def poll_gamepad() -> None:
        if gamepad.connected:
            pad_badge.config(text=f"  [Gamepad: {gamepad.device_name}]", fg="#3fb950")
        else:
            pad_badge.config(text="  [KB/Mouse]", fg=MUTED)
        for act in gamepad.drain_actions():
            handle_action(act)
        if root.winfo_exists():
            root.after(40, poll_gamepad)

    def _on_key(evt) -> None:
        if root.focus_get() is search_entry:
            if evt.keysym == "Escape":
                listbox.focus_set()
            return
        k = evt.keysym
        if k in ("Up", "k"):
            handle_action("up")
        elif k in ("Down", "j"):
            handle_action("down")
        elif k == "Return":
            handle_action("confirm")
        elif k == "Tab":
            handle_action("next_filter")
            return "break"
        elif k == "ISO_Left_Tab":
            handle_action("prev_filter")
            return "break"
        elif k in ("t", "T"):
            handle_action("dry_run")
        elif k in ("s", "S"):
            handle_action("sync")
        elif k == "slash":
            search_entry.focus_set()
            return "break"

    listbox.bind("<<ListboxSelect>>", show_detail)
    listbox.bind("<Double-Button-1>", lambda _e: on_launch(False))
    root.bind("<Key>", _on_key)
    search_var.trace_add("write", lambda *_: refresh_list())

    # Status bar
    sbar = tk.Label(root, textvariable=status_var, bg=PANEL, fg=MUTED, anchor="w", padx=18, pady=8, font=("Sans", 9))
    sbar.pack(fill="x")

    set_filter("all")
    gamepad.start()
    root.after(40, poll_gamepad)
    try:
        root.mainloop()
    finally:
        gamepad.stop()
    return 0
