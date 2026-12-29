/*
 * kernel32.dll - clean-room implementation on top of Linux syscalls/pthreads.
 * Behaviour follows Microsoft's public Win32 API documentation.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TRUE  1
#define FALSE 0

/* ===================================================================== */
/* Handle table                                                          */
/* ===================================================================== */

enum { H_FREE, H_FILE, H_THREAD, H_EVENT, H_MUTEX, H_SEMAPHORE };

struct hobj {
    int type;
    int fd;
    int signaled, manual_reset, suspended;
    int ready;
    DWORD tid;
    DWORD owner_tid;
    int count;
    int max_count;
    DWORD exit_code;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
};

#define MAX_HANDLES 4096
static struct hobj htab[MAX_HANDLES];
static pthread_mutex_t htab_lock = PTHREAD_MUTEX_INITIALIZER;

static HANDLE h_alloc(int type)
{
    pthread_mutex_lock(&htab_lock);
    for (int i = 3; i < MAX_HANDLES; i++) {
        if (htab[i].type == H_FREE) {
            memset(&htab[i], 0, sizeof htab[i]);
            htab[i].type = type;
            htab[i].fd = -1;
            pthread_mutex_init(&htab[i].mu, NULL);
            pthread_cond_init(&htab[i].cv, NULL);
            pthread_mutex_unlock(&htab_lock);
            return (HANDLE)(uintptr_t)((i + 1) * 4);
        }
    }
    pthread_mutex_unlock(&htab_lock);
    return NULL;
}

static struct hobj *h_get(HANDLE h)
{
    uintptr_t v = (uintptr_t)h;
    if (v < 4 || v % 4 || v / 4 > MAX_HANDLES) return NULL;
    struct hobj *o = &htab[v / 4 - 1];
    return o->type == H_FREE ? NULL : o;
}

__attribute__((constructor)) static void init_std_handles(void)
{
    for (int i = 0; i < 3; i++) {
        htab[i].type = H_FILE;
        htab[i].fd = i;
        pthread_mutex_init(&htab[i].mu, NULL);
        pthread_cond_init(&htab[i].cv, NULL);
    }
}

static int h_fd(HANDLE h)
{
    struct hobj *o = h_get(h);
    return (o && o->type == H_FILE) ? o->fd : -1;
}

static BOOL fail_errno(void) { nt_set_last_error(nt_errno_to_win(errno)); return FALSE; }

/* ===================================================================== */
/* Console / file I/O                                                    */
/* ===================================================================== */

static WINAPI HANDLE k32_GetStdHandle(DWORD n)
{
    switch (n) {
    case (DWORD)-10: return (HANDLE)4;
    case (DWORD)-11: return (HANDLE)8;
    case (DWORD)-12: return (HANDLE)12;
    }
    return INVALID_HANDLE_VALUE;
}

static WINAPI BOOL k32_WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *written, void *ovl)
{
    int fd = h_fd(h);
    if (written) *written = 0;
    if (fd < 0) { nt_set_last_error(6); return FALSE; }
    if (fd == 2) fflush(stdout);                 /* keep CRT/Win32 output ordered */
    if (fd == 1) fflush(stdout);
    size_t done = 0;
    while (done < n) {
        ssize_t r = write(fd, (const char *)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return fail_errno(); }
        done += r;
    }
    if (written) *written = (DWORD)done;
    return TRUE;
}

static WINAPI BOOL k32_ReadFile(HANDLE h, void *buf, DWORD n, DWORD *nread, void *ovl)
{
    int fd = h_fd(h);
    if (nread) *nread = 0;
    if (fd < 0) { nt_set_last_error(6); return FALSE; }
    ssize_t r;
    do r = read(fd, buf, n); while (r < 0 && errno == EINTR);
    if (r < 0) return fail_errno();
    if (nread) *nread = (DWORD)r;
    return TRUE;
}

static WINAPI BOOL k32_WriteConsoleA(HANDLE h, const void *buf, DWORD n, DWORD *written, void *res)
{
    return k32_WriteFile(h, buf, n, written, NULL);
}

static WINAPI BOOL k32_WriteConsoleW(HANDLE h, const WCHAR *buf, DWORD n, DWORD *written, void *res)
{
    size_t len = nt_utf16_to_utf8_buf(buf, n, NULL, 0);
    char *tmp = malloc(len + 1);
    nt_utf16_to_utf8_buf(buf, n, tmp, len);
    BOOL ok = k32_WriteFile(h, tmp, (DWORD)len, NULL, NULL);
    free(tmp);
    if (written) *written = ok ? n : 0;
    return ok;
}

static WINAPI HANDLE k32_CreateFileA(const char *name, DWORD desired_access, DWORD share, void *sa,
                                     DWORD disposition, DWORD flags, HANDLE tmpl)
{
    int oflags = O_CLOEXEC;
    int r = (desired_access & 0x80000000u) || (desired_access & 0x10000000u) || (desired_access & 1);
    int w = (desired_access & 0x40000000u) || (desired_access & 0x10000000u) || (desired_access & 2);
    oflags |= (r && w) ? O_RDWR : w ? O_WRONLY : O_RDONLY;
    switch (disposition) {
    case 1: oflags |= O_CREAT | O_EXCL;  break;  /* CREATE_NEW */
    case 2: oflags |= O_CREAT | O_TRUNC; break;  /* CREATE_ALWAYS */
    case 3: break;                               /* OPEN_EXISTING */
    case 4: oflags |= O_CREAT;           break;  /* OPEN_ALWAYS */
    case 5: oflags |= O_TRUNC;           break;  /* TRUNCATE_EXISTING */
    default: nt_set_last_error(87); return INVALID_HANDLE_VALUE;
    }
    char *path = nt_unix_path(name);
    int existed = access(path, F_OK) == 0;
    int fd = open(path, oflags, 0644);
    free(path);
    if (fd < 0) { fail_errno(); return INVALID_HANDLE_VALUE; }
    HANDLE h = h_alloc(H_FILE);
    if (!h) { close(fd); nt_set_last_error(4); return INVALID_HANDLE_VALUE; }
    h_get(h)->fd = fd;
    /* CREATE_ALWAYS/OPEN_ALWAYS report ERROR_ALREADY_EXISTS when the file existed */
    nt_set_last_error(((disposition == 2 || disposition == 4) && existed) ? 183 : 0);
    return h;
}

static WINAPI HANDLE k32_CreateFileW(const WCHAR *name, DWORD desired_access, DWORD share, void *sa,
                                     DWORD disposition, DWORD flags, HANDLE tmpl)
{
    char *n = nt_utf16_to_utf8(name);
    HANDLE h = k32_CreateFileA(n, desired_access, share, sa, disposition, flags, tmpl);
    free(n);
    return h;
}

static WINAPI BOOL k32_CloseHandle(HANDLE h)
{
    uintptr_t v = (uintptr_t)h;
    if ((intptr_t)v < 0) return TRUE;            /* pseudo handles */
    struct hobj *o = h_get(h);
    if (!o) { nt_set_last_error(6); return FALSE; }
    if (v / 4 - 1 < 3) return TRUE;              /* never close std handles' fds */
    if (o->type == H_FILE) {
        if (o->fd >= 0) close(o->fd);
        o->type = H_FREE;
    } else if (o->type == H_EVENT || o->type == H_MUTEX || o->type == H_SEMAPHORE) {
        o->type = H_FREE;
    }
    /* thread objects stay alive so late waiters still work */
    return TRUE;
}

static WINAPI DWORD k32_GetFileSize(HANDLE h, DWORD *high)
{
    struct stat st;
    int fd = h_fd(h);
    if (fd < 0 || fstat(fd, &st) < 0) { nt_set_last_error(6); return 0xFFFFFFFFu; }
    if (high) *high = (DWORD)((uint64_t)st.st_size >> 32);
    return (DWORD)st.st_size;
}

static WINAPI BOOL k32_GetFileSizeEx(HANDLE h, int64_t *size)
{
    struct stat st;
    int fd = h_fd(h);
    if (fd < 0 || fstat(fd, &st) < 0) { nt_set_last_error(6); return FALSE; }
    *size = st.st_size;
    return TRUE;
}

static WINAPI DWORD k32_SetFilePointer(HANDLE h, int32_t lo, int32_t *hi, DWORD method)
{
    int fd = h_fd(h);
    int64_t off = hi ? (((int64_t)*hi << 32) | (uint32_t)lo) : lo;
    off_t r = lseek(fd, off, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { fail_errno(); return 0xFFFFFFFFu; }
    if (hi) *hi = (int32_t)(r >> 32);
    return (DWORD)r;
}

static WINAPI BOOL k32_SetFilePointerEx(HANDLE h, int64_t dist, int64_t *newpos, DWORD method)
{
    off_t r = lseek(h_fd(h), dist, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) return fail_errno();
    if (newpos) *newpos = r;
    return TRUE;
}

static WINAPI BOOL k32_FlushFileBuffers(HANDLE h)
{
    int fd = h_fd(h);
    if (fd <= 2) { fflush(stdout); return TRUE; }
    return fsync(fd) == 0 ? TRUE : fail_errno();
}

static WINAPI DWORD k32_GetFileType(HANDLE h)
{
    struct stat st;
    int fd = h_fd(h);
    if (fd < 0 || fstat(fd, &st) < 0) return 0;
    if (S_ISCHR(st.st_mode)) return 2;   /* FILE_TYPE_CHAR */
    if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) return 3; /* FILE_TYPE_PIPE */
    return 1;                            /* FILE_TYPE_DISK */
}

static WINAPI BOOL k32_SetEndOfFile(HANDLE h)
{
    int fd = h_fd(h);
    if (fd < 0) { nt_set_last_error(6); return FALSE; }
    off_t pos = lseek(fd, 0, SEEK_CUR);
    if (pos < 0 || ftruncate(fd, pos) < 0) return fail_errno();
    return TRUE;
}

static WINAPI DWORD k32_GetTempPathA(DWORD size, char *buf)
{
    const char *t = getenv("TMPDIR");
    if (!t || !*t) t = "/tmp";
    size_t len = strlen(t);
    int need_slash = (t[len - 1] != '/');
    DWORD need = (DWORD)(len + (need_slash ? 1 : 0));
    if (!buf || size <= need) return need + 1;
    memcpy(buf, t, len);
    if (need_slash) buf[len++] = '/';
    buf[len] = 0;
    return need;
}

static WINAPI DWORD k32_GetTempPathW(DWORD size, WCHAR *buf)
{
    char tmp[4096];
    DWORD n = k32_GetTempPathA(sizeof tmp, tmp);
    if (!n || n >= sizeof tmp) return 0;
    size_t need = nt_utf8_to_utf16_buf(tmp, strlen(tmp), NULL, 0);
    if (!buf || size <= need) return (DWORD)need + 1;
    nt_utf8_to_utf16_buf(tmp, strlen(tmp), buf, size);
    buf[need] = 0;
    return (DWORD)need;
}

static WINAPI BOOL k32_DeleteFileA(const char *name)
{
    char *p = nt_unix_path(name);
    int r = unlink(p);
    free(p);
    return r == 0 ? TRUE : fail_errno();
}

static WINAPI BOOL k32_DeleteFileW(const WCHAR *name)
{
    char *n = nt_utf16_to_utf8(name);
    BOOL r = k32_DeleteFileA(n);
    free(n);
    return r;
}

static WINAPI BOOL k32_CreateDirectoryA(const char *name, void *sa)
{
    char *p = nt_unix_path(name);
    int r = mkdir(p, 0755);
    free(p);
    if (r < 0 && errno == EEXIST) { nt_set_last_error(183); return FALSE; }
    return r == 0 ? TRUE : fail_errno();
}

static WINAPI BOOL k32_CreateDirectoryW(const WCHAR *name, void *sa)
{
    char *n = nt_utf16_to_utf8(name);
    BOOL r = k32_CreateDirectoryA(n, sa);
    free(n);
    return r;
}

static WINAPI BOOL k32_RemoveDirectoryA(const char *name)
{
    char *p = nt_unix_path(name);
    int r = rmdir(p);
    free(p);
    return r == 0 ? TRUE : fail_errno();
}

static WINAPI BOOL k32_RemoveDirectoryW(const WCHAR *name)
{
    char *n = nt_utf16_to_utf8(name);
    BOOL r = k32_RemoveDirectoryA(n);
    free(n);
    return r;
}

static WINAPI DWORD k32_GetFileAttributesA(const char *name)
{
    struct stat st;
    char *p = nt_unix_path(name);
    int r = stat(p, &st);
    free(p);
    if (r < 0) { fail_errno(); return 0xFFFFFFFFu; }
    DWORD a = S_ISDIR(st.st_mode) ? 0x10 : 0x80;     /* DIRECTORY : NORMAL */
    if (!(st.st_mode & S_IWUSR)) a |= 0x1;           /* READONLY */
    return a;
}

static WINAPI DWORD k32_GetFileAttributesW(const WCHAR *name)
{
    char *n = nt_utf16_to_utf8(name);
    DWORD r = k32_GetFileAttributesA(n);
    free(n);
    return r;
}

static WINAPI BOOL k32_MoveFileA(const char *from, const char *to)
{
    char *a = nt_unix_path(from), *b = nt_unix_path(to);
    int r = rename(a, b);
    free(a); free(b);
    return r == 0 ? TRUE : fail_errno();
}

static WINAPI BOOL k32_MoveFileW(const WCHAR *from, const WCHAR *to)
{
    char *a = nt_utf16_to_utf8(from), *b = nt_utf16_to_utf8(to);
    BOOL r = k32_MoveFileA(a, b);
    free(a); free(b);
    return r;
}

static WINAPI DWORD k32_GetCurrentDirectoryA(DWORD size, char *buf)
{
    char tmp[4096];
    if (!getcwd(tmp, sizeof tmp)) return 0;
    DWORD n = (DWORD)strlen(tmp);
    if (!buf || size <= n) return n + 1;
    memcpy(buf, tmp, n + 1);
    return n;
}

static WINAPI DWORD k32_GetCurrentDirectoryW(DWORD size, WCHAR *buf)
{
    char tmp[4096];
    if (!getcwd(tmp, sizeof tmp)) return 0;
    size_t need = nt_utf8_to_utf16_buf(tmp, strlen(tmp), NULL, 0);
    if (!buf || size <= need) return (DWORD)need + 1;
    nt_utf8_to_utf16_buf(tmp, strlen(tmp), buf, size);
    buf[need] = 0;
    return (DWORD)need;
}

static WINAPI BOOL k32_SetCurrentDirectoryA(const char *dir)
{
    char *p = nt_unix_path(dir);
    int r = chdir(p);
    free(p);
    return r == 0 ? TRUE : fail_errno();
}

static WINAPI BOOL k32_SetCurrentDirectoryW(const WCHAR *dir)
{
    char *n = nt_utf16_to_utf8(dir);
    BOOL r = k32_SetCurrentDirectoryA(n);
    free(n);
    return r;
}

extern char **environ;

static WINAPI char *k32_GetEnvironmentStringsA(void)
{
    size_t total = 1;
    for (char **e = environ; e && *e; e++) total += strlen(*e) + 1;
    char *blk = malloc(total + 1), *o = blk;
    if (!blk) return NULL;
    for (char **e = environ; e && *e; e++) {
        size_t l = strlen(*e) + 1;
        memcpy(o, *e, l);
        o += l;
    }
    *o++ = 0;
    *o = 0;
    return blk;
}

static WINAPI WCHAR *k32_GetEnvironmentStringsW(void)
{
    size_t total = 1;
    for (char **e = environ; e && *e; e++)
        total += nt_utf8_to_utf16_buf(*e, strlen(*e), NULL, 0) + 1;
    WCHAR *blk = malloc((total + 1) * sizeof(WCHAR)), *o = blk;
    if (!blk) return NULL;
    for (char **e = environ; e && *e; e++) {
        size_t l = nt_utf8_to_utf16_buf(*e, strlen(*e), o, total);
        o += l;
        *o++ = 0;
    }
    *o++ = 0;
    *o = 0;
    return blk;
}

static WINAPI BOOL k32_FreeEnvironmentStringsA(char *blk)  { free(blk); return TRUE; }
static WINAPI BOOL k32_FreeEnvironmentStringsW(WCHAR *blk) { free(blk); return TRUE; }

/* ---- console niceties ---------------------------------------------- */

static WINAPI BOOL k32_GetConsoleMode(HANDLE h, DWORD *mode)
{
    int fd = h_fd(h);
    if (fd < 0 || !isatty(fd)) { nt_set_last_error(6); return FALSE; }
    if (mode) *mode = 3;
    return TRUE;
}
static WINAPI BOOL k32_SetConsoleMode(HANDLE h, DWORD mode) { return TRUE; }
static WINAPI BOOL k32_SetConsoleTitleA(const char *t)
{
    if (isatty(1)) { fflush(stdout); printf("\033]0;%s\007", t); fflush(stdout); }
    return TRUE;
}
static WINAPI BOOL k32_SetConsoleCtrlHandler(void *fn, BOOL add) { return TRUE; }
static WINAPI DWORD k32_GetConsoleCP(void) { return 65001; }
static WINAPI BOOL k32_SetConsoleOutputCP(DWORD cp) { return TRUE; }
static WINAPI BOOL k32_SetConsoleCP(DWORD cp) { return TRUE; }

/* Translate classic console colours into ANSI escapes. */
static WINAPI BOOL k32_SetConsoleTextAttribute(HANDLE h, WORD attr)
{
    static const int map[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };  /* BGR -> ANSI RGB order */
    int fd = h_fd(h);
    if (fd < 0) return FALSE;
    if (!isatty(fd)) return TRUE;
    char buf[32];
    int fg = map[attr & 7] + ((attr & 8) ? 90 : 30);
    int bg = map[(attr >> 4) & 7] + ((attr & 0x80) ? 100 : 40);
    int n = snprintf(buf, sizeof buf, "\033[0;%d;%dm", fg, bg);
    if (attr == 7) n = snprintf(buf, sizeof buf, "\033[0m");
    fflush(stdout);
    return write(fd, buf, n) == n;
}

/* ===================================================================== */
/* Process, modules, environment                                         */
/* ===================================================================== */

static WINAPI void k32_ExitProcess(DWORD code) { nt_exit((int)code); }

static WINAPI BOOL k32_TerminateProcess(HANDLE h, DWORD code)
{
    if ((intptr_t)h == -1) nt_exit((int)code);
    nt_set_last_error(5);
    return FALSE;
}

static WINAPI const char  *k32_GetCommandLineA(void) { return nt_cmdline_a; }
static WINAPI const WCHAR *k32_GetCommandLineW(void) { return nt_cmdline_w; }

static WINAPI void *k32_GetModuleHandleA(const char *name)
{
    if (!name) return nt_main_image.base;
    void *h = nt_module_handle(name);
    if (!h) nt_set_last_error(126);   /* ERROR_MOD_NOT_FOUND */
    return h;
}

static WINAPI void *k32_GetModuleHandleW(const WCHAR *name)
{
    if (!name) return nt_main_image.base;
    char *n = nt_utf16_to_utf8(name);
    void *h = k32_GetModuleHandleA(n);
    free(n);
    return h;
}

static WINAPI BOOL k32_GetModuleHandleExA(DWORD flags, const char *name, void **out)
{
    *out = (flags & 4) ? nt_main_image.base : k32_GetModuleHandleA(name);
    return *out != NULL;
}

static WINAPI BOOL k32_GetModuleHandleExW(DWORD flags, const WCHAR *name, void **out)
{
    *out = (flags & 4) ? nt_main_image.base : k32_GetModuleHandleW(name);
    return *out != NULL;
}

static WINAPI void *k32_LoadLibraryA(const char *name)
{
    void *h = nt_module_handle(name);
    if (!h) {
        NT_LOG("LoadLibrary(\"%s\") - DLL not available\n", name);
        nt_set_last_error(126);
    }
    return h;
}

static WINAPI void *k32_LoadLibraryW(const WCHAR *name)
{
    char *n = nt_utf16_to_utf8(name);
    void *h = k32_LoadLibraryA(n);
    free(n);
    return h;
}

static WINAPI void *k32_LoadLibraryExA(const char *name, HANDLE f, DWORD flags) { return k32_LoadLibraryA(name); }
static WINAPI void *k32_LoadLibraryExW(const WCHAR *name, HANDLE f, DWORD flags) { return k32_LoadLibraryW(name); }
static WINAPI BOOL k32_FreeLibrary(void *h) { return TRUE; }

static WINAPI void *k32_GetProcAddress(void *h, const char *name)
{
    void *p = nt_module_proc(h, name);
    if (!p) {
        if ((uintptr_t)name >= 0x10000) NT_LOG("GetProcAddress(\"%s\") - not found\n", name);
        nt_set_last_error(127);       /* ERROR_PROC_NOT_FOUND */
    }
    return p;
}

static WINAPI DWORD k32_GetModuleFileNameA(void *h, char *buf, DWORD size)
{
    if (!size) return 0;
    DWORD n = (DWORD)strlen(nt_exe_path);
    if (n >= size) { memcpy(buf, nt_exe_path, size - 1); buf[size - 1] = 0; nt_set_last_error(122); return size; }
    memcpy(buf, nt_exe_path, n + 1);
    return n;
}

static WINAPI DWORD k32_GetModuleFileNameW(void *h, WCHAR *buf, DWORD size)
{
    if (!size) return 0;
    size_t n = nt_utf8_to_utf16_buf(nt_exe_path, strlen(nt_exe_path), buf, size - 1);
    if (n >= size) n = size - 1;
    buf[n] = 0;
    return (DWORD)n;
}

static WINAPI DWORD k32_GetEnvironmentVariableA(const char *name, char *buf, DWORD size)
{
    const char *v = getenv(name);
    if (!v) { nt_set_last_error(203); return 0; }     /* ERROR_ENVVAR_NOT_FOUND */
    DWORD n = (DWORD)strlen(v);
    if (!buf || size <= n) return n + 1;
    memcpy(buf, v, n + 1);
    return n;
}

static WINAPI DWORD k32_GetEnvironmentVariableW(const WCHAR *name, WCHAR *buf, DWORD size)
{
    char *n8 = nt_utf16_to_utf8(name);
    const char *v = getenv(n8);
    free(n8);
    if (!v) { nt_set_last_error(203); return 0; }
    size_t need = nt_utf8_to_utf16_buf(v, strlen(v), NULL, 0);
    if (!buf || size <= need) return (DWORD)need + 1;
    nt_utf8_to_utf16_buf(v, strlen(v), buf, size);
    buf[need] = 0;
    return (DWORD)need;
}

static WINAPI BOOL k32_SetEnvironmentVariableA(const char *name, const char *val)
{
    return (val ? setenv(name, val, 1) : unsetenv(name)) == 0;
}

static WINAPI DWORD k32_GetCurrentProcessId(void) { return (DWORD)getpid(); }
static WINAPI DWORD k32_GetCurrentThreadId(void)  { return (DWORD)gettid(); }
static WINAPI HANDLE k32_GetCurrentProcess(void)  { return (HANDLE)(intptr_t)-1; }
static WINAPI HANDLE k32_GetCurrentThread(void)   { return (HANDLE)(intptr_t)-2; }

static WINAPI DWORD k32_GetLastError(void)        { return nt_get_last_error(); }
static WINAPI void  k32_SetLastError(DWORD e)     { nt_set_last_error(e); }

static WINAPI BOOL k32_IsDebuggerPresent(void)    { return FALSE; }
static WINAPI void k32_OutputDebugStringA(const char *s) { NT_LOG("debug: %s", s); }
static WINAPI void k32_OutputDebugStringW(const WCHAR *s)
{
    char *u = nt_utf16_to_utf8(s);
    if (u) { NT_LOG("debug: %s", u); free(u); }
}
static WINAPI void *k32_SetUnhandledExceptionFilter(void *f) { return NULL; }
static WINAPI int32_t k32_UnhandledExceptionFilter(void *e) { return 1; }
static WINAPI BOOL  k32_IsProcessorFeaturePresent(DWORD f) { return f == 10 /* SSE2 */ || f == 6 || f == 7; }
static WINAPI BOOL  k32_Beep(DWORD freq, DWORD ms) { fputc('\a', stderr); return TRUE; }
static WINAPI void *k32_EncodePointer(void *p) { return p; }
static WINAPI void *k32_DecodePointer(void *p) { return p; }
static WINAPI void  k32_InitializeSListHead(void *head) { if (head) memset(head, 0, 16); }
static WINAPI void *k32_AddVectoredExceptionHandler(DWORD first, void *fn) { return (void *)1; }
static WINAPI DWORD k32_RemoveVectoredExceptionHandler(void *h) { return 1; }
static WINAPI void  k32_RaiseException(DWORD code, DWORD flags, DWORD argc, const uintptr_t *args)
{
    fflush(stdout);
    fprintf(stderr, "[ntrun] unhandled Windows exception 0x%08X (flags=0x%X)\n", code, flags);
    _exit(128);
}
static WINAPI void  k32_RtlCaptureContext(void *ctx) { if (ctx) memset(ctx, 0, 1232); }
static WINAPI void *k32_RtlLookupFunctionEntry(uint64_t pc, uint64_t *base, void *hist) { if (base) *base = 0; return NULL; }
static WINAPI void *k32_RtlVirtualUnwind(DWORD type, uint64_t base, uint64_t pc, void *fn, void *ctx, void **data, uint64_t *frame, void *nv) { return NULL; }

static WINAPI BOOL k32_GetComputerNameA(char *buf, DWORD *size)
{
    if (!size) { nt_set_last_error(87); return FALSE; }
    char host[256];
    if (gethostname(host, sizeof host) != 0) strcpy(host, "ntbridge");
    host[sizeof host - 1] = 0;
    DWORD need = (DWORD)strlen(host) + 1;
    if (!buf || *size < need) { *size = need; nt_set_last_error(111); return FALSE; }
    memcpy(buf, host, need);
    *size = need - 1;
    return TRUE;
}

/* Report Windows 10 22H2 - the newest NT version we target. */
static WINAPI DWORD k32_GetVersion(void) { return (19045u << 16) | (0 << 8) | 10; }

static WINAPI BOOL k32_GetVersionExA(DWORD *vi)
{
    DWORD sz = vi[0];
    vi[1] = 10; vi[2] = 0; vi[3] = 19045; vi[4] = 2;   /* VER_PLATFORM_WIN32_NT */
    memset(&vi[5], 0, 128);
    (void)sz;
    return TRUE;
}

static WINAPI BOOL k32_GetVersionExW(DWORD *vi)
{
    vi[1] = 10; vi[2] = 0; vi[3] = 19045; vi[4] = 2;
    memset(&vi[5], 0, 256);
    return TRUE;
}

struct win_system_info {
    WORD arch, reserved; DWORD page_size;
    void *min_addr, *max_addr; uint64_t active_mask;
    DWORD nprocs, proc_type, alloc_granularity; WORD level, revision;
};

static WINAPI void k32_GetSystemInfo(struct win_system_info *si)
{
    memset(si, 0, sizeof *si);
    si->arch = 9;                         /* PROCESSOR_ARCHITECTURE_AMD64 */
    si->page_size = 4096;
    si->min_addr = (void *)0x10000;
    si->max_addr = (void *)0x7FFFFFFEFFFFull;
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    si->nprocs = n > 0 ? (DWORD)n : 1;
    si->active_mask = si->nprocs >= 64 ? ~0ull : ((1ull << si->nprocs) - 1);
    si->proc_type = 8664;
    si->alloc_granularity = 65536;
    si->level = 6;
}

static WINAPI void k32_GetStartupInfoA(DWORD *si) { memset(si, 0, 104); si[0] = 104; }
static WINAPI void k32_GetStartupInfoW(DWORD *si) { memset(si, 0, 104); si[0] = 104; }

/* ===================================================================== */
/* Time                                                                  */
/* ===================================================================== */

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static WINAPI DWORD    k32_GetTickCount(void)   { return (DWORD)(mono_ns() / 1000000); }
static WINAPI uint64_t k32_GetTickCount64(void) { return mono_ns() / 1000000; }
static WINAPI BOOL k32_QueryPerformanceCounter(int64_t *c)   { *c = (int64_t)(mono_ns() / 100); return TRUE; }
static WINAPI BOOL k32_QueryPerformanceFrequency(int64_t *f) { *f = 10000000; return TRUE; }

static WINAPI void k32_GetSystemTimeAsFileTime(uint64_t *ft)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    /* FILETIME: 100ns intervals since 1601-01-01 */
    *ft = ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + ts.tv_nsec / 100;
}

static void fill_systemtime(WORD *st, int local)
{
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (local) localtime_r(&ts.tv_sec, &tm); else gmtime_r(&ts.tv_sec, &tm);
    st[0] = (WORD)(tm.tm_year + 1900); st[1] = (WORD)(tm.tm_mon + 1); st[2] = (WORD)tm.tm_wday;
    st[3] = (WORD)tm.tm_mday; st[4] = (WORD)tm.tm_hour; st[5] = (WORD)tm.tm_min;
    st[6] = (WORD)tm.tm_sec; st[7] = (WORD)(ts.tv_nsec / 1000000);
}

static WINAPI void k32_GetLocalTime(WORD *st)  { fill_systemtime(st, 1); }
static WINAPI void k32_GetSystemTime(WORD *st) { fill_systemtime(st, 0); }

static WINAPI void k32_Sleep(DWORD ms)
{
    if (ms == 0) { sched_yield(); return; }
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000 };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {}
}
static WINAPI DWORD k32_SleepEx(DWORD ms, BOOL alertable) { k32_Sleep(ms); return 0; }
static WINAPI BOOL k32_SwitchToThread(void) { sched_yield(); return TRUE; }

/* ===================================================================== */
/* Memory                                                                */
/* ===================================================================== */

static int win_to_prot(DWORD p)
{
    switch (p & 0xFF) {
    case 0x01: return PROT_NONE;
    case 0x02: return PROT_READ;
    case 0x04: case 0x08: return PROT_READ | PROT_WRITE;
    case 0x10: return PROT_EXEC;
    case 0x20: return PROT_READ | PROT_EXEC;
    case 0x40: case 0x80: return PROT_READ | PROT_WRITE | PROT_EXEC;
    }
    return PROT_READ | PROT_WRITE;
}

static DWORD prot_to_win(int r, int w, int x)
{
    if (x) return w ? 0x40 : r ? 0x20 : 0x10;
    if (w) return 0x04;
    if (r) return 0x02;
    return 0x01;
}

/* Look an address up in /proc/self/maps. Returns 1 if mapped. */
static int query_map(uintptr_t addr, uintptr_t *start, uintptr_t *end, DWORD *prot)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long s, e; char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &s, &e, perms) != 3) continue;
        if (addr >= s && addr < e) {
            *start = s; *end = e;
            *prot = prot_to_win(perms[0] == 'r', perms[1] == 'w', perms[2] == 'x');
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

struct valloc { uintptr_t addr; size_t size; struct valloc *next; };
static struct valloc *vallocs;
static pthread_mutex_t valloc_lock = PTHREAD_MUTEX_INITIALIZER;

static WINAPI void *k32_VirtualAlloc(void *addr, size_t size, DWORD type, DWORD prot)
{
    if (size == 0) { nt_set_last_error(87); return NULL; }
    if (addr && !(type & 0x2000)) {               /* MEM_COMMIT of a reserved range */
        uintptr_t a = (uintptr_t)addr & ~(uintptr_t)4095;
        size_t len = (((uintptr_t)addr + size + 4095) & ~(uintptr_t)4095) - a;
        if (mprotect((void *)a, len, win_to_prot(prot)) < 0) { fail_errno(); return NULL; }
        return addr;
    }
    uintptr_t req = addr ? ((uintptr_t)addr & ~(uintptr_t)4095) : 0;
    size_t len = addr
        ? ((((uintptr_t)addr + size + 4095) & ~(uintptr_t)4095) - req)
        : ((size + 4095) & ~(size_t)4095);
    int p = (type & 0x1000) ? win_to_prot(prot) : PROT_NONE;   /* reserve-only = no access */
    int fl = MAP_PRIVATE | MAP_ANONYMOUS | (req ? MAP_FIXED_NOREPLACE : 0);
    void *r = mmap((void *)req, len, p, fl, -1, 0);
    if (r == MAP_FAILED) { nt_set_last_error(487); return NULL; }  /* ERROR_INVALID_ADDRESS */
    struct valloc *v = malloc(sizeof *v);
    if (!v) { munmap(r, len); nt_set_last_error(8); return NULL; }
    v->addr = (uintptr_t)r; v->size = len;
    pthread_mutex_lock(&valloc_lock);
    v->next = vallocs; vallocs = v;
    pthread_mutex_unlock(&valloc_lock);
    return r;
}

static WINAPI BOOL k32_VirtualFree(void *addr, size_t size, DWORD type)
{
    if (type & 0x8000) {                         /* MEM_RELEASE */
        pthread_mutex_lock(&valloc_lock);
        for (struct valloc **pp = &vallocs; *pp; pp = &(*pp)->next) {
            if ((*pp)->addr == (uintptr_t)addr) {
                struct valloc *v = *pp;
                *pp = v->next;
                pthread_mutex_unlock(&valloc_lock);
                munmap(addr, v->size);
                free(v);
                return TRUE;
            }
        }
        pthread_mutex_unlock(&valloc_lock);
        nt_set_last_error(487);
        return FALSE;
    }
    if (type & 0x4000) {                         /* MEM_DECOMMIT */
        size = (size + 4095) & ~(size_t)4095;
        madvise(addr, size, MADV_DONTNEED);
        mprotect(addr, size, PROT_NONE);
        return TRUE;
    }
    nt_set_last_error(87);
    return FALSE;
}

static WINAPI BOOL k32_VirtualProtect(void *addr, size_t size, DWORD prot, DWORD *old)
{
    uintptr_t a = (uintptr_t)addr & ~(uintptr_t)4095;
    size_t len = (((uintptr_t)addr + size + 4095) & ~(uintptr_t)4095) - a;
    uintptr_t s, e; DWORD cur = 0x40;
    if (query_map(a, &s, &e, &cur) && old) *old = cur;
    else if (old) *old = 0x40;
    if (mprotect((void *)a, len, win_to_prot(prot)) < 0) return fail_errno();
    return TRUE;
}

struct win_mbi {
    void *BaseAddress, *AllocationBase;
    DWORD AllocationProtect; WORD PartitionId; WORD pad;
    size_t RegionSize;
    DWORD State, Protect, Type, pad2;
};

static WINAPI size_t k32_VirtualQuery(const void *addr, struct win_mbi *m, size_t len)
{
    if (len < sizeof *m) { nt_set_last_error(24); return 0; }
    uintptr_t page = (uintptr_t)addr & ~(uintptr_t)4095, s, e;
    DWORD prot;
    memset(m, 0, sizeof *m);
    m->BaseAddress = (void *)page;
    if (query_map(page, &s, &e, &prot)) {
        int in_image = page >= (uintptr_t)nt_main_image.base &&
                       page < (uintptr_t)nt_main_image.base + nt_main_image.size;
        m->AllocationBase = in_image ? (void *)nt_main_image.base : (void *)s;
        m->AllocationProtect = in_image ? 0x80 : prot;
        m->RegionSize = e - page;
        m->State = 0x1000;                                 /* MEM_COMMIT */
        m->Protect = prot;
        m->Type = in_image ? 0x1000000 : 0x20000;          /* MEM_IMAGE : MEM_PRIVATE */
    } else {
        m->RegionSize = 4096;
        m->State = 0x10000;                                /* MEM_FREE */
        m->Protect = 0x01;
    }
    return sizeof *m;
}

/* Heaps all map to the C allocator for now. */
static WINAPI HANDLE k32_GetProcessHeap(void) { return (HANDLE)1; }
static WINAPI HANDLE k32_HeapCreate(DWORD o, size_t i, size_t m) { return (HANDLE)2; }
static WINAPI BOOL   k32_HeapDestroy(HANDLE h) { return TRUE; }
static WINAPI void  *k32_HeapAlloc(HANDLE h, DWORD flags, size_t n)
{
    void *p = (flags & 8) ? calloc(1, n ? n : 1) : malloc(n ? n : 1);
    if (!p) nt_set_last_error(8);
    return p;
}
static WINAPI BOOL   k32_HeapFree(HANDLE h, DWORD flags, void *p) { free(p); return TRUE; }
static WINAPI void  *k32_HeapReAlloc(HANDLE h, DWORD flags, void *p, size_t n) { return realloc(p, n ? n : 1); }
static WINAPI size_t k32_HeapSize(HANDLE h, DWORD flags, const void *p);
#include <malloc.h>
static WINAPI size_t k32_HeapSize(HANDLE h, DWORD flags, const void *p) { return malloc_usable_size((void *)p); }

static WINAPI void *k32_LocalAlloc(DWORD flags, size_t n)  { return (flags & 0x40) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
static WINAPI void *k32_LocalFree(void *p)                 { free(p); return NULL; }
static WINAPI void *k32_GlobalAlloc(DWORD flags, size_t n) { return (flags & 0x40) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
static WINAPI void *k32_GlobalFree(void *p)                { free(p); return NULL; }

/* ===================================================================== */
/* Synchronisation                                                       */
/* ===================================================================== */

static pthread_mutex_t lazy_lock = PTHREAD_MUTEX_INITIALIZER;

/* CRITICAL_SECTION is 40 bytes; we keep a pthread mutex pointer in its
 * first field (DebugInfo) and create it lazily. */
static pthread_mutex_t *cs_mutex(void *cs)
{
    pthread_mutex_t **slot = cs;
    pthread_mutex_t *m = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (m && m != (void *)(intptr_t)-1) return m;
    pthread_mutex_lock(&lazy_lock);
    m = *slot;
    if (!m || m == (void *)(intptr_t)-1) {
        m = malloc(sizeof *m);
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(m, &a);
        __atomic_store_n(slot, m, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&lazy_lock);
    return m;
}

static WINAPI void k32_InitializeCriticalSection(void *cs) { memset(cs, 0, 40); cs_mutex(cs); }
static WINAPI BOOL k32_InitializeCriticalSectionAndSpinCount(void *cs, DWORD spin) { k32_InitializeCriticalSection(cs); return TRUE; }
static WINAPI BOOL k32_InitializeCriticalSectionEx(void *cs, DWORD spin, DWORD flags) { k32_InitializeCriticalSection(cs); return TRUE; }
static WINAPI void k32_EnterCriticalSection(void *cs) { pthread_mutex_lock(cs_mutex(cs)); }
static WINAPI void k32_LeaveCriticalSection(void *cs) { pthread_mutex_unlock(cs_mutex(cs)); }
static WINAPI BOOL k32_TryEnterCriticalSection(void *cs) { return pthread_mutex_trylock(cs_mutex(cs)) == 0; }
void nt_delete_cs(void *cs)
{
    pthread_mutex_t **slot = cs;
    if (*slot && *slot != (void *)(intptr_t)-1) { pthread_mutex_destroy(*slot); free(*slot); }
    *slot = NULL;
}
static WINAPI void k32_DeleteCriticalSection(void *cs) { nt_delete_cs(cs); }

/* SRWLOCK (Vista+): pointer-sized, zero = unlocked. */
static pthread_rwlock_t *srw(void **lock)
{
    pthread_rwlock_t *l = __atomic_load_n(lock, __ATOMIC_ACQUIRE);
    if (l) return l;
    pthread_mutex_lock(&lazy_lock);
    if (!*lock) {
        l = malloc(sizeof *l);
        pthread_rwlock_init(l, NULL);
        __atomic_store_n(lock, l, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&lazy_lock);
    return *lock;
}
static WINAPI void k32_InitializeSRWLock(void **l)          { *l = NULL; }
static WINAPI void k32_AcquireSRWLockExclusive(void **l)    { pthread_rwlock_wrlock(srw(l)); }
static WINAPI void k32_AcquireSRWLockShared(void **l)       { pthread_rwlock_rdlock(srw(l)); }
static WINAPI void k32_ReleaseSRWLockExclusive(void **l)    { pthread_rwlock_unlock(srw(l)); }
static WINAPI void k32_ReleaseSRWLockShared(void **l)       { pthread_rwlock_unlock(srw(l)); }
static WINAPI BOOL k32_TryAcquireSRWLockExclusive(void **l) { return pthread_rwlock_trywrlock(srw(l)) == 0; }
static WINAPI BOOL k32_TryAcquireSRWLockShared(void **l)    { return pthread_rwlock_tryrdlock(srw(l)) == 0; }

/* CONDITION_VARIABLE (Vista+), usable with critical sections. */
static pthread_cond_t *condvar(void **cv)
{
    pthread_cond_t *c = __atomic_load_n(cv, __ATOMIC_ACQUIRE);
    if (c) return c;
    pthread_mutex_lock(&lazy_lock);
    if (!*cv) {
        c = malloc(sizeof *c);
        pthread_cond_init(c, NULL);
        __atomic_store_n(cv, c, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&lazy_lock);
    return *cv;
}
static WINAPI void k32_InitializeConditionVariable(void **cv) { *cv = NULL; }
static WINAPI void k32_WakeConditionVariable(void **cv)       { pthread_cond_signal(condvar(cv)); }
static WINAPI void k32_WakeAllConditionVariable(void **cv)    { pthread_cond_broadcast(condvar(cv)); }
static WINAPI BOOL k32_SleepConditionVariableCS(void **cv, void *cs, DWORD ms)
{
    pthread_mutex_t *m = cs_mutex(cs);
    if (ms == INFINITE) { pthread_cond_wait(condvar(cv), m); return TRUE; }
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_sec += ms / 1000; dl.tv_nsec += (long)(ms % 1000) * 1000000;
    if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
    if (pthread_cond_timedwait(condvar(cv), m, &dl) == ETIMEDOUT) { nt_set_last_error(1460); return FALSE; }
    return TRUE;
}

/* ---- waitable objects: events, mutexes, semaphores, threads -------- */

static DWORD wait_one(struct hobj *h, DWORD ms)
{
    if (h->type == H_FILE) return 0;
    struct timespec dl;
    if (ms != INFINITE) {
        clock_gettime(CLOCK_REALTIME, &dl);
        dl.tv_sec += ms / 1000; dl.tv_nsec += (long)(ms % 1000) * 1000000;
        if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
    }
    DWORD me = (DWORD)gettid();
    pthread_mutex_lock(&h->mu);
    if (h->type == H_MUTEX && h->owner_tid == me) {
        h->count++;
        pthread_mutex_unlock(&h->mu);
        return 0;
    }
    int rc = 0;
    while (!h->signaled && rc != ETIMEDOUT)
        rc = ms == INFINITE ? pthread_cond_wait(&h->cv, &h->mu) : pthread_cond_timedwait(&h->cv, &h->mu, &dl);
    DWORD ret = 0x102;                                   /* WAIT_TIMEOUT */
    if (h->signaled) {
        ret = 0;                                         /* WAIT_OBJECT_0 */
        if (h->type == H_EVENT && !h->manual_reset) {
            h->signaled = 0;
        } else if (h->type == H_MUTEX) {
            h->owner_tid = me;
            h->count = 1;
            h->signaled = 0;
        } else if (h->type == H_SEMAPHORE) {
            h->count--;
            h->signaled = h->count > 0;
        }
    }
    pthread_mutex_unlock(&h->mu);
    return ret;
}

static WINAPI DWORD k32_WaitForSingleObject(HANDLE h, DWORD ms)
{
    struct hobj *o = h_get(h);
    if (!o) { nt_set_last_error(6); return 0xFFFFFFFFu; }
    return wait_one(o, ms);
}

static WINAPI DWORD k32_WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL alertable) { return k32_WaitForSingleObject(h, ms); }

static WINAPI DWORD k32_WaitForMultipleObjects(DWORD n, const HANDLE *hs, BOOL all, DWORD ms)
{
    for (DWORD i = 0; i < n; i++) if (!h_get(hs[i])) { nt_set_last_error(6); return 0xFFFFFFFFu; }
    if (all) {
        for (DWORD i = 0; i < n; i++)
            if (wait_one(h_get(hs[i]), ms) != 0) return 0x102;
        return 0;
    }
    uint64_t deadline = mono_ns() + (uint64_t)ms * 1000000ull;
    for (;;) {
        for (DWORD i = 0; i < n; i++)
            if (wait_one(h_get(hs[i]), 0) == 0) return i;
        if (ms != INFINITE && mono_ns() >= deadline) return 0x102;
        struct timespec ts = { 0, 500000 };
        nanosleep(&ts, NULL);
    }
}

static WINAPI HANDLE k32_CreateEventA(void *sa, BOOL manual, BOOL initial, const char *name)
{
    HANDLE h = h_alloc(H_EVENT);
    if (!h) { nt_set_last_error(8); return NULL; }
    struct hobj *o = h_get(h);
    o->manual_reset = manual;
    o->signaled = initial;
    return h;
}
static WINAPI HANDLE k32_CreateEventW(void *sa, BOOL manual, BOOL initial, const WCHAR *name)
{
    return k32_CreateEventA(sa, manual, initial, NULL);
}
static WINAPI BOOL k32_SetEvent(HANDLE h)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_EVENT) { nt_set_last_error(6); return FALSE; }
    pthread_mutex_lock(&o->mu);
    o->signaled = 1;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
    return TRUE;
}
static WINAPI BOOL k32_ResetEvent(HANDLE h)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_EVENT) { nt_set_last_error(6); return FALSE; }
    pthread_mutex_lock(&o->mu);
    o->signaled = 0;
    pthread_mutex_unlock(&o->mu);
    return TRUE;
}

static WINAPI HANDLE k32_CreateMutexA(void *sa, BOOL initial_owner, const char *name)
{
    HANDLE h = h_alloc(H_MUTEX);
    if (!h) { nt_set_last_error(8); return NULL; }
    struct hobj *o = h_get(h);
    o->owner_tid = initial_owner ? (DWORD)gettid() : 0;
    o->count = initial_owner ? 1 : 0;
    o->signaled = !initial_owner;
    return h;
}
static WINAPI HANDLE k32_CreateMutexW(void *sa, BOOL initial_owner, const WCHAR *name)
{
    return k32_CreateMutexA(sa, initial_owner, NULL);
}
static WINAPI BOOL k32_ReleaseMutex(HANDLE h)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_MUTEX) { nt_set_last_error(6); return FALSE; }
    DWORD me = (DWORD)gettid();
    pthread_mutex_lock(&o->mu);
    if (o->owner_tid != me) {
        pthread_mutex_unlock(&o->mu);
        nt_set_last_error(288); /* ERROR_NOT_OWNER */
        return FALSE;
    }
    o->count--;
    if (o->count == 0) {
        o->owner_tid = 0;
        o->signaled = 1;
        pthread_cond_signal(&o->cv);
    }
    pthread_mutex_unlock(&o->mu);
    return TRUE;
}

static WINAPI HANDLE k32_CreateSemaphoreA(void *sa, int32_t initial, int32_t max_count, const char *name)
{
    if (max_count <= 0 || initial < 0 || initial > max_count) {
        nt_set_last_error(87);
        return NULL;
    }
    HANDLE h = h_alloc(H_SEMAPHORE);
    if (!h) { nt_set_last_error(8); return NULL; }
    struct hobj *o = h_get(h);
    o->count = initial;
    o->max_count = max_count;
    o->signaled = initial > 0;
    return h;
}
static WINAPI HANDLE k32_CreateSemaphoreW(void *sa, int32_t initial, int32_t max_count, const WCHAR *name)
{
    return k32_CreateSemaphoreA(sa, initial, max_count, NULL);
}
static WINAPI BOOL k32_ReleaseSemaphore(HANDLE h, int32_t release_count, int32_t *prev_count)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_SEMAPHORE) { nt_set_last_error(6); return FALSE; }
    if (release_count <= 0) { nt_set_last_error(87); return FALSE; }
    pthread_mutex_lock(&o->mu);
    if (prev_count) *prev_count = o->count;
    if ((int64_t)o->count + release_count > o->max_count) {
        pthread_mutex_unlock(&o->mu);
        nt_set_last_error(298); /* ERROR_TOO_MANY_POSTS */
        return FALSE;
    }
    o->count += release_count;
    o->signaled = o->count > 0;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
    return TRUE;
}

/* ===================================================================== */
/* Threads                                                               */
/* ===================================================================== */

typedef DWORD (WINAPI *thread_proc)(void *);
struct thread_start { thread_proc fn; void *param; struct hobj *h; };
static __thread struct hobj *cur_thread;

static void thread_finish(DWORD code)
{
    struct hobj *h = cur_thread;
    if (!h) return;
    pthread_mutex_lock(&h->mu);
    h->exit_code = code;
    h->signaled = 1;
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->mu);
}

static void *thread_main(void *arg)
{
    struct thread_start ts = *(struct thread_start *)arg;
    free(arg);

    void *teb = nt_create_teb();
    pthread_attr_t a;
    void *stk; size_t stksz;
    if (pthread_getattr_np(pthread_self(), &a) == 0) {
        pthread_attr_getstack(&a, &stk, &stksz);
        nt_set_teb_stack(teb, (uint8_t *)stk + stksz, stk);
        pthread_attr_destroy(&a);
    }
    nt_set_gs(teb);
    cur_thread = ts.h;

    pthread_mutex_lock(&ts.h->mu);
    ts.h->tid = (DWORD)gettid();
    ts.h->ready = 1;
    pthread_cond_broadcast(&ts.h->cv);
    while (ts.h->suspended) pthread_cond_wait(&ts.h->cv, &ts.h->mu);
    pthread_mutex_unlock(&ts.h->mu);

    nt_tls_attach(teb, 2 /* DLL_THREAD_ATTACH */);
    thread_finish(ts.fn(ts.param));
    return NULL;
}

HANDLE nt_create_thread(size_t stack, thread_proc fn, void *param, DWORD flags, DWORD *tid)
{
    HANDLE h = h_alloc(H_THREAD);
    if (!h) { nt_set_last_error(8); return NULL; }
    struct hobj *o = h_get(h);
    o->suspended = (flags & 4) != 0;     /* CREATE_SUSPENDED */
    o->exit_code = 259;                  /* STILL_ACTIVE */

    struct thread_start *ts = malloc(sizeof *ts);
    if (!ts) { o->type = H_FREE; nt_set_last_error(8); return NULL; }
    ts->fn = fn; ts->param = param; ts->h = o;

    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, stack > (2u << 20) ? stack : (2u << 20));
    pthread_t th;
    int rc = pthread_create(&th, &a, thread_main, ts);
    pthread_attr_destroy(&a);
    if (rc) { free(ts); o->type = H_FREE; nt_set_last_error(8); return NULL; }

    pthread_mutex_lock(&o->mu);
    while (!o->ready) pthread_cond_wait(&o->cv, &o->mu);
    DWORD actual_tid = o->tid;
    pthread_mutex_unlock(&o->mu);
    if (tid) *tid = actual_tid;
    return h;
}

static WINAPI HANDLE k32_CreateThread(void *sa, size_t stack, thread_proc fn, void *param,
                                      DWORD flags, DWORD *tid)
{
    return nt_create_thread(stack, fn, param, flags, tid);
}

static WINAPI DWORD k32_ResumeThread(HANDLE h)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_THREAD) return 0xFFFFFFFFu;
    pthread_mutex_lock(&o->mu);
    DWORD prev = o->suspended;
    o->suspended = 0;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
    return prev;
}

void nt_exit_thread(DWORD code)
{
    thread_finish(code);
    pthread_exit(NULL);
}

static WINAPI void k32_ExitThread(DWORD code)
{
    nt_exit_thread(code);
}

static WINAPI BOOL k32_GetExitCodeThread(HANDLE h, DWORD *code)
{
    struct hobj *o = h_get(h);
    if (!o || o->type != H_THREAD) { nt_set_last_error(6); return FALSE; }
    pthread_mutex_lock(&o->mu);
    *code = o->signaled ? o->exit_code : 259;
    pthread_mutex_unlock(&o->mu);
    return TRUE;
}

/* Thread-local storage slots live in the TEB (TlsSlots at +0x1480). */
static uint64_t tls_bitmap;
static void **tls_slots(void) { return (void **)((uint8_t *)nt_current_teb() + 0x1480); }

static WINAPI DWORD k32_TlsAlloc(void)
{
    pthread_mutex_lock(&lazy_lock);
    for (int i = 0; i < 64; i++) {
        if (!(tls_bitmap & (1ull << i))) {
            tls_bitmap |= 1ull << i;
            pthread_mutex_unlock(&lazy_lock);
            tls_slots()[i] = NULL;
            return (DWORD)i;
        }
    }
    pthread_mutex_unlock(&lazy_lock);
    return 0xFFFFFFFFu;                          /* TLS_OUT_OF_INDEXES */
}
static WINAPI BOOL k32_TlsFree(DWORD i)
{
    if (i >= 64) return FALSE;
    pthread_mutex_lock(&lazy_lock);
    tls_bitmap &= ~(1ull << i);
    pthread_mutex_unlock(&lazy_lock);
    return TRUE;
}
static WINAPI void *k32_TlsGetValue(DWORD i)
{
    if (i >= 64) { nt_set_last_error(87); return NULL; }
    nt_set_last_error(0);
    return tls_slots()[i];
}
static WINAPI BOOL k32_TlsSetValue(DWORD i, void *v)
{
    if (i >= 64) { nt_set_last_error(87); return FALSE; }
    tls_slots()[i] = v;
    return TRUE;
}

/* ===================================================================== */
/* Strings / code pages (everything is treated as UTF-8)                 */
/* ===================================================================== */

static WINAPI int k32_MultiByteToWideChar(DWORD cp, DWORD flags, const char *src, int srclen,
                                          WCHAR *dst, int dstlen)
{
    size_t len = srclen < 0 ? strlen(src) + 1 : (size_t)srclen;
    size_t need = nt_utf8_to_utf16_buf(src, len, NULL, 0);
    if (!dstlen) return (int)need;
    if ((size_t)dstlen < need) { nt_set_last_error(122); return 0; }   /* INSUFFICIENT_BUFFER */
    return (int)nt_utf8_to_utf16_buf(src, len, dst, dstlen);
}

static WINAPI int k32_WideCharToMultiByte(DWORD cp, DWORD flags, const WCHAR *src, int srclen,
                                          char *dst, int dstlen, const char *defchar, BOOL *used)
{
    size_t len = srclen < 0 ? nt_wcslen(src) + 1 : (size_t)srclen;
    size_t need = nt_utf16_to_utf8_buf(src, len, NULL, 0);
    if (used) *used = FALSE;
    if (!dstlen) return (int)need;
    if ((size_t)dstlen < need) { nt_set_last_error(122); return 0; }
    return (int)nt_utf16_to_utf8_buf(src, len, dst, dstlen);
}

static WINAPI DWORD k32_GetACP(void)   { return 65001; }
static WINAPI DWORD k32_GetOEMCP(void) { return 65001; }
static WINAPI BOOL  k32_IsValidCodePage(DWORD cp) { return TRUE; }
static WINAPI BOOL  k32_IsDBCSLeadByteEx(DWORD cp, uint8_t ch) { (void)cp; (void)ch; return FALSE; }
static WINAPI int   k32_lstrlenA(const char *s) { return s ? (int)strlen(s) : 0; }
static WINAPI int   k32_lstrlenW(const WCHAR *s) { return (int)nt_wcslen(s); }
static WINAPI int   k32_lstrcmpA(const char *a, const char *b) { return strcmp(a, b); }
static WINAPI int   k32_lstrcmpiA(const char *a, const char *b) { return strcasecmp(a, b); }
static WINAPI char *k32_lstrcpyA(char *d, const char *s) { return strcpy(d, s); }

/* x64 SEH registration: we accept tables but don't unwind yet. */
static WINAPI BOOL k32_RtlAddFunctionTable(void *t, DWORD n, uint64_t base) { return TRUE; }
static WINAPI BOOL k32_RtlDeleteFunctionTable(void *t) { return TRUE; }
static WINAPI int  k32___C_specific_handler(void *a, void *b, void *c, void *d) { return 1; /* ExceptionContinueSearch */ }

/* ===================================================================== */

#define E(name) { #name, (void *)k32_##name }
const struct nt_export kernel32_exports[] = {
    E(GetStdHandle), E(WriteFile), E(ReadFile), E(WriteConsoleA), E(WriteConsoleW),
    E(CreateFileA), E(CreateFileW), E(CloseHandle), E(GetFileSize), E(GetFileSizeEx),
    E(SetFilePointer), E(SetFilePointerEx), E(FlushFileBuffers), E(GetFileType), E(SetEndOfFile),
    E(GetTempPathA), E(GetTempPathW),
    E(DeleteFileA), E(DeleteFileW), E(CreateDirectoryA), E(CreateDirectoryW),
    E(RemoveDirectoryA), E(RemoveDirectoryW), E(GetFileAttributesA), E(GetFileAttributesW),
    E(MoveFileA), E(MoveFileW), E(GetCurrentDirectoryA), E(GetCurrentDirectoryW),
    E(SetCurrentDirectoryA), E(SetCurrentDirectoryW),
    E(GetEnvironmentStringsA), E(GetEnvironmentStringsW),
    E(FreeEnvironmentStringsA), E(FreeEnvironmentStringsW),
    E(GetConsoleMode), E(SetConsoleMode), E(SetConsoleTitleA), E(SetConsoleCtrlHandler),
    E(SetConsoleTextAttribute), E(GetConsoleCP), E(SetConsoleOutputCP), E(SetConsoleCP),
    { "GetConsoleOutputCP", (void *)k32_GetConsoleCP },
    E(ExitProcess), E(TerminateProcess), E(GetCommandLineA), E(GetCommandLineW),
    E(GetModuleHandleA), E(GetModuleHandleW), E(GetModuleHandleExA), E(GetModuleHandleExW),
    E(LoadLibraryA), E(LoadLibraryW), E(LoadLibraryExA), E(LoadLibraryExW), E(FreeLibrary),
    E(GetProcAddress), E(GetModuleFileNameA), E(GetModuleFileNameW),
    E(GetEnvironmentVariableA), E(GetEnvironmentVariableW), E(SetEnvironmentVariableA),
    E(GetCurrentProcessId), E(GetCurrentThreadId), E(GetCurrentProcess), E(GetCurrentThread),
    E(GetLastError), E(SetLastError), E(IsDebuggerPresent),
    E(OutputDebugStringA), E(OutputDebugStringW),
    E(SetUnhandledExceptionFilter), E(UnhandledExceptionFilter), E(IsProcessorFeaturePresent),
    E(EncodePointer), E(DecodePointer), E(InitializeSListHead),
    E(AddVectoredExceptionHandler), E(RemoveVectoredExceptionHandler), E(RaiseException),
    E(RtlCaptureContext), E(RtlLookupFunctionEntry), E(RtlVirtualUnwind),
    E(GetComputerNameA),
    E(Beep), E(GetVersion), E(GetVersionExA), E(GetVersionExW), E(GetSystemInfo),
    { "GetNativeSystemInfo", (void *)k32_GetSystemInfo },
    E(GetStartupInfoA), E(GetStartupInfoW),
    E(GetTickCount), E(GetTickCount64), E(QueryPerformanceCounter), E(QueryPerformanceFrequency),
    E(GetSystemTimeAsFileTime), { "GetSystemTimePreciseAsFileTime", (void *)k32_GetSystemTimeAsFileTime },
    E(GetLocalTime), E(GetSystemTime), E(Sleep), E(SleepEx), E(SwitchToThread),
    E(VirtualAlloc), E(VirtualFree), E(VirtualProtect), E(VirtualQuery),
    E(GetProcessHeap), E(HeapCreate), E(HeapDestroy), E(HeapAlloc), E(HeapFree),
    E(HeapReAlloc), E(HeapSize), E(LocalAlloc), E(LocalFree), E(GlobalAlloc), E(GlobalFree),
    E(InitializeCriticalSection), E(InitializeCriticalSectionAndSpinCount),
    E(InitializeCriticalSectionEx), E(EnterCriticalSection), E(LeaveCriticalSection),
    E(TryEnterCriticalSection), E(DeleteCriticalSection),
    E(InitializeSRWLock), E(AcquireSRWLockExclusive), E(AcquireSRWLockShared),
    E(ReleaseSRWLockExclusive), E(ReleaseSRWLockShared), E(TryAcquireSRWLockExclusive),
    E(TryAcquireSRWLockShared), E(InitializeConditionVariable), E(WakeConditionVariable),
    E(WakeAllConditionVariable), E(SleepConditionVariableCS),
    E(WaitForSingleObject), E(WaitForSingleObjectEx), E(WaitForMultipleObjects),
    E(CreateEventA), E(CreateEventW), E(SetEvent), E(ResetEvent),
    E(CreateMutexA), E(CreateMutexW), E(ReleaseMutex),
    E(CreateSemaphoreA), E(CreateSemaphoreW), E(ReleaseSemaphore),
    E(CreateThread), E(ResumeThread), E(ExitThread), E(GetExitCodeThread),
    E(TlsAlloc), E(TlsFree), E(TlsGetValue), E(TlsSetValue),
    E(MultiByteToWideChar), E(WideCharToMultiByte), E(GetACP), E(GetOEMCP), E(IsValidCodePage),
    E(IsDBCSLeadByteEx),
    E(lstrlenA), E(lstrlenW), E(lstrcmpA), E(lstrcmpiA), E(lstrcpyA),
    E(RtlAddFunctionTable), E(RtlDeleteFunctionTable), E(__C_specific_handler),
    { NULL, NULL }
};
