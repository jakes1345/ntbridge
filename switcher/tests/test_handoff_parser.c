/*
 * Native Linux C unit tests for switcher/windows/handoff_parser.c
 *
 * SPDX-License-Identifier: MIT
 */
#include "../windows/handoff_parser.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    struct nt_handoff h;
    char err[128] = {0};

    /* 1. Valid CRLF parse with comments, whitespace, optional section header */
    const char *valid =
        "\xEF\xBB\xBF# comment\r\n"
        "; another comment\r\n"
        "[handoff]\r\n"
        "version = 1\r\n"
        "id =   apex-legends  \r\n"
        "name = Apex Legends\r\n"
        "launcher = steam\r\n"
        "target = steam://rungameid/1172470\r\n"
        "args = -novid -high\r\n"
        "workdir = C:\\Games\\Apex\r\n"
        "watch_process = r5apex_dx12.exe, r5apex.exe\r\n"
        "launch_timeout_sec = 99999\r\n"
        "countdown_sec = -5\r\n"
        "return_to_linux = 1\r\n"
        "created_at = 1000\r\n"
        "expires_at = 1300\r\n"
        "nonce = abc123\r\n";

    assert(nt_handoff_parse_str(valid, &h, err, sizeof err) == 0);
    assert(h.version == 1);
    assert(strcmp(h.id, "apex-legends") == 0);
    assert(strcmp(h.name, "Apex Legends") == 0);
    assert(strcmp(h.launcher, "steam") == 0);
    assert(strcmp(h.target, "steam://rungameid/1172470") == 0);
    assert(strcmp(h.args, "-novid -high") == 0);
    assert(strcmp(h.workdir, "C:\\Games\\Apex") == 0);
    assert(strcmp(h.nonce, "abc123") == 0);
    assert(h.launch_timeout_sec == 3600); /* clamped max */
    assert(h.countdown_sec == 0);         /* clamped min */
    assert(h.return_to_linux == 1);

    /* 2. Expiration boundaries */
    assert(nt_handoff_is_expired(&h, 1299) == 0);
    assert(nt_handoff_is_expired(&h, 1300) == 0);
    assert(nt_handoff_is_expired(&h, 1301) == 1);

    /* 3. Case-insensitive CSV process matching */
    assert(nt_handoff_match_process(h.watch_process, "r5apex_dx12.exe") == 1);
    assert(nt_handoff_match_process(h.watch_process, "R5APEX.EXE") == 1);
    assert(nt_handoff_match_process(h.watch_process, "r5apex.exe.bak") == 0);
    assert(nt_handoff_match_process(" , foo.exe , ", "FOO.EXE") == 1);
    assert(nt_handoff_match_process("", "foo.exe") == 0);

    /* 4. Desktop launcher allowed without target */
    const char *desktop = "version=1\nid=desktop\nlauncher=desktop\nreturn_to_linux=false\n";
    assert(nt_handoff_parse_str(desktop, &h, err, sizeof err) == 0);
    assert(h.return_to_linux == 0);
    assert(strcmp(h.name, "desktop") == 0);

    /* 5. Reject missing version / missing target / missing id */
    assert(nt_handoff_parse_str("version=2\nid=x\nlauncher=exe\ntarget=a.exe\n", &h, err, sizeof err) != 0);
    assert(nt_handoff_parse_str("version=1\nlauncher=exe\ntarget=a.exe\n", &h, err, sizeof err) != 0);
    assert(nt_handoff_parse_str("version=1\nid=x\ntarget=a.exe\n", &h, err, sizeof err) != 0);
    assert(nt_handoff_parse_str("version=1\nid=x\nlauncher=steam\n", &h, err, sizeof err) != 0);

    /* 6. last_run.ini write + newline sanitization */
    const char *tmp = "/tmp/ntbridge_test_last_run.ini";
    assert(nt_handoff_write_last_run(tmp, "ok", "apex-legends", "Apex\nLegends", 42, 0, 2000, "clean\r\nmsg") == 0);
    FILE *fp = fopen(tmp, "rb");
    assert(fp != NULL);
    char buf[512] = {0};
    size_t n = fread(buf, 1, sizeof buf - 1, fp);
    fclose(fp);
    remove(tmp);
    assert(n > 0);
    assert(strstr(buf, "name=Apex Legends\n") != NULL);
    assert(strstr(buf, "message=clean  msg\n") != NULL);
    assert(strstr(buf, "duration_sec=42\n") != NULL);

    printf("[test_handoff_parser] ALL TESTS PASSED\n");
    return 0;
}
