"""Comprehensive tests for NTBridge Kernel Switcher (ntswitch + ntbridge-win-runner.exe)."""

from __future__ import annotations

import json
import subprocess
import sys
import time
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "switcher" / "linux"))

from ntswitch.cli import main as cli_main
from ntswitch.efi import (
    find_esp_mount,
    find_windows_entry,
    parse_efibootmgr,
    set_boot_next,
    validate_boot_id,
)
from ntswitch.handoff import clear_handoff, read_handoff, read_last_run, write_handoff
from ntswitch.launcher import launch_game, launch_windows_desktop
from ntswitch.library import load_library, sync_libraries
from ntswitch.models import GameEntry, HandoffPayload, SwitcherConfig

SAMPLE_EFIBOOTMGR = """\
BootCurrent: 0001
Timeout: 2 seconds
BootOrder: 0001,0002,0000,0003
Boot0000* Fedora Linux\tHD(1,GPT,1111,0x800,0x100000)/File(\\EFI\\fedora\\shimx64.efi)
Boot0001* NTBridge OS  HD(1,GPT,1111,0x800,0x100000)/File(\\EFI\\fedora\\grubx64.efi)
Boot0002* Windows Boot Manager\tHD(1,GPT,1111,0x800,0x100000)/File(\\EFI\\Microsoft\\Boot\\BOOTMGFW.EFI)WINDOWS
Boot0003  UEFI: PXE IPv4  PciRoot(0x0)/Pci(0x1f,0x6)
"""


def test_parse_efibootmgr_and_find_windows() -> None:
    state = parse_efibootmgr(SAMPLE_EFIBOOTMGR)
    assert state.boot_current == "0001"
    assert state.boot_next is None
    assert state.boot_order == ["0001", "0002", "0000", "0003"]
    assert len(state.entries) == 4
    assert state.entries[3].active is False

    win = find_windows_entry(state)
    assert win is not None
    assert win.boot_id == "0002"
    assert win.label == "Windows Boot Manager"

    # Also test label fallback when bootmgfw.efi path is absent
    label_only = "Boot000A* Windows Boot Manager\tHD(1,GPT,abcd)"
    st2 = parse_efibootmgr(label_only)
    win2 = find_windows_entry(st2)
    assert win2 is not None and win2.boot_id == "000A"


def test_boot_id_validation() -> None:
    assert validate_boot_id("00a2") == "00A2"
    for bad in ("", "000", "00001", "000G", "0001; rm -rf /", "-n 0002"):
        with pytest.raises(ValueError):
            validate_boot_id(bad)
    with pytest.raises(ValueError):
        set_boot_next("bad!", dry_run=True)


def test_find_esp_override(tmp_path: Path) -> None:
    assert find_esp_mount(str(tmp_path)) == tmp_path
    assert find_esp_mount(str(tmp_path / "does-not-exist")) is None


def test_handoff_roundtrip_sanitize_and_clear(tmp_path: Path) -> None:
    hdir = tmp_path / "NTBridge"
    now = int(time.time())
    payload = HandoffPayload(
        id="apex-legends",
        name="Apex\nLegends\r\n",
        launcher="steam",
        target="steam://rungameid/1172470",
        args="-novid",
        watch_process="r5apex_dx12.exe, r5apex.exe",
        launch_timeout_sec=90,
        countdown_sec=4,
        return_to_linux=True,
        created_at=now,
        expires_at=now + 300,
        nonce="deadbeef12345678",
    )
    hpath = write_handoff(hdir, payload)
    assert hpath.is_file()
    assert not (hdir / "handoff.ini.tmp").exists()

    parsed = read_handoff(hdir)
    assert parsed is not None
    assert parsed.id == "apex-legends"
    assert "\n" not in parsed.name and "\r" not in parsed.name
    assert parsed.name == "Apex Legends"
    assert parsed.nonce == "deadbeef12345678"
    assert parsed.return_to_linux is True

    assert clear_handoff(hdir) is True
    assert read_handoff(hdir) is None
    assert clear_handoff(hdir) is False


def test_cross_language_python_to_windows_runner_dry_run(tmp_path: Path) -> None:
    """Write handoff.ini from Python, execute real Windows .exe via ntrun, read last_run.ini back."""
    ntrun = REPO_ROOT / "build" / "ntrun"
    runner_exe = REPO_ROOT / "build" / "ntbridge-win-runner.exe"
    if not ntrun.is_file() or not runner_exe.is_file():
        pytest.skip("build artifacts not present")

    hdir = tmp_path / "NTBridge"
    now = int(time.time())
    write_handoff(
        hdir,
        HandoffPayload(
            id="apex-legends",
            name="Apex Legends",
            launcher="steam",
            target="steam://rungameid/1172470",
            watch_process="r5apex_dx12.exe,r5apex.exe",
            created_at=now,
            expires_at=now + 300,
        ),
    )

    res = subprocess.run(
        [str(ntrun), str(runner_exe), "--dry-run", "--handoff-dir", str(hdir)],
        capture_output=True,
        text=True,
        check=False,
    )
    assert res.returncode == 0, f"stdout={res.stdout}\nstderr={res.stderr}"
    assert "consumed handoff for apex-legends" in res.stdout

    # Handoff MUST be consumed to prevent boot loops!
    assert not (hdir / "handoff.ini").exists()

    last = read_last_run(hdir)
    assert last is not None
    assert last.status == "ok"
    assert last.id == "apex-legends"
    assert last.name == "Apex Legends"
    assert last.exit_code == 0


def test_launch_game_rollback_on_bootnext_failure(tmp_path: Path) -> None:
    esp = tmp_path / "esp"
    esp.mkdir()
    cfg = SwitcherConfig(efi_mount=str(esp), windows_boot_id="0002")
    apex = GameEntry(
        id="apex-legends",
        name="Apex Legends",
        runtime="win-kernel",
        launcher="steam",
        target="steam://rungameid/1172470",
        watch_process="r5apex_dx12.exe,r5apex.exe",
    )

    def failing_runner(cmd: list[str]) -> subprocess.CompletedProcess[str]:
        return subprocess.CompletedProcess(cmd, 1, "", "efibootmgr permission denied")

    with pytest.raises(RuntimeError, match="permission denied"):
        launch_game(apex, cfg, dry_run=False, runner=failing_runner)

    # Stale handoff.ini MUST have been rolled back!
    assert not (esp / "NTBridge" / "handoff.ini").exists()


def test_launch_game_all_runtimes_dry_run(tmp_path: Path) -> None:
    esp = tmp_path / "esp"
    esp.mkdir()
    cfg = SwitcherConfig(efi_mount=str(esp), windows_boot_id="0002")

    apex = GameEntry(id="apex", name="Apex", runtime="win-kernel", launcher="steam", target="steam://rungameid/1172470")
    r_win = launch_game(apex, cfg, dry_run=True)
    assert r_win.ok and r_win.boot_id == "0002" and "BootNext=0002" in r_win.message
    assert not (esp / "NTBridge" / "handoff.ini").exists()

    fh6 = GameEntry(id="fh6", name="FH6", runtime="steam-proton", launcher="steam", target="steam://rungameid/2483190")
    r_pro = launch_game(fh6, cfg, dry_run=True)
    assert r_pro.ok and r_pro.commands == [["steam", "steam://rungameid/2483190"]]

    cli_exe = GameEntry(id="tool", name="Tool", runtime="ntrun", launcher="exe", target="/tmp/tool.exe")
    r_nt = launch_game(cli_exe, cfg, dry_run=True)
    assert r_nt.ok and r_nt.commands == [["ntrun", "/tmp/tool.exe"]]

    cloud = GameEntry(id="gp", name="Cloud", runtime="xbox-cloud", launcher="uri", target="https://www.xbox.com/play")
    r_cl = launch_game(cloud, cfg, dry_run=True)
    assert r_cl.ok and r_cl.commands == [["ntbridge-gamepass"]]

    r_desk = launch_windows_desktop(cfg, dry_run=True)
    assert r_desk.ok and r_desk.runtime == "win-kernel" and "Windows Desktop" in r_desk.message


def test_sync_libraries_linux_steam_and_windows_json(tmp_path: Path) -> None:
    steam = tmp_path / "Steam"
    sa = steam / "steamapps"
    sa.mkdir(parents=True)
    (sa / "appmanifest_2483190.acf").write_text(
        '"AppState"\n{\n  "appid" "2483190"\n  "name" "Forza Horizon 6"\n}\n',
        encoding="utf-8",
    )
    (sa / "appmanifest_999999.acf").write_text(
        '"AppState"\n{\n  "appid" "999999"\n  "name" "Cool Indie Game"\n}\n',
        encoding="utf-8",
    )
    (sa / "appmanifest_1493710.acf").write_text(
        '"AppState"\n{\n  "appid" "1493710"\n  "name" "Proton Experimental"\n}\n',
        encoding="utf-8",
    )

    win_json = tmp_path / "win_library.json"
    win_json.write_text(
        json.dumps(
            {
                "version": 1,
                "games": [
                    {
                        "id": "steam-1172470",
                        "name": "Apex Legends",
                        "launcher": "steam",
                        "target": "steam://rungameid/1172470",
                        "source": "windows-steam",
                        "appid": "1172470",
                    },
                    {
                        "id": "xbox-halo-infinite",
                        "name": "Halo Infinite",
                        "launcher": "xbox",
                        "target": "Microsoft.254428597CFE2_8wekyb3d8bbwe!OlympusRelease",
                        "source": "windows-xbox",
                    },
                    {
                        "id": "valorant",
                        "name": "VALORANT",
                        "launcher": "riot",
                        "target": "riotclient://launch-product/valorant/live",
                        "source": "windows-riot",
                    },
                ],
            }
        ),
        encoding="utf-8",
    )

    merged, added, updated = sync_libraries([], win_library_json=win_json, steam_root=steam)
    by_id = {g.id: g for g in merged}
    assert added == 5 and updated == 0
    assert "steam-1493710" not in by_id  # Proton runtime skipped
    assert by_id["forza-horizon-6"].runtime == "steam-proton"
    assert by_id["steam-999999"].runtime == "steam-proton"
    assert by_id["apex-legends"].runtime == "win-kernel"
    assert "r5apex_dx12.exe" in by_id["apex-legends"].watch_process
    assert by_id["xbox-halo-infinite"].runtime == "win-kernel"
    assert by_id["valorant"].runtime == "win-kernel"
    assert by_id["valorant"].watch_process == "VALORANT-Win64-Shipping.exe"


def test_cli_end_to_end(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    esp = tmp_path / "esp"
    esp.mkdir()
    lib_path = tmp_path / "library.json"
    cfg_path = tmp_path / "config.json"
    cfg = SwitcherConfig(
        efi_mount=str(esp),
        windows_boot_id="0002",
        library_path=str(lib_path),
        config_path=str(cfg_path),
    )
    cfg.save()

    assert cli_main(["--config", str(cfg_path), "doctor"]) == 0
    doc_out = capsys.readouterr().out
    assert "=== NTBridge Switcher Doctor ===" in doc_out
    assert str(esp) in doc_out

    assert cli_main(["--config", str(cfg_path), "list"]) == 0
    out = capsys.readouterr().out
    assert "apex-legends" in out
    assert "forza-horizon-6" in out

    assert cli_main(
        [
            "--config", str(cfg_path),
            "add", "my-game",
            "--name", "My Game",
            "--runtime", "win-kernel",
            "--launcher", "exe",
            "--target", "C:\\Games\\mygame.exe",
            "--watch", "mygame.exe",
        ]
    ) == 0
    capsys.readouterr()
    assert any(g.id == "my-game" for g in load_library(lib_path))

    assert cli_main(["--config", str(cfg_path), "launch", "my-game", "--dry-run"]) == 0
    assert "BootNext=0002" in capsys.readouterr().out

    assert cli_main(["--config", str(cfg_path), "status"]) == 0
    assert "Pending handoff: none" in capsys.readouterr().out

    write_handoff(
        esp / "NTBridge",
        HandoffPayload(id="my-game", name="My Game", launcher="exe", target="C:\\Games\\mygame.exe"),
    )
    assert cli_main(["--config", str(cfg_path), "status"]) == 0
    assert "Pending handoff: my-game" in capsys.readouterr().out

    assert cli_main(["--config", str(cfg_path), "cancel", "--clear-boot-next", "--dry-run"]) == 0
    assert "Cleared pending handoff: yes" in capsys.readouterr().out

    assert cli_main(["--config", str(cfg_path), "remove", "my-game"]) == 0
    assert all(g.id != "my-game" for g in load_library(lib_path))


def test_oobe_first_boot_setup_and_windows_kit_export(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    from ntswitch.oobe import OobeChoices, apply_oobe_choices, export_windows_kit, is_oobe_done

    esp = tmp_path / "esp"
    esp.mkdir()
    kit_dir = tmp_path / "win-kit"
    cfg_path = tmp_path / "cfg" / "config.json"
    lib_path = tmp_path / "cfg" / "library.json"
    cfg = SwitcherConfig(efi_mount=str(esp), library_path=str(lib_path), config_path=str(cfg_path))

    assert is_oobe_done(cfg) is False

    ran_cmds: list[list[str]] = []

    def fake_flatpak(cmd: list[str]) -> subprocess.CompletedProcess[str]:
        ran_cmds.append(cmd)
        return subprocess.CompletedProcess(cmd, 0, "", "")

    summary = apply_oobe_choices(
        cfg,
        OobeChoices(
            efi_mount=str(esp),
            windows_boot_id="0002",
            countdown_sec=7,
            handoff_ttl_sec=600,
            install_flatpaks=["com.valvesoftware.Steam"],
            export_kit_dir=str(kit_dir),
            run_sync=True,
            normal_login_only=True,
        ),
        install_runner=fake_flatpak,
    )

    assert is_oobe_done(cfg) is True
    assert Path(str(summary["config_path"])).is_file()
    assert Path(str(summary["library_path"])).is_file()
    assert "install-runner.ps1" in summary["exported"]
    assert "README-WINDOWS.txt" in summary["exported"]
    assert (kit_dir / "install-runner.ps1").is_file()
    assert (kit_dir / "debloat-console.ps1").is_file()
    assert (kit_dir / "scan-games.ps1").is_file()
    assert (kit_dir / "ntbridge-win-runner.exe").is_file()
    assert summary["installed_apps"] == ["com.valvesoftware.Steam"]
    assert any("com.valvesoftware.Steam" in c for c in ran_cmds)

    reloaded = SwitcherConfig.load(cfg_path)
    assert reloaded.windows_boot_id == "0002"
    assert reloaded.countdown_sec == 7
    assert reloaded.handoff_ttl_sec == 600

    # --first-boot must exit cleanly with no output once oobe_done exists
    assert cli_main(["--config", str(cfg_path), "setup", "--first-boot", "--cli", "--non-interactive"]) == 0
    assert capsys.readouterr().out == ""

    # export-kit CLI command works standalone and includes SYSTEM ESP bridge script
    kit2 = tmp_path / "win-kit-cli"
    assert cli_main(["--config", str(cfg_path), "export-kit", str(kit2)]) == 0
    assert "Exported" in capsys.readouterr().out
    assert (kit2 / "README-WINDOWS.txt").is_file()
    assert (kit2 / "sync-esp-handoff.ps1").is_file()
    assert len(export_windows_kit(kit2)) >= 6

    # Invalid Boot ID must be rejected by apply_oobe_choices
    with pytest.raises(ValueError):
        apply_oobe_choices(
            cfg,
            OobeChoices(efi_mount=str(esp), windows_boot_id="not-hex", run_sync=False),
        )


def test_runner_edge_cases_and_privileged_helper_validation(tmp_path: Path) -> None:
    ntrun = REPO_ROOT / "build" / "ntrun"
    runner_exe = REPO_ROOT / "build" / "ntbridge-win-runner.exe"
    if ntrun.is_file() and runner_exe.is_file():
        hdir = tmp_path / "NTBridge"
        hdir.mkdir()
        now = int(time.time())

        # Desktop handoff records status=desktop
        write_handoff(
            hdir,
            HandoffPayload(
                id="windows-desktop",
                name="Windows Desktop",
                launcher="desktop",
                return_to_linux=False,
                created_at=now,
                expires_at=now + 300,
            ),
        )
        r = subprocess.run([str(ntrun), str(runner_exe), "--dry-run", "--handoff-dir", str(hdir)],
                           capture_output=True, text=True, check=False)
        assert r.returncode == 0
        last = read_last_run(hdir)
        assert last is not None and last.status == "desktop"

        # Expired handoff is consumed and records status=expired
        write_handoff(
            hdir,
            HandoffPayload(
                id="apex-legends",
                name="Apex Legends",
                launcher="steam",
                target="steam://rungameid/1172470",
                created_at=100,
                expires_at=200,
            ),
        )
        r2 = subprocess.run([str(ntrun), str(runner_exe), "--dry-run", "--handoff-dir", str(hdir)],
                            capture_output=True, text=True, check=False)
        assert r2.returncode == 4
        assert not (hdir / "handoff.ini").exists()
        last2 = read_last_run(hdir)
        assert last2 is not None and last2.status == "expired"

    # Privileged helper rejects bad boot IDs and path traversal
    helper = REPO_ROOT / "os" / "files" / "usr" / "libexec" / "ntbridge-privileged"
    bad_bid = subprocess.run(["bash", str(helper), "set-boot-next", "zzzz"], capture_output=True, text=True)
    assert bad_bid.returncode == 2
    bad_esp = subprocess.run(["bash", str(helper), "clear-handoff", "/tmp/../etc"], capture_output=True, text=True)
    assert bad_esp.returncode == 2


def test_linux_gamepad_event_decoder_and_poller(tmp_path: Path) -> None:
    import os
    import struct
    from ntswitch.gamepad import (
        GamepadPoller,
        JS_EVENT_AXIS,
        JS_EVENT_BUTTON,
        JS_EVENT_FORMAT,
        JS_EVENT_INIT,
        decode_js_event,
        parse_js_event,
    )

    # Synthetic button press & release + ignored init event
    pkt = struct.pack(JS_EVENT_FORMAT, 100, 1, JS_EVENT_BUTTON, 0)
    t, val, etype, num = parse_js_event(pkt)
    assert (t, val, etype, num) == (100, 1, JS_EVENT_BUTTON, 0)

    axis_state: dict[int, int] = {}
    assert decode_js_event(1, JS_EVENT_BUTTON | JS_EVENT_INIT, 0, axis_state) is None
    assert decode_js_event(1, JS_EVENT_BUTTON, 0, axis_state) == "confirm"
    assert decode_js_event(0, JS_EVENT_BUTTON, 0, axis_state) is None
    assert decode_js_event(1, JS_EVENT_BUTTON, 5, axis_state) == "next_filter"
    assert decode_js_event(1, JS_EVENT_BUTTON, 7, axis_state) == "setup"

    # Axis deadzone + edge-triggered repeat suppression + recenter
    assert decode_js_event(5000, JS_EVENT_AXIS, 1, axis_state) is None
    assert decode_js_event(30000, JS_EVENT_AXIS, 1, axis_state) == "down"
    assert decode_js_event(32000, JS_EVENT_AXIS, 1, axis_state) is None  # held
    assert decode_js_event(0, JS_EVENT_AXIS, 1, axis_state) is None      # recentered
    assert decode_js_event(-30000, JS_EVENT_AXIS, 1, axis_state) == "up"
    assert decode_js_event(32767, JS_EVENT_AXIS, 6, axis_state) == "next_filter"

    # Live GamepadPoller reading real js_event bytes from a named FIFO
    fifo = tmp_path / "js0"
    os.mkfifo(fifo)
    writer = os.open(str(fifo), os.O_RDWR | os.O_NONBLOCK)
    try:
        poller = GamepadPoller(device_finder=lambda: fifo)
        poller.start()
        os.write(
            writer,
            struct.pack(JS_EVENT_FORMAT, 1, 32767, JS_EVENT_AXIS, 7)
            + struct.pack(JS_EVENT_FORMAT, 2, 1, JS_EVENT_BUTTON, 2),
        )
        actions: list[str] = []
        deadline = time.time() + 2.0
        while len(actions) < 2 and time.time() < deadline:
            actions.extend(poller.drain_actions())
            time.sleep(0.02)
        poller.stop()
        assert actions == ["down", "dry_run"]
    finally:
        os.close(writer)





def test_tarkov_and_gta_presets_scan_import_and_handoff(tmp_path: Path) -> None:
    seeded = {g.id: g for g in load_library(tmp_path / "missing.json")}
    for gid in ("escape-from-tarkov", "gta-v-enhanced", "gta-v-legacy"):
        assert seeded[gid].runtime == "win-kernel"
        assert seeded[gid].source == "preset"
    assert seeded["escape-from-tarkov"].launcher == "exe"
    assert seeded["escape-from-tarkov"].target.endswith("BsgLauncher.exe")
    assert seeded["escape-from-tarkov"].launch_timeout_sec == 900

    # GTA V installed in Linux Steam only serves Story Mode (no BattlEye under Proton).
    steam = tmp_path / "Steam"
    sa = steam / "steamapps"
    sa.mkdir(parents=True)
    (sa / "appmanifest_3240220.acf").write_text(
        '"AppState"\n{\n  "appid" "3240220"\n  "name" "Grand Theft Auto V Enhanced"\n}\n',
        encoding="utf-8",
    )

    rockstar_dir = r"D:\Games\Grand Theft Auto V"
    win_json = tmp_path / "win_library.json"
    win_json.write_text(
        json.dumps(
            {
                "version": 1,
                "games": [
                    {
                        "id": "escape-from-tarkov",
                        "name": "Escape from Tarkov",
                        "launcher": "exe",
                        "target": r"E:\BSG\BsgLauncher\BsgLauncher.exe",
                        "workdir": r"E:\BSG\BsgLauncher",
                        "watch_process": "EscapeFromTarkov.exe,EscapeFromTarkovArena.exe",
                        "source": "windows-bsg",
                    },
                    {
                        "id": "gta-v-legacy",
                        "name": "Grand Theft Auto V Legacy",
                        "launcher": "exe",
                        "target": r"C:\Program Files\Rockstar Games\Launcher\Launcher.exe",
                        "args": f'-launchTitleInFolder "{rockstar_dir}"',
                        "workdir": rockstar_dir,
                        "watch_process": "GTA5.exe",
                        "source": "windows-rockstar",
                    },
                    {
                        "id": "epic-grand-theft-auto-v-enhanced",
                        "name": "Grand Theft Auto V Enhanced",
                        "launcher": "epic",
                        "target": "com.epicgames.launcher://apps/abc123?action=launch&silent=true",
                        "source": "windows-epic",
                    },
                ],
            }
        ),
        encoding="utf-8",
    )

    merged, added, updated = sync_libraries(
        list(seeded.values()), win_library_json=win_json, steam_root=steam
    )
    by_id = {g.id: g for g in merged}
    assert added == 1 and updated == 3

    story = by_id["gta-v-enhanced-story-mode"]
    assert story.runtime == "steam-proton"
    assert story.target == "steam://rungameid/3240220"

    eft = by_id["escape-from-tarkov"]
    assert eft.runtime == "win-kernel" and eft.source == "windows-bsg"
    assert eft.target == r"E:\BSG\BsgLauncher\BsgLauncher.exe"
    assert eft.workdir == r"E:\BSG\BsgLauncher"
    assert eft.launch_timeout_sec == 900

    legacy = by_id["gta-v-legacy"]
    assert legacy.launcher == "exe" and legacy.runtime == "win-kernel"
    assert legacy.args == f'-launchTitleInFolder "{rockstar_dir}"'
    assert legacy.workdir == rockstar_dir

    # Epic display name resolves to the preset and keeps the Windows-kernel route.
    enhanced = by_id["gta-v-enhanced"]
    assert enhanced.launcher == "epic" and enhanced.runtime == "win-kernel"
    assert enhanced.watch_process == "GTA5_Enhanced.exe"
    assert enhanced.args == "" and enhanced.workdir == ""

    # A Steam copy of Tarkov on Windows is routed through Steam by appid.
    steam_json = tmp_path / "win_steam.json"
    steam_json.write_text(
        json.dumps(
            {
                "games": [
                    {
                        "id": "steam-3932890",
                        "name": "Escape from Tarkov",
                        "launcher": "steam",
                        "target": "steam://rungameid/3932890",
                        "source": "windows-steam",
                        "appid": "3932890",
                    }
                ]
            }
        ),
        encoding="utf-8",
    )
    merged2, _, _ = sync_libraries(
        load_library(tmp_path / "missing.json"), win_library_json=steam_json, steam_root=tmp_path / "none"
    )
    eft2 = {g.id: g for g in merged2}["escape-from-tarkov"]
    assert eft2.launcher == "steam" and eft2.target == "steam://rungameid/3932890"
    assert eft2.workdir == "" and eft2.watch_process.startswith("EscapeFromTarkov.exe")

    # The handoff the real Windows runner consumes carries args, workdir and the long timeout.
    esp = tmp_path / "esp"
    esp.mkdir()
    cfg = SwitcherConfig(efi_mount=str(esp), windows_boot_id="0002")
    calls: list[list[str]] = []

    def runner(cmd: list[str]) -> subprocess.CompletedProcess[str]:
        calls.append(cmd)
        return subprocess.CompletedProcess(cmd, 0, "", "")

    rep = launch_game(legacy, cfg, runner=runner)
    assert rep.ok and rep.runtime == "win-kernel"
    handoff = read_handoff(esp / "NTBridge")
    assert handoff is not None
    assert handoff.launcher == "exe"
    assert handoff.args == f'-launchTitleInFolder "{rockstar_dir}"'
    assert handoff.workdir == rockstar_dir
    assert handoff.watch_process == "GTA5.exe"
    assert handoff.launch_timeout_sec == 300

    ntrun = REPO_ROOT / "build" / "ntrun"
    win_runner = REPO_ROOT / "build" / "ntbridge-win-runner.exe"
    if ntrun.exists() and win_runner.exists():
        clear_handoff(esp / "NTBridge")
        launch_game(eft, cfg, runner=runner)
        res = subprocess.run(
            [str(ntrun), str(win_runner), "--dry-run", "--handoff-dir", str(esp / "NTBridge")],
            capture_output=True,
            text=True,
            check=False,
        )
        assert res.returncode == 0, res.stdout + res.stderr
        assert "escape-from-tarkov" in res.stdout
        assert read_handoff(esp / "NTBridge") is None  # consumed by the runner


def test_call_of_duty_store_pages_and_cold_war_routing(tmp_path: Path) -> None:
    seeded = {g.id: g for g in load_library(tmp_path / "missing.json")}
    assert seeded["call-of-duty"].runtime == "win-kernel"
    assert seeded["call-of-duty-black-ops-cold-war"].runtime == "steam-proton"

    # Cold War installed in Linux Steam stays on Linux (no kernel anti-cheat).
    steam = tmp_path / "Steam"
    sa = steam / "steamapps"
    sa.mkdir(parents=True)
    (sa / "appmanifest_1985810.acf").write_text(
        '"AppState"\n{\n  "appid" "1985810"\n  "name" "Call of Duty\u00ae: Black Ops Cold War"\n}\n',
        encoding="utf-8",
    )

    # Black Ops 7 found on the Windows partition under its own store appid.
    win_json = tmp_path / "win_library.json"
    win_json.write_text(
        json.dumps(
            {
                "games": [
                    {
                        "id": "steam-3606480",
                        "name": "Call of Duty\u00ae: Black Ops 7",
                        "launcher": "steam",
                        "target": "steam://rungameid/3606480",
                        "source": "windows-steam",
                        "appid": "3606480",
                    }
                ]
            }
        ),
        encoding="utf-8",
    )
    merged, added, updated = sync_libraries(
        list(seeded.values()), win_library_json=win_json, steam_root=steam
    )
    by_id = {g.id: g for g in merged}
    assert added == 0 and updated == 2
    assert "steam-3606480" not in by_id

    cod = by_id["call-of-duty"]
    assert cod.runtime == "win-kernel" and cod.source == "windows-steam"
    assert cod.target == "steam://rungameid/3606480"
    assert cod.watch_process == "cod.exe"

    cold_war = by_id["call-of-duty-black-ops-cold-war"]
    assert cold_war.runtime == "steam-proton" and cold_war.source == "linux-steam"

    cfg = SwitcherConfig(efi_mount=str(tmp_path), windows_boot_id="0002")
    rep = launch_game(cold_war, cfg, dry_run=True)
    assert rep.runtime == "steam-proton"
    assert rep.commands == [["steam", "steam://rungameid/1985810"]]

    # Store names resolve without an appid too (e.g. a Battle.net or Epic listing).
    name_json = tmp_path / "win_names.json"
    name_json.write_text(
        json.dumps(
            {
                "games": [
                    {
                        "id": "epic-call-of-duty-modern-warfare-iii",
                        "name": "Call of Duty\u00ae: Modern Warfare\u00ae III",
                        "launcher": "epic",
                        "target": "com.epicgames.launcher://apps/x?action=launch&silent=true",
                        "source": "windows-epic",
                    }
                ]
            }
        ),
        encoding="utf-8",
    )
    merged2, _, _ = sync_libraries([], win_library_json=name_json, steam_root=tmp_path / "none")
    assert [g.id for g in merged2] == ["call-of-duty"]
    assert merged2[0].runtime == "win-kernel" and merged2[0].watch_process == "cod.exe"
