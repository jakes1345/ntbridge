"""Launch dispatcher for win-kernel (UEFI BootNext), Proton, ntrun, Cloud, and native Linux."""

from __future__ import annotations

import secrets
import subprocess
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from .efi import (
    find_esp_mount,
    find_windows_entry,
    handoff_dir_for_esp,
    read_efi_state,
    set_boot_next,
    stage_handoff_privileged,
    trigger_reboot,
    validate_boot_id,
)
from .handoff import clear_handoff, format_handoff, write_handoff
from .models import GameEntry, HandoffPayload, SwitcherConfig

CommandRunner = Callable[[list[str]], subprocess.CompletedProcess[str]]


def _default_runner(cmd: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


@dataclass
class LaunchReport:
    ok: bool
    runtime: str
    dry_run: bool
    message: str
    commands: list[list[str]]
    handoff_path: str = ""
    boot_id: str = ""


def _resolve_win_boot_id(config: SwitcherConfig, runner: CommandRunner) -> str:
    if config.windows_boot_id:
        return validate_boot_id(config.windows_boot_id)
    state = read_efi_state(runner=runner)
    win = find_windows_entry(state)
    if win is None:
        raise RuntimeError(
            "Windows Boot Manager UEFI entry not found. Set windows_boot_id in config.json."
        )
    return validate_boot_id(win.boot_id)


def launch_game(
    game: GameEntry,
    config: SwitcherConfig,
    *,
    dry_run: bool = False,
    no_return: bool = False,
    detached: bool = False,
    runner: CommandRunner = _default_runner,
) -> LaunchReport:
    if game.runtime == "win-kernel":
        esp = find_esp_mount(config.efi_mount or None)
        if esp is None:
            raise RuntimeError(
                "EFI System Partition not mounted/found. Set efi_mount or NTBRIDGE_EFI_DIR."
            )
        boot_id = _resolve_win_boot_id(config, runner)
        hdir = handoff_dir_for_esp(esp)
        now = int(time.time())
        payload = HandoffPayload(
            id=game.id,
            name=game.name,
            launcher=game.launcher,
            target=game.target,
            args=game.args,
            workdir=game.workdir,
            watch_process=game.watch_process,
            launch_timeout_sec=game.launch_timeout_sec or config.launch_timeout_sec,
            countdown_sec=game.countdown_sec if game.countdown_sec >= 0 else config.countdown_sec,
            return_to_linux=not no_return,
            created_at=now,
            expires_at=now + config.handoff_ttl_sec,
            nonce=secrets.token_hex(8),
        )

        if dry_run:
            bn_cmd = set_boot_next(boot_id, dry_run=True, runner=runner)
            rb_cmd = trigger_reboot(dry_run=True, runner=runner)
            return LaunchReport(
                ok=True,
                runtime="win-kernel",
                dry_run=True,
                message=f"[dry-run] Would write {hdir / 'handoff.ini'}, set BootNext={boot_id}, and reboot into {game.name}.",
                commands=[bn_cmd, rb_cmd],
                handoff_path=str(hdir / "handoff.ini"),
                boot_id=boot_id,
            )

        try:
            hpath = write_handoff(hdir, payload)
        except PermissionError:
            # Root-owned /boot/efi: stage into temp file and commit + set BootNext atomically via helper.
            with tempfile.NamedTemporaryFile("w", encoding="utf-8", delete=False, suffix=".ini") as tf:
                tf.write(format_handoff(payload))
                staged = Path(tf.name)
            try:
                bn_cmd = stage_handoff_privileged(esp, boot_id, staged, dry_run=False, runner=runner)
            finally:
                staged.unlink(missing_ok=True)
            rb_cmd = trigger_reboot(dry_run=False, runner=runner)
            return LaunchReport(
                ok=True,
                runtime="win-kernel",
                dry_run=False,
                message=f"Rebooting into Windows Console Mode for {game.name} (BootNext={boot_id}).",
                commands=[bn_cmd, rb_cmd],
                handoff_path=str(hdir / "handoff.ini"),
                boot_id=boot_id,
            )

        try:
            bn_cmd = set_boot_next(boot_id, dry_run=False, runner=runner)
        except Exception:
            # Never leave a stale handoff.ini behind if BootNext failed.
            clear_handoff(hdir)
            raise

        rb_cmd = trigger_reboot(dry_run=False, runner=runner)
        return LaunchReport(
            ok=True,
            runtime="win-kernel",
            dry_run=False,
            message=f"Rebooting into Windows Console Mode for {game.name} (BootNext={boot_id}).",
            commands=[bn_cmd, rb_cmd],
            handoff_path=str(hpath),
            boot_id=boot_id,
        )

    if game.runtime == "steam-proton":
        cmd = [config.steam_cmd, game.target]
    elif game.runtime == "ntrun":
        cmd = [config.ntrun_path, game.target]
        if game.args:
            cmd.extend(game.args.split())
    elif game.runtime == "xbox-cloud":
        cmd = [config.gamepass_cmd]
    elif game.runtime == "linux-native":
        cmd = [game.target]
        if game.args:
            cmd.extend(game.args.split())
    else:
        raise ValueError(f"Unsupported runtime: {game.runtime!r}")

    if dry_run:
        return LaunchReport(
            ok=True,
            runtime=game.runtime,
            dry_run=True,
            message=f"[dry-run] Would run: {' '.join(cmd)}",
            commands=[cmd],
        )

    if detached and runner is _default_runner:
        subprocess.Popen(cmd, start_new_session=True)
        return LaunchReport(
            ok=True,
            runtime=game.runtime,
            dry_run=False,
            message=f"Started {game.name} via {game.runtime}.",
            commands=[cmd],
        )

    res = runner(cmd)
    return LaunchReport(
        ok=res.returncode == 0,
        runtime=game.runtime,
        dry_run=False,
        message=f"Launched {game.name} via {game.runtime} (rc={res.returncode}).",
        commands=[cmd],
    )


def launch_windows_desktop(
    config: SwitcherConfig,
    *,
    dry_run: bool = False,
    runner: CommandRunner = _default_runner,
) -> LaunchReport:
    desktop_entry = GameEntry(
        id="windows-desktop",
        name="Windows Desktop",
        runtime="win-kernel",
        launcher="desktop",
        target="",
        countdown_sec=0,
    )
    return launch_game(desktop_entry, config, dry_run=dry_run, no_return=True, runner=runner)
