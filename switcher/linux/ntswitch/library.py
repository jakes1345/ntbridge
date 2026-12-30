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
        notes=(
            "Black Ops 7, Black Ops 6, Modern Warfare III and Warzone all launch from this entry. "
            "Requires Ricochet kernel anti-cheat; Black Ops 7 also needs Secure Boot and TPM 2.0 on in firmware."
        ),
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
        id="escape-from-tarkov",
        name="Escape from Tarkov",
        runtime="win-kernel",
        launcher="exe",
        target=r"C:\Battlestate Games\BsgLauncher\BsgLauncher.exe",
        workdir=r"C:\Battlestate Games\BsgLauncher",
        watch_process="EscapeFromTarkov.exe,EscapeFromTarkovArena.exe",
        launch_timeout_sec=900,
        notes=(
            "Requires Windows BattlEye anti-cheat (no Linux/Proton support). "
            "Opens the BSG Launcher; press Play there. Steam copies are re-pointed by `ntswitch sync`."
        ),
        source="preset",
        appid="3932890",
    ),
    GameEntry(
        id="gta-v-enhanced",
        name="Grand Theft Auto V Enhanced",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/3240220",
        watch_process="GTA5_Enhanced.exe",
        launch_timeout_sec=300,
        notes="GTA Online requires Windows BattlEye anti-cheat. Story Mode also runs on Linux via Proton.",
        source="preset",
        appid="3240220",
    ),
    GameEntry(
        id="gta-v-legacy",
        name="Grand Theft Auto V Legacy",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/271590",
        watch_process="GTA5.exe",
        launch_timeout_sec=300,
        notes="GTA Online requires Windows BattlEye anti-cheat. Story Mode also runs on Linux via Proton.",
        source="preset",
        appid="271590",
    ),
    GameEntry(
        id="call-of-duty-black-ops-cold-war",
        name="Call of Duty: Black Ops Cold War",
        runtime="steam-proton",
        launcher="steam",
        target="steam://rungameid/1985810",
        notes="No kernel anti-cheat. Community reports it running under Proton; not officially supported on Linux.",
        source="preset",
        appid="1985810",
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

def _norm_name(name: str) -> str:
    """Lower-case a store display name and drop trademark symbols."""
    return " ".join(name.replace("\u00ae", "").replace("\u2122", "").lower().split())


_KNOWN_BY_APPID: dict[str, GameEntry] = {g.appid: g for g in KNOWN_GAMES if g.appid}
_KNOWN_BY_ID: dict[str, GameEntry] = {g.id: g for g in KNOWN_GAMES}
_KNOWN_BY_NAME: dict[str, GameEntry] = {_norm_name(g.name): g for g in KNOWN_GAMES}

# Steam store pages that belong to another catalog entry (same launcher, same
# anti-cheat). A discovered copy keeps its own appid in the launch target.
_APPID_ALIASES: dict[str, str] = {
    "3606480": "call-of-duty",  # Call of Duty: Black Ops 7
    "2933620": "call-of-duty",  # Call of Duty: Black Ops 6
    "2519060": "call-of-duty",  # Call of Duty: Modern Warfare III (2023)
    "1962663": "call-of-duty",  # Call of Duty: Warzone
}
for _appid, _gid in _APPID_ALIASES.items():
    _KNOWN_BY_APPID.setdefault(_appid, _KNOWN_BY_ID[_gid])

# Store/launcher display names that differ from the preset name.
_NAME_ALIASES: dict[str, str] = {
    "grand theft auto v": "gta-v-legacy",
    "grand theft auto v: legacy": "gta-v-legacy",
    "grand theft auto v: enhanced": "gta-v-enhanced",
    "gta v": "gta-v-legacy",
    "gta v enhanced": "gta-v-enhanced",
    "escape from tarkov: arena": "escape-from-tarkov",
    "escape from tarkov arena": "escape-from-tarkov",
    "call of duty: black ops 7": "call-of-duty",
    "call of duty: black ops 6": "call-of-duty",
    "call of duty: modern warfare iii": "call-of-duty",
    "call of duty: warzone": "call-of-duty",
    "call of duty black ops: cold war": "call-of-duty-black-ops-cold-war",
}
for _alias, _gid in _NAME_ALIASES.items():
    _KNOWN_BY_NAME.setdefault(_alias, _KNOWN_BY_ID[_gid])

# Anti-cheat titles whose single-player mode still runs on Linux under Proton.
# When one is installed in Linux Steam it gets a second, no-reboot library entry.
_PROTON_OFFLINE_MODES: dict[str, tuple[str, str]] = {
    "3240220": ("Story Mode", "Single-player on Linux via Proton. GTA Online needs the Windows entry."),
    "271590": ("Story Mode", "Single-player on Linux via Proton. GTA Online needs the Windows entry."),
}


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
            offline = _PROTON_OFFLINE_MODES.get(appid)
            if known and offline and known.runtime == "win-kernel":
                # A Linux-side install can only serve the offline mode; the
                # win-kernel preset keeps pointing at the Windows partition.
                mode, mode_notes = offline
                found.append(
                    GameEntry(
                        id=f"{known.id}-{mode.lower().replace(' ', '-')}",
                        name=f"{known.name} ({mode})",
                        runtime="steam-proton",
                        launcher="steam",
                        target=f"steam://rungameid/{appid}",
                        notes=mode_notes,
                        source="linux-steam",
                        appid=appid,
                    )
                )
            elif known:
                found.append(
                    GameEntry(
                        id=known.id,
                        name=known.name,
                        runtime=known.runtime,
                        launcher="steam",
                        target=f"steam://rungameid/{appid}",
                        watch_process=known.watch_process,
                        launch_timeout_sec=known.launch_timeout_sec,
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
        args = str(item.get("args", ""))
        workdir = str(item.get("workdir", ""))
        source = str(item.get("source", "windows-scan"))
        timeout = 120

        known = (
            _KNOWN_BY_APPID.get(appid)
            or _KNOWN_BY_ID.get(gid)
            or _KNOWN_BY_NAME.get(_norm_name(name))
        )
        if known:
            gid = known.id
            if not watch:
                watch = known.watch_process
            # Windows-scanned anti-cheat or Xbox titles stay on win-kernel.
            runtime = "win-kernel" if (known.runtime == "win-kernel" or launcher == "xbox") else known.runtime
            notes = known.notes
            timeout = known.launch_timeout_sec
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
                args=args,
                workdir=workdir,
                watch_process=watch,
                launch_timeout_sec=timeout,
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
            if g.target:
                # args/workdir belong to the target they were discovered with.
                cur.target = g.target
                cur.args = g.args
                cur.workdir = g.workdir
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
