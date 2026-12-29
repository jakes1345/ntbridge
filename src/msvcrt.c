/*
 * msvcrt.dll - the classic Microsoft C runtime, clean-room on top of glibc.
 *
 * Key ABI differences handled here:
 *  - Windows x64 is LLP64: `long` is 32-bit, so printf("%ld") takes an int.
 *  - Varargs use the Microsoft convention (__builtin_ms_va_list).
 *  - Windows FILE* for stdin/stdout/stderr point into msvcrt's _iob array.
 *  - Callbacks (qsort, atexit, _initterm) are ms_abi function pointers.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

typedef __builtin_ms_va_list ms_va_list;
#define ms_va_start(ap, last) __builtin_ms_va_start(ap, last)
#define ms_va_end(ap)         __builtin_ms_va_end(ap)
#define ms_va_arg(ap, t)      __builtin_va_arg(ap, t)

/* ===================================================================== */
/* exit / atexit                                                         */
/* ===================================================================== */

typedef void (WINAPI *vfn)(void);
static vfn atexit_fns[512];
static int atexit_n;
static pthread_mutex_t atexit_lock = PTHREAD_MUTEX_INITIALIZER;

static void add_atexit(vfn f)
{
    pthread_mutex_lock(&atexit_lock);
    if (atexit_n < 512) atexit_fns[atexit_n++] = f;
    pthread_mutex_unlock(&atexit_lock);
}

void nt_run_atexit(void)
{
    for (;;) {
        pthread_mutex_lock(&atexit_lock);
        vfn f = atexit_n > 0 ? atexit_fns[--atexit_n] : NULL;
        pthread_mutex_unlock(&atexit_lock);
        if (!f) break;
        f();
    }
}

_Noreturn void nt_exit(int code)
{
    nt_run_atexit();
    fflush(NULL);
    _exit(code);
}

static WINAPI void ms_exit(int c)  { nt_exit(c); }
static WINAPI void ms__exit(int c) { fflush(NULL); _exit(c); }
static WINAPI void ms_abort(void)  { fflush(NULL); fprintf(stderr, "\nabnormal program termination\n"); _exit(3); }
static WINAPI int  ms_atexit(vfn f) { add_atexit(f); return 0; }
static WINAPI vfn  ms__onexit(vfn f) { add_atexit(f); return f; }
static WINAPI vfn  ms___dllonexit(vfn f, void *b, void *e) { add_atexit(f); return f; }
static WINAPI void ms__cexit(void)  { nt_run_atexit(); fflush(NULL); }
static WINAPI void ms__c_exit(void) { fflush(NULL); }
static WINAPI void ms__amsg_exit(int n) { fprintf(stderr, "runtime error R60%02d\n", n); nt_exit(255); }

/* ===================================================================== */
/* CRT startup glue                                                      */
/* ===================================================================== */

static int    ms_argc_v;
static char **ms_argv_v;
static char **ms_initenv;
static int    ms_fmode_v, ms_commode_v;
extern char **environ;

static WINAPI int ms___getmainargs(int *argc, char ***argv, char ***env, int wildcard, void *si)
{
    ms_argc_v = nt_argc;
    ms_argv_v = nt_argv;
    ms_initenv = environ;
    *argc = nt_argc; *argv = nt_argv; *env = environ;
    return 0;
}

static WINAPI void ms__initterm(vfn *b, vfn *e)
{
    for (; b < e; b++) if (*b) (*b)();
}

typedef int (WINAPI *ifn)(void);
static WINAPI int ms__initterm_e(ifn *b, ifn *e)
{
    for (; b < e; b++) if (*b) { int r = (*b)(); if (r) return r; }
    return 0;
}

static WINAPI void   ms___set_app_type(int t) {}
static WINAPI void   ms___setusermatherr(void *f) {}
static WINAPI void   ms__fpreset(void) {}
static WINAPI int   *ms___p__fmode(void)   { return &ms_fmode_v; }
static WINAPI int   *ms___p__commode(void) { return &ms_commode_v; }
static WINAPI int   *ms___p___argc(void)   { return &ms_argc_v; }
static WINAPI char ***ms___p___argv(void)  { return &ms_argv_v; }
static WINAPI char ***ms___p__environ(void){ return &environ; }
static WINAPI int   *ms__errno(void)       { return &errno; }
static WINAPI void   ms__lock(int n) {}
static WINAPI void   ms__unlock(int n) {}
static WINAPI void  *ms_signal(int sig, void *h) { return NULL; }
static WINAPI int    ms___C_specific_handler(void *a, void *b, void *c, void *d) { return 1; /* ContinueSearch */ }
static WINAPI unsigned ms__controlfp(unsigned n, unsigned m) { return 0x9001f; }
static WINAPI char  *ms_setlocale(int cat, const char *l) { return "C"; }
static WINAPI int    ms____lc_codepage_func(void) { return 65001; }
#include <locale.h>
static int mb_cur_max_v = 4;
static WINAPI int    ms____mb_cur_max_func(void) { return mb_cur_max_v; }
static WINAPI void  *ms__set_invalid_parameter_handler(void *h) { return NULL; }
static WINAPI int    ms___lconv_init(void) { return 0; }
static WINAPI struct lconv *ms_localeconv(void) { return localeconv(); }

/* ===================================================================== */
/* FILE mapping                                                          */
/* ===================================================================== */

/* msvcrt's _iob table has 20 entries of 48 bytes each on x64. External
 * FILE* handles returned by fopen() are wrapped in struct ms_file so
 * MinGW's _lock_file() finds a valid zeroed CRITICAL_SECTION at +0x30
 * instead of trampling glibc's internal _IO_FILE layout. */
#define MS_FILE_MAGIC 0x4E544246494C4531ULL
struct ms_file {
    char     _iob[48];
    uint8_t  cs[40];
    uint64_t magic;
    FILE    *real;
};

static char ms_iob[20][48];

static FILE *F(void *f)
{
    if (!f) return NULL;
    if (f == ms_iob[0]) return stdin;
    if (f == ms_iob[1]) return stdout;
    if (f == ms_iob[2]) return stderr;
    struct ms_file *mf = (struct ms_file *)f;
    if (mf->magic == MS_FILE_MAGIC) return mf->real;
    return (FILE *)f;
}

static WINAPI void *ms___iob_func(void) { return ms_iob; }
static WINAPI void *ms___acrt_iob_func(unsigned i) { return ms_iob[i < 20 ? i : 0]; }

/* ===================================================================== */
/* printf family (Microsoft format semantics)                            */
/* ===================================================================== */

struct sb { char *buf; size_t len, cap; };

static void sb_put(struct sb *s, const char *p, size_t n)
{
    if (s->len + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap : 128;
        while (s->len + n + 1 > nc) nc *= 2;
        s->buf = realloc(s->buf, nc);
        s->cap = nc;
    }
    memcpy(s->buf + s->len, p, n);
    s->len += n;
    s->buf[s->len] = 0;
}

__attribute__((format(printf, 2, 3)))
static void sb_printf(struct sb *s, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) { sb_put(s, tmp, n); return; }
    char *big = malloc(n + 1);
    va_start(ap, fmt);
    vsnprintf(big, n + 1, fmt, ap);
    va_end(ap);
    sb_put(s, big, n);
    free(big);
}

static WINAPI void ms_vformat(struct sb *s, const char *f, ms_va_list ap, int wide_default)
{
    while (*f) {
        if (*f != '%') {
            const char *e = strchr(f, '%');
            size_t n = e ? (size_t)(e - f) : strlen(f);
            sb_put(s, f, n);
            f += n;
            continue;
        }
        f++;
        if (*f == '%') { sb_put(s, "%", 1); f++; continue; }

        char spec[64];
        int k = 0;
        spec[k++] = '%';
        while (*f && strchr("-+ #0", *f) && k < 10) spec[k++] = *f++;
        if (*f == '*') { k += snprintf(spec + k, 16, "%d", ms_va_arg(ap, int)); f++; }
        else while (isdigit((unsigned char)*f) && k < 24) spec[k++] = *f++;
        if (*f == '.') {
            spec[k++] = *f++;
            if (*f == '*') { k += snprintf(spec + k, 16, "%d", ms_va_arg(ap, int)); f++; }
            else while (isdigit((unsigned char)*f) && k < 40) spec[k++] = *f++;
        }

        int size = 0, wide = -1;   /* size: -2 hh, -1 h, 0 int, 1 64-bit */
        for (;;) {
            if (*f == 'h') { size = size == -1 ? -2 : -1; wide = 0; f++; }
            else if (*f == 'l') { if (f[1] == 'l') { size = 1; f += 2; } else { wide = 1; f++; } }
            else if (*f == 'L') f++;
            else if (*f == 'I' && f[1] == '6' && f[2] == '4') { size = 1; f += 3; }
            else if (*f == 'I' && f[1] == '3' && f[2] == '2') { size = 0; f += 3; }
            else if (*f == 'I') { size = 1; f++; }
            else if (*f == 'z' || *f == 'j' || *f == 't') { size = 1; f++; }
            else if (*f == 'w') { wide = 1; f++; }
            else break;
        }
        char c = *f;
        if (!c) break;
        f++;
        spec[k] = 0;

        switch (c) {
        case 'd': case 'i': {
            long long v = size == 1 ? ms_va_arg(ap, long long) : ms_va_arg(ap, int);
            if (size == -1) v = (short)v; else if (size == -2) v = (signed char)v;
            strcat(spec, "lld");
            sb_printf(s, spec, v);
            break;
        }
        case 'u': case 'o': case 'x': case 'X': {
            unsigned long long v = size == 1 ? ms_va_arg(ap, unsigned long long) : ms_va_arg(ap, unsigned);
            if (size == -1) v = (unsigned short)v; else if (size == -2) v = (unsigned char)v;
            char tail[4] = { 'l', 'l', c, 0 };
            strcat(spec, tail);
            sb_printf(s, spec, v);
            break;
        }
        case 'p': {
            void *p = ms_va_arg(ap, void *);
            sb_printf(s, "%016llX", (unsigned long long)(uintptr_t)p);   /* MS style */
            break;
        }
        case 'c': case 'C': {
            int ch = ms_va_arg(ap, int);
            int w = (wide == -1 ? wide_default : wide);
            if (c == 'C') w = wide == 0 ? 0 : !wide_default;
            if (w) {
                WCHAR wc = (WCHAR)ch; char u[8];
                size_t n = nt_utf16_to_utf8_buf(&wc, 1, u, sizeof u - 1);
                u[n] = 0;
                strcat(spec, "s");
                sb_printf(s, spec, u);
            } else {
                strcat(spec, "c");
                sb_printf(s, spec, ch);
            }
            break;
        }
        case 's': case 'S': {
            void *p = ms_va_arg(ap, void *);
            int w = wide == -1 ? wide_default : wide;
            if (c == 'S') w = wide == 0 ? 0 : !wide_default;   /* %S = opposite width */
            strcat(spec, "s");
            if (!p) { sb_printf(s, spec, "(null)"); break; }
            if (w) {
                char *u = nt_utf16_to_utf8(p);
                sb_printf(s, spec, u);
                free(u);
            } else {
                sb_printf(s, spec, (const char *)p);
            }
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            double d = ms_va_arg(ap, double);
            char tail[2] = { c, 0 };
            strcat(spec, tail);
            sb_printf(s, spec, d);
            break;
        }
        case 'n':
            (void)ms_va_arg(ap, void *);      /* %n is disabled, as in modern MSVCRT */
            break;
        default:
            sb_put(s, &c, 1);
        }
    }
    if (!s->buf) sb_put(s, "", 0);
}

static int emit(FILE *fp, struct sb *s)
{
    size_t n = fwrite(s->buf, 1, s->len, fp);
    free(s->buf);
    return (int)n;
}

static WINAPI int ms_vfprintf(void *fp, const char *fmt, ms_va_list ap)
{
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    return emit(F(fp), &s);
}

static WINAPI int ms_printf(const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    ms_va_end(ap);
    return emit(stdout, &s);
}

static WINAPI int ms_vprintf(const char *fmt, ms_va_list ap) { return ms_vfprintf(ms_iob[1], fmt, ap); }

static WINAPI int ms_fprintf(void *fp, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms_vfprintf(fp, fmt, ap);
    ms_va_end(ap);
    return r;
}

static WINAPI int ms_vsprintf(char *buf, const char *fmt, ms_va_list ap)
{
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    memcpy(buf, s.buf, s.len + 1);
    free(s.buf);
    return (int)s.len;
}

static WINAPI int ms_sprintf(char *buf, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms_vsprintf(buf, fmt, ap);
    ms_va_end(ap);
    return r;
}

/* Microsoft _vsnprintf: returns -1 and does NOT terminate on truncation. */
static WINAPI int ms__vsnprintf(char *buf, size_t n, const char *fmt, ms_va_list ap)
{
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    int r;
    if (s.len < n) { memcpy(buf, s.buf, s.len + 1); r = (int)s.len; }
    else { if (n) memcpy(buf, s.buf, n); r = -1; }
    free(s.buf);
    return r;
}

static WINAPI int ms__snprintf(char *buf, size_t n, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms__vsnprintf(buf, n, fmt, ap);
    ms_va_end(ap);
    return r;
}

/* C99 vsnprintf semantics. */
static WINAPI int ms_vsnprintf(char *buf, size_t n, const char *fmt, ms_va_list ap)
{
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    if (n) {
        size_t c = s.len < n - 1 ? s.len : n - 1;
        memcpy(buf, s.buf, c);
        buf[c] = 0;
    }
    free(s.buf);
    return (int)s.len;
}

static WINAPI int ms_snprintf(char *buf, size_t n, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms_vsnprintf(buf, n, fmt, ap);
    ms_va_end(ap);
    return r;
}

static WINAPI int ms_wprintf(const WCHAR *fmt, ...)
{
    char *f8 = nt_utf16_to_utf8(fmt);
    ms_va_list ap; ms_va_start(ap, fmt);
    struct sb s = {0};
    ms_vformat(&s, f8, ap, 1);
    ms_va_end(ap);
    free(f8);
    return emit(stdout, &s);
}

static WINAPI int ms__vscprintf(const char *fmt, ms_va_list ap)
{
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    int n = (int)s.len;
    free(s.buf);
    return n;
}

static WINAPI int ms__scprintf(const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms__vscprintf(fmt, ap);
    ms_va_end(ap);
    return r;
}

static WINAPI int ms_vsprintf_s(char *buf, size_t n, const char *fmt, ms_va_list ap)
{
    if (!buf || !n || !fmt) { errno = EINVAL; return -1; }
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    if (s.len >= n) { buf[0] = 0; free(s.buf); errno = ERANGE; return -1; }
    memcpy(buf, s.buf, s.len + 1);
    int r = (int)s.len;
    free(s.buf);
    return r;
}

static WINAPI int ms_sprintf_s(char *buf, size_t n, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms_vsprintf_s(buf, n, fmt, ap);
    ms_va_end(ap);
    return r;
}

static WINAPI int ms__vsnprintf_s(char *buf, size_t n, size_t count, const char *fmt, ms_va_list ap)
{
    if (!buf || !n || !fmt) { errno = EINVAL; return -1; }
    struct sb s = {0};
    ms_vformat(&s, fmt, ap, 0);
    size_t lim = count == (size_t)-1 ? n - 1 : (count < n ? count : n - 1);
    if (s.len <= lim) {
        memcpy(buf, s.buf, s.len + 1);
        int r = (int)s.len;
        free(s.buf);
        return r;
    }
    if (count == (size_t)-1) {
        memcpy(buf, s.buf, n - 1);
        buf[n - 1] = 0;
        free(s.buf);
        return -1;
    }
    buf[0] = 0;
    free(s.buf);
    errno = ERANGE;
    return -1;
}

static WINAPI int ms__snprintf_s(char *buf, size_t n, size_t count, const char *fmt, ...)
{
    ms_va_list ap; ms_va_start(ap, fmt);
    int r = ms__vsnprintf_s(buf, n, count, fmt, ap);
    ms_va_end(ap);
    return r;
}

/* ===================================================================== */
/* stdio                                                                 */
/* ===================================================================== */

static WINAPI int    ms_puts(const char *s)            { return puts(s); }
static WINAPI int    ms_putchar(int c)                 { return putchar(c); }
static WINAPI int    ms_fputs(const char *s, void *f)  { return fputs(s, F(f)); }
static WINAPI int    ms_fputc(int c, void *f)          { return fputc(c, F(f)); }
static WINAPI size_t ms_fwrite(const void *p, size_t sz, size_t n, void *f) { return fwrite(p, sz, n, F(f)); }
static WINAPI size_t ms_fread(void *p, size_t sz, size_t n, void *f)        { return fread(p, sz, n, F(f)); }
static WINAPI char  *ms_fgets(char *b, int n, void *f) { return fgets(b, n, F(f)); }
static WINAPI int    ms_fgetc(void *f)                 { return fgetc(F(f)); }
static WINAPI int    ms_getchar(void)                  { return getchar(); }
static WINAPI int    ms_ungetc(int c, void *f)         { return ungetc(c, F(f)); }
static WINAPI int    ms_fflush(void *f)                { return fflush(f ? F(f) : NULL); }
static WINAPI int ms_fclose(void *f)
{
    if (!f) return EOF;
    if (f == ms_iob[0] || f == ms_iob[1] || f == ms_iob[2]) return fclose(F(f));
    struct ms_file *mf = (struct ms_file *)f;
    if (mf->magic == MS_FILE_MAGIC) {
        int r = fclose(mf->real);
        nt_delete_cs(mf->cs);
        mf->magic = 0;
        free(mf);
        return r;
    }
    return fclose((FILE *)f);
}
static WINAPI int    ms_fseek(void *f, int32_t off, int w){ return fseek(F(f), off, w); }
static WINAPI int    ms__fseeki64(void *f, long long off, int w) { return fseeko(F(f), off, w); }
static WINAPI int32_t ms_ftell(void *f)                { return (int32_t)ftell(F(f)); }
static WINAPI long long ms__ftelli64(void *f)          { return ftello(F(f)); }
static WINAPI int    ms_feof(void *f)                  { return feof(F(f)); }
static WINAPI int    ms_ferror(void *f)                { return ferror(F(f)); }
static WINAPI void   ms_rewind(void *f)                { rewind(F(f)); }
static WINAPI int    ms_setvbuf(void *f, char *b, int mode, size_t sz)
{
    /* MS: _IOFBF=0, _IOLBF=0x40, _IONBF=4 */
    return setvbuf(F(f), b, mode == 4 ? _IONBF : mode == 0x40 ? _IOLBF : _IOFBF, sz);
}
static WINAPI int    ms__fileno(void *f)               { return fileno(F(f)); }
static WINAPI int    ms__isatty(int fd)                { return isatty(fd); }
static WINAPI int    ms__setmode(int fd, int mode)     { return 0x4000; /* _O_TEXT */ }
static WINAPI int    ms__write(int fd, const void *b, unsigned n) { fflush(stdout); return (int)write(fd, b, n); }
static WINAPI int    ms__read(int fd, void *b, unsigned n)        { return (int)read(fd, b, n); }
static WINAPI int    ms__close(int fd)                 { return close(fd); }
static WINAPI void   ms_perror(const char *s)          { perror(s); }

static WINAPI void *ms_fopen(const char *name, const char *mode)
{
    char *p = nt_unix_path(name);
    char m[16];
    size_t j = 0;
    for (size_t i = 0; mode[i] && j < sizeof m - 1; i++)
        if (strchr("rwa+bx", mode[i])) m[j++] = mode[i];      /* drop t, S, R, ccs= ... */
    m[j] = 0;
    FILE *f = fopen(p, m);
    free(p);
    if (!f) return NULL;
    struct ms_file *mf = calloc(1, sizeof *mf);
    if (!mf) { fclose(f); return NULL; }
    mf->magic = MS_FILE_MAGIC;
    mf->real = f;
    return mf;
}

static WINAPI int ms_remove(const char *name)
{
    char *p = nt_unix_path(name);
    int r = remove(p);
    free(p);
    return r;
}

static WINAPI int ms_rename(const char *a, const char *b)
{
    char *pa = nt_unix_path(a), *pb = nt_unix_path(b);
    int r = rename(pa, pb);
    free(pa); free(pb);
    return r;
}

/* ===================================================================== */
/* memory & strings                                                      */
/* ===================================================================== */

static WINAPI void  *ms_malloc(size_t n)            { return malloc(n); }
static WINAPI void  *ms_calloc(size_t n, size_t s)  { return calloc(n, s); }
static WINAPI void  *ms_realloc(void *p, size_t n)  { return realloc(p, n); }
static WINAPI void   ms_free(void *p)               { free(p); }
static WINAPI char  *ms__strdup(const char *s)      { return strdup(s); }

static WINAPI void  *ms_memcpy(void *d, const void *s, size_t n)  { return memcpy(d, s, n); }
static WINAPI void  *ms_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
static WINAPI void  *ms_memset(void *d, int c, size_t n)          { return memset(d, c, n); }
static WINAPI int    ms_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
static WINAPI void  *ms_memchr(const void *s, int c, size_t n)    { return memchr(s, c, n); }
static WINAPI size_t ms_strlen(const char *s)                     { return strlen(s); }
static WINAPI size_t ms_strnlen(const char *s, size_t n)          { return strnlen(s, n); }
static WINAPI int    ms_strcmp(const char *a, const char *b)      { return strcmp(a, b); }
static WINAPI int    ms_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
static WINAPI int    ms__stricmp(const char *a, const char *b)    { return strcasecmp(a, b); }
static WINAPI int    ms__strnicmp(const char *a, const char *b, size_t n) { return strncasecmp(a, b, n); }
static WINAPI char  *ms_strcpy(char *d, const char *s)            { return strcpy(d, s); }
static WINAPI char  *ms_strncpy(char *d, const char *s, size_t n) { return strncpy(d, s, n); }
static WINAPI char  *ms_strcat(char *d, const char *s)            { return strcat(d, s); }
static WINAPI char  *ms_strncat(char *d, const char *s, size_t n) { return strncat(d, s, n); }
static WINAPI char  *ms_strchr(const char *s, int c)              { return strchr(s, c); }
static WINAPI char  *ms_strrchr(const char *s, int c)             { return strrchr(s, c); }
static WINAPI char  *ms_strstr(const char *a, const char *b)      { return strstr(a, b); }
static WINAPI size_t ms_strspn(const char *a, const char *b)      { return strspn(a, b); }
static WINAPI size_t ms_strcspn(const char *a, const char *b)     { return strcspn(a, b); }
static WINAPI char  *ms_strpbrk(const char *a, const char *b)     { return strpbrk(a, b); }
static WINAPI char  *ms_strtok(char *s, const char *d)            { return strtok(s, d); }
static WINAPI char  *ms_strerror(int e)                           { return strerror(e); }
static WINAPI size_t ms_wcslen(const WCHAR *s)                    { return nt_wcslen(s); }

static WINAPI int    ms_atoi(const char *s)                       { return atoi(s); }
static WINAPI int32_t ms_atol(const char *s)                      { return (int32_t)atol(s); }
static WINAPI double ms_atof(const char *s)                       { return atof(s); }
static WINAPI long long ms__atoi64(const char *s)                 { return atoll(s); }
static WINAPI int32_t ms_strtol(const char *s, char **e, int b)   { long v = strtol(s, e, b); return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v; }
static WINAPI uint32_t ms_strtoul(const char *s, char **e, int b) { unsigned long v = strtoul(s, e, b); return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v; }
static WINAPI long long ms_strtoll(const char *s, char **e, int b) { return strtoll(s, e, b); }
static WINAPI unsigned long long ms_strtoull(const char *s, char **e, int b) { return strtoull(s, e, b); }
static WINAPI double ms_strtod(const char *s, char **e)           { return strtod(s, e); }
static WINAPI int    ms_abs(int x)                                { return abs(x); }
static WINAPI int32_t ms_labs(int32_t x)                          { return x < 0 ? -x : x; }
static WINAPI long long ms_llabs(long long x)                     { return llabs(x); }

static WINAPI int ms_toupper(int c) { return toupper(c); }
static WINAPI int ms_tolower(int c) { return tolower(c); }
static WINAPI int ms_isalpha(int c) { return isalpha(c); }
static WINAPI int ms_isdigit(int c) { return isdigit(c); }
static WINAPI int ms_isalnum(int c) { return isalnum(c); }
static WINAPI int ms_isspace(int c) { return isspace(c); }
static WINAPI int ms_isupper(int c) { return isupper(c); }
static WINAPI int ms_islower(int c) { return islower(c); }
static WINAPI int ms_isprint(int c) { return isprint(c); }
static WINAPI int ms_ispunct(int c) { return ispunct(c); }
static WINAPI int ms_isxdigit(int c){ return isxdigit(c); }

/* Microsoft rand(): 15-bit LCG, so seeded sequences match real Windows. */
static unsigned ms_rand_state = 1;
static WINAPI void ms_srand(unsigned s) { ms_rand_state = s; }
static WINAPI int  ms_rand(void)
{
    ms_rand_state = ms_rand_state * 214013u + 2531011u;
    return (int)((ms_rand_state >> 16) & 0x7fff);
}

/* qsort with an ms_abi comparator */
typedef int (WINAPI *cmpfn)(const void *, const void *);
static int qsort_tramp(const void *a, const void *b, void *ctx) { return ((cmpfn)ctx)(a, b); }
static WINAPI void ms_qsort(void *base, size_t n, size_t sz, cmpfn cmp) { qsort_r(base, n, sz, qsort_tramp, (void *)cmp); }

static WINAPI void *ms_bsearch(const void *key, const void *base, size_t n, size_t sz, cmpfn cmp)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const void *p = (const char *)base + mid * sz;
        int r = cmp(key, p);
        if (r == 0) return (void *)p;
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

static WINAPI char *ms_getenv(const char *n) { return getenv(n); }

/* ---- wide strings --------------------------------------------------- */

static WINAPI WCHAR *ms_wcscpy(WCHAR *d, const WCHAR *s)
{
    WCHAR *o = d;
    while ((*o++ = *s++) != 0) {}
    return d;
}
static WINAPI WCHAR *ms_wcsncpy(WCHAR *d, const WCHAR *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
static WINAPI WCHAR *ms_wcscat(WCHAR *d, const WCHAR *s)
{
    WCHAR *o = d;
    while (*o) o++;
    while ((*o++ = *s++) != 0) {}
    return d;
}
static WINAPI int ms_wcscmp(const WCHAR *a, const WCHAR *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (int)*a - (int)*b;
}
static WINAPI int ms_wcsncmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) return (int)a[i] - (int)b[i];
    }
    return 0;
}
static WINAPI WCHAR *ms_wcschr(const WCHAR *s, WCHAR c)
{
    for (; *s; s++) if (*s == c) return (WCHAR *)s;
    return c == 0 ? (WCHAR *)s : NULL;
}
static WINAPI WCHAR *ms_wcsrchr(const WCHAR *s, WCHAR c)
{
    const WCHAR *last = NULL;
    for (; *s; s++) if (*s == c) last = s;
    return c == 0 ? (WCHAR *)s : (WCHAR *)last;
}

/* ---- bounds-checked *_s memory/string helpers ----------------------- */

static WINAPI int ms_memcpy_s(void *d, size_t dsz, const void *s, size_t n)
{
    if (!d) return EINVAL;
    if (!s || n > dsz) { memset(d, 0, dsz); return !s ? EINVAL : ERANGE; }
    memcpy(d, s, n);
    return 0;
}
static WINAPI int ms_memmove_s(void *d, size_t dsz, const void *s, size_t n)
{
    if (!d) return EINVAL;
    if (!s || n > dsz) { memset(d, 0, dsz); return !s ? EINVAL : ERANGE; }
    memmove(d, s, n);
    return 0;
}
static WINAPI int ms_strcpy_s(char *d, size_t dsz, const char *s)
{
    if (!d || !dsz) return EINVAL;
    if (!s) { d[0] = 0; return EINVAL; }
    size_t l = strlen(s);
    if (l >= dsz) { d[0] = 0; return ERANGE; }
    memcpy(d, s, l + 1);
    return 0;
}
static WINAPI int ms_strncpy_s(char *d, size_t dsz, const char *s, size_t count)
{
    if (!d || !dsz) return EINVAL;
    if (!s) { d[0] = 0; return EINVAL; }
    size_t l = strnlen(s, count == (size_t)-1 ? dsz : count);
    if (l >= dsz) {
        if (count == (size_t)-1) { memcpy(d, s, dsz - 1); d[dsz - 1] = 0; return 80; /* STRUNCATE */ }
        d[0] = 0;
        return ERANGE;
    }
    memcpy(d, s, l);
    d[l] = 0;
    return 0;
}

/* ---- threads -------------------------------------------------------- */

static WINAPI uintptr_t ms__beginthreadex(void *sa, unsigned stack,
                                          DWORD (WINAPI *fn)(void *), void *arg,
                                          unsigned initflag, unsigned *thrdaddr)
{
    DWORD tid = 0;
    HANDLE h = nt_create_thread(stack, fn, arg, initflag, thrdaddr ? &tid : NULL);
    if (!h) { errno = EAGAIN; return 0; }
    if (thrdaddr) *thrdaddr = tid;
    return (uintptr_t)h;
}
static WINAPI void ms__endthreadex(unsigned code) { nt_exit_thread(code); }

/* ---- POSIX / OS-handle CRT helpers ---------------------------------- */

#include <sys/stat.h>
static WINAPI intptr_t ms__get_osfhandle(int fd)
{
    if (fd == 0) return 4;
    if (fd == 1) return 8;
    if (fd == 2) return 12;
    return (intptr_t)fd;
}
static WINAPI int ms__open_osfhandle(intptr_t h, int flags)
{
    if (h == 4) return 0;
    if (h == 8) return 1;
    if (h == 12) return 2;
    return (int)h;
}
static WINAPI int ms__access(const char *path, int mode)
{
    char *p = nt_unix_path(path);
    int r = access(p, mode);
    free(p);
    return r;
}
static WINAPI int ms__unlink(const char *path)
{
    char *p = nt_unix_path(path);
    int r = unlink(p);
    free(p);
    return r;
}
static WINAPI int ms__mkdir(const char *path)
{
    char *p = nt_unix_path(path);
    int r = mkdir(p, 0755);
    free(p);
    return r;
}
static WINAPI int ms__rmdir(const char *path)
{
    char *p = nt_unix_path(path);
    int r = rmdir(p);
    free(p);
    return r;
}
static WINAPI char *ms__getcwd(char *buf, int maxlen)
{
    if (!buf) return getcwd(NULL, 0);
    return getcwd(buf, (size_t)maxlen);
}
static WINAPI int ms__chdir(const char *path)
{
    char *p = nt_unix_path(path);
    int r = chdir(p);
    free(p);
    return r;
}
static WINAPI int ms__putenv(const char *s)
{
    char *dup = strdup(s);
    return dup ? putenv(dup) : -1;
}

/* ===================================================================== */
/* time (x64 msvcrt time_t is 64-bit; struct tm layout matches)          */
/* ===================================================================== */

static WINAPI long long ms_time(long long *t) { long long v = time(NULL); if (t) *t = v; return v; }
static WINAPI int32_t ms_clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (int32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);   /* CLOCKS_PER_SEC = 1000 */
}
static WINAPI double ms_difftime(long long a, long long b) { return (double)(a - b); }

static struct tm *conv_tm(const long long *t, int local)
{
    static __thread struct tm out;
    time_t tt = (time_t)*t;
    return local ? localtime_r(&tt, &out) : gmtime_r(&tt, &out);
}
static WINAPI struct tm *ms_localtime(const long long *t) { return conv_tm(t, 1); }
static WINAPI struct tm *ms_gmtime(const long long *t)    { return conv_tm(t, 0); }
static WINAPI long long ms_mktime(struct tm *tm)          { struct tm c = {0}; memcpy(&c, tm, 9 * sizeof(int)); long long r = mktime(&c); memcpy(tm, &c, 9 * sizeof(int)); return r; }
static WINAPI size_t ms_strftime(char *b, size_t n, const char *f, const struct tm *tm)
{
    struct tm c = {0};
    memcpy(&c, tm, 9 * sizeof(int));          /* MS struct tm has only the 9 standard fields */
    return strftime(b, n, f, &c);
}

/* ===================================================================== */
/* math                                                                  */
/* ===================================================================== */

#define M1(n) static WINAPI double ms_##n(double x) { return n(x); }
#define M2(n) static WINAPI double ms_##n(double x, double y) { return n(x, y); }
M1(sin) M1(cos) M1(tan) M1(asin) M1(acos) M1(atan) M1(sinh) M1(cosh) M1(tanh)
M1(sqrt) M1(exp) M1(log) M1(log10) M1(floor) M1(ceil) M1(fabs)
M2(pow) M2(atan2) M2(fmod)

/* ===================================================================== */

#define E(name) { #name, (void *)ms_##name }
const struct nt_export msvcrt_exports[] = {
    E(exit), E(_exit), E(abort), E(atexit), E(_onexit), E(__dllonexit), E(_cexit), E(_c_exit),
    E(_amsg_exit), E(__getmainargs), E(_initterm), E(_initterm_e), E(__set_app_type),
    E(__setusermatherr), E(_fpreset), E(__p__fmode), E(__p__commode), E(__p___argc),
    E(__p___argv), E(__p__environ), E(_errno), E(_lock), E(_unlock), E(signal),
    E(__C_specific_handler), E(_controlfp), E(setlocale), E(___lc_codepage_func),
    E(___mb_cur_max_func), E(_set_invalid_parameter_handler), E(__lconv_init), E(localeconv),
    { "__mb_cur_max", &mb_cur_max_v },
    { "_fmode", &ms_fmode_v }, { "_commode", &ms_commode_v }, { "__initenv", &ms_initenv },
    { "__argc", &ms_argc_v }, { "__argv", &ms_argv_v }, { "_environ", &environ },
    { "_iob", ms_iob }, E(__iob_func), E(__acrt_iob_func),
    E(printf), E(vprintf), E(fprintf), E(vfprintf), E(sprintf), E(vsprintf),
    E(_snprintf), E(_vsnprintf), E(snprintf), E(vsnprintf), E(wprintf),
    E(_scprintf), E(_vscprintf), E(sprintf_s), E(vsprintf_s), E(_snprintf_s), E(_vsnprintf_s),
    E(puts), E(putchar), E(fputs), E(fputc), { "putc", (void *)ms_fputc }, E(fwrite), E(fread),
    E(fgets), E(fgetc), { "getc", (void *)ms_fgetc }, E(getchar), E(ungetc), E(fflush),
    E(fopen), E(fclose), E(fseek), E(_fseeki64), E(ftell), E(_ftelli64), E(feof), E(ferror),
    E(rewind), E(setvbuf), E(_fileno), E(_isatty), E(_setmode), E(_write), E(_read), E(_close),
    E(_get_osfhandle), E(_open_osfhandle), E(_access), E(_unlink), E(_mkdir), E(_rmdir),
    E(_getcwd), E(_chdir), E(_putenv),
    E(perror), E(remove), E(rename),
    E(malloc), E(calloc), E(realloc), E(free), E(_strdup), { "strdup", (void *)ms__strdup },
    E(memcpy), E(memmove), E(memset), E(memcmp), E(memchr), E(strlen), E(strnlen), E(strcmp),
    E(strncmp), E(_stricmp), E(_strnicmp), E(strcpy), E(strncpy), E(strcat), E(strncat),
    E(strchr), E(strrchr), E(strstr), E(strspn), E(strcspn), E(strpbrk), E(strtok), E(strerror),
    E(wcslen), E(wcscpy), E(wcsncpy), E(wcscat), E(wcscmp), E(wcsncmp), E(wcschr), E(wcsrchr),
    E(memcpy_s), E(memmove_s), E(strcpy_s), E(strncpy_s),
    E(_beginthreadex), E(_endthreadex),
    E(atoi), E(atol), E(atof), E(_atoi64), E(strtol), E(strtoul), E(strtoll),
    E(strtoull), { "_strtoi64", (void *)ms_strtoll }, { "_strtoui64", (void *)ms_strtoull },
    E(strtod), E(abs), E(labs), E(llabs),
    E(toupper), E(tolower), E(isalpha), E(isdigit), E(isalnum), E(isspace), E(isupper),
    E(islower), E(isprint), E(ispunct), E(isxdigit),
    E(srand), E(rand), E(qsort), E(bsearch), E(getenv),
    E(time), { "_time64", (void *)ms_time }, E(clock), E(difftime),
    E(localtime), { "_localtime64", (void *)ms_localtime }, E(gmtime), { "_gmtime64", (void *)ms_gmtime },
    E(mktime), { "_mktime64", (void *)ms_mktime }, E(strftime),
    E(sin), E(cos), E(tan), E(asin), E(acos), E(atan), E(sinh), E(cosh), E(tanh), E(sqrt),
    E(exp), E(log), E(log10), E(floor), E(ceil), E(fabs), E(pow), E(atan2), E(fmod),
    { NULL, NULL }
};
