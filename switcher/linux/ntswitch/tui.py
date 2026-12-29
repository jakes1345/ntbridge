"""Big-Picture-style curses TUI for ntswitch."""

from __future__ import annotations

import curses

from .efi import find_esp_mount, find_windows_entry, handoff_dir_for_esp, read_efi_state
from .launcher import launch_game, launch_windows_desktop
from .library import load_library, save_library, sync_libraries
from .models import GameEntry, SwitcherConfig

BADGES = {
    "win-kernel": "[WIN-KERNEL]",
    "steam-proton": "[PROTON]    ",
    "ntrun": "[NTRUN]     ",
    "xbox-cloud": "[CLOUD]     ",
    "linux-native": "[LINUX]     ",
}


def _env_summary(config: SwitcherConfig) -> str:
    esp = find_esp_mount(config.efi_mount or None)
    esp_txt = str(esp) if esp else "ESP: missing"
    boot_txt = f"WinBoot: {config.windows_boot_id}" if config.windows_boot_id else "WinBoot: auto"
    if not config.windows_boot_id:
        try:
            win = find_windows_entry(read_efi_state())
            boot_txt = f"WinBoot: {win.boot_id}" if win else "WinBoot: not found"
        except Exception:
            boot_txt = "WinBoot: unavailable"
    return f"{esp_txt}  |  {boot_txt}"


def _draw(
    stdscr: "curses._CursesWindow",
    games: list[GameEntry],
    sel: int,
    status_line: str,
    header_info: str,
) -> None:
    stdscr.erase()
    h, w = stdscr.getmaxyx()

    title = " NTBridge Kernel Switcher // Unified Library "
    stdscr.addnstr(0, 0, title.ljust(w), w - 1, curses.A_REVERSE | curses.A_BOLD)
    stdscr.addnstr(1, 0, f" {header_info}", w - 1)
    stdscr.hline(2, 0, ord("-"), max(1, w - 1))

    list_w = max(32, min(w // 2, 54))
    max_rows = max(1, h - 6)
    offset = 0
    if sel >= max_rows:
        offset = sel - max_rows + 1

    for row in range(max_rows):
        idx = offset + row
        if idx >= len(games):
            break
        g = games[idx]
        badge = BADGES.get(g.runtime, f"[{g.runtime.upper()}]")
        line = f" {badge} {g.name}"
        attr = curses.A_REVERSE | curses.A_BOLD if idx == sel else curses.A_NORMAL
        stdscr.addnstr(3 + row, 0, line.ljust(list_w - 1), list_w - 1, attr)

    if w > list_w + 18:
        stdscr.vline(3, list_w, ord("|"), max_rows)
        if games:
            g = games[sel]
            dx = list_w + 2
            dw = w - dx - 1
            stdscr.addnstr(3, dx, g.name, dw, curses.A_BOLD)
            stdscr.addnstr(5, dx, f"ID:       {g.id}", dw)
            stdscr.addnstr(6, dx, f"Runtime:  {g.runtime}", dw)
            stdscr.addnstr(7, dx, f"Launcher: {g.launcher}", dw)
            stdscr.addnstr(8, dx, f"Target:   {g.target or '(desktop)'}", dw)
            stdscr.addnstr(9, dx, f"Watch:    {g.watch_process or '(none)'}", dw)
            stdscr.addnstr(10, dx, f"Source:   {g.source}", dw)
            if g.notes:
                stdscr.addnstr(12, dx, g.notes, dw)

    stdscr.hline(h - 3, 0, ord("-"), max(1, w - 1))
    stdscr.addnstr(h - 2, 0, f" {status_line}", w - 1)
    help_txt = " [Up/Down] Select  [Enter] Launch  [t] Dry-Run  [s] Sync  [d] Win Desktop  [q] Quit "
    stdscr.addnstr(h - 1, 0, help_txt.ljust(w), w - 1, curses.A_REVERSE)
    stdscr.refresh()


def run_tui(config: SwitcherConfig) -> int:
    def _loop(stdscr: "curses._CursesWindow") -> int:
        curses.curs_set(0)
        stdscr.keypad(True)
        games = load_library(config.resolved_library_path())
        sel = 0
        header = _env_summary(config)
        status = f"Loaded {len(games)} game(s). Press [t] to preview launch safely."

        while True:
            _draw(stdscr, games, sel, status, header)
            ch = stdscr.getch()
            if ch in (ord("q"), ord("Q"), 27):
                return 0
            if ch in (curses.KEY_UP, ord("k")) and games:
                sel = (sel - 1) % len(games)
            elif ch in (curses.KEY_DOWN, ord("j")) and games:
                sel = (sel + 1) % len(games)
            elif ch in (ord("t"), ord("T")) and games:
                try:
                    rep = launch_game(games[sel], config, dry_run=True)
                    status = rep.message
                except Exception as exc:
                    status = f"Error: {exc}"
            elif ch in (10, 13, curses.KEY_ENTER) and games:
                try:
                    rep = launch_game(games[sel], config, dry_run=False)
                    status = rep.message
                except Exception as exc:
                    status = f"Launch failed: {exc}"
            elif ch in (ord("d"), ord("D")):
                try:
                    rep = launch_windows_desktop(config, dry_run=True)
                    status = rep.message + " (use `ntswitch desktop` to reboot)"
                except Exception as exc:
                    status = f"Error: {exc}"
            elif ch in (ord("s"), ord("S")):
                esp = find_esp_mount(config.efi_mount or None)
                win_json = (handoff_dir_for_esp(esp) / "win_library.json") if esp else None
                games, added, updated = sync_libraries(games, win_library_json=win_json)
                save_library(config.resolved_library_path(), games)
                status = f"Synced library: +{added} added, {updated} updated."
                if sel >= len(games):
                    sel = max(0, len(games) - 1)

    return curses.wrapper(_loop)
