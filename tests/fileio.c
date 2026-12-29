/*
 * NTBridge test: Win32 file I/O, Windows path translation, SetEndOfFile,
 * and C stdio fseek with negative 32-bit LLP64 offsets.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    const char *winpath = "C:\\tmp\\ntbridge_test_io.txt";
    const char *payload = "NTBridge-Win64-FileIO-Payload!";
    DWORD written = 0, nread = 0;

    HANDLE h = CreateFileA(winpath, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "FAIL: CreateFileA write err=%lu\n", (unsigned long)GetLastError());
        return 1;
    }

    if (!WriteFile(h, payload, (DWORD)strlen(payload), &written, NULL) || written != strlen(payload)) {
        fprintf(stderr, "FAIL: WriteFile\n");
        CloseHandle(h);
        return 2;
    }

    /* Truncate to 14 bytes ("NTBridge-Win64") using SetFilePointer + SetEndOfFile */
    if (SetFilePointer(h, 14, NULL, FILE_BEGIN) != 14 || !SetEndOfFile(h)) {
        fprintf(stderr, "FAIL: SetEndOfFile\n");
        CloseHandle(h);
        return 3;
    }

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart != 14) {
        fprintf(stderr, "FAIL: GetFileSizeEx got %lld\n", (long long)sz.QuadPart);
        CloseHandle(h);
        return 4;
    }

    SetFilePointer(h, 0, NULL, FILE_BEGIN);
    char buf[64] = {0};
    if (!ReadFile(h, buf, sizeof buf - 1, &nread, NULL) || nread != 14 || strcmp(buf, "NTBridge-Win64") != 0) {
        fprintf(stderr, "FAIL: ReadFile got '%s' (%lu)\n", buf, (unsigned long)nread);
        CloseHandle(h);
        return 5;
    }
    CloseHandle(h);

    DWORD attrs = GetFileAttributesA(winpath);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        fprintf(stderr, "FAIL: GetFileAttributesA attrs=0x%lx\n", (unsigned long)attrs);
        return 6;
    }

    /* C stdio test: negative 32-bit fseek offset (tests LLP64 int32_t fix!) */
    FILE *fp = fopen(winpath, "rb");
    if (!fp) {
        fprintf(stderr, "FAIL: fopen\n");
        return 7;
    }
    if (fseek(fp, 0, SEEK_END) != 0 || ftell(fp) != 14) {
        fprintf(stderr, "FAIL: fseek END / ftell\n");
        fclose(fp);
        return 8;
    }
    if (fseek(fp, -5, SEEK_CUR) != 0 || ftell(fp) != 9) {
        fprintf(stderr, "FAIL: fseek negative SEEK_CUR got pos=%ld\n", ftell(fp));
        fclose(fp);
        return 9;
    }
    char tail[16] = {0};
    size_t got = fread(tail, 1, 5, fp);
    fclose(fp);
    if (got != 5 || strcmp(tail, "Win64") != 0) {
        fprintf(stderr, "FAIL: fread tail got '%s' (%zu)\n", tail, got);
        return 10;
    }

    if (!DeleteFileA(winpath)) {
        fprintf(stderr, "FAIL: DeleteFileA err=%lu\n", (unsigned long)GetLastError());
        return 11;
    }
    if (GetFileAttributesA(winpath) != INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "FAIL: file still exists after DeleteFileA\n");
        return 12;
    }

    printf("[fileio] PASS\n");
    return 0;
}
