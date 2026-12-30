# Seamless Console-Mode Kernel Switcher (`ntswitch`)

`ntswitch` lets you live in **Linux** as your daily OS while seamlessly launching **Windows-kernel-only games** (Apex Legends, Escape from Tarkov, GTA Online, VALORANT, Fortnite, Call of Duty, Destiny 2, and native PC Game Pass installs) on a **genuine, bare-metal, console-mode Windows partition** — zero desktop bloat, zero VM detection, zero anti-cheat ban risk — and rebooting **straight back into Linux** the second you quit.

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

## 1. Normal Login & First-Boot Setup Wizard (OOBE)

When you install NTBridge OS from a `bootc` ISO, the installer sets up your normal Linux username, password, timezone, and disk layout. On boot:

1. **Normal SDDM Login Screen:** Enter your username and password as usual (auto-login is disabled by default). You can choose between **Plasma (Wayland)** (full desktop) or **NTBridge Gaming Mode** (fullscreen Gamescope launcher).
2. **Automatic First-Boot Setup Wizard (`ntbridge-oobe`):** Pops up once after your first login (or anytime via `ntswitch setup` / Applications menu) to:
   - Inspect your GPU, kernel, `/dev/ntsync`, EFI partition, and Windows Boot Manager UEFI entry
   - Confirm normal login settings & switcher countdown/TTL timing
   - Install Steam, Heroic, ProtonUp-Qt, and Lutris via Flathub
   - Export the **Windows Setup Kit** (`ntswitch export-kit ~/NTBridge-Windows-Kit`) containing `ntbridge-win-runner.exe` + all PowerShell setup scripts

## 2. One-Time Windows Partition Setup

Keep a small, clean Windows 10/11 (or LTSC) partition alongside Linux. Normal Windows login (password / PIN / Windows Hello) is preserved, and Secure Boot / TPM / Windows Defender stay intact for anti-cheat titles.

1. Copy the exported **Windows Setup Kit** (`ntbridge-win-runner.exe` + `*.ps1`) onto your Windows partition or a USB drive.
2. Sign into Windows normally, open an **Administrator PowerShell** in that folder, and run:
   ```powershell
   .\install-runner.ps1
   ```
   This installs `ntbridge-win-runner.exe` to `C:\Program Files\NTBridge\`, sets it as the per-user Windows `Shell` (pass `-SystemWide` for `HKLM`), and **disables Windows Fast Startup (`HiberbootEnabled=0`)** so the shared EFI partition and UEFI `BootNext` always stay consistent.
3. Optional safe debloat (removes ads, consumer suggestions, widgets, and OneDrive autostart while **preserving** Xbox Identity Provider, Gaming Services, Microsoft Store, Security, TPM, and VBS/HVCI):
   ```powershell
   .\debloat-console.ps1
   ```
4. Export your installed Windows Steam, Xbox Game Pass, Riot, Epic, Battlestate Games Launcher (Escape from Tarkov), and Rockstar Games Launcher (GTA V) games to `<ESP>\NTBridge\win_library.json`:
   ```powershell
   .\scan-games.ps1
   ```

### Launcher-specific notes

- **Escape from Tarkov:** a copy bought from Battlestate Games opens the BSG Launcher, and you press **Play** there; a Steam copy launches through Steam. Either way the runner tracks `EscapeFromTarkov.exe` (and Arena) and waits up to 15 minutes for it to appear, so launcher updates don't trip the timeout.
- **GTA V (Enhanced and Legacy):** GTA Online needs BattlEye on a real Windows kernel, so both editions route to Windows. If the game is also installed in Linux Steam, `ntswitch sync` adds a separate **Story Mode** entry that launches on Linux through Proton with no reboot.

## 3. Linux Usage (`ntswitch`)

```bash
ntswitch setup                          # Open First-Boot Setup Wizard (GUI or CLI)
ntswitch gui                            # Open dark-mode Desktop Game Launcher
ntswitch ui                             # Open interactive Big-Picture terminal UI
ntswitch doctor                         # Check ESP, UEFI BootNext, Windows Boot Manager, ntsync
ntswitch sync                           # Merge Linux Steam + Windows win_library.json
ntswitch list                           # List unified game library
ntswitch launch apex-legends --dry-run  # Preview exact handoff + efibootmgr BootNext command
ntswitch launch apex-legends            # Write handoff, set one-shot BootNext, reboot to game
ntswitch status                         # Show pending handoff and last Windows run result
ntswitch cancel --clear-boot-next       # Abort a pending switch before rebooting
ntswitch desktop                        # Reboot once into normal full Windows Desktop
ntswitch export-kit ~/NTBridge-Win-Kit  # Export Windows runner + PowerShell scripts
```

## Safety Nets & Recovery

- **One-shot UEFI `BootNext`:** Windows only boots once; a normal reboot always returns to your default Linux entry.
- **Immediate handoff consumption:** `ntbridge-win-runner.exe` deletes `handoff.ini` *before* launching any game, so crashes or BSODs can never cause a boot loop.
- **5-minute TTL:** Stale handoff files automatically fall back to `explorer.exe`.
- **Keyboard escape hatches:** Hold `Left Shift` or `F8` during Windows sign-in, or press `D` during launch wait / return countdown, to drop into normal Windows Desktop.
- **Atomic rollback:** If `efibootmgr -n` fails on Linux, `ntswitch` immediately deletes the pending `handoff.ini`.
- **Clean uninstall:** Run `.\uninstall-runner.ps1` on Windows to restore `explorer.exe` and remove `C:\Program Files\NTBridge\`.
