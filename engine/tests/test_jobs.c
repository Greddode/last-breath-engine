#include "test.h"
#include "engine/jobs.h"
#include <stdlib.h>

// --- helpers ---

static void Increment(void *p) { atomic_fetch_add((atomic_int *)p, 1); }

typedef struct { atomic_int *marks; atomic_int bad_index; } MarkData;

// Marks every item it is given, and checks the thread index it was handed
static void MarkRange(void *p, int begin, int end, int thread) {
    MarkData *m = p;
    if (thread < 0 || thread >= Jobs_ThreadCount() || thread != Jobs_ThreadIndex())
        atomic_fetch_add(&m->bad_index, 1);
    for (int i = begin; i < end; i++) atomic_fetch_add(&m->marks[i], 1);
}

// ParallelFor over 'count' items: true if every item was visited exactly once
static bool EachOnce(int count, int min_batch) {
    MarkData m = { calloc((size_t)count + 1, sizeof(atomic_int)), 0 };
    Jobs_ParallelFor(count, min_batch, MarkRange, &m);
    bool ok = atomic_load(&m.bad_index) == 0;
    for (int i = 0; i < count; i++) if (atomic_load(&m.marks[i]) != 1) ok = false;
    free(m.marks);
    return ok;
}

// --- inline mode: no Jobs_Init ---

TEST(inline_without_init) {
    CHECK(!Jobs_Running());
    CHECK_EQ_INT(Jobs_WorkerCount(), 0);
    CHECK_EQ_INT(Jobs_ThreadCount(), 1);
    CHECK_EQ_INT(Jobs_ThreadIndex(), 0);
    atomic_int n = 0;
    JobCounter c = { 0 };
    Jobs_Run(Increment, &n, &c);
    CHECK_EQ_INT(atomic_load(&n), 1);          // ran at once, before any wait
    Jobs_Wait(&c);
    Jobs_Wait(NULL);
    CHECK(EachOnce(1000, 16));
    CHECK(EachOnce(0, 16));
}

// --- with workers ---

#define MANY 100000
static atomic_int flags[MANY];

TEST(every_job_runs_once) {
    for (int i = 0; i < MANY; i++) atomic_store(&flags[i], 0);
    JobCounter c = { 0 };
    for (int i = 0; i < MANY; i++) Jobs_Run(Increment, &flags[i], &c);
    Jobs_Wait(&c);
    CHECK_EQ_INT(atomic_load(&c.pending), 0);
    int wrong = 0;
    for (int i = 0; i < MANY; i++) if (atomic_load(&flags[i]) != 1) wrong++;
    CHECK_EQ_INT(wrong, 0);
}

// A tree of jobs: each spawns children and waits on them from inside a job
typedef struct { int depth; atomic_int *leaves; } Node;

static void Tree(void *p) {
    Node *n = p;
    if (n->depth == 0) { atomic_fetch_add(n->leaves, 1); return; }
    Node kids[4];
    JobCounter c = { 0 };
    for (int i = 0; i < 4; i++) {
        kids[i] = (Node){ n->depth - 1, n->leaves };
        Jobs_Run(Tree, &kids[i], &c);
    }
    Jobs_Wait(&c);
}

TEST(nested_jobs) {
    for (int round = 0; round < 20; round++) {
        atomic_int leaves = 0;
        Node root = { 7, &leaves };                 // 4^7 = 16384 leaves
        JobCounter c = { 0 };
        Jobs_Run(Tree, &root, &c);
        Jobs_Wait(&c);
        CHECK_EQ_INT(atomic_load(&leaves), 16384);
    }
}

// A job that runs a parallel-for, so waits on it, inside a job
typedef struct { atomic_int ok; } WaitData;

static void JobWithParallelFor(void *p) {
    WaitData *w = p;
    if (EachOnce(5000, 10)) atomic_fetch_add(&w->ok, 1);
}

TEST(wait_inside_job) {
    WaitData w = { 0 };
    JobCounter c = { 0 };
    for (int i = 0; i < 32; i++) Jobs_Run(JobWithParallelFor, &w, &c);
    Jobs_Wait(&c);
    CHECK_EQ_INT(atomic_load(&w.ok), 32);
}

#define SUM_COUNT 10000000
typedef struct { const int *values; long long partial[64]; } SumData;

static void SumRange(void *p, int begin, int end, int thread) {
    SumData *s = p;
    long long sum = 0;
    for (int i = begin; i < end; i++) sum += s->values[i];
    s->partial[thread] += sum;                      // one batch at a time per thread
}

TEST(parallel_for_sum) {
    int *values = malloc(SUM_COUNT * sizeof(int));
    long long serial = 0;
    for (int i = 0; i < SUM_COUNT; i++) { values[i] = (int)((long long)i * 7919 % 1000) - 500; serial += values[i]; }
    for (int round = 0; round < 3; round++) {
        SumData s = { values, { 0 } };
        Jobs_ParallelFor(SUM_COUNT, 4096, SumRange, &s);
        long long total = 0;
        for (int t = 0; t < 64; t++) total += s.partial[t];
        CHECK_EQ_INT(total, serial);
    }
    free(values);
}

TEST(parallel_for_sizes) {
    CHECK(EachOnce(0, 64));
    CHECK(EachOnce(1, 64));
    CHECK(EachOnce(63, 64));
    CHECK(EachOnce(64, 64));
    CHECK(EachOnce(65, 64));
    CHECK(EachOnce(1000, 1));
    CHECK(EachOnce(1000, 0));                       // treated as 1
    CHECK(EachOnce(100003, 7));
}

// Records the thread each job ran on
typedef struct { atomic_int bad; atomic_int seen[64]; } IndexData;

static void RecordIndex(void *p) {
    IndexData *d = p;
    int t = Jobs_ThreadIndex();
    if (t < 0 || t >= Jobs_ThreadCount()) atomic_fetch_add(&d->bad, 1);
    else atomic_fetch_add(&d->seen[t], 1);
    for (volatile int i = 0; i < 2000; i++) {}      // long enough for workers to join in
}

TEST(thread_indices) {
    CHECK_EQ_INT(Jobs_ThreadIndex(), 0);
    IndexData d = { 0 };
    JobCounter c = { 0 };
    for (int i = 0; i < 20000; i++) Jobs_Run(RecordIndex, &d, &c);
    Jobs_Wait(&c);
    CHECK_EQ_INT(atomic_load(&d.bad), 0);
    int total = 0;
    for (int t = 0; t < 64; t++) total += atomic_load(&d.seen[t]);
    CHECK_EQ_INT(total, 20000);
}

TEST(shutdown_finishes_queued_jobs) {
    atomic_int n = 0;
    for (int i = 0; i < 3000; i++) Jobs_Run(Increment, &n, NULL);   // never waited on
    Jobs_Shutdown();
    CHECK(!Jobs_Running());
    CHECK_EQ_INT(atomic_load(&n), 3000);
}

TEST(init_again) {
    Jobs_Init(3);
    CHECK(Jobs_Running());
    CHECK_EQ_INT(Jobs_WorkerCount(), 3);
    CHECK_EQ_INT(Jobs_ThreadCount(), 4);
    every_job_runs_once();
    nested_jobs();
    Jobs_Shutdown();

    Jobs_Init(1);                                   // one worker: stealing has one victim
    CHECK(EachOnce(100000, 100));
    nested_jobs();
    Jobs_Shutdown();
    CHECK(!Jobs_Running());
    CHECK_EQ_INT(Jobs_ThreadCount(), 1);

    Jobs_Init(1000);                                // capped
    CHECK_EQ_INT(Jobs_WorkerCount(), 63);
    Jobs_Shutdown();
}

int main(void) {
    RUN(inline_without_init);
    Jobs_Init(0);
    printf("  (%d workers)\n", Jobs_WorkerCount());
    CHECK(Jobs_Running());
    RUN(every_job_runs_once);
    RUN(nested_jobs);
    RUN(wait_inside_job);
    RUN(parallel_for_sum);
    RUN(parallel_for_sizes);
    RUN(thread_indices);
    RUN(shutdown_finishes_queued_jobs);
    RUN(init_again);
    return TEST_RESULT();
}
