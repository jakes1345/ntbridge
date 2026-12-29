/*
 * advapi32.dll - clean-room user identity, cryptographic randomness, and
 * minimal registry fallback stubs.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <fcntl.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

static const char *current_username(void)
{
    const char *u = getenv("USER");
    if (u && *u) return u;
    struct passwd *pw = getpwuid(geteuid());
    if (pw && pw->pw_name && *pw->pw_name) return pw->pw_name;
    return "user";
}

static WINAPI BOOL adv_GetUserNameA(char *buf, DWORD *size)
{
    if (!size) { nt_set_last_error(87); return 0; }
    const char *u = current_username();
    DWORD need = (DWORD)strlen(u) + 1;
    if (!buf || *size < need) {
        *size = need;
        nt_set_last_error(122); /* ERROR_INSUFFICIENT_BUFFER */
        return 0;
    }
    memcpy(buf, u, need);
    *size = need;
    return 1;
}

static WINAPI BOOL adv_GetUserNameW(WCHAR *buf, DWORD *size)
{
    if (!size) { nt_set_last_error(87); return 0; }
    const char *u = current_username();
    size_t n = nt_utf8_to_utf16_buf(u, strlen(u), NULL, 0);
    DWORD need = (DWORD)n + 1;
    if (!buf || *size < need) {
        *size = need;
        nt_set_last_error(122);
        return 0;
    }
    nt_utf8_to_utf16_buf(u, strlen(u), buf, n);
    buf[n] = 0;
    *size = need;
    return 1;
}

/* RtlGenRandom */
static WINAPI uint8_t adv_SystemFunction036(void *buf, uint32_t len)
{
    uint8_t *p = buf;
    size_t done = 0;
    while (done < len) {
        ssize_t r = getrandom(p + done, len - done, 0);
        if (r < 0) {
            int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            if (fd < 0) return 0;
            while (done < len) {
                ssize_t n = read(fd, p + done, len - done);
                if (n <= 0) { close(fd); return 0; }
                done += (size_t)n;
            }
            close(fd);
            return 1;
        }
        done += (size_t)r;
    }
    return 1;
}

/* Registry stubs: report key/value not found so applications use defaults. */
static WINAPI int32_t adv_RegOpenKeyExA(void *key, const char *sub, DWORD opt, DWORD sam, void **out)
{
    if (out) *out = NULL;
    return 2; /* ERROR_FILE_NOT_FOUND */
}
static WINAPI int32_t adv_RegOpenKeyExW(void *key, const WCHAR *sub, DWORD opt, DWORD sam, void **out)
{
    if (out) *out = NULL;
    return 2;
}
static WINAPI int32_t adv_RegQueryValueExA(void *key, const char *name, DWORD *res, DWORD *type, void *data, DWORD *cb)
{
    return 2;
}
static WINAPI int32_t adv_RegQueryValueExW(void *key, const WCHAR *name, DWORD *res, DWORD *type, void *data, DWORD *cb)
{
    return 2;
}
static WINAPI int32_t adv_RegCloseKey(void *key)
{
    return 0; /* ERROR_SUCCESS */
}

#define E(name) { #name, (void *)adv_##name }
const struct nt_export advapi32_exports[] = {
    E(GetUserNameA), E(GetUserNameW),
    E(SystemFunction036),
    E(RegOpenKeyExA), E(RegOpenKeyExW),
    E(RegQueryValueExA), E(RegQueryValueExW),
    E(RegCloseKey),
    { NULL, NULL }
};
