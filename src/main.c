/*
 * ntrun - launch a Windows x64 .exe directly on Linux.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

int    nt_verbose;
int    nt_argc;
char **nt_argv;
char  *nt_exe_path;
char  *nt_cmdline_a;
WCHAR *nt_cmdline_w;

static void usage(void)
{
    fprintf(stderr,
        "NTBridge - run Windows x64 programs natively on Linux (no Wine)\n\n"
        "usage: ntrun [options] program.exe [args...]\n\n"
        "  -v, --verbose   log loader activity\n"
        "  --imports       list the program's imported APIs and which are implemented\n"
        "  --force-reloc   skip preferred ImageBase to exercise PE relocations\n"
        "  --info          show host kernel, ntsync status, and implemented DLL/export counts\n"
        "  -h, --help      show this help\n");
    exit(2);
}

static void print_info(void)
{
    struct utsname u;
    memset(&u, 0, sizeof u);
    uname(&u);
    int ntsync = access("/dev/ntsync", F_OK) == 0;
    printf("NTBridge ntrun 0.1.0\n");
    printf("  arch:      %s\n", u.machine);
    printf("  kernel:    %s %s\n", u.sysname, u.release);
    printf("  /dev/ntsync: %s\n", ntsync ? "available" : "not present (using pthread/futex backend)");
    printf("  dlls:      %zu (%zu exported symbols)\n", nt_dll_count(), nt_export_count());
}

/* Quote arguments the way the Windows CRT expects to parse them back. */
static char *build_cmdline(int argc, char **argv)
{
    size_t cap = 16;
    for (int i = 0; i < argc; i++) cap += strlen(argv[i]) * 2 + 3;
    char *out = malloc(cap), *o = out;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];
        int quote = !*a || strpbrk(a, " \t\"") != NULL;
        if (i) *o++ = ' ';
        if (quote) *o++ = '"';
        for (const char *c = a; *c; c++) {
            if (*c == '"') *o++ = '\\';
            *o++ = *c;
        }
        if (quote) *o++ = '"';
    }
    *o = 0;
    return out;
}

int main(int argc, char **argv)
{
    int i = 1, list = 0, force_reloc = 0;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose")) nt_verbose = 1;
        else if (!strcmp(argv[i], "--imports")) list = 1;
        else if (!strcmp(argv[i], "--force-reloc")) force_reloc = 1;
        else if (!strcmp(argv[i], "--info")) { print_info(); return 0; }
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else usage();
    }
    if (i >= argc) usage();

    nt_argc = argc - i;
    nt_argv = argv + i;
    char resolved[PATH_MAX];
    nt_exe_path  = strdup(realpath(argv[i], resolved) ? resolved : argv[i]);
    nt_cmdline_a = build_cmdline(nt_argc, nt_argv);
    nt_cmdline_w = nt_utf8_to_utf16(nt_cmdline_a);

    int load_flags = (list ? NT_LOAD_LIST_IMPORTS : 0) | (force_reloc ? NT_LOAD_FORCE_RELOC : 0);
    if (nt_load_image(argv[i], &nt_main_image, load_flags) < 0)
        return 126;
    if (list) {
        printf("\n%d unimplemented import(s)\n", nt_main_image.missing_imports);
        return 0;
    }
    if (nt_main_image.subsystem == 2)
        NT_LOG("note: GUI program - only MessageBox-style UI is implemented so far\n");

    nt_init_peb(nt_main_image.base);
    void *teb = nt_create_teb();
    char here;
    uintptr_t sb = ((uintptr_t)&here + 0xFFFF) & ~(uintptr_t)0xFFFF;
    nt_set_teb_stack(teb, (void *)sb, (void *)(sb - 8 * 1024 * 1024));
    nt_set_gs(teb);
    nt_tls_attach(teb, 1 /* DLL_PROCESS_ATTACH */);

    typedef DWORD (WINAPI *entry_fn)(void *peb);
    entry_fn entry = (entry_fn)(nt_main_image.base + nt_main_image.entry_rva);
    NT_LOG("jumping to entry point %p\n", (void *)entry);
    DWORD rc = entry(nt_peb);
    nt_exit((int)rc);
}
