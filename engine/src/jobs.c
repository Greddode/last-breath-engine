#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/thread.h"
#include <stdint.h>
#include <stdlib.h>

// How it works
//
// Every thread that may queue jobs (the one that called Jobs_Init, and each worker) owns a
// Chase–Lev deque: a fixed ring of jobs with two ends. The owner pushes and pops at the
// bottom (newest first, so its data is still in cache); other threads steal from the top
// (oldest first, usually the biggest pieces of work). Jobs live by value in the ring, so
// queuing one never allocates. When a ring is full the new job just runs at once.
//
// An idle worker spins briefly ('spinning'), then sleeps on a condition variable. Whoever
// queues a job wakes a sleeper, unless a worker is still spinning: that one will find it.
// Lost wake-ups are ruled out by a Dekker-style handshake: the pusher publishes the job and
// then reads 'spinning' and 'sleepers'; a worker stops spinning, bumps 'sleepers' and then
// looks for work one last time, under the lock it waits with. Both sides use sequentially
// consistent operations, so at least one of them sees the other.
//
// Only the thread that called Jobs_Init and the workers own deques. Any other thread's
// Jobs_Run runs the job at once (its Jobs_Wait may still steal).

#define MAX_WORKERS 63
#define MAX_THREADS (MAX_WORKERS + 1)
#define DEQUE_SIZE 4096                 // jobs waiting per thread; a power of two
#define DEQUE_MASK (DEQUE_SIZE - 1)
#define BATCHES_PER_THREAD 4            // ParallelFor: enough pieces to even out the load
#define SPIN_PAUSES 64                  // an idle worker spins this many rounds...
#define SPIN_YIELDS 128                 // ...then yields until this many, then sleeps

typedef struct { JobFn fn; void *data; JobCounter *counter; } Job;

// One ring slot. A thief may read a slot while the owner rewrites it (the thief then loses
// the race on 'top' and drops what it read), so the fields are atomics, read relaxed.
typedef struct {
    _Atomic(JobFn) fn;
    _Atomic(void *) data;
    _Atomic(JobCounter *) counter;
} Slot;

// top and bottom only ever grow (bar pop's brief step back), so 64 bits never wrap.
// Each sits on its own cache line: thieves hammer top, the owner hammers bottom.
typedef struct {
    _Alignas(64) atomic_llong top;
    _Alignas(64) atomic_llong bottom;
    long long top_seen;                 // owner only: a past value of top, which never shrinks
    Slot *slots;
} Deque;

static struct {
    atomic_bool running;
    int workers, started;
    Thread threads[MAX_WORKERS];
    Deque deques[MAX_THREADS];          // [0] belongs to the thread that called Jobs_Init
    Mutex lock;                         // guards sleeping and waking only
    CondVar wake;
    atomic_int sleepers;                // workers in Sleep
    atomic_int spinning;                // workers out of work and looking for more
    atomic_bool stopping;
} pool;

static THREAD_LOCAL int tls_index;              // 0 = main or any other non-worker thread
static THREAD_LOCAL Deque *tls_deque;           // NULL where queuing is not allowed
static THREAD_LOCAL uint32_t tls_rng = 1;       // picks where to start stealing

// --- The deque -----------------------------------------------------------------------

static void SlotWrite(Slot *s, Job j) {
    atomic_store_explicit(&s->fn, j.fn, memory_order_relaxed);
    atomic_store_explicit(&s->data, j.data, memory_order_relaxed);
    atomic_store_explicit(&s->counter, j.counter, memory_order_relaxed);
}

static Job SlotRead(Slot *s) {
    Job j;
    j.fn = atomic_load_explicit(&s->fn, memory_order_relaxed);
    j.data = atomic_load_explicit(&s->data, memory_order_relaxed);
    j.counter = atomic_load_explicit(&s->counter, memory_order_relaxed);
    return j;
}

// Owner only. False when the ring is full.
static bool Push(Deque *d, Job j) {
    long long b = atomic_load_explicit(&d->bottom, memory_order_relaxed);
    // Room is checked against an old top first, sparing a read of the line thieves fight over
    if (b - d->top_seen >= DEQUE_SIZE) {
        d->top_seen = atomic_load_explicit(&d->top, memory_order_acquire);
        if (b - d->top_seen >= DEQUE_SIZE) return false;
    }
    SlotWrite(&d->slots[b & DEQUE_MASK], j);
    // Release publishes the slot to thieves; seq_cst also orders it before the
    // read of 'sleepers' in Wake (the handshake described at the top)
    atomic_store_explicit(&d->bottom, b + 1, memory_order_seq_cst);
    return true;
}

// Owner only: takes the newest job.
static bool Pop(Deque *d, Job *out) {
    long long b = atomic_load_explicit(&d->bottom, memory_order_relaxed) - 1;
    // Claim slot b first, then look at top: a thief reading the old bottom must
    // already be visible to us as a moved top, or see our new bottom (seq_cst both ways)
    atomic_store_explicit(&d->bottom, b, memory_order_seq_cst);
    long long t = atomic_load_explicit(&d->top, memory_order_seq_cst);
    if (t > b) {                                        // it was empty
        atomic_store_explicit(&d->bottom, b + 1, memory_order_release);
        return false;
    }
    *out = SlotRead(&d->slots[b & DEQUE_MASK]);
    if (t < b) return true;                             // more left: no thief can reach b
    // The last job: race the thieves for it by moving top, as they do
    bool won = atomic_compare_exchange_strong_explicit(&d->top, &t, t + 1,
        memory_order_seq_cst, memory_order_relaxed);
    atomic_store_explicit(&d->bottom, b + 1, memory_order_release);
    return won;
}

// Any thread: takes the oldest job. Can fail while jobs remain if another thief won.
static bool Steal(Deque *d, Job *out) {
    long long t = atomic_load_explicit(&d->top, memory_order_seq_cst);
    long long b = atomic_load_explicit(&d->bottom, memory_order_seq_cst);
    if (t >= b) return false;
    Job j = SlotRead(&d->slots[t & DEQUE_MASK]);
    if (!atomic_compare_exchange_strong_explicit(&d->top, &t, t + 1,
            memory_order_seq_cst, memory_order_relaxed)) return false;
    *out = j;
    return true;
}

static bool HasWork(Deque *d) {
    long long t = atomic_load_explicit(&d->top, memory_order_seq_cst);
    long long b = atomic_load_explicit(&d->bottom, memory_order_seq_cst);
    return b > t;
}

// --- Finding, running and waking ---------------------------------------------------------

static uint32_t Random(void) {
    tls_rng ^= tls_rng << 13;
    tls_rng ^= tls_rng >> 17;
    tls_rng ^= tls_rng << 5;
    return tls_rng;
}

// Our own newest job if we have one, else the oldest job of someone else
static bool FindJob(Job *out) {
    if (tls_deque && Pop(tls_deque, out)) return true;
    int n = pool.workers + 1;
    int start = (int)(Random() % (uint32_t)n);
    for (int k = 0; k < n; k++) {
        Deque *d = &pool.deques[(start + k) % n];
        if (d != tls_deque && Steal(d, out)) return true;
    }
    return false;
}

static bool AnyWork(void) {
    for (int i = 0; i <= pool.workers; i++) if (HasWork(&pool.deques[i])) return true;
    return false;
}

static void RunJob(Job j) {
    j.fn(j.data);
    // Release: whoever sees the counter reach zero also sees what the job wrote
    if (j.counter) atomic_fetch_sub_explicit(&j.counter->pending, 1, memory_order_release);
}

// Wakes a sleeping worker for new work. Not needed while some worker is still out looking:
// it will find the job, or see it when it goes to sleep. 'all' wakes every sleeper.
static void Wake(bool all) {
    if (atomic_load_explicit(&pool.sleepers, memory_order_seq_cst) == 0) return;
    if (!all && atomic_load_explicit(&pool.spinning, memory_order_seq_cst) > 0) return;
    Mutex_Lock(&pool.lock);
    if (all) CondVar_Broadcast(&pool.wake);
    else CondVar_Signal(&pool.wake);
    Mutex_Unlock(&pool.lock);
}

// Counts the job, then queues it on our deque (or runs it now if the deque is full)
static void Enqueue(Job j) {
    if (j.counter) atomic_fetch_add_explicit(&j.counter->pending, 1, memory_order_relaxed);
    if (!Push(tls_deque, j)) RunJob(j);
}

// Sleeps until woken. False once the pool is stopping and no work is left.
static bool Sleep(void) {
    bool keep_going = true;
    Mutex_Lock(&pool.lock);
    atomic_fetch_add_explicit(&pool.sleepers, 1, memory_order_seq_cst);
    if (AnyWork()) { /* a job came in meanwhile: go get it */ }
    else if (atomic_load_explicit(&pool.stopping, memory_order_relaxed)) keep_going = false;
    else CondVar_Wait(&pool.wake, &pool.lock);       // a spurious wake just loops round
    atomic_fetch_sub_explicit(&pool.sleepers, 1, memory_order_relaxed);
    Mutex_Unlock(&pool.lock);
    return keep_going;
}

// Counts this worker in or out of the ones looking for work
static void SetSpinning(bool *spinning, bool on) {
    if (*spinning == on) return;
    *spinning = on;
    if (on) atomic_fetch_add_explicit(&pool.spinning, 1, memory_order_seq_cst);
    else atomic_fetch_sub_explicit(&pool.spinning, 1, memory_order_seq_cst);
}

static void WorkerMain(void *arg) {
    tls_index = (int)(intptr_t)arg;
    tls_deque = &pool.deques[tls_index];
    tls_rng = (uint32_t)tls_index * 2654435761u + 1;
    bool spinning = false;
    int idle = 0;
    for (;;) {
        Job j;
        if (FindJob(&j)) {
            // The last one looking found work: there may be more, so wake a replacement
            // (who then does the same). This is how a burst of jobs wakes the pool.
            if (spinning) {
                SetSpinning(&spinning, false);
                if (atomic_load_explicit(&pool.spinning, memory_order_seq_cst) == 0) Wake(false);
            }
            RunJob(j);
            idle = 0;
            continue;
        }
        SetSpinning(&spinning, true);
        idle++;
        if (idle < SPIN_PAUSES) Thread_Pause();
        else if (idle < SPIN_YIELDS) Thread_Yield();
        else {
            SetSpinning(&spinning, false);      // before Sleep looks for work one last time
            if (!Sleep()) break;
            SetSpinning(&spinning, true);       // woken: go looking
            idle = 0;
        }
    }
}

// --- Public API --------------------------------------------------------------------------

void Jobs_Init(int workers) {
    if (atomic_load(&pool.running)) { Log_Error("Jobs_Init: already running"); return; }
    if (workers <= 0) workers = Thread_CpuCount() - 1;
    if (workers > MAX_WORKERS) workers = MAX_WORKERS;
    if (workers < 0) workers = 0;

    for (int i = 0; i <= workers; i++) {
        Deque *d = &pool.deques[i];
        atomic_store(&d->top, 0);
        atomic_store(&d->bottom, 0);
        d->top_seen = 0;
        d->slots = calloc(DEQUE_SIZE, sizeof(Slot));
        if (!d->slots) { Log_Error("Jobs_Init: out of memory"); abort(); }
    }
    Mutex_Init(&pool.lock);
    CondVar_Init(&pool.wake);
    atomic_store(&pool.sleepers, 0);
    atomic_store(&pool.spinning, 0);
    atomic_store(&pool.stopping, false);
    pool.workers = workers;
    tls_index = 0;
    tls_deque = &pool.deques[0];
    atomic_store(&pool.running, true);

    // A worker that fails to start just leaves its deque empty; nothing else changes
    pool.started = 0;
    for (int i = 0; i < workers; i++) {
        if (!Thread_Create(&pool.threads[i], WorkerMain, (void *)(intptr_t)(i + 1))) break;
        pool.started++;
    }
    Log_Info("Jobs: %d worker threads", pool.started);
}

void Jobs_Shutdown(void) {
    if (!atomic_load(&pool.running)) return;
    if (tls_deque != &pool.deques[0]) {
        Log_Error("Jobs_Shutdown: call it from the thread that called Jobs_Init");
        return;
    }
    // Help finish what is queued; the workers drain the rest before they stop
    Job j;
    while (FindJob(&j)) RunJob(j);

    Mutex_Lock(&pool.lock);
    atomic_store(&pool.stopping, true);
    CondVar_Broadcast(&pool.wake);
    Mutex_Unlock(&pool.lock);
    for (int i = 0; i < pool.started; i++) Thread_Join(&pool.threads[i]);
    // A worker can stop while another is still busy, so check for stragglers
    while (FindJob(&j)) RunJob(j);

    for (int i = 0; i <= pool.workers; i++) { free(pool.deques[i].slots); pool.deques[i].slots = NULL; }
    CondVar_Destroy(&pool.wake);
    Mutex_Destroy(&pool.lock);
    tls_deque = NULL;
    pool.workers = pool.started = 0;
    atomic_store(&pool.running, false);
}

bool Jobs_Running(void) { return atomic_load(&pool.running); }
int Jobs_WorkerCount(void) { return atomic_load(&pool.running) ? pool.workers : 0; }
int Jobs_ThreadIndex(void) { return tls_index; }
int Jobs_ThreadCount(void) { return Jobs_WorkerCount() + 1; }

void Jobs_Run(JobFn fn, void *data, JobCounter *counter) {
    if (!tls_deque) { fn(data); return; }       // not running, or a thread with no deque
    Enqueue((Job){ fn, data, counter });
    Wake(false);
}

void Jobs_Wait(JobCounter *counter) {
    if (!counter) return;
    int idle = 0;
    while (atomic_load_explicit(&counter->pending, memory_order_acquire) > 0) {
        Job j;
        if (FindJob(&j)) { RunJob(j); idle = 0; }
        else if (++idle < SPIN_PAUSES) Thread_Pause();
        else Thread_Yield();            // the last jobs are running elsewhere
    }
}

// --- Parallel for ------------------------------------------------------------------------

typedef struct { JobRangeFn fn; void *data; int begin, end; } RangeJob;

static void RunRange(void *p) {
    RangeJob *r = p;
    r->fn(r->data, r->begin, r->end, tls_index);
}

void Jobs_ParallelFor(int count, int min_batch, JobRangeFn fn, void *data) {
    if (count <= 0) return;
    if (min_batch < 1) min_batch = 1;
    if (!tls_deque || count <= min_batch) { fn(data, 0, count, tls_index); return; }

    // About BATCHES_PER_THREAD pieces per thread, but none under min_batch
    long long pieces = (long long)Jobs_ThreadCount() * BATCHES_PER_THREAD;
    long long size = ((long long)count + pieces - 1) / pieces;
    if (size < min_batch) size = min_batch;
    int batches = (int)(((long long)count + size - 1) / size);

    RangeJob jobs[MAX_THREADS * BATCHES_PER_THREAD];      // lives until Jobs_Wait returns
    JobCounter done = { 0 };
    for (int i = 1; i < batches; i++) {
        long long begin = i * size, end = begin + size;
        jobs[i] = (RangeJob){ fn, data, (int)begin, (int)(end < count ? end : count) };
        Enqueue((Job){ RunRange, &jobs[i], &done });
    }
    Wake(true);
    fn(data, 0, (int)(size < count ? size : count), tls_index);   // the first piece is ours
    Jobs_Wait(&done);
}
