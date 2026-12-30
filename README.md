# NTBridge

Open-source **Windows + Linux hybrid** gaming platform — built to run **every** game from one clean, Linux-first unified library without VM detection, anti-cheat bans, or Windows desktop bloat.

## Three Pieces in One Repo

1. **Seamless Console-Mode Kernel Switcher (`switcher/` — `ntswitch` + `ntbridge-win-runner.exe`)**
   - Your daily OS stays **pure Linux** with **normal username & password login** (SDDM on Linux + standard sign-in on Windows — no forced auto-login).
   - **First-Boot Setup Wizard (OOBE)** (`ntswitch setup` / `ntbridge-oobe`) pops up automatically on first login to check hardware, pick gaming stores (Steam, Heroic, ProtonUp-Qt, Lutris, Xbox Cloud), pair your Windows UEFI partition, and 1-click export your **Windows Setup Kit**.
   - **One unified library** (`ntswitch gui` desktop app or `ntswitch ui` terminal UI) merges Linux Steam, Windows Steam, native PC **Xbox Game Pass** apps, Riot, Epic, Battlestate Games Launcher, Rockstar Games Launcher, `ntrun`, and Cloud Gaming.
   - Clicking a Windows-kernel-only game (**Apex Legends**, **Escape from Tarkov**, **GTA Online**, **VALORANT**, **Fortnite**, **Call of Duty**, **Destiny 2**, native **Game Pass**) writes an atomic one-shot handoff to `<ESP>/NTBridge/handoff.ini`, sets UEFI `BootNext` (`efibootmgr -n`), fast-reboots straight into a stripped **console-mode Windows shell** (no desktop bloat!), tracks the real game process, and reboots **straight back into Linux** when you quit.
   - Full recovery safety nets: immediate handoff consumption (no boot loops), 5-min TTL, `Left Shift`/`F8` desktop escape hatch, `[D]` desktop key, and automatic `handoff.ini` rollback if `BootNext` fails.
   - See [docs/KERNEL_SWITCHER.md](docs/KERNEL_SWITCHER.md).

2. **`ntrun` (`src/`) — Clean-Room Native Windows x64 PE Loader**
   - Runs Windows x64 console `.exe` binaries natively on Linux with **zero Wine and zero Proton** (clean-room `kernel32`, `msvcrt`, `user32`, `advapi32`, `%gs` TEB/PEB, API-set forwarding, real x86-64 JIT execution).
   - Also used in CI to execute `ntbridge-win-runner.exe --self-test` and `--dry-run` right on Linux!

3. **NTBridge OS (`os/`)**
   - Bootable **Fedora Atomic / Universal Blue (`bootc`)** gaming OS image shipping normal **SDDM password login** with a choice of **Plasma (Wayland)** or **NTBridge Gaming Mode** (Gamescope) sessions, automatic **First-Boot Setup Wizard**, `ntswitch` (GUI/TUI/CLI), `ntrun`, `efibootmgr`, `ntsync` autoload, Xbox Cloud Gaming helper, and VFIO readiness tooling.

## Honest Compatibility Matrix

| Game / Workload | How NTBridge Runs It |
| :--- | :--- |
| **Apex Legends, Escape from Tarkov, GTA Online, VALORANT, Fortnite, CoD (Black Ops 7 / Black Ops 6 / MW III / Warzone), Destiny 2, R6 Siege** | `ntswitch` -> bare-metal console-mode Windows kernel (0% VM detection, 100% genuine kernel) |
| **Call of Duty: Black Ops Cold War, classic CoD titles** | Instant launch on Linux via Steam + Proton (no kernel anti-cheat) |
| **GTA V Story Mode** (installed in Linux Steam) | Instant launch on Linux via Steam + Proton (separate library entry; GTA Online stays on the Windows route) |
| **Xbox Game Pass (native PC installs)** | `ntswitch` -> bare-metal console-mode Windows kernel (full Gaming Services + Store licensing) |
| **Forza Horizon 6 & Steam/Proton library** | Instant launch on Linux via Steam + Proton (`ntsync` autoloaded) |
| **Xbox Game Pass (Cloud)** | Instant on Linux via `ntbridge-gamepass` |
| **Windows x64 console `.exe` / utilities** | Native Linux execution via `ntrun` (no Wine/Proton) |

## Quickstart: Build & Test Everything

Prerequisites on Ubuntu/Debian:

```bash
sudo apt-get install -y build-essential gcc-mingw-w64-x86-64 file python3-pytest
```

Build `ntrun`, `ntbridge-win-runner.exe`, C unit tests, MinGW Windows test `.exe`s, and run **all** test suites (including cross-language Python → Windows `.exe` dry-run handoff via `ntrun`):

```bash
make clean && make check
```

Try the unified switcher right now (zero reboot required with `--dry-run`):

```bash
NTBRIDGE_EFI_DIR=/tmp/ntbridge-esp PYTHONPATH=switcher/linux python3 -m ntswitch list
NTBRIDGE_EFI_DIR=/tmp/ntbridge-esp PYTHONPATH=switcher/linux python3 -m ntswitch launch apex-legends --dry-run
NTBRIDGE_EFI_DIR=/tmp/ntbridge-esp PYTHONPATH=switcher/linux python3 -m ntswitch ui
```

## Project Layout

- `switcher/linux/ntswitch/` — Zero-dependency Python 3.12 switcher engine, CLI, and `curses` TUI
- `switcher/windows/` — Portable C11 `handoff_parser`, native `ntbridge-win-runner.exe` shell, and PowerShell setup/debloat/scanner scripts
- `switcher/tests/` — Native C parser unit tests + full `pytest` suite
- `src/` — Clean-room `ntrun` PE64 loader and Win32/CRT DLL implementations
- `tests/` & `demos/` — MinGW PE32+ test suite and multi-threaded Win32 benchmark (`bench.exe`)
- `os/` — Fedora Atomic / Universal Blue `Containerfile`, `ujust` recipes, and ISO builder
- `docs/` — [INSTALL.md](docs/INSTALL.md), [KERNEL_SWITCHER.md](docs/KERNEL_SWITCHER.md), [ARCHITECTURE.md](docs/ARCHITECTURE.md), [ROADMAP.md](docs/ROADMAP.md), [VFIO_PASSTHROUGH.md](docs/VFIO_PASSTHROUGH.md)

## License

[MIT](LICENSE)
