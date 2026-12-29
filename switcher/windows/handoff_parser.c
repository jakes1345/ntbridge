/*
 * NTBridge Kernel Switcher - portable handoff.ini / last_run.ini parser.
 *
 * SPDX-License-Identifier: MIT
 */
#include "handoff_parser.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t errcap, const char *msg)
{
    if (!err || errcap == 0) return;
    size_t n = strlen(msg);
    if (n >= errcap) n = errcap - 1;
    memcpy(err, msg, n);
    err[n] = '\0';
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (cap == 0) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static char *trim_inplace(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int parse_int_clamped(const char *val, int fallback, int min_v, int max_v)
{
    if (!val || !*val) return fallback;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0') return fallback;
    if (v < min_v) return min_v;
    if (v > max_v) return max_v;
    return (int)v;
}

static int64_t parse_i64(const char *val, int64_t fallback)
{
    if (!val || !*val) return fallback;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0') return fallback;
    return (int64_t)v;
}

static int parse_bool(const char *val, int fallback)
{
    if (!val || !*val) return fallback;
    if (!strcmp(val, "1") || ci_eq(val, "true") || ci_eq(val, "yes") || ci_eq(val, "on")) return 1;
    if (!strcmp(val, "0") || ci_eq(val, "false") || ci_eq(val, "no") || ci_eq(val, "off")) return 0;
    return fallback;
}

void nt_handoff_init(struct nt_handoff *h)
{
    memset(h, 0, sizeof *h);
    h->launch_timeout_sec = 120;
    h->countdown_sec = 5;
    h->return_to_linux = 1;
}

int nt_handoff_parse_str(const char *text, struct nt_handoff *out, char *err, size_t errcap)
{
    if (!text || !out) {
        set_err(err, errcap, "null input");
        return -1;
    }
    nt_handoff_init(out);

    char *copy = (char *)malloc(strlen(text) + 1);
    if (!copy) {
        set_err(err, errcap, "out of memory");
        return -1;
    }
    strcpy(copy, text);

    char *p = copy;
    /* Strip UTF-8 BOM if present */
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        p += 3;
    }

    while (*p) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if (*p) {
            if (*p == '\r' && p[1] == '\n') { *p = '\0'; p += 2; }
            else { *p = '\0'; p++; }
        }
        line = trim_inplace(line);
        if (*line == '\0' || *line == '#' || *line == ';') continue;
        if (*line == '[') continue; /* tolerate optional [section] header */

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim_inplace(line);
        char *val = trim_inplace(eq + 1);

        if (ci_eq(key, "version")) {
            out->version = (int)parse_i64(val, 0);
        } else if (ci_eq(key, "id")) {
            copy_str(out->id, sizeof out->id, val);
        } else if (ci_eq(key, "name")) {
            copy_str(out->name, sizeof out->name, val);
        } else if (ci_eq(key, "launcher")) {
            copy_str(out->launcher, sizeof out->launcher, val);
        } else if (ci_eq(key, "target")) {
            copy_str(out->target, sizeof out->target, val);
        } else if (ci_eq(key, "args")) {
            copy_str(out->args, sizeof out->args, val);
        } else if (ci_eq(key, "workdir")) {
            copy_str(out->workdir, sizeof out->workdir, val);
        } else if (ci_eq(key, "watch_process")) {
            copy_str(out->watch_process, sizeof out->watch_process, val);
        } else if (ci_eq(key, "nonce")) {
            copy_str(out->nonce, sizeof out->nonce, val);
        } else if (ci_eq(key, "launch_timeout_sec")) {
            out->launch_timeout_sec = parse_int_clamped(val, 120, 5, 3600);
        } else if (ci_eq(key, "countdown_sec")) {
            out->countdown_sec = parse_int_clamped(val, 5, 0, 60);
        } else if (ci_eq(key, "return_to_linux")) {
            out->return_to_linux = parse_bool(val, 1);
        } else if (ci_eq(key, "created_at")) {
            out->created_at = parse_i64(val, 0);
        } else if (ci_eq(key, "expires_at")) {
            out->expires_at = parse_i64(val, 0);
        }
    }

    free(copy);

    if (out->version != NT_HANDOFF_VERSION) {
        set_err(err, errcap, "unsupported or missing version (expected 1)");
        return -1;
    }
    if (!out->id[0]) {
        set_err(err, errcap, "missing required field: id");
        return -1;
    }
    if (!out->launcher[0]) {
        set_err(err, errcap, "missing required field: launcher");
        return -1;
    }
    if (!ci_eq(out->launcher, "desktop") && !out->target[0]) {
        set_err(err, errcap, "missing required field: target");
        return -1;
    }
    if (!out->name[0]) {
        copy_str(out->name, sizeof out->name, out->id);
    }
    return 0;
}

int nt_handoff_parse_file(const char *path, struct nt_handoff *out, char *err, size_t errcap)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_err(err, errcap, "cannot open handoff file");
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err, errcap, "cannot seek handoff file");
        return -1;
    }
    int32_t fsz = (int32_t)ftell(fp);
    if (fsz < 0 || fsz > 65536) {
        fclose(fp);
        set_err(err, errcap, "handoff file size invalid or too large");
        return -1;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        set_err(err, errcap, "cannot rewind handoff file");
        return -1;
    }
    char *buf = (char *)malloc((size_t)fsz + 1);
    if (!buf) {
        fclose(fp);
        set_err(err, errcap, "out of memory");
        return -1;
    }
    size_t got = fsz > 0 ? fread(buf, 1, (size_t)fsz, fp) : 0;
    fclose(fp);
    buf[got] = '\0';

    int rc = nt_handoff_parse_str(buf, out, err, errcap);
    free(buf);
    return rc;
}

int nt_handoff_is_expired(const struct nt_handoff *h, int64_t now_epoch)
{
    if (!h) return 1;
    if (h->expires_at <= 0) return 0;
    return now_epoch > h->expires_at ? 1 : 0;
}

int nt_handoff_match_process(const char *watch_csv, const char *proc_name)
{
    if (!watch_csv || !*watch_csv || !proc_name || !*proc_name) return 0;

    const char *p = watch_csv;
    char token[256];
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;
        size_t len = 0;
        while (*p && *p != ',' && len + 1 < sizeof token) {
            token[len++] = *p++;
        }
        while (*p && *p != ',') p++;
        while (len > 0 && isspace((unsigned char)token[len - 1])) len--;
        token[len] = '\0';
        if (len > 0 && ci_eq(token, proc_name)) return 1;
    }
    return 0;
}

static void write_sanitized(FILE *fp, const char *s)
{
    if (!s) return;
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n') fputc(' ', fp);
        else fputc(*s, fp);
    }
}

int nt_handoff_write_last_run(const char *path, const char *status, const char *game_id,
                              const char *name, int64_t duration_sec, int exit_code,
                              int64_t finished_at, const char *message)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;

    fputs("[last_run]\n", fp);
    fprintf(fp, "version=%d\n", NT_HANDOFF_VERSION);
    fputs("status=", fp);   write_sanitized(fp, status ? status : "unknown"); fputc('\n', fp);
    fputs("id=", fp);       write_sanitized(fp, game_id ? game_id : "");      fputc('\n', fp);
    fputs("name=", fp);     write_sanitized(fp, name ? name : "");            fputc('\n', fp);
    fprintf(fp, "duration_sec=%lld\n", (long long)duration_sec);
    fprintf(fp, "exit_code=%d\n", exit_code);
    fprintf(fp, "finished_at=%lld\n", (long long)finished_at);
    fputs("message=", fp);  write_sanitized(fp, message ? message : "");      fputc('\n', fp);

    int err = ferror(fp);
    if (fclose(fp) != 0 || err) return -1;
    return 0;
}
