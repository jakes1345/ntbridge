/*
 * NTBridge test: CRT startup, Win32 queries, advapi32, MessageBox,
 * ms_abi qsort callback, MS LCG rand(), math, atexit.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int atexit_ran = 0;

static void on_exit_cb(void)
{
    atexit_ran = 1;
    printf("[hello] atexit callback ran\n");
    fflush(stdout);
}

static int cmp_int(const void *a, const void *b)
{
    return (*(const int *)a) - (*(const int *)b);
}

int main(int argc, char **argv)
{
    atexit(on_exit_cb);

    printf("[hello] argc=%d\n", argc);
    for (int i = 0; i < argc; i++) {
        printf("[hello] argv[%d]=%s\n", i, argv[i]);
    }
    if (argc < 2 || strcmp(argv[1], "ntbridge") != 0) {
        fprintf(stderr, "FAIL: unexpected argv[1]\n");
        return 1;
    }

    const char *cmd = GetCommandLineA();
    if (!cmd || !strstr(cmd, "ntbridge")) {
        fprintf(stderr, "FAIL: GetCommandLineA\n");
        return 2;
    }

    DWORD ver = GetVersion();
    DWORD major = ver & 0xFF;
    DWORD minor = (ver >> 8) & 0xFF;
    DWORD build = (ver >> 16) & 0xFFFF;
    printf("[hello] Windows version reported: %lu.%lu (build %lu)\n",
           (unsigned long)major, (unsigned long)minor, (unsigned long)build);
    if (major < 6) {
        fprintf(stderr, "FAIL: version major < 6\n");
        return 3;
    }

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    printf("[hello] arch=%u page=%lu cpus=%lu\n",
           (unsigned)si.wProcessorArchitecture,
           (unsigned long)si.dwPageSize,
           (unsigned long)si.dwNumberOfProcessors);
    if (si.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_AMD64 || si.dwPageSize != 4096 || si.dwNumberOfProcessors == 0) {
        fprintf(stderr, "FAIL: GetSystemInfo\n");
        return 4;
    }

    if (!SetEnvironmentVariableA("NTBRIDGE_TEST", "hello_win64")) {
        fprintf(stderr, "FAIL: SetEnvironmentVariableA\n");
        return 5;
    }
    char env[64] = {0};
    DWORD n = GetEnvironmentVariableA("NTBRIDGE_TEST", env, sizeof env);
    if (n != strlen("hello_win64") || strcmp(env, "hello_win64") != 0) {
        fprintf(stderr, "FAIL: GetEnvironmentVariableA (%lu, '%s')\n", (unsigned long)n, env);
        return 6;
    }

    char user[128] = {0};
    DWORD usz = sizeof user;
    if (!GetUserNameA(user, &usz) || user[0] == 0) {
        fprintf(stderr, "FAIL: GetUserNameA\n");
        return 7;
    }
    printf("[hello] user=%s\n", user);

    /* MS LCG rand() seeded with 1: 41, 18467, 6334 */
    srand(1);
    int r0 = rand(), r1 = rand(), r2 = rand();
    printf("[hello] rand(1)=%d,%d,%d\n", r0, r1, r2);
    if (r0 != 41 || r1 != 18467 || r2 != 6334) {
        fprintf(stderr, "FAIL: MS rand() sequence mismatch\n");
        return 8;
    }

    int nums[] = { 42, -7, 19, 0, 100, 3 };
    qsort(nums, 6, sizeof(int), cmp_int);
    if (nums[0] != -7 || nums[1] != 0 || nums[5] != 100) {
        fprintf(stderr, "FAIL: qsort ms_abi callback\n");
        return 9;
    }

    double m = sqrt(144.0) + pow(2.0, 5.0);
    if (fabs(m - 44.0) > 1e-9) {
        fprintf(stderr, "FAIL: math %.6f\n", m);
        return 10;
    }

    /* Check LLP64 formatting (%ld is 32-bit, %I64d is 64-bit) */
    char fbuf[128];
    const char *ms_fmt = "%ld|%I64d|%s";
    sprintf(fbuf, ms_fmt, 123456L, 9000000000LL, "ok");
    if (strcmp(fbuf, "123456|9000000000|ok") != 0) {
        fprintf(stderr, "FAIL: printf format got '%s'\n", fbuf);
        return 11;
    }

    int mb = MessageBoxA(NULL, "Hello from real Windows x64!\r\nZero Wine. Zero Proton.", "NTBridge", MB_OK);
    if (mb != IDOK) {
        fprintf(stderr, "FAIL: MessageBoxA returned %d\n", mb);
        return 12;
    }

    printf("[hello] PASS\n");
    return 0;
}
