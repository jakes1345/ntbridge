# Seamless Console-Mode Kernel Switcher (`ntswitch`)

`ntswitch` lets you live in **Linux** as your daily OS while seamlessly launching **Windows-kernel-only games** (Apex Legends, VALORANT, Fortnite, Call of Duty, Destiny 2, and native PC Game Pass installs) on a **genuine, bare-metal, console-mode Windows partition** — zero desktop bloat, zero VM detection, zero anti-cheat ban risk — and rebooting **straight back into Linux** the second you quit.

## How It Works

```
Linux Desktop (`ntswitch` unified library)
  ├── Steam/Proton game (e.g. Forza Horizon 6) ──> launches immediately on Linux
  ├── Native Win32 console .exe ────────────────> runs via `ntrun` (no Wine/Proton)
  ├── Xbox Cloud Gaming ────────────────────────> opens `ntbridge-gamepass`
  └── Windows-kernel game (Apex / Game Pass / VALORANT)
        │
        ├─ 1. Atomically writes `<ESP>/NTBridge/handoff.ini` (with 5-min TTL + nonce)
        ├─ 2. Sets one-shot UEFI `BootNext` (`efibootmgr -n <WIN_ID>`)
        ├─ 3. Fast-reboots into Windows (NVMe: ~8–12s)
        ▼
Windows Console-Mode Runner (`ntbridge-win-runner.exe` as Shell)
        ├─ 1. Escape hatch: hold Left Shift or F8 -> normal `explorer.exe`
        ├─ 2. Auto-mounts ESP, reads & IMMEDIATELY deletes `handoff.ini` (no boot loops!)
        ├─ 3. Launches game (Steam, Xbox/Game Pass AUMID, Riot, Epic, EA, or `.exe`)
        ├─ 4. Watches real game process via Toolhelp snapshots (3s restart grace)
        ├─ 5. Writes `<ESP>/NTBridge/last_run.ini`
        └─ 6. 5s cancelable countdown -> reboots back into Linux (BootNext was one-shot!)
```

## 1. One-Time Windows Partition Setup

Keep a small, clean Windows 10/11 (or LTSC) partition alongside Linux. Make sure **Secure Boot / TPM / Windows Defender** stay configured for whatever anti-cheat titles you play.

1. Build or download `build/ntbridge-win-runner.exe` and copy it plus `switcher/windows/scripts/*.ps1` onto your Windows partition (or USB).
2. Open **Administrator PowerShell** on Windows and run:
   ```powershell
   .\install-runner.ps1
   ```
   This installs `ntbridge-win-runner.exe` to `C:\Program Files\NTBridge\`, sets it as the per-user Windows `Shell` (pass `-SystemWide` for `HKLM`), and **disables Windows Fast Startup (`HiberbootEnabled=0`)** so the shared EFI partition and UEFI `BootNext` always stay consistent.
3. Optional safe debloat (removes ads, consumer suggestions, widgets, and OneDrive autostart while **preserving** Xbox Identity Provider, Gaming Services, Microsoft Store, Security, TPM, and VBS/HVCI):
   ```powershell
   .\debloat-console.ps1
   ```
4. Export your installed Windows Steam, Xbox Game Pass, Riot, and Epic games to `<ESP>\NTBridge\win_library.json`:
   ```powershell
   .\scan-games.ps1
   ```

## 2. Linux Usage (`ntswitch`)

```bash
ntswitch doctor                         # Check ESP, UEFI BootNext, Windows Boot Manager, ntsync
ntswitch sync                           # Merge Linux Steam + Windows win_library.json
ntswitch list                           # List unified game library
ntswitch launch apex-legends --dry-run  # Preview exact handoff + efibootmgr BootNext command
ntswitch launch apex-legends            # Write handoff, set one-shot BootNext, reboot to game
ntswitch status                         # Show pending handoff and last Windows run result
ntswitch cancel --clear-boot-next       # Abort a pending switch before rebooting
ntswitch desktop                        # Reboot once into normal full Windows Desktop
ntswitch ui                             # Open interactive Big-Picture-style terminal UI
```

## Safety Nets & Recovery

- **One-shot UEFI `BootNext`:** Windows only boots once; a normal reboot always returns to your default Linux entry.
- **Immediate handoff consumption:** `ntbridge-win-runner.exe` deletes `handoff.ini` *before* launching any game, so crashes or BSODs can never cause a boot loop.
- **5-minute TTL:** Stale handoff files automatically fall back to `explorer.exe`.
- **Keyboard escape hatches:** Hold `Left Shift` or `F8` during Windows sign-in, or press `D` during launch wait / return countdown, to drop into normal Windows Desktop.
- **Atomic rollback:** If `efibootmgr -n` fails on Linux, `ntswitch` immediately deletes the pending `handoff.ini`.
- **Clean uninstall:** Run `.\uninstall-runner.ps1` on Windows to restore `explorer.exe` and remove `C:\Program Files\NTBridge\`.
