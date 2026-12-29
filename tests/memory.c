/*
 * NTBridge test: VirtualAlloc (reserve+commit & combined), VirtualQuery,
 * VirtualProtect (JIT-emit real x86_64 machine code and execute it via ms_abi),
 * VirtualFree, HeapAlloc/ReAlloc/Free, QueryPerformanceCounter/Frequency.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef int (WINAPI *jit_fn)(int a, int b);

int main(void)
{
    /* Reserve 64 KiB, then commit first 4 KiB */
    uint8_t *region = (uint8_t *)VirtualAlloc(NULL, 65536, MEM_RESERVE, PAGE_NOACCESS);
    if (!region) {
        fprintf(stderr, "FAIL: VirtualAlloc MEM_RESERVE\n");
        return 1;
    }
    if (!VirtualAlloc(region, 4096, MEM_COMMIT, PAGE_READWRITE)) {
        fprintf(stderr, "FAIL: VirtualAlloc MEM_COMMIT\n");
        return 2;
    }

    /* Emit x86-64 ms_abi function: return ecx * edx + 7
     *   89 c8          mov eax, ecx
     *   0f af c2       imul eax, edx
     *   83 c0 07       add eax, 7
     *   c3             ret
     */
    const uint8_t code[] = { 0x89, 0xC8, 0x0F, 0xAF, 0xC2, 0x83, 0xC0, 0x07, 0xC3 };
    memcpy(region, code, sizeof code);

    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(region, &mbi, sizeof mbi) != sizeof mbi || mbi.State != MEM_COMMIT) {
        fprintf(stderr, "FAIL: VirtualQuery\n");
        return 3;
    }

    DWORD old_prot = 0;
    if (!VirtualProtect(region, 4096, PAGE_EXECUTE_READ, &old_prot)) {
        fprintf(stderr, "FAIL: VirtualProtect RX\n");
        return 4;
    }

    jit_fn fn = (jit_fn)(void *)region;
    int res = fn(6, 7);
    if (res != 49) {
        fprintf(stderr, "FAIL: JIT function returned %d (expected 49)\n", res);
        return 5;
    }

    if (!VirtualFree(region, 0, MEM_RELEASE)) {
        fprintf(stderr, "FAIL: VirtualFree\n");
        return 6;
    }

    HANDLE heap = GetProcessHeap();
    char *p = (char *)HeapAlloc(heap, HEAP_ZERO_MEMORY, 32);
    if (!p) return 7;
    strcpy(p, "NTBridge-heap");
    p = (char *)HeapReAlloc(heap, 0, p, 128);
    if (!p || strcmp(p, "NTBridge-heap") != 0) return 8;
    HeapFree(heap, 0, p);

    LARGE_INTEGER freq, t0, t1;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 9;
    QueryPerformanceCounter(&t0);
    Sleep(5);
    QueryPerformanceCounter(&t1);
    if (t1.QuadPart <= t0.QuadPart) {
        fprintf(stderr, "FAIL: QPC did not advance\n");
        return 10;
    }

    printf("[memory] PASS (jit(6,7)=%d, qpc_freq=%lld)\n", res, (long long)freq.QuadPart);
    return 0;
}
