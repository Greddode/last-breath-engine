#ifndef ENGINE_JOBS_H
#define ENGINE_JOBS_H
#include <stdatomic.h>
#include <stdbool.h>

// The job system: small pieces of work spread over every CPU core.
//
// A pool of worker threads (one per core, minus one for the main thread) takes jobs from
// per-thread queues; an idle worker steals from a busy one. Jobs are grouped by a
// JobCounter, which counts the ones still to finish: Jobs_Wait returns when it reaches
// zero, and while it waits it runs other jobs instead of sitting idle, so waiting from
// inside a job is fine and nested work never deadlocks.
//
//   Jobs_Init(0);                                    // once, at start
//   JobCounter done = { 0 };
//   for (...) Jobs_Run(fn, data, &done);
//   Jobs_Wait(&done);
//
//   Jobs_ParallelFor(count, 256, fn, data);          // the common case: split a range
//
// Without Jobs_Init (tools, tests, a server) everything still works: each job simply
// runs at once on the calling thread.
//
// Jobs must not block on each other except through Jobs_Wait. Idle workers sleep; they do
// not spin.

typedef void (*JobFn)(void *data);
// One batch of a parallel-for: items [begin, end). 'thread' is the running thread's index
// (0 = main thread, 1.. = workers), for per-thread scratch memory.
typedef void (*JobRangeFn)(void *data, int begin, int end, int thread);

typedef struct { atomic_int pending; } JobCounter;      // zero it before first use

void Jobs_Init(int workers);          // 0 = one per core minus one; capped at 63
void Jobs_Shutdown(void);             // finishes queued jobs, then stops the workers
bool Jobs_Running(void);
int  Jobs_WorkerCount(void);          // 0 when not running
int  Jobs_ThreadIndex(void);          // 0 = main (or any non-worker) thread, 1..N = workers
int  Jobs_ThreadCount(void);          // workers + 1: the size of a per-thread array

void Jobs_Run(JobFn fn, void *data, JobCounter *counter);      // counter may be NULL
void Jobs_Wait(JobCounter *counter);                            // runs other jobs meanwhile

// Calls fn over [0, count) in batches of at least min_batch items, on every thread, and
// returns when all are done. Runs inline when count <= min_batch or jobs are not running.
void Jobs_ParallelFor(int count, int min_batch, JobRangeFn fn, void *data);

#endif
