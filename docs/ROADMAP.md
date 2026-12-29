# NTBridge Roadmap

## v0.1 (Current)
- Clean-room PE32+ x86-64 loader (`ntrun`) with relocations, TLS, page protections, `--force-reloc`, `--imports`, `--info`
- Core `kernel32` (files, console, `VirtualAlloc`/`Protect`/`Query`, heaps, critical sections, SRW locks, condition variables, events, recursive mutexes, semaphores, threads with real TIDs, TLS slots, QPC)
- Core `msvcrt` (CRT startup, LLP64 `printf`/`fseek`, bounds-checked `*_s`, `_beginthreadex`/`_endthreadex`, MS LCG `rand()`, `qsort`, math, wide strings)
- Minimal `user32` (terminal `MessageBoxA/W`) and `advapi32` (`GetUserName`, `RtlGenRandom`, registry fallback stubs)
- API-set forwarding (`ucrtbase`, `vcruntime140*`, `api-ms-win-crt-*`, `api-ms-win-core-*`)
- Real MinGW PE32+ test suite + multi-threaded game-loop benchmark demo
- Fedora Atomic / Universal Blue (`bootc`) OS image recipe + helper CLIs

## v0.2 — Dynamic DLL Loading & Better NT Semantics
- Recursive PE DLL loader (load real companion `.dll` files alongside `.exe`)
- `ntsync` backend (`/dev/ntsync`) for events, mutexes, and semaphores when present on Linux 6.14+
- Full x64 SEH / unwind support (`RtlVirtualUnwind`, `RaiseException`, `signal` integration)
- Persistent file-backed registry store for `advapi32` (`Reg*` APIs)
- Named synchronization objects & `CreateProcessA/W`

## v0.3 — Vista / Win7 / Win10 Desktop & Windowing
- Wayland / X11 windowing backend in `user32` (real windows, message queues, keyboard/mouse/gamepad input)
- `gdi32` software rasterizer + FreeType font rendering
- Audio backend (`winmm` / `WASAPI` over PipeWire)
- Networking (`ws2_32` over POSIX sockets)
- Differential test harness running identical probes against real Windows VMs and `ntrun`

## v0.4 — Graphics & Gaming Exploration
- Explore direct DX9 / DX10 / DX11 implementation on Vulkan/Mesa (Gallium-style state tracking)
- Shader translation pipeline & DXGI swapchain integration on Wayland
- Expanded `os/` ISO builder CI + optional pre-configured gaming profile

## Hard Non-Goals (Legal & Cryptographic Boundaries)
- Forging Microsoft kernel signatures or bypassing Store/MSIXVC DRM
- Bypassing anti-cheat attestation (kernel anti-cheat requires vendor opt-in)
- Copying or decompiling proprietary Windows binaries (strict clean-room only)
