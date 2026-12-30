"""Command-line interface for ntswitch."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from .efi import (
    clear_boot_next,
    find_esp_mount,
    find_windows_entry,
    handoff_dir_for_esp,
    read_efi_state,
)
from .gui import run_gui
from .handoff import clear_handoff, read_handoff, read_last_run
from .launcher import launch_game, launch_windows_desktop
from .library import load_library, save_library, sync_libraries
from .models import GameEntry, SwitcherConfig, VALID_RUNTIMES
from .oobe import export_windows_kit, run_oobe
from .tui import run_tui


def _cmd_doctor(config: SwitcherConfig, _args: argparse.Namespace) -> int:
    print("=== NTBridge Switcher Doctor ===")
    esp = find_esp_mount(config.efi_mount or None)
    if esp:
        print(f"  [ok]   ESP mount: {esp} (handoff dir: {handoff_dir_for_esp(esp)})")
    else:
        print("  [warn] ESP mount: not found (set NTBRIDGE_EFI_DIR or efi_mount in config.json)")

    try:
        state = read_efi_state()
        print(f"  [ok]   efibootmgr: BootCurrent={state.boot_current or '?'} BootNext={state.boot_next or 'none'}")
        win = find_windows_entry(state, config.windows_boot_id or None)
        if win:
            print(f"  [ok]   Windows Boot Manager: Boot{win.boot_id} ({win.label})")
        else:
            print("  [warn] Windows Boot Manager entry not found in UEFI entries")
    except Exception as exc:
        print(f"  [warn] efibootmgr unavailable: {exc}")

    ntsync = Path("/dev/ntsync").exists()
    print(f"  [{'ok' if ntsync else 'info'}] /dev/ntsync: {'available' if ntsync else 'not present'}")

    lib_path = config.resolved_library_path()
    games = load_library(lib_path)
    print(f"  [ok]   Library: {len(games)} game(s) ({lib_path})")
    return 0


def _cmd_list(config: SwitcherConfig, _args: argparse.Namespace) -> int:
    games = load_library(config.resolved_library_path())
    if not games:
        print("No games in library.")
        return 0
    for g in games:
        print(f"{g.id:<22} [{g.runtime:<12}] {g.name} ({g.launcher}: {g.target})")
    return 0


def _cmd_add(config: SwitcherConfig, args: argparse.Namespace) -> int:
    lib_path = config.resolved_library_path()
    games = load_library(lib_path)
    entry = GameEntry(
        id=args.id,
        name=args.name or args.id,
        runtime=args.runtime,
        launcher=args.launcher,
        target=args.target,
        args=args.game_args or "",
        workdir=args.workdir or "",
        watch_process=args.watch or "",
        notes=args.notes or "",
        source="manual",
    )
    games = [g for g in games if g.id != entry.id]
    games.append(entry)
    save_library(lib_path, games)
    print(f"Added/updated '{entry.id}' ({entry.runtime}) in {lib_path}")
    return 0


def _cmd_remove(config: SwitcherConfig, args: argparse.Namespace) -> int:
    lib_path = config.resolved_library_path()
    games = load_library(lib_path)
    remaining = [g for g in games if g.id != args.id]
    if len(remaining) == len(games):
        print(f"Game '{args.id}' not found.", file=sys.stderr)
        return 1
    save_library(lib_path, remaining)
    print(f"Removed '{args.id}'.")
    return 0


def _cmd_sync(config: SwitcherConfig, args: argparse.Namespace) -> int:
    lib_path = config.resolved_library_path()
    games = load_library(lib_path)
    win_json: Path | None = None
    if args.win_library:
        win_json = Path(args.win_library)
    else:
        esp = find_esp_mount(config.efi_mount or None)
        if esp:
            win_json = handoff_dir_for_esp(esp) / "win_library.json"
    steam_root = Path(args.steam_root) if args.steam_root else None
    merged, added, updated = sync_libraries(games, win_library_json=win_json, steam_root=steam_root)
    save_library(lib_path, merged)
    print(f"Synced library: {added} added, {updated} updated, {len(merged)} total.")
    return 0


def _cmd_launch(config: SwitcherConfig, args: argparse.Namespace) -> int:
    games = load_library(config.resolved_library_path())
    match = next((g for g in games if g.id == args.id), None)
    if match is None:
        print(f"Game '{args.id}' not found. Run 'ntswitch list' to see IDs.", file=sys.stderr)
        return 1
    try:
        rep = launch_game(match, config, dry_run=args.dry_run, no_return=args.no_return)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(rep.message)
    return 0 if rep.ok else 1


def _cmd_desktop(config: SwitcherConfig, args: argparse.Namespace) -> int:
    try:
        rep = launch_windows_desktop(config, dry_run=args.dry_run)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(rep.message)
    return 0 if rep.ok else 1


def _cmd_status(config: SwitcherConfig, _args: argparse.Namespace) -> int:
    esp = find_esp_mount(config.efi_mount or None)
    if not esp:
        print("ESP not found (set NTBRIDGE_EFI_DIR or efi_mount).")
        return 1
    hdir = handoff_dir_for_esp(esp)
    pending = read_handoff(hdir)
    if pending:
        print(f"Pending handoff: {pending.id} ({pending.name}) via {pending.launcher} -> {pending.target}")
    else:
        print("Pending handoff: none")
    last = read_last_run(hdir)
    if last:
        print(
            f"Last run: {last.id} status={last.status} duration={last.duration_sec}s "
            f"exit={last.exit_code} ({last.message})"
        )
    else:
        print("Last run: none")
    return 0


def _cmd_cancel(config: SwitcherConfig, args: argparse.Namespace) -> int:
    esp = find_esp_mount(config.efi_mount or None)
    removed = False
    if esp:
        removed = clear_handoff(handoff_dir_for_esp(esp))
    print(f"Cleared pending handoff: {'yes' if removed else 'none present'}")
    if args.clear_boot_next:
        try:
            cmd = clear_boot_next(dry_run=args.dry_run)
            print(f"BootNext clear: {' '.join(cmd)}")
        except Exception as exc:
            print(f"warning: could not clear BootNext: {exc}", file=sys.stderr)
    return 0


def _cmd_setup(config: SwitcherConfig, args: argparse.Namespace) -> int:
    return run_oobe(
        config,
        force_cli=args.cli,
        first_boot_only=args.first_boot,
        non_interactive=args.non_interactive,
    )


def _cmd_export_kit(_config: SwitcherConfig, args: argparse.Namespace) -> int:
    dest = Path(args.dest).expanduser()
    files = export_windows_kit(dest)
    print(f"Exported {len(files)} file(s) to {dest}: {', '.join(files)}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="ntswitch",
        description="NTBridge Seamless Console-Mode Kernel Switcher",
    )
    p.add_argument("--config", help="Path to config.json")
    sub = p.add_subparsers(dest="command")

    sub.add_parser("doctor", help="Check ESP, UEFI BootNext, Windows entry, and library")
    sub.add_parser("list", help="List unified game library")

    pa = sub.add_parser("add", help="Add or update a game in the library")
    pa.add_argument("id")
    pa.add_argument("--name")
    pa.add_argument("--runtime", choices=VALID_RUNTIMES, default="win-kernel")
    pa.add_argument("--launcher", default="steam")
    pa.add_argument("--target", required=True)
    pa.add_argument("--args", dest="game_args", default="")
    pa.add_argument("--workdir", default="")
    pa.add_argument("--watch", default="")
    pa.add_argument("--notes", default="")

    pr = sub.add_parser("remove", help="Remove a game from the library")
    pr.add_argument("id")

    ps = sub.add_parser("sync", help="Scan Linux Steam and import Windows win_library.json")
    ps.add_argument("--win-library", help="Override path to win_library.json")
    ps.add_argument("--steam-root", help="Override Linux Steam root directory")

    pl = sub.add_parser("launch", help="Launch a game by ID")
    pl.add_argument("id")
    pl.add_argument("--dry-run", action="store_true", help="Preview launch without writing/rebooting")
    pl.add_argument("--no-return", action="store_true", help="Stay in Windows after game exits")

    pd = sub.add_parser("desktop", help="Reboot once into full Windows Desktop")
    pd.add_argument("--dry-run", action="store_true")

    sub.add_parser("status", help="Show pending handoff and last Windows run status")

    pc = sub.add_parser("cancel", help="Delete pending handoff.ini (and optionally clear BootNext)")
    pc.add_argument("--clear-boot-next", action="store_true")
    pc.add_argument("--dry-run", action="store_true")

    po = sub.add_parser("setup", help="Run NTBridge First-Boot Setup Wizard (GUI or CLI)")
    po.add_argument("--config", dest="setup_config", help="Path to config.json")
    po.add_argument("--cli", action="store_true", help="Force terminal setup instead of GUI")
    po.add_argument("--first-boot", action="store_true", help="Exit immediately if already completed")
    po.add_argument("--non-interactive", action="store_true", help="Accept detected defaults without prompting")

    pe = sub.add_parser("export-kit", help="Export Windows runner + PowerShell setup scripts to a folder")
    pe.add_argument("dest", nargs="?", default=str(Path.home() / "NTBridge-Windows-Kit"))

    sub.add_parser("gui", help="Open dark-mode desktop GUI game launcher")
    sub.add_parser("ui", help="Open interactive Big-Picture-style terminal UI")
    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    cfg_arg = getattr(args, "setup_config", None) or args.config
    config = SwitcherConfig.load(Path(cfg_arg) if cfg_arg else None)

    cmd = args.command or "ui"
    handlers = {
        "doctor": _cmd_doctor,
        "list": _cmd_list,
        "add": _cmd_add,
        "remove": _cmd_remove,
        "sync": _cmd_sync,
        "launch": _cmd_launch,
        "desktop": _cmd_desktop,
        "status": _cmd_status,
        "cancel": _cmd_cancel,
        "setup": _cmd_setup,
        "export-kit": _cmd_export_kit,
        "gui": lambda cfg, _a: run_gui(cfg),
        "ui": lambda cfg, _a: run_tui(cfg),
    }
    return handlers[cmd](config, args)
