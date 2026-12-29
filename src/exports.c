/*
 * Export registry: maps "KERNEL32.dll!WriteFile" to our implementation,
 * and generates diagnostic stubs for anything we don't implement yet.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>

static const struct nt_dll dlls[] = {
    { "kernel32",   kernel32_exports },
    { "kernelbase", kernel32_exports },
    { "ntdll",      kernel32_exports },
    { "msvcrt",     msvcrt_exports   },
    { "user32",     user32_exports   },
    { "advapi32",   advapi32_exports },
    { NULL, NULL }
};

static void normalize(const char *in, char *out, size_t cap)
{
    size_t i = 0;
    for (; in[i] && i + 1 < cap; i++) out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = 0;
    if (i > 4 && !strcmp(out + i - 4, ".dll")) out[i - 4] = 0;
}

const struct nt_dll *nt_find_dll(const char *name)
{
    char n[128];
    normalize(name, n, sizeof n);
    /* Forward modern UCRT/VC runtime and Windows API-set DLL names. */
    const char *target = n;
    if (!strcmp(n, "ucrtbase") || !strncmp(n, "vcruntime140", 12) || !strncmp(n, "api-ms-win-crt-", 15))
        target = "msvcrt";
    else if (!strncmp(n, "api-ms-win-core-", 16))
        target = "kernel32";
    for (const struct nt_dll *d = dlls; d->name; d++)
        if (!strcmp(d->name, target)) return d;
    return NULL;
}

void *nt_find_export(const struct nt_dll *dll, const char *name)
{
    for (const struct nt_export *e = dll->exports; e->name; e++)
        if (!strcmp(e->name, name)) return e->addr;
    return NULL;
}

size_t nt_dll_count(void)
{
    size_t n = 0;
    for (const struct nt_dll *d = dlls; d->name; d++) n++;
    return n;
}

size_t nt_export_count(void)
{
    size_t n = 0;
    for (const struct nt_dll *d = dlls; d->name; d++)
        for (const struct nt_export *e = d->exports; e->name; e++) n++;
    return n;
}

void *nt_module_handle(const char *name)
{
    const struct nt_dll *d = nt_find_dll(name);
    return (void *)d;
}

void *nt_module_proc(void *h, const char *name)
{
    if ((uintptr_t)name < 0x10000) return NULL;      /* by-ordinal lookups unsupported */
    for (const struct nt_dll *d = dlls; d->name; d++)
        if ((void *)d == h) return nt_find_export(d, name);
    return NULL;
}

/* ---- unimplemented-API trampolines ---------------------------------- */

static void unimplemented(const char *what)
{
    fflush(stdout);
    fprintf(stderr, "\n[ntrun] program called an API NTBridge doesn't implement yet: %s\n", what);
    _exit(127);
}

void *nt_make_unimplemented_stub(const char *dll, const char *name)
{
    static uint8_t *page;
    static size_t used;
    const size_t cap = 1 << 20;
    if (!page) {
        page = mmap(NULL, cap, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) { perror("mmap"); _exit(126); }
    }
    if (used + 32 > cap) return (void *)unimplemented;

    char *info = malloc(strlen(dll) + strlen(name) + 2);
    sprintf(info, "%s!%s", dll, name);

    /* mov rdi, info ; mov rax, unimplemented ; jmp rax */
    uint8_t *p = page + used;
    void *handler = (void *)unimplemented;
    p[0] = 0x48; p[1] = 0xBF; memcpy(p + 2, &info, 8);
    p[10] = 0x48; p[11] = 0xB8; memcpy(p + 12, &handler, 8);
    p[20] = 0xFF; p[21] = 0xE0;
    used += 32;
    return p;
}
