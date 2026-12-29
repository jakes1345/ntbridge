"""Data models and config persistence for ntswitch."""

from __future__ import annotations

import json
import os
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any

VALID_RUNTIMES = ("win-kernel", "steam-proton", "linux-native", "ntrun", "xbox-cloud")
VALID_LAUNCHERS = ("steam", "xbox", "uwp", "aumid", "exe", "uri", "ea", "riot", "epic", "desktop", "native")


def default_config_dir() -> Path:
    xdg = os.environ.get("XDG_CONFIG_HOME")
    base = Path(xdg) if xdg else Path.home() / ".config"
    return base / "ntbridge"


@dataclass
class GameEntry:
    id: str
    name: str
    runtime: str  # win-kernel | steam-proton | linux-native | ntrun | xbox-cloud
    launcher: str  # steam | xbox | exe | uri | riot | epic | ea | native
    target: str
    args: str = ""
    workdir: str = ""
    watch_process: str = ""
    launch_timeout_sec: int = 120
    countdown_sec: int = 5
    notes: str = ""
    source: str = "manual"
    appid: str = ""

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "GameEntry":
        return cls(
            id=str(data["id"]),
            name=str(data.get("name") or data["id"]),
            runtime=str(data.get("runtime", "win-kernel")),
            launcher=str(data.get("launcher", "steam")),
            target=str(data.get("target", "")),
            args=str(data.get("args", "")),
            workdir=str(data.get("workdir", "")),
            watch_process=str(data.get("watch_process", "")),
            launch_timeout_sec=int(data.get("launch_timeout_sec", 120)),
            countdown_sec=int(data.get("countdown_sec", 5)),
            notes=str(data.get("notes", "")),
            source=str(data.get("source", "manual")),
            appid=str(data.get("appid", "")),
        )


@dataclass
class SwitcherConfig:
    efi_mount: str = ""
    windows_boot_id: str = ""
    handoff_ttl_sec: int = 300
    countdown_sec: int = 5
    launch_timeout_sec: int = 120
    ntrun_path: str = "ntrun"
    gamepass_cmd: str = "ntbridge-gamepass"
    steam_cmd: str = "steam"
    library_path: str = ""
    config_path: str = ""

    def resolved_config_path(self) -> Path:
        return Path(self.config_path) if self.config_path else default_config_dir() / "config.json"

    def resolved_library_path(self) -> Path:
        return Path(self.library_path) if self.library_path else default_config_dir() / "library.json"

    def to_dict(self) -> dict[str, Any]:
        d = asdict(self)
        d.pop("config_path", None)
        return d

    @classmethod
    def load(cls, path: Path | None = None) -> "SwitcherConfig":
        cfg_path = path or (default_config_dir() / "config.json")
        if not cfg_path.exists():
            return cls(config_path=str(cfg_path))
        data = json.loads(cfg_path.read_text(encoding="utf-8"))
        return cls(
            efi_mount=str(data.get("efi_mount", "")),
            windows_boot_id=str(data.get("windows_boot_id", "")),
            handoff_ttl_sec=int(data.get("handoff_ttl_sec", 300)),
            countdown_sec=int(data.get("countdown_sec", 5)),
            launch_timeout_sec=int(data.get("launch_timeout_sec", 120)),
            ntrun_path=str(data.get("ntrun_path", "ntrun")),
            gamepass_cmd=str(data.get("gamepass_cmd", "ntbridge-gamepass")),
            steam_cmd=str(data.get("steam_cmd", "steam")),
            library_path=str(data.get("library_path", "")),
            config_path=str(cfg_path),
        )

    def save(self) -> Path:
        cfg_path = self.resolved_config_path()
        cfg_path.parent.mkdir(parents=True, exist_ok=True)
        cfg_path.write_text(json.dumps(self.to_dict(), indent=2) + "\n", encoding="utf-8")
        return cfg_path


@dataclass
class EfiEntry:
    boot_id: str
    label: str
    active: bool
    device_path: str = ""


@dataclass
class EfiState:
    boot_current: str | None = None
    boot_next: str | None = None
    boot_order: list[str] = field(default_factory=list)
    entries: list[EfiEntry] = field(default_factory=list)


@dataclass
class HandoffPayload:
    id: str
    name: str
    launcher: str
    target: str = ""
    args: str = ""
    workdir: str = ""
    watch_process: str = ""
    launch_timeout_sec: int = 120
    countdown_sec: int = 5
    return_to_linux: bool = True
    created_at: int = 0
    expires_at: int = 0
    nonce: str = ""
    version: int = 1


@dataclass
class RunResult:
    status: str
    id: str
    name: str
    duration_sec: int
    exit_code: int
    finished_at: int
    message: str
