/*
 * NTBridge Console-Mode Windows Runner (ntbridge-win-runner.exe).
 *
 * Replaces explorer.exe as the Windows Shell when installed with
 * install-runner.ps1. Reads <ESP>\NTBridge\handoff.ini written by ntswitch
 * on Linux, consumes it immediately (preventing boot loops), launches the
 * requested game directly in bare-metal Windows, watches the real game
 * process until exit, records last_run.ini, and reboots straight back into
 * Linux via one-shot UEFI BootNext semantics.
 *
 * Escape hatches:
 *   - Hold Left Shift or F8 during startup -> normal explorer.exe desktop
 *   - Missing, invalid, or expired handoff.ini -> normal explorer.exe desktop
 *   - Press [D] while waiting or during return countdown -> explorer.exe
 *
 * Modes:
 *   --self-test                  Run parser unit checks (works under ntrun!)
 *   --dry-run --handoff-dir DIR  Parse/consume handoff.ini & write last_run.ini
 *   --handoff-dir DIR            Override ESP auto-mount directory
 *
 * SPDX-License-Identifier: MIT
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "handoff_parser.h"

static int64_t unix_now(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    const uint64_t epoch_diff = 116444736000000000ULL;
    if (ticks < epoch_diff) return 0;
    return (int64_t)((ticks - epoch_diff) / 10000000ULL);
}

static void join_path(char *out, size_t cap, const char *dir, const char *file)
{
    size_t dlen = strlen(dir);
    int has_sep = (dlen > 0 && (dir[dlen - 1] == '\\' || dir[dlen - 1] == '/'));
    snprintf(out, cap, "%s%s%s", dir, has_sep ? "" : "\\", file);
}

static int file_exists(const char *path)
{
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

/* Uses standard CRT remove/rename so --dry-run works identically on Windows and ntrun. */
static int consume_handoff(const char *handoff_path, const char *active_path)
{
    remove(active_path);
    if (rename(handoff_path, active_path) == 0) {
        remove(active_path);
        return 0;
    }
    if (remove(handoff_path) == 0) {
        return 0;
    }
    return -1;
}

static int run_self_test(void)
{
    const char *sample =
        "[handoff]\r\n"
        "version = 1\r\n"
        "id = apex-legends\r\n"
        "name = Apex Legends\r\n"
        "launcher = steam\r\n"
        "target = steam://rungameid/1172470\r\n"
        "watch_process = r5apex_dx12.exe, r5apex.exe\r\n"
        "launch_timeout_sec = 90\r\n"
        "countdown_sec = 3\r\n"
        "return_to_linux = 1\r\n"
        "created_at = 1000\r\n"
        "expires_at = 1300\r\n";

    struct nt_handoff h;
    char err[128] = {0};
    if (nt_handoff_parse_str(sample, &h, err, sizeof err) != 0) {
        fprintf(stderr, "SELF-TEST FAIL: parse error: %s\n", err);
        return 1;
    }
    if (strcmp(h.id, "apex-legends") != 0 || h.countdown_sec != 3 || h.launch_timeout_sec != 90) {
        fprintf(stderr, "SELF-TEST FAIL: unexpected fields\n");
        return 2;
    }
    if (nt_handoff_is_expired(&h, 1200) != 0 || nt_handoff_is_expired(&h, 1301) != 1) {
        fprintf(stderr, "SELF-TEST FAIL: TTL check\n");
        return 3;
    }
    if (!nt_handoff_match_process(h.watch_process, "R5APEX.EXE") ||
        !nt_handoff_match_process(h.watch_process, "r5apex_dx12.exe") ||
        nt_handoff_match_process(h.watch_process, "notepad.exe")) {
        fprintf(stderr, "SELF-TEST FAIL: process match\n");
        return 4;
    }

    char tmpdir[512] = {0};
    DWORD n = GetTempPathA(sizeof tmpdir, tmpdir);
    if (n == 0 || n >= sizeof tmpdir) strcpy(tmpdir, ".");
    char outpath[600];
    join_path(outpath, sizeof outpath, tmpdir, "ntbridge_runner_selftest.ini");
    if (nt_handoff_write_last_run(outpath, "ok", h.id, h.name, 12, 0, 1250, "line1\nline2") != 0) {
        fprintf(stderr, "SELF-TEST FAIL: write_last_run\n");
        return 5;
    }
    remove(outpath);
    printf("[ntbridge-win-runner] SELF-TEST PASS\n");
    return 0;
}

static int run_dry_mode(const char *handoff_dir)
{
    char handoff_path[1024], active_path[1024], last_run_path[1024];
    join_path(handoff_path, sizeof handoff_path, handoff_dir, "handoff.ini");
    join_path(active_path, sizeof active_path, handoff_dir, "handoff.active.ini");
    join_path(last_run_path, sizeof last_run_path, handoff_dir, "last_run.ini");

    if (!file_exists(handoff_path)) {
        fprintf(stderr, "DRY-RUN FAIL: handoff.ini not found at %s\n", handoff_path);
        return 2;
    }

    struct nt_handoff h;
    char err[256] = {0};
    int64_t now = unix_now();
    if (nt_handoff_parse_file(handoff_path, &h, err, sizeof err) != 0) {
        consume_handoff(handoff_path, active_path);
        nt_handoff_write_last_run(last_run_path, "invalid", "", "", 0, 1, now, err);
        fprintf(stderr, "DRY-RUN FAIL: invalid handoff: %s\n", err);
        return 3;
    }

    consume_handoff(handoff_path, active_path);

    if (nt_handoff_is_expired(&h, now)) {
        nt_handoff_write_last_run(last_run_path, "expired", h.id, h.name, 0, 1, now, "handoff TTL expired");
        printf("[dry-run] expired handoff for %s\n", h.id);
        return 4;
    }

    const char *st = (_stricmp(h.launcher, "desktop") == 0) ? "desktop" : "ok";
    char msg[256];
    snprintf(msg, sizeof msg, "dry-run completed (%s)", h.launcher);
    if (nt_handoff_write_last_run(last_run_path, st, h.id, h.name, 0, 0, now, msg) != 0) {
        fprintf(stderr, "DRY-RUN FAIL: could not write last_run.ini\n");
        return 5;
    }

    printf("[dry-run] consumed handoff for %s (%s -> %s)\n", h.id, h.launcher, h.target);
    return 0;
}

static void launch_explorer_and_wait(void)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    char cmd[] = "explorer.exe";
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static int run_silent_cmd(char *cmdline)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)rc;
}

static char find_free_drive_letter(void)
{
    DWORD mask = GetLogicalDrives();
    for (char c = 'Z'; c >= 'M'; c--) {
        if (!(mask & (1u << (c - 'A')))) return c;
    }
    return 0;
}

static int mount_esp(char *drive_out)
{
    char d = find_free_drive_letter();
    if (!d) return -1;
    char cmd[64];
    snprintf(cmd, sizeof cmd, "mountvol %c: /S", d);
    if (run_silent_cmd(cmd) != 0) return -1;
    *drive_out = d;
    return 0;
}

static void unmount_esp(char drive)
{
    if (!drive) return;
    char cmd[64];
    snprintf(cmd, sizeof cmd, "mountvol %c: /D", drive);
    run_silent_cmd(cmd);
}

static int read_steam_exe(char *out, size_t cap)
{
    HKEY key = NULL;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD type = 0, sz = (DWORD)cap;
        LONG r = RegQueryValueExA(key, "SteamExe", NULL, &type, (LPBYTE)out, &sz);
        RegCloseKey(key);
        if (r == ERROR_SUCCESS && out[0]) {
            for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
            if (file_exists(out)) return 0;
        }
    }
    const char *fallback = "C:\\Program Files (x86)\\Steam\\steam.exe";
    if (file_exists(fallback)) {
        snprintf(out, cap, "%s", fallback);
        return 0;
    }
    return -1;
}

static int process_running(const char *watch_csv)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof pe;
    int found = 0;
    if (Process32First(snap, &pe)) {
        do {
            if (nt_handoff_match_process(watch_csv, pe.szExeFile)) {
                found = 1;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static int poll_user_key(void)
{
    if (_kbhit()) {
        int ch = _getch();
        if (ch == 'd' || ch == 'D') return 'D';
        if (ch == 'w' || ch == 'W') return 'W';
        if (ch == 'r' || ch == 'R') return 'R';
        if (ch == 27) return 27; /* Esc */
        if (ch == 13) return 13; /* Enter */
    }
    if (GetAsyncKeyState('D') & 0x8000) return 'D';
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) return 27;
    return 0;
}

static void reboot_to_linux(void)
{
    HANDLE token = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        TOKEN_PRIVILEGES tp;
        ZeroMemory(&tp, sizeof tp);
        if (LookupPrivilegeValueA(NULL, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
        }
        CloseHandle(token);
    }
    char msg[] = "NTBridge returning to Linux";
    if (!InitiateSystemShutdownExA(NULL, msg, 0, TRUE, TRUE, 0)) {
        char cmd[] = "shutdown.exe /r /t 0";
        run_silent_cmd(cmd);
    }
}

static HANDLE launch_target(const struct nt_handoff *h)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;

    const char *workdir = h->workdir[0] ? h->workdir : NULL;

    if (_stricmp(h->launcher, "exe") == 0) {
        char cmd[2200];
        if (h->args[0]) snprintf(cmd, sizeof cmd, "\"%s\" %s", h->target, h->args);
        else snprintf(cmd, sizeof cmd, "\"%s\"", h->target);
        if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, workdir, &si, &pi)) {
            CloseHandle(pi.hThread);
            return pi.hProcess;
        }
        return NULL;
    }

    if (_stricmp(h->launcher, "steam") == 0) {
        char steam_exe[512];
        if (read_steam_exe(steam_exe, sizeof steam_exe) == 0) {
            char cmd[2400];
            if (h->args[0])
                snprintf(cmd, sizeof cmd, "\"%s\" -silent -nochatui -nofriendsui %s %s", steam_exe, h->target, h->args);
            else
                snprintf(cmd, sizeof cmd, "\"%s\" -silent -nochatui -nofriendsui %s", steam_exe, h->target);
            if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread);
                return pi.hProcess;
            }
        }
        ShellExecuteA(NULL, "open", h->target, h->args[0] ? h->args : NULL, NULL, SW_SHOWNORMAL);
        return NULL;
    }

    if (_stricmp(h->launcher, "xbox") == 0 ||
        _stricmp(h->launcher, "uwp") == 0 ||
        _stricmp(h->launcher, "aumid") == 0) {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "shell:AppsFolder\\%s", h->target);
        ShellExecuteA(NULL, "open", cmd, NULL, NULL, SW_SHOWNORMAL);
        return NULL;
    }

    /* uri / ea / riot / epic */
    ShellExecuteA(NULL, "open", h->target, h->args[0] ? h->args : NULL, workdir, SW_SHOWNORMAL);
    return NULL;
}

static void write_result_esp(const char *explicit_dir, const char *status,
                             const struct nt_handoff *h, int64_t duration,
                             int exit_code, const char *message)
{
    char drive = 0;
    char dir[512];
    if (explicit_dir && explicit_dir[0]) {
        snprintf(dir, sizeof dir, "%s", explicit_dir);
    } else if (mount_esp(&drive) == 0) {
        snprintf(dir, sizeof dir, "%c:\\NTBridge", drive);
    } else {
        /* Normal unelevated login: write to ProgramData; SYSTEM boot bridge syncs to ESP. */
        snprintf(dir, sizeof dir, "C:\\ProgramData\\NTBridge");
    }
    CreateDirectoryA(dir, NULL);
    char last_run[1024];
    join_path(last_run, sizeof last_run, dir, "last_run.ini");
    nt_handoff_write_last_run(last_run, status, h ? h->id : "", h ? h->name : "",
                              duration, exit_code, unix_now(), message);
    if (drive) unmount_esp(drive);
}

int main(int argc, char **argv)
{
    int dry_run = 0;
    const char *handoff_dir_arg = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--self-test") == 0) {
            return run_self_test();
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--handoff-dir") == 0 && i + 1 < argc) {
            handoff_dir_arg = argv[++i];
        }
    }

    if (dry_run) {
        const char *dir = handoff_dir_arg ? handoff_dir_arg : getenv("NTBRIDGE_HANDOFF_DIR");
        if (!dir || !*dir) {
            fprintf(stderr, "usage: ntbridge-win-runner.exe --dry-run --handoff-dir <dir>\n");
            return 2;
        }
        return run_dry_mode(dir);
    }

    /* Escape hatch 1: Hold Left Shift or F8 to drop straight into Windows desktop. */
    if ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) || (GetAsyncKeyState(VK_F8) & 0x8000)) {
        launch_explorer_and_wait();
        return 0;
    }

    const char *explicit_dir = handoff_dir_arg ? handoff_dir_arg : getenv("NTBRIDGE_HANDOFF_DIR");
    char esp_drive = 0;
    char handoff_dir[512];
    const char *programdata_dir = "C:\\ProgramData\\NTBridge";
    char pd_handoff[512];
    join_path(pd_handoff, sizeof pd_handoff, programdata_dir, "handoff.ini");

    if (explicit_dir && explicit_dir[0]) {
        snprintf(handoff_dir, sizeof handoff_dir, "%s", explicit_dir);
    } else if (file_exists(pd_handoff)) {
        /* Populated at boot by NTBridge-ESP-Bridge SYSTEM task (works for normal users). */
        snprintf(handoff_dir, sizeof handoff_dir, "%s", programdata_dir);
        explicit_dir = programdata_dir;
    } else if (mount_esp(&esp_drive) == 0) {
        snprintf(handoff_dir, sizeof handoff_dir, "%c:\\NTBridge", esp_drive);
    } else {
        launch_explorer_and_wait();
        return 0;
    }

    char handoff_path[1024], active_path[1024];
    join_path(handoff_path, sizeof handoff_path, handoff_dir, "handoff.ini");
    join_path(active_path, sizeof active_path, handoff_dir, "handoff.active.ini");

    if (!file_exists(handoff_path)) {
        if (esp_drive) unmount_esp(esp_drive);
        launch_explorer_and_wait();
        return 0;
    }

    struct nt_handoff h;
    char err[256] = {0};
    int parse_rc = nt_handoff_parse_file(handoff_path, &h, err, sizeof err);

    /* Consume handoff immediately before launching anything so crashes can't boot-loop. */
    consume_handoff(handoff_path, active_path);
    if (esp_drive) {
        unmount_esp(esp_drive);
        esp_drive = 0;
    }

    if (parse_rc != 0) {
        write_result_esp(explicit_dir, "invalid", NULL, 0, 1, err);
        launch_explorer_and_wait();
        return 0;
    }

    int64_t start_ts = unix_now();
    if (nt_handoff_is_expired(&h, start_ts)) {
        write_result_esp(explicit_dir, "expired", &h, 0, 1, "handoff TTL expired");
        launch_explorer_and_wait();
        return 0;
    }

    if (_stricmp(h.launcher, "desktop") == 0) {
        write_result_esp(explicit_dir, "desktop", &h, 0, 0, "opened Windows desktop");
        launch_explorer_and_wait();
        return 0;
    }

    SetConsoleTitleA("NTBridge Console Mode");
    printf("============================================================\n");
    printf("  NTBridge Console Mode // Launching %s\n", h.name);
    printf("  Launcher: %s | [D] Windows Desktop | [Esc] Abort\n", h.launcher);
    printf("============================================================\n\n");
    fflush(stdout);

    HANDLE proc = launch_target(&h);
    int exit_code = 0;
    const char *status = "ok";
    const char *message = "game exited normally";
    int go_desktop = 0;

    if (h.watch_process[0]) {
        /* Phase 1: wait for real game process to appear */
        int seen = 0;
        while (!seen) {
            int64_t deadline = unix_now() + h.launch_timeout_sec;
            while (unix_now() < deadline) {
                if (process_running(h.watch_process)) { seen = 1; break; }
                int k = poll_user_key();
                if (k == 'D') { go_desktop = 1; status = "desktop"; message = "user switched to desktop"; break; }
                if (k == 27)  { status = "aborted"; message = "user aborted launch"; break; }
                Sleep(500);
            }
            if (seen || go_desktop || strcmp(status, "aborted") == 0) break;

            printf("\nTimed out waiting for (%s). [W]ait again | [D]esktop | [R]eturn to Linux: ",
                   h.watch_process);
            fflush(stdout);
            for (;;) {
                int k = poll_user_key();
                if (k == 'W') { printf("waiting...\n"); break; }
                if (k == 'D') { go_desktop = 1; status = "desktop"; message = "timeout -> desktop"; break; }
                if (k == 'R' || k == 27) { status = "timeout"; message = "timed out waiting for process"; break; }
                Sleep(100);
            }
            if (go_desktop || strcmp(status, "timeout") == 0) break;
        }

        /* Phase 2: wait until process stays absent for 3 consecutive seconds */
        if (seen) {
            printf("Tracking game process (%s)...\n", h.watch_process);
            fflush(stdout);
            int absent_streak = 0;
            while (absent_streak < 3) {
                Sleep(1000);
                if (process_running(h.watch_process)) {
                    absent_streak = 0;
                } else {
                    absent_streak++;
                }
                int k = poll_user_key();
                if (k == 'D') { go_desktop = 1; status = "desktop"; message = "user switched to desktop"; break; }
            }
        }
        if (proc) CloseHandle(proc);
    } else if (proc) {
        WaitForSingleObject(proc, INFINITE);
        DWORD ec = 0;
        if (GetExitCodeProcess(proc, &ec)) exit_code = (int)ec;
        CloseHandle(proc);
    } else {
        printf("No watch_process configured for URI launch.\n");
        printf("Press [Enter] when finished or [D] for Windows Desktop.\n");
        fflush(stdout);
        for (;;) {
            int k = poll_user_key();
            if (k == 13 || k == 27) break;
            if (k == 'D') { go_desktop = 1; status = "desktop"; message = "user switched to desktop"; break; }
            Sleep(150);
        }
    }

    int64_t duration = unix_now() - start_ts;
    if (duration < 0) duration = 0;
    write_result_esp(explicit_dir, status, &h, duration, exit_code, message);

    if (go_desktop || !h.return_to_linux) {
        launch_explorer_and_wait();
        return 0;
    }

    for (int rem = h.countdown_sec; rem > 0; rem--) {
        printf("\rReturning to Linux in %ds... [D] Windows Desktop | [Enter] Reboot Now   ", rem);
        fflush(stdout);
        for (int s = 0; s < 10; s++) {
            int k = poll_user_key();
            if (k == 'D') {
                printf("\nOpening Windows desktop...\n");
                launch_explorer_and_wait();
                return 0;
            }
            if (k == 13) { rem = 0; break; }
            Sleep(100);
        }
    }

    printf("\nRebooting back into Linux...\n");
    fflush(stdout);
    reboot_to_linux();
    return 0;
}
