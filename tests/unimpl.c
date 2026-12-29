/*
 * NTBridge test: intentionally invokes an unimplemented Win32 API to verify
 * the diagnostic trampoline reports the missing DLL!Function and exits 127.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void mainCRTStartup(void)
{
    DWORD spc, bps, free_c, total_c;
    GetDiskFreeSpaceA("C:\\", &spc, &bps, &free_c, &total_c);
    ExitProcess(0);
}
