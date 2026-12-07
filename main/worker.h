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
/* The same, for a job whose end is worth knowing about after its page was
   left, such as a save. report then runs on the UI thread in place of done
   and writes one line ("Saved", or what went wrong), returning true when the
   news is bad; leaving text empty says nothing. */
typedef bool (*worker_report_t)(const void *job, char *text, size_t capacity);
bool worker_submit_told(void *owner, void *job, worker_routine_t work, worker_routine_t done, worker_report_t report);
/* tell receives those lines; changed is called on the UI thread whenever a
   job joins or leaves the line. Either may be NULL. */
void worker_attend(void (*tell)(const char *text, bool trouble), void (*changed)(void));
/* The owner's page is gone: its jobs still run to the end (a save must not be
   lost) but done is not called; what worker_submit_told was given is. */
void worker_cancel(void *owner);
/* The owner's page is kept out of sight (NULL: none is). Its jobs end as
   usual, and what worker_submit_told was given is told as well. */
void worker_unseen(void *owner);
/* Jobs waiting or running. */
unsigned worker_backlog(void);
bool worker_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
