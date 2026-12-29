/*
 * NTBridge test: raw Win32 binary linked with -nostdlib (no CRT at all).
 * Tests GetStdHandle, WriteConsoleA, WriteConsoleW, SetConsoleTextAttribute,
 * MessageBoxW, and ExitProcess(42).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void mainCRTStartup(void)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    const char msg[] = "[win32_raw] raw PE entry without CRT\n";
    WriteConsoleA(out, msg, (DWORD)(sizeof(msg) - 1), &written, NULL);

    SetConsoleTextAttribute(out, FOREGROUND_GREEN | FOREGROUND_INTENSITY);
    const WCHAR wmsg[] = L"[win32_raw] UTF-16 WriteConsoleW OK\n";
    WriteConsoleW(out, wmsg, (DWORD)(sizeof(wmsg) / sizeof(WCHAR) - 1), &written, NULL);
    SetConsoleTextAttribute(out, 7);

    MessageBoxW(NULL, L"Raw Win32 Unicode dialog", L"NTBridge", MB_OK);
    ExitProcess(42);
}
