"""UEFI BootNext inspection, validation, and ESP discovery."""

from __future__ import annotations

import os
import re
import subprocess
from pathlib import Path
from typing import Callable

from .models import EfiEntry, EfiState

BOOT_ID_RE = re.compile(r"^[0-9A-Fa-f]{4}$")
ENTRY_LINE_RE = re.compile(r"^Boot([0-9A-Fa-f]{4})(\*?)\s+(.*)$")
CURRENT_RE = re.compile(r"^BootCurrent:\s*([0-9A-Fa-f]{4})\s*$")
NEXT_RE = re.compile(r"^BootNext:\s*([0-9A-Fa-f]{4})\s*$")
ORDER_RE = re.compile(r"^BootOrder:\s*(.+?)\s*$")

CommandRunner = Callable[[list[str]], subprocess.CompletedProcess[str]]


def _default_runner(cmd: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def validate_boot_id(boot_id: str) -> str:
    cleaned = boot_id.strip().upper()
    if not BOOT_ID_RE.match(cleaned):
        raise ValueError(f"Invalid UEFI boot ID {boot_id!r} (expected 4 hex digits, e.g. 0002)")
    return cleaned


def parse_efibootmgr(output: str) -> EfiState:
    state = EfiState()
    for raw_line in output.splitlines():
        line = raw_line.strip()
        if not line:
            continue

        m = CURRENT_RE.match(line)
        if m:
            state.boot_current = m.group(1).upper()
            continue

        m = NEXT_RE.match(line)
        if m:
            state.boot_next = m.group(1).upper()
            continue

        m = ORDER_RE.match(line)
        if m:
            ids = [tok.strip().upper() for tok in m.group(1).split(",") if tok.strip()]
            state.boot_order = [bid for bid in ids if BOOT_ID_RE.match(bid)]
            continue

        m = ENTRY_LINE_RE.match(line)
        if m:
            boot_id = m.group(1).upper()
            active = m.group(2) == "*"
            rest = m.group(3)
            if "\t" in rest:
                label, device_path = rest.split("\t", 1)
            else:
                parts = re.split(r"\s{2,}", rest, maxsplit=1)
                if len(parts) == 2:
                    label, device_path = parts
                else:
                    # Fallback when separated by a single space before HD(/PciRoot(
                    dm = re.search(r"\s+(HD\(|PciRoot\(|FvVol\(|VenHw\()", rest)
                    if dm:
                        label = rest[: dm.start()]
                        device_path = rest[dm.start() + 1 :]
                    else:
                        label, device_path = rest, ""
            state.entries.append(
                EfiEntry(
                    boot_id=boot_id,
                    label=label.strip(),
                    active=active,
                    device_path=device_path.strip(),
                )
            )
    return state


def read_efi_state(runner: CommandRunner = _default_runner) -> EfiState:
    res = runner(["efibootmgr", "-v"])
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or "efibootmgr failed")
    return parse_efibootmgr(res.stdout)


def find_windows_entry(state: EfiState, preferred_id: str | None = None) -> EfiEntry | None:
    if preferred_id:
        pid = validate_boot_id(preferred_id)
        for entry in state.entries:
            if entry.boot_id == pid:
                return entry

    # Prefer exact bootmgfw.efi path match (case-insensitive)
    for entry in state.entries:
        if "bootmgfw.efi" in entry.device_path.lower():
            return entry

    # Fallback to label match
    for entry in state.entries:
        if "windows boot manager" in entry.label.lower():
            return entry
    return None


def find_esp_mount(override: str | None = None) -> Path | None:
    explicit = override or os.environ.get("NTBRIDGE_EFI_DIR")
    if explicit:
        p = Path(explicit)
        return p if p.exists() and p.is_dir() else None

    for candidate in (Path("/boot/efi"), Path("/efi"), Path("/boot")):
        if candidate.is_dir() and ((candidate / "EFI").is_dir() or (candidate / "efi").is_dir()):
            return candidate
    return None


def handoff_dir_for_esp(esp_mount: Path) -> Path:
    return esp_mount / "NTBridge"


import shutil
import sys


def find_privileged_helper() -> str | None:
    for p in ("/usr/libexec/ntbridge-privileged", "/usr/local/libexec/ntbridge-privileged"):
        if Path(p).is_file() and os.access(p, os.X_OK):
            return p
    return None


def _prefer_pkexec() -> bool:
    return (
        os.geteuid() != 0
        and shutil.which("pkexec") is not None
        and (bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")) and not sys.stdin.isatty())
    )


def _maybe_sudo(cmd: list[str]) -> list[str]:
    if os.geteuid() == 0:
        return cmd
    if _prefer_pkexec():
        return ["pkexec", *cmd]
    return ["sudo", *cmd]


def stage_handoff_privileged(
    esp_mount: Path,
    boot_id: str,
    staged_file: Path,
    *,
    dry_run: bool = False,
    runner: CommandRunner = _default_runner,
) -> list[str]:
    """Use the Polkit/sudo helper to atomically write handoff.ini into a root-owned ESP and set BootNext."""
    bid = validate_boot_id(boot_id)
    helper = find_privileged_helper()
    if not helper:
        raise PermissionError(
            f"Cannot write to {esp_mount} and privileged helper (/usr/libexec/ntbridge-privileged) is not installed."
        )
    cmd = _maybe_sudo([helper, "stage-handoff", str(esp_mount), bid, str(staged_file)])
    if dry_run:
        return cmd
    res = runner(cmd)
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or "Privileged handoff staging failed")
    return cmd


def set_boot_next(
    boot_id: str,
    *,
    dry_run: bool = False,
    runner: CommandRunner = _default_runner,
) -> list[str]:
    bid = validate_boot_id(boot_id)
    helper = find_privileged_helper()
    if _prefer_pkexec() and helper:
        cmd = ["pkexec", helper, "set-boot-next", bid]
    else:
        cmd = _maybe_sudo(["efibootmgr", "-n", bid])
    if dry_run:
        return cmd
    res = runner(cmd)
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or f"Failed to set BootNext={bid}")
    return cmd


def clear_boot_next(
    *,
    dry_run: bool = False,
    runner: CommandRunner = _default_runner,
) -> list[str]:
    helper = find_privileged_helper()
    if _prefer_pkexec() and helper:
        cmd = ["pkexec", helper, "clear-boot-next"]
    else:
        cmd = _maybe_sudo(["efibootmgr", "-N"])
    if dry_run:
        return cmd
    res = runner(cmd)
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or "Failed to clear BootNext")
    return cmd


def trigger_reboot(
    *,
    dry_run: bool = False,
    runner: CommandRunner = _default_runner,
) -> list[str]:
    cmd = ["systemctl", "reboot"]
    if dry_run:
        return cmd
    res = runner(cmd)
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or "Failed to trigger reboot")
    return cmd
