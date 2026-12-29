/*
 * NTBridge demo: multi-threaded Win32 game-loop timing benchmark (.exe).
 * Runs natively on Linux with zero Wine/Proton via ntrun.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>

#define NUM_WORKERS 4
#define FRAMES      60
#define ENTITIES    25000

static SRWLOCK g_lock = SRWLOCK_INIT;
static volatile uint64_t g_checksum = 0;

struct worker_arg {
    int start;
    int end;
    int frame;
};

static DWORD WINAPI simulate_slice(LPVOID param)
{
    struct worker_arg *a = (struct worker_arg *)param;
    double acc = 0.0;
    for (int i = a->start; i < a->end; i++) {
        double t = (double)(i + a->frame * 13) * 0.001;
        acc += sin(t) * cos(t * 0.5) + sqrt(fabs(t) + 1.0);
    }
    AcquireSRWLockExclusive(&g_lock);
    g_checksum += (uint64_t)(acc * 100.0);
    ReleaseSRWLockExclusive(&g_lock);
    return 0;
}

int main(void)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);

    SetConsoleTextAttribute(out, FOREGROUND_BLUE | FOREGROUND_GREEN | FOREGROUND_INTENSITY);
    printf("NTBridge Win32 Multi-Threaded Frame Benchmark\n");
    SetConsoleTextAttribute(out, 7);
    printf("  Threads: %d  |  Frames: %d  |  Entities/frame: %d  |  Host CPUs: %lu\n",
           NUM_WORKERS, FRAMES, ENTITIES, (unsigned long)si.dwNumberOfProcessors);

    double total_ms = 0.0, min_ms = 1e9, max_ms = 0.0;
    int chunk = ENTITIES / NUM_WORKERS;

    for (int f = 0; f < FRAMES; f++) {
        HANDLE th[NUM_WORKERS];
        struct worker_arg args[NUM_WORKERS];
        QueryPerformanceCounter(&t0);
        for (int w = 0; w < NUM_WORKERS; w++) {
            args[w].start = w * chunk;
            args[w].end   = (w == NUM_WORKERS - 1) ? ENTITIES : (w + 1) * chunk;
            args[w].frame = f;
            th[w] = CreateThread(NULL, 0, simulate_slice, &args[w], 0, NULL);
        }
        WaitForMultipleObjects(NUM_WORKERS, th, TRUE, INFINITE);
        for (int w = 0; w < NUM_WORKERS; w++) CloseHandle(th[w]);
        QueryPerformanceCounter(&t1);

        double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
        total_ms += ms;
        if (ms < min_ms) min_ms = ms;
        if (ms > max_ms) max_ms = ms;
    }

    double avg_ms = total_ms / FRAMES;
    printf("  Total: %.2f ms | Avg: %.2f ms/frame (%.1f FPS) | Min: %.2f ms | Max: %.2f ms\n",
           total_ms, avg_ms, avg_ms > 0.0 ? 1000.0 / avg_ms : 0.0, min_ms, max_ms);
    printf("  Checksum: %llu\n", (unsigned long long)g_checksum);
    return 0;
}
