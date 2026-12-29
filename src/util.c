/*
 * Helpers: UTF-16 <-> UTF-8, Windows paths, error codes.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

size_t nt_wcslen(const WCHAR *w)
{
    size_t n = 0;
    if (w) while (w[n]) n++;
    return n;
}

size_t nt_utf8_to_utf16_buf(const char *s, size_t len, WCHAR *out, size_t cap)
{
    const unsigned char *u = (const unsigned char *)s;
    size_t i = 0, o = 0;
    while (i < len) {
        uint32_t cp; int n;
        unsigned c = u[i];
        if (c < 0x80)                              { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < len) { cp = ((c & 0x1F) << 6) | (u[i+1] & 0x3F); n = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < len) { cp = ((c & 0x0F) << 12) | ((u[i+1] & 0x3F) << 6) | (u[i+2] & 0x3F); n = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < len) { cp = ((c & 0x07) << 18) | ((u[i+1] & 0x3F) << 12) | ((u[i+2] & 0x3F) << 6) | (u[i+3] & 0x3F); n = 4; }
        else                                       { cp = 0xFFFD; n = 1; }
        i += n;
        if (cp >= 0x10000) {
            if (out && o + 1 < cap) {
                out[o]     = (WCHAR)(0xD800 + ((cp - 0x10000) >> 10));
                out[o + 1] = (WCHAR)(0xDC00 + ((cp - 0x10000) & 0x3FF));
            }
            o += 2;
        } else {
            if (out && o < cap) out[o] = (WCHAR)cp;
            o++;
        }
    }
    return o;
}

size_t nt_utf16_to_utf8_buf(const WCHAR *w, size_t len, char *out, size_t cap)
{
    size_t i = 0, o = 0;
    while (i < len) {
        uint32_t cp = w[i++];
        if (cp >= 0xD800 && cp < 0xDC00 && i < len && w[i] >= 0xDC00 && w[i] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (w[i++] - 0xDC00);
        char t[4]; int n;
        if (cp < 0x80)         { t[0] = (char)cp; n = 1; }
        else if (cp < 0x800)   { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
        else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[2] = (char)(0x80 | (cp & 0x3F)); n = 3; }
        else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); t[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[3] = (char)(0x80 | (cp & 0x3F)); n = 4; }
        if (out && o + n <= cap) memcpy(out + o, t, n);
        o += n;
    }
    return o;
}

char *nt_utf16_to_utf8(const WCHAR *w)
{
    if (!w) return NULL;
    size_t l = nt_wcslen(w), n = nt_utf16_to_utf8_buf(w, l, NULL, 0);
    char *r = malloc(n + 1);
    nt_utf16_to_utf8_buf(w, l, r, n);
    r[n] = 0;
    return r;
}

WCHAR *nt_utf8_to_utf16(const char *s)
{
    if (!s) return NULL;
    size_t l = strlen(s), n = nt_utf8_to_utf16_buf(s, l, NULL, 0);
    WCHAR *r = malloc((n + 1) * sizeof(WCHAR));
    nt_utf8_to_utf16_buf(s, l, r, n);
    r[n] = 0;
    return r;
}

/* "C:\Users\me\file.txt" -> "/Users/me/file.txt", "dir\file" -> "dir/file" */
char *nt_unix_path(const char *p)
{
    if (!p) return NULL;
    if (isalpha((unsigned char)p[0]) && p[1] == ':') p += 2;
    char *r = strdup(p);
    for (char *c = r; *c; c++) if (*c == '\\') *c = '/';
    return r;
}

DWORD nt_errno_to_win(int e)
{
    switch (e) {
    case 0:       return 0;
    case ENOENT:  return 2;    /* ERROR_FILE_NOT_FOUND */
    case ENOTDIR: return 3;    /* ERROR_PATH_NOT_FOUND */
    case EMFILE:  return 4;    /* ERROR_TOO_MANY_OPEN_FILES */
    case EACCES:
    case EPERM:   return 5;    /* ERROR_ACCESS_DENIED */
    case EBADF:   return 6;    /* ERROR_INVALID_HANDLE */
    case ENOMEM:  return 8;    /* ERROR_NOT_ENOUGH_MEMORY */
    case EEXIST:  return 80;   /* ERROR_FILE_EXISTS */
    case EINVAL:  return 87;   /* ERROR_INVALID_PARAMETER */
    case ENOSPC:  return 112;  /* ERROR_DISK_FULL */
    case ENOTEMPTY: return 145;/* ERROR_DIR_NOT_EMPTY */
    default:      return 31;   /* ERROR_GEN_FAILURE */
    }
}
