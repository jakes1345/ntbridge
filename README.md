# NTBridge

Open-source **Windows + Linux hybrid** project combining two layers in one repository:

1. **`ntrun` (`src/`)** — A clean-room, from-scratch native **Windows x64 PE32+ loader** for Linux (`MIT` license, zero Wine, zero Proton). It maps Windows `.exe` binaries directly into Linux memory, sets up the Windows `TEB`/`PEB` via the x86-64 `%gs` segment, resolves imports against clean-room `kernel32`, `msvcrt`, `user32`, and `advapi32` implementations, and runs real Windows x64 machine code directly on the CPU.
2. **NTBridge OS (`os/`)** — A bootable **Fedora Atomic / Universal Blue (`bootc`)** gaming OS image recipe that ships `ntrun`, autoloads mainline Linux `ntsync`, provides instant Steam/Proton + Xbox Cloud Gaming (Game Pass) helpers, includes VFIO/Looking Glass readiness tooling, and keeps `binfmt_misc` opt-in so Steam/Proton is never disturbed.

## Quickstart: Build & Run `ntrun`

Prerequisites on Ubuntu/Debian:

```bash
sudo apt-get install -y build-essential gcc-mingw-w64-x86-64
```

Build the loader and run the real Windows x64 test suite:

```bash
make
make check
```

Run any supported Windows x64 console `.exe`:

```bash
./build/ntrun path/to/program.exe [args...]
./build/ntrun --imports path/to/program.exe   # Inspect imported APIs
./build/ntrun --force-reloc program.exe       # Exercise PE base relocations
./build/ntrun --info                          # Show kernel, ntsync, DLL/export counts
```

## Quickstart: Build NTBridge OS (`os/`)

```bash
# Build the OCI image
podman build -f os/Containerfile -t ghcr.io/<your-user>/ntbridge-os:latest .

# Build a bootable ISO or qcow2 image
./os/scripts/build-iso.sh ghcr.io/<your-user>/ntbridge-os:latest iso
```

Once booted into NTBridge OS:

- `ujust ntbridge-status` — Show `ntrun`, `binfmt_misc`, and `/dev/ntsync` status.
- `ujust ntbridge-setup` — Enable Flathub and optionally install Steam, Heroic, ProtonUp-Qt, and Lutris.
- `ujust ntbridge-gamepass` — Launch Xbox Cloud Gaming (`xbox.com/play`) in fullscreen app mode.
- `ujust ntbridge-binfmt enable` — Opt in to running `.exe` files directly via `ntrun` through `binfmt_misc`.
- `ujust ntbridge-vm-check` — Verify VT-x/AMD-V, `/dev/kvm`, IOMMU groups, and GPUs for optional VFIO passthrough.

## Honest Compatibility Matrix

| Workload | `ntrun` (Zero Wine/Proton) | NTBridge OS (Steam/Proton/Cloud/VFIO) |
| :--- | :--- | :--- |
| Windows x64 console `.exe` (Win32 / CRT / threads / file I/O / JIT) | Supported (v0.1 baseline) | Supported |
| Modern AAA games (e.g., Forza Horizon 6 on Steam) | Not yet (needs DX11/12 + full GUI/DLL stack) | Supported via Steam + Proton |
| Xbox Game Pass (Cloud) | N/A | Supported via `ntbridge-gamepass` |
| Xbox Game Pass (Local encrypted MSIXVC installs) | Blocked by Microsoft Store DRM / signing | Requires real Windows (e.g., KVM + VFIO VM) |
| Strict kernel anti-cheat (Vanguard, Ricochet) | Blocked by cryptographic kernel attestation | Requires vendor opt-in or Windows VM/dual-boot |

## Project Layout

- `src/` — Clean-room `ntrun` PE64 loader and Win32/CRT DLL implementations
- `tests/` — Real MinGW-compiled PE32+ Windows x64 test programs and `run_tests.sh`
- `demos/` — Multi-threaded Win32 game-loop timing benchmark (`bench.exe`)
- `os/` — Fedora Atomic / Universal Blue `Containerfile`, scripts, and `bootc` ISO builder
- `docs/` — Architecture, Roadmap, and VFIO/Looking Glass guide
- `.github/workflows/` — CI for `ntrun` + OS image builds

## Contributing

NTBridge follows strict **clean-room engineering**: all Win32/PE behavior is implemented from Microsoft's public specifications and black-box testing — never copy or decompile proprietary Windows binaries. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/ROADMAP.md](docs/ROADMAP.md).

## License

[MIT](LICENSE)
