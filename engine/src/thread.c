#include "engine/thread.h"
#include "engine/log.h"

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <immintrin.h>
#define CPU_PAUSE() _mm_pause()
#elif defined(__aarch64__) || defined(__arm__)
#define CPU_PAUSE() __asm__ __volatile__("yield")
#else
#define CPU_PAUSE() ((void)0)
#endif

void Thread_Pause(void) { CPU_PAUSE(); }

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

_Static_assert(sizeof(SRWLOCK) == sizeof(void *), "Mutex must hold an SRWLOCK");
_Static_assert(sizeof(CONDITION_VARIABLE) == sizeof(void *), "CondVar must hold a CONDITION_VARIABLE");

// Win32 threads return a DWORD; ours return nothing
static DWORD WINAPI Trampoline(LPVOID p) {
    Thread *t = p;
    t->fn(t->arg);
    return 0;
}

bool Thread_Create(Thread *t, ThreadFn fn, void *arg) {
    t->fn = fn;
    t->arg = arg;
    t->handle = CreateThread(NULL, 0, Trampoline, t, 0, NULL);
    if (!t->handle) Log_Error("CreateThread failed (%lu)", (unsigned long)GetLastError());
    return t->handle != NULL;
}

void Thread_Join(Thread *t) {
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    t->handle = NULL;
}

int Thread_CpuCount(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);   // past 64 cores too
    return n > 0 ? (int)n : 1;
}

void Thread_Yield(void) { SwitchToThread(); }

// SRW locks and condition variables need no clean-up
void Mutex_Init(Mutex *m) { InitializeSRWLock((PSRWLOCK)&m->lock); }
void Mutex_Destroy(Mutex *m) { (void)m; }
void Mutex_Lock(Mutex *m) { AcquireSRWLockExclusive((PSRWLOCK)&m->lock); }
void Mutex_Unlock(Mutex *m) { ReleaseSRWLockExclusive((PSRWLOCK)&m->lock); }

void CondVar_Init(CondVar *c) { InitializeConditionVariable((PCONDITION_VARIABLE)&c->cond); }
void CondVar_Destroy(CondVar *c) { (void)c; }
void CondVar_Wait(CondVar *c, Mutex *m) {
    SleepConditionVariableSRW((PCONDITION_VARIABLE)&c->cond, (PSRWLOCK)&m->lock, INFINITE, 0);
}
void CondVar_Signal(CondVar *c) { WakeConditionVariable((PCONDITION_VARIABLE)&c->cond); }
void CondVar_Broadcast(CondVar *c) { WakeAllConditionVariable((PCONDITION_VARIABLE)&c->cond); }

#else
#include <sched.h>
#include <string.h>
#include <unistd.h>

// pthreads want a function returning void *; ours return nothing
static void *Trampoline(void *p) {
    Thread *t = p;
    t->fn(t->arg);
    return NULL;
}

bool Thread_Create(Thread *t, ThreadFn fn, void *arg) {
    t->fn = fn;
    t->arg = arg;
    int err = pthread_create(&t->handle, NULL, Trampoline, t);
    if (err) Log_Error("pthread_create failed: %s", strerror(err));
    return err == 0;
}

void Thread_Join(Thread *t) { pthread_join(t->handle, NULL); }

int Thread_CpuCount(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

void Thread_Yield(void) { sched_yield(); }

void Mutex_Init(Mutex *m) { pthread_mutex_init(&m->lock, NULL); }
void Mutex_Destroy(Mutex *m) { pthread_mutex_destroy(&m->lock); }
void Mutex_Lock(Mutex *m) { pthread_mutex_lock(&m->lock); }
void Mutex_Unlock(Mutex *m) { pthread_mutex_unlock(&m->lock); }

void CondVar_Init(CondVar *c) { pthread_cond_init(&c->cond, NULL); }
void CondVar_Destroy(CondVar *c) { pthread_cond_destroy(&c->cond); }
void CondVar_Wait(CondVar *c, Mutex *m) { pthread_cond_wait(&c->cond, &m->lock); }
void CondVar_Signal(CondVar *c) { pthread_cond_signal(&c->cond); }
void CondVar_Broadcast(CondVar *c) { pthread_cond_broadcast(&c->cond); }
#endif
