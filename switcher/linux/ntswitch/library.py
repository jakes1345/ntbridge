"""Unified game library, curated anti-cheat routing, and Steam/Windows sync."""

from __future__ import annotations

import json
import re
from pathlib import Path

from .models import GameEntry

KNOWN_GAMES: list[GameEntry] = [
    GameEntry(
        id="apex-legends",
        name="Apex Legends",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/1172470",
        watch_process="r5apex_dx12.exe,r5apex.exe",
        notes="EA blocked Linux/Proton; routed to bare-metal Windows kernel.",
        source="preset",
        appid="1172470",
    ),
    GameEntry(
        id="valorant",
        name="VALORANT",
        runtime="win-kernel",
        launcher="riot",
        target="riotclient://launch-product/valorant/live",
        watch_process="VALORANT-Win64-Shipping.exe",
        notes="Requires Riot Vanguard (signed Windows kernel).",
        source="preset",
    ),
    GameEntry(
        id="fortnite",
        name="Fortnite",
        runtime="win-kernel",
        launcher="epic",
        target="com.epicgames.launcher://apps/Fortnite?action=launch&silent=true",
        watch_process="FortniteClient-Win64-Shipping.exe",
        notes="Requires Windows EAC anti-cheat.",
        source="preset",
    ),
    GameEntry(
        id="call-of-duty",
        name="Call of Duty",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/1938090",
        watch_process="cod.exe",
        notes="Requires Ricochet kernel anti-cheat.",
        source="preset",
        appid="1938090",
    ),
    GameEntry(
        id="rainbow-six-siege",
        name="Rainbow Six Siege",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/359550",
        watch_process="RainbowSix.exe,RainbowSix_Vulkan.exe",
        notes="Requires Windows BattlEye anti-cheat.",
        source="preset",
        appid="359550",
    ),
    GameEntry(
        id="destiny-2",
        name="Destiny 2",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/1085660",
        watch_process="destiny2.exe",
        notes="Requires Windows BattlEye anti-cheat.",
        source="preset",
        appid="1085660",
    ),
    GameEntry(
        id="forza-horizon-6",
        name="Forza Horizon 6",
        runtime="steam-proton",
        launcher="steam",
        target="steam://rungameid/2483190",
        notes="Steam Deck Verified / ProtonDB Gold. Tip: turn NVIDIA Reflex OFF on NVIDIA GPUs.",
        source="preset",
        appid="2483190",
    ),
    GameEntry(
        id="xbox-cloud-gaming",
        name="Xbox Game Pass (Cloud)",
        runtime="xbox-cloud",
        launcher="uri",
        target="https://www.xbox.com/play",
        notes="Instant Game Pass streaming on Linux via ntbridge-gamepass.",
        source="preset",
    ),
]

_KNOWN_BY_APPID: dict[str, GameEntry] = {g.appid: g for g in KNOWN_GAMES if g.appid}
_KNOWN_BY_ID: dict[str, GameEntry] = {g.id: g for g in KNOWN_GAMES}
_KNOWN_BY_NAME: dict[str, GameEntry] = {g.name.lower(): g for g in KNOWN_GAMES}


def load_library(path: Path, *, seed_if_missing: bool = True) -> list[GameEntry]:
    if not path.exists():
        return [GameEntry.from_dict(g.to_dict()) for g in KNOWN_GAMES] if seed_if_missing else []
    raw = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(raw, dict):
        items = raw.get("games", [])
    else:
        items = raw
    return [GameEntry.from_dict(item) for item in items]


def save_library(path: Path, games: list[GameEntry]) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    payload = {"version": 1, "games": [g.to_dict() for g in games]}
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return path


def _parse_acf(text: str) -> tuple[str, str]:
    am = re.search(r'"appid"\s+"(\d+)"', text)
    nm = re.search(r'"name"\s+"([^"]+)"', text)
    return (am.group(1) if am else "", nm.group(1) if nm else "")


def scan_linux_steam(steam_root: Path | None = None) -> list[GameEntry]:
    candidates = [steam_root] if steam_root else [
        Path.home() / ".local/share/Steam",
        Path.home() / ".steam/steam",
        Path.home() / ".var/app/com.valvesoftware.Steam/.local/share/Steam",
    ]
    found: list[GameEntry] = []
    seen_appids: set[str] = set()
    lib_dirs: list[Path] = []

    for root in candidates:
        if not root or not root.is_dir():
            continue
        lib_dirs.append(root)
        vdf = root / "steamapps" / "libraryfolders.vdf"
        if vdf.is_file():
            for match in re.finditer(r'"path"\s+"([^"]+)"', vdf.read_text(encoding="utf-8", errors="ignore")):
                p = Path(match.group(1).replace("\\\\", "\\"))
                if p.is_dir() and p not in lib_dirs:
                    lib_dirs.append(p)

    for lib in lib_dirs:
        steamapps = lib / "steamapps"
        if not steamapps.is_dir():
            continue
        for acf in sorted(steamapps.glob("appmanifest_*.acf")):
            appid, name = _parse_acf(acf.read_text(encoding="utf-8", errors="ignore"))
            if not appid or not name or appid in seen_appids:
                continue
            if any(skip in name for skip in ("Proton ", "Steam Linux Runtime", "Steamworks Common")):
                continue
            seen_appids.add(appid)
            known = _KNOWN_BY_APPID.get(appid)
            if known:
                found.append(
                    GameEntry(
                        id=known.id,
                        name=known.name,
                        runtime=known.runtime,
                        launcher="steam",
                        target=f"steam://rungameid/{appid}",
                        watch_process=known.watch_process,
                        notes=known.notes,
                        source="linux-steam",
                        appid=appid,
                    )
                )
            else:
                found.append(
                    GameEntry(
                        id=f"steam-{appid}",
                        name=name,
                        runtime="steam-proton",
                        launcher="steam",
                        target=f"steam://rungameid/{appid}",
                        source="linux-steam",
                        appid=appid,
                    )
                )
    return found


def import_windows_scan(win_library_json: Path) -> list[GameEntry]:
    if not win_library_json.is_file():
        return []
    raw = json.loads(win_library_json.read_text(encoding="utf-8-sig"))
    items = raw.get("games", []) if isinstance(raw, dict) else []
    imported: list[GameEntry] = []

    for item in items:
        appid = str(item.get("appid", ""))
        name = str(item.get("name", item.get("id", "")))
        gid = str(item.get("id", ""))
        launcher = str(item.get("launcher", "uri"))
        target = str(item.get("target", ""))
        watch = str(item.get("watch_process", ""))
        source = str(item.get("source", "windows-scan"))

        known = (
            _KNOWN_BY_APPID.get(appid)
            or _KNOWN_BY_ID.get(gid)
            or _KNOWN_BY_NAME.get(name.lower())
        )
        if known:
            gid = known.id
            if not watch:
                watch = known.watch_process
            # Windows-scanned anti-cheat or Xbox titles stay on win-kernel.
            runtime = "win-kernel" if (known.runtime == "win-kernel" or launcher == "xbox") else known.runtime
            notes = known.notes
        else:
            runtime = "win-kernel"
            notes = "Discovered on Windows gaming partition."

        if not gid or not target:
            continue

        imported.append(
            GameEntry(
                id=gid,
                name=name or gid,
                runtime=runtime,
                launcher=launcher,
                target=target,
                watch_process=watch,
                notes=notes,
                source=source,
                appid=appid,
            )
        )
    return imported


def sync_libraries(
    existing: list[GameEntry],
    *,
    win_library_json: Path | None = None,
    steam_root: Path | None = None,
) -> tuple[list[GameEntry], int, int]:
    """Merge discovered Linux Steam and Windows games without clobbering manual entries."""
    by_id: dict[str, GameEntry] = {g.id: g for g in existing}
    added = 0
    updated = 0

    discovered: list[GameEntry] = []
    discovered.extend(scan_linux_steam(steam_root))
    if win_library_json is not None:
        discovered.extend(import_windows_scan(win_library_json))

    for g in discovered:
        cur = by_id.get(g.id)
        if cur is None:
            by_id[g.id] = g
            added += 1
        elif cur.source == "preset":
            # Promote preset with discovered launcher/target/watch metadata
            cur.target = g.target or cur.target
            cur.launcher = g.launcher or cur.launcher
            if not cur.watch_process and g.watch_process:
                cur.watch_process = g.watch_process
            if g.runtime == "win-kernel":
                cur.runtime = "win-kernel"
            cur.source = g.source
            updated += 1
        elif cur.source != "manual":
            # Keep non-manual synced entries fresh while preserving user watch_process tweaks
            if not cur.watch_process and g.watch_process:
                cur.watch_process = g.watch_process
                updated += 1

    return list(by_id.values()), added, updated
