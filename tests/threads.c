/*
 * NTBridge test: threads (CREATE_SUSPENDED + accurate tid), CRITICAL_SECTION,
 * SRWLOCK, CONDITION_VARIABLE, Event, WaitForMultipleObjects, Mutex (recursive),
 * Semaphore, TLS slots, GetExitCodeThread, and _beginthreadex.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdint.h>

static CRITICAL_SECTION g_cs;
static SRWLOCK g_srw = SRWLOCK_INIT;
static CONDITION_VARIABLE g_cv = CONDITION_VARIABLE_INIT;
static int g_ready = 0;
static int g_cs_counter = 0;
static int g_srw_counter = 0;
static int g_mutex_counter = 0;
static DWORD g_tls_slot;
static HANDLE g_mutex;
static HANDLE g_sem;
static DWORD g_worker_seen_tid = 0;

static DWORD WINAPI suspended_worker(LPVOID arg)
{
    g_worker_seen_tid = GetCurrentThreadId();
    HANDLE ev = (HANDLE)arg;
    EnterCriticalSection(&g_cs);
    g_ready = 1;
    WakeConditionVariable(&g_cv);
    LeaveCriticalSection(&g_cs);
    SetEvent(ev);
    return 77;
}

static DWORD WINAPI sync_worker(LPVOID arg)
{
    int id = (int)(intptr_t)arg;
    TlsSetValue(g_tls_slot, (LPVOID)(intptr_t)(1000 + id));

    for (int i = 0; i < 200; i++) {
        EnterCriticalSection(&g_cs);
        g_cs_counter++;
        LeaveCriticalSection(&g_cs);

        AcquireSRWLockExclusive(&g_srw);
        g_srw_counter++;
        ReleaseSRWLockExclusive(&g_srw);

        WaitForSingleObject(g_mutex, INFINITE);
        /* Test recursive acquisition */
        WaitForSingleObject(g_mutex, INFINITE);
        g_mutex_counter++;
        ReleaseMutex(g_mutex);
        ReleaseMutex(g_mutex);
    }

    if ((int)(intptr_t)TlsGetValue(g_tls_slot) != 1000 + id) return 99;
    ReleaseSemaphore(g_sem, 1, NULL);
    return 0;
}

static unsigned __stdcall crt_worker(void *arg)
{
    int *out = (int *)arg;
    *out = 314;
    return 11;
}

int main(void)
{
    InitializeCriticalSection(&g_cs);
    g_tls_slot = TlsAlloc();
    if (g_tls_slot == TLS_OUT_OF_INDEXES) {
        fprintf(stderr, "FAIL: TlsAlloc\n");
        return 1;
    }
    TlsSetValue(g_tls_slot, (LPVOID)(intptr_t)555);

    HANDLE ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    HANDLE ev2 = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_mutex = CreateMutexA(NULL, FALSE, NULL);
    g_sem = CreateSemaphoreA(NULL, 0, 4, NULL);
    if (!ev || !ev2 || !g_mutex || !g_sem) {
        fprintf(stderr, "FAIL: sync handle creation\n");
        return 2;
    }

    DWORD reported_tid = 0;
    HANDLE th = CreateThread(NULL, 0, suspended_worker, ev, CREATE_SUSPENDED, &reported_tid);
    if (!th || reported_tid == 0) {
        fprintf(stderr, "FAIL: CreateThread suspended\n");
        return 3;
    }
    Sleep(20);
    if (g_ready != 0) {
        fprintf(stderr, "FAIL: suspended thread ran before ResumeThread\n");
        return 4;
    }
    if (ResumeThread(th) != 1) {
        fprintf(stderr, "FAIL: ResumeThread\n");
        return 5;
    }

    EnterCriticalSection(&g_cs);
    while (!g_ready) {
        if (!SleepConditionVariableCS(&g_cv, &g_cs, 2000)) {
            fprintf(stderr, "FAIL: SleepConditionVariableCS timed out\n");
            return 6;
        }
    }
    LeaveCriticalSection(&g_cs);

    HANDLE hs[2] = { ev, th };
    if (WaitForMultipleObjects(2, hs, TRUE, 2000) != WAIT_OBJECT_0) {
        fprintf(stderr, "FAIL: WaitForMultipleObjects\n");
        return 7;
    }
    DWORD ec = 0;
    if (!GetExitCodeThread(th, &ec) || ec != 77) {
        fprintf(stderr, "FAIL: GetExitCodeThread got %lu\n", (unsigned long)ec);
        return 8;
    }
    if (g_worker_seen_tid != reported_tid) {
        fprintf(stderr, "FAIL: tid mismatch reported=%lu actual=%lu\n",
                (unsigned long)reported_tid, (unsigned long)g_worker_seen_tid);
        return 9;
    }
    CloseHandle(th);

    HANDLE workers[4];
    for (int i = 0; i < 4; i++) {
        workers[i] = CreateThread(NULL, 0, sync_worker, (LPVOID)(intptr_t)i, 0, NULL);
        if (!workers[i]) return 10;
    }
    for (int i = 0; i < 4; i++) {
        if (WaitForSingleObject(g_sem, 3000) != WAIT_OBJECT_0) {
            fprintf(stderr, "FAIL: semaphore wait %d\n", i);
            return 11;
        }
    }
    if (WaitForMultipleObjects(4, workers, TRUE, 3000) != WAIT_OBJECT_0) {
        fprintf(stderr, "FAIL: waiting workers\n");
        return 12;
    }
    for (int i = 0; i < 4; i++) {
        GetExitCodeThread(workers[i], &ec);
        if (ec != 0) { fprintf(stderr, "FAIL: worker %d exit=%lu\n", i, (unsigned long)ec); return 13; }
        CloseHandle(workers[i]);
    }
    if (g_cs_counter != 800 || g_srw_counter != 800 || g_mutex_counter != 800) {
        fprintf(stderr, "FAIL: counters cs=%d srw=%d mutex=%d (expected 800 each)\n",
                g_cs_counter, g_srw_counter, g_mutex_counter);
        return 14;
    }
    int total = g_cs_counter + g_srw_counter + g_mutex_counter;
    if ((int)(intptr_t)TlsGetValue(g_tls_slot) != 555) {
        fprintf(stderr, "FAIL: main thread TLS corrupted\n");
        return 15;
    }

    int crt_val = 0;
    uintptr_t cth = _beginthreadex(NULL, 0, crt_worker, &crt_val, 0, NULL);
    if (!cth || WaitForSingleObject((HANDLE)cth, 2000) != WAIT_OBJECT_0) {
        fprintf(stderr, "FAIL: _beginthreadex\n");
        return 16;
    }
    GetExitCodeThread((HANDLE)cth, &ec);
    CloseHandle((HANDLE)cth);
    if (crt_val != 314 || ec != 11) {
        fprintf(stderr, "FAIL: crt worker val=%d ec=%lu\n", crt_val, (unsigned long)ec);
        return 17;
    }

    CloseHandle(ev); CloseHandle(ev2); CloseHandle(g_mutex); CloseHandle(g_sem);
    TlsFree(g_tls_slot);
    DeleteCriticalSection(&g_cs);

    printf("[threads] PASS (tid=%lu, counter=%d)\n", (unsigned long)reported_tid, total);
    return 0;
}
