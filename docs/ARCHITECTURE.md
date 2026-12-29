# NTBridge Architecture

NTBridge pairs a clean-room userspace Windows NT/Win32 compatibility runner (`ntrun`) with a bootable Linux gaming OS definition (`os/`).

## 1. The `ntrun` PE64 Loader (`src/`)

```
program.exe (PE32+ x86-64)
        │
        ▼
  src/pe.c         ── mmap image, apply DIR64/HIGHLOW relocations,
        │             patch IAT, record TLS dir, enforce page protections
        ▼
  src/teb.c        ── allocate PEB & per-thread TEB, bind %gs via
        │             arch_prctl(ARCH_SET_GS), copy static TLS & run callbacks
        ▼
  src/exports.c    ── dispatch DLL!Symbol (with API-set forwarding for
        │             ucrtbase / api-ms-win-crt-* / api-ms-win-core-*)
        │             or generate x86-64 diagnostic trampoline (exit 127)
        ├── src/kernel32.c  (handles, files, memory, sync, threads, time, UTF-16)
        ├── src/msvcrt.c    (CRT glue, LLP64 printf/fseek, stdio, strings, math, rand)
        ├── src/user32.c    (MessageBoxA/W terminal UI, basic metrics)
        └── src/advapi32.c  (GetUserName, RtlGenRandom, registry fallback stubs)
```

### Key ABI & OS Bridges

1. **Calling Convention (`ms_abi` ↔ System V AMD64):**
   Every exported function and callback uses `__attribute__((ms_abi))` (`WINAPI`), letting GCC generate exact Windows shadow-space and register conventions (`RCX`, `RDX`, `R8`, `R9`, `XMM0–3`). Varargs functions in `msvcrt.c` use `__builtin_ms_va_list`.
2. **LLP64 Type Widths:**
   On Windows x64, `long` is 32 bits, whereas on Linux x86-64 it is 64 bits. All `WINAPI` signatures use explicit fixed-width types (`int32_t`, `DWORD`, `int64_t`, `size_t`) to prevent sign-extension and truncation bugs (e.g., `fseek` with negative offsets).
3. **TEB & PEB via `%gs`:**
   glibc uses `%fs` for Linux thread-local storage on x86-64, leaving `%gs` free. `ntrun` points `%gs` at a clean-room TEB (`gs:[0x30]` self-pointer, `gs:[0x60]` PEB pointer, `gs:[0x68]` `LastErrorValue`, `gs:[0x1480]` `TlsSlots`).
4. **Accurate Thread IDs:**
   `CreateThread` synchronizes briefly with `thread_main` until the child thread publishes its real Linux `gettid()` value, guaranteeing `*lpThreadId == GetCurrentThreadId()`.
5. **Unimplemented-API Trampolines:**
   Missing imports are patched with executable x86-64 stubs (`mov rdi, info; mov rax, unimplemented; jmp rax`) so execution fails loudly with the exact `DLL!Function` name and exit code `127`.
6. **API-Set Forwarding:**
   Modern binaries compiled against UCRT or Windows 10 API-set forwarders (`ucrtbase.dll`, `vcruntime140*.dll`, `api-ms-win-crt-*.dll`, `api-ms-win-core-*.dll`) resolve transparently to `msvcrt` or `kernel32`.

## 2. NTBridge OS (`os/`)

NTBridge OS builds on `ghcr.io/ublue-os/kinoite-main:latest` (Fedora Atomic / Universal Blue `bootc`), giving atomic updates and rollbacks:

- Compiles and installs `/usr/bin/ntrun` in a multi-stage `Containerfile`.
- Ships `/usr/lib/modules-load.d/ntbridge-ntsync.conf` so mainline Linux `ntsync` loads automatically on kernels 6.14+.
- Keeps `binfmt_misc` PE registration opt-in via `ntbridge-binfmt` to avoid interfering with Steam/Proton.
- Includes `ntbridge-setup`, `ntbridge-gamepass`, `ntbridge-vm-check`, and `ujust` recipes.
