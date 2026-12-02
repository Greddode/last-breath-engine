// Job system benchmark (not a test; run it by hand on a Release build):
//     ./build-release/engine/tests/bench_jobs
// Times 1M empty jobs (all queued by the main thread, then queued by 1000 parent jobs
// spread over the pool) and a parallel-for over 10M floats; inline (no Jobs_Init, one
// thread) and with 1, 2, 4... workers up to one per core.
#include "engine/jobs.h"
#include "engine/thread.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define JOBS 1000000
#define FLOATS 10000000
#define ROUNDS 5

static double Now(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void Empty(void *data) { (void)data; }

static void Work(void *data, int begin, int end, int thread) {
    (void)thread;
    float *v = data;
    for (int i = begin; i < end; i++) v[i] = sqrtf(v[i] + 1.0f) * 1.0001f;
}

// 1000 parent jobs, each queuing 1000 empty ones: the jobs are made on every thread
static void Parent(void *data) {
    JobCounter *c = data;
    for (int i = 0; i < JOBS / 1000; i++) Jobs_Run(Empty, NULL, c);
}

static double TimeSpreadJobs(void) {
    double best = 1e9;
    for (int r = 0; r < ROUNDS; r++) {
        JobCounter parents = { 0 }, children = { 0 };
        double t = Now();
        for (int i = 0; i < 1000; i++) Jobs_Run(Parent, &children, &parents);
        Jobs_Wait(&parents);
        Jobs_Wait(&children);
        t = (Now() - t) * 1000.0;
        if (t < best) best = t;
    }
    return best;
}

// Best of a few rounds, in milliseconds. All 1M jobs are queued by the main thread.
static double TimeEmptyJobs(void) {
    double best = 1e9;
    for (int r = 0; r < ROUNDS; r++) {
        JobCounter c = { 0 };
        double t = Now();
        for (int i = 0; i < JOBS; i++) Jobs_Run(Empty, NULL, &c);
        Jobs_Wait(&c);
        t = (Now() - t) * 1000.0;
        if (t < best) best = t;
    }
    return best;
}

static double TimeParallelFor(float *v) {
    double best = 1e9;
    for (int r = 0; r < ROUNDS; r++) {
        double t = Now();
        Jobs_ParallelFor(FLOATS, 4096, Work, v);
        t = (Now() - t) * 1000.0;
        if (t < best) best = t;
    }
    return best;
}

static void Row(const char *name, float *v, double base_for) {
    double jobs = TimeEmptyJobs(), spread = TimeSpreadJobs(), pf = TimeParallelFor(v);
    printf("%-12s %8.1f ms %6.1f ns/job %8.1f ms %6.1f ns/job %8.2f ms  x%.2f\n", name,
           jobs, jobs * 1e6 / JOBS, spread, spread * 1e6 / JOBS, pf, base_for / pf);
}

int main(void) {
    int cores = Thread_CpuCount();
    float *v = malloc(FLOATS * sizeof(float));
    for (int i = 0; i < FLOATS; i++) v[i] = (float)(i % 1000);
    printf("%d logical cores. Best of %d rounds.\n", cores, ROUNDS);
    printf("%-12s %22s %24s %24s\n", "", "1M jobs, one producer", "1M jobs, all producing",
           "parallel-for 10M");

    double base = TimeParallelFor(v);
    Row("inline", v, base);
    for (int w = 1; ; w *= 2) {
        if (w >= cores - 1) w = cores - 1;
        if (w < 1) break;
        Jobs_Init(w);
        char name[32];
        snprintf(name, sizeof name, "%d threads", w + 1);
        Row(name, v, base);
        Jobs_Shutdown();
        if (w == cores - 1) break;
    }
    free(v);
    return 0;
}
