/*
 * NTBridge Kernel Switcher - portable handoff.ini / last_run.ini parser.
 * Pure C11 with zero Windows-only headers so it builds identically on Linux
 * (for unit tests) and Windows x64 via MinGW (for ntbridge-win-runner.exe).
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define NT_HANDOFF_VERSION 1

struct nt_handoff {
    int     version;
    char    id[128];
    char    name[256];
    char    launcher[32];
    char    target[1024];
    char    args[1024];
    char    workdir[512];
    char    watch_process[512];
    char    nonce[64];
    int     launch_timeout_sec;
    int     countdown_sec;
    int     return_to_linux;
    int64_t created_at;
    int64_t expires_at;
};

void nt_handoff_init(struct nt_handoff *h);
int  nt_handoff_parse_str(const char *text, struct nt_handoff *out, char *err, size_t errcap);
int  nt_handoff_parse_file(const char *path, struct nt_handoff *out, char *err, size_t errcap);
int  nt_handoff_is_expired(const struct nt_handoff *h, int64_t now_epoch);
int  nt_handoff_match_process(const char *watch_csv, const char *proc_name);
int  nt_handoff_write_last_run(const char *path, const char *status, const char *game_id,
                               const char *name, int64_t duration_sec, int exit_code,
                               int64_t finished_at, const char *message);
