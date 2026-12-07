#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The one background worker. Slow work (reading and writing files, hashing,
   decoding a picture) is queued here instead of each app starting a task of
   its own, so there is never more than one 12 KB stack for it, jobs run in
   the order they were asked for, and nothing polls for the result: the
   finishing call arrives on the UI thread through events.h.

   The task exists only while there is work. It is made for the first job and
   leaves two seconds after the last, giving its stack back. The stack is in
   internal RAM because a job may write to the internal flash, which a task
   with a PSRAM stack must not do. */

typedef void (*worker_routine_t)(void *job);

/* work(job) runs on the worker; then done(job) runs on the UI thread, unless
   owner was cancelled meanwhile; then job is freed. owner is any address that
   identifies the page asking. False when memory ran out: job is still the
   caller's. Call from the UI thread. */
bool worker_submit(void *owner, void *job, worker_routine_t work, worker_routine_t done);
/* The owner's page is gone: its jobs still run to the end (a save must not be
   lost) but done is not called. */
void worker_cancel(void *owner);
/* Jobs waiting or running. */
unsigned worker_backlog(void);
bool worker_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
