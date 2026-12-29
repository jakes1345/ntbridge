/*
 * NTBridge - run Windows x64 programs natively on Linux, clean-room.
 * Shared definitions.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

/* Windows x64 calling convention. Every function a Windows program can
 * call into must be declared with this. */
#define WINAPI __attribute__((ms_abi))

typedef uint16_t WCHAR;
typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WORD;

#define INFINITE              0xFFFFFFFFu
#define INVALID_HANDLE_VALUE  ((HANDLE)(intptr_t)-1)

/* ---- export registry (exports.c) ---------------------------------- */
struct nt_export { const char *name; void *addr; };
struct nt_dll    { const char *name; const struct nt_export *exports; };

extern const struct nt_export kernel32_exports[];
extern const struct nt_export msvcrt_exports[];
extern const struct nt_export user32_exports[];
extern const struct nt_export advapi32_exports[];

const struct nt_dll *nt_find_dll(const char *name);
void *nt_find_export(const struct nt_dll *dll, const char *name);
void *nt_make_unimplemented_stub(const char *dll, const char *name);
void *nt_module_handle(const char *name);           /* NULL = not found */
void *nt_module_proc(void *hmodule, const char *name);
size_t nt_dll_count(void);
size_t nt_export_count(void);

/* ---- PE image (pe.c) ---------------------------------------------- */
struct nt_image {
    uint8_t  *base;
    size_t    size;
    uint32_t  entry_rva;
    uint16_t  subsystem;          /* 2 = GUI, 3 = console */
    int       has_tls;
    uint64_t  tls_start, tls_end, tls_index_va, tls_callbacks_va;
    uint32_t  tls_zerofill;
    int       missing_imports;
};

#define NT_LOAD_LIST_IMPORTS 1
#define NT_LOAD_FORCE_RELOC  2
int nt_load_image(const char *path, struct nt_image *img, int flags);
extern struct nt_image nt_main_image;

/* ---- threads & sync (kernel32.c) ---------------------------------- */
HANDLE nt_create_thread(size_t stack, DWORD (WINAPI *fn)(void *), void *param, DWORD flags, DWORD *tid);
void   nt_exit_thread(DWORD code);
void   nt_delete_cs(void *cs);

/* ---- TEB / PEB (teb.c) -------------------------------------------- */
extern void *nt_peb;
void  nt_init_peb(void *image_base);
void *nt_create_teb(void);
void  nt_set_teb_stack(void *teb, void *base, void *limit);
void  nt_set_gs(void *teb);
void *nt_current_teb(void);
DWORD nt_get_last_error(void);
void  nt_set_last_error(DWORD err);
void  nt_tls_attach(void *teb, DWORD reason);

/* ---- process state (main.c / msvcrt.c) ---------------------------- */
extern int    nt_verbose;
extern int    nt_argc;
extern char **nt_argv;
extern char  *nt_exe_path;
extern char  *nt_cmdline_a;
extern WCHAR *nt_cmdline_w;

void nt_run_atexit(void);
_Noreturn void nt_exit(int code);

/* ---- helpers (util.c) --------------------------------------------- */
size_t nt_wcslen(const WCHAR *w);
size_t nt_utf8_to_utf16_buf(const char *s, size_t len, WCHAR *out, size_t cap);
size_t nt_utf16_to_utf8_buf(const WCHAR *w, size_t len, char *out, size_t cap);
char  *nt_utf16_to_utf8(const WCHAR *w);     /* malloc'd, NULL-safe */
WCHAR *nt_utf8_to_utf16(const char *s);      /* malloc'd, NULL-safe */
char  *nt_unix_path(const char *winpath);    /* malloc'd */
DWORD  nt_errno_to_win(int e);

#define NT_LOG(...) do { if (nt_verbose) fprintf(stderr, "[ntrun] " __VA_ARGS__); } while (0)
