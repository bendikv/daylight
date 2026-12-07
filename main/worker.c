#include "worker.h"
#include "events.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

enum { STACK = 12288, LINGER_MS = 2000 };
typedef struct job {
    struct job *next;
    void *owner, *payload;
    worker_routine_t work, done;
    worker_report_t report;
} job_t;
typedef struct { job_t *first, *last; } line_t;

static line_t waiting, finished;
static job_t *running;
static bool alive, watching;
static void (*tell)(const char *text, bool trouble);
static void (*changed)(void);
static void *unseen;
void worker_unseen(void *owner) { unseen = owner; }
void worker_attend(void (*lines)(const char *text, bool trouble), void (*moved)(void)) { tell = lines; changed = moved; }

#ifdef ESP_PLATFORM
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t bell;
static void lock(void) { portENTER_CRITICAL(&guard); }
static void unlock(void) { portEXIT_CRITICAL(&guard); }
#else
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bell = PTHREAD_COND_INITIALIZER;
static void lock(void) { pthread_mutex_lock(&guard); }
static void unlock(void) { pthread_mutex_unlock(&guard); }
#endif

static void join(line_t *line, job_t *job)
{
    job->next = NULL;
    if (line->last) line->last->next = job;
    else line->first = job;
    line->last = job;
}
static job_t *leave(line_t *line)
{
    job_t *job = line->first;
    if (!job) return NULL;
    line->first = job->next;
    if (!line->first) line->last = NULL;
    return job;
}

/* Takes the next job, waiting a while for one. NULL: the worker should leave,
   and has been marked as gone. */
static job_t *next_job(void)
{
#ifdef ESP_PLATFORM
    for (;;) {
        lock();
        job_t *job = running = leave(&waiting);
        unlock();
        if (job) return job;
        if (xSemaphoreTake(bell, pdMS_TO_TICKS(LINGER_MS)) == pdTRUE) continue;
        lock();
        bool idle = !waiting.first;
        if (idle) alive = false;
        unlock();
        if (idle) return NULL;
    }
#else
    lock();
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += LINGER_MS / 1000;
    while (!waiting.first)
        if (pthread_cond_timedwait(&bell, &guard, &until) == ETIMEDOUT && !waiting.first) {
            alive = false;
            unlock();
            return NULL;
        }
    job_t *job = running = leave(&waiting);
    unlock();
    return job;
#endif
}
#ifdef ESP_PLATFORM
static void serve(void *unused)
#else
static void *serve(void *unused)
#endif
{
    (void)unused;
    for (job_t *job; (job = next_job());) {
        job->work(job->payload);
        lock();
        running = NULL;
        join(&finished, job);
        unlock();
        events_post(EVENT_JOB);
    }
#ifdef ESP_PLATFORM
    vTaskDelete(NULL);
#else
    return NULL;
#endif
}
static bool start(void)
{
#ifdef ESP_PLATFORM
    if (!bell) bell = xSemaphoreCreateBinary();
    return bell && xTaskCreate(serve, "worker", STACK, NULL, 3, NULL) == pdPASS;
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, serve, NULL)) return false;
    pthread_detach(thread);
    return true;
#endif
}

/* On the UI thread: finish what the worker completed, in order. */
static void complete(unsigned which, void *user)
{
    (void)which;
    (void)user;
    for (;;) {
        lock();
        job_t *job = leave(&finished);
        unlock();
        if (!job) break;
        if (job->owner && job->done) job->done(job->payload);
        if ((!job->owner || job->owner == unseen) && job->report && tell) {
            char text[64] = "";
            bool trouble = job->report(job->payload, text, sizeof(text));
            if (text[0]) tell(text, trouble);
        }
        free(job->payload);
        free(job);
    }
    if (changed) changed();
}
bool worker_submit(void *owner, void *payload, worker_routine_t work, worker_routine_t done)
{
    return worker_submit_told(owner, payload, work, done, NULL);
}
bool worker_submit_told(void *owner, void *payload, worker_routine_t work, worker_routine_t done, worker_report_t report)
{
    if (!watching) watching = events_watch(EVENT_JOB, complete, NULL);
    job_t *job = watching ? calloc(1, sizeof(*job)) : NULL;
    if (!job) return false;
    job->owner = owner;
    job->payload = payload;
    job->work = work;
    job->done = done;
    job->report = report;
    lock();
    join(&waiting, job);
    bool needed = !alive;
    alive = true;
    unlock();
    if (needed && !start()) {
        /* Nobody will serve the line: take the job back out, whatever else joined. */
        lock();
        alive = false;
        job_t **at = &waiting.first, *before = NULL;
        while (*at && *at != job) {
            before = *at;
            at = &(*at)->next;
        }
        if (*at) {
            *at = job->next;
            if (waiting.last == job) waiting.last = before;
        }
        unlock();
        free(job);
        return false;
    }
#ifdef ESP_PLATFORM
    xSemaphoreGive(bell);
#else
    lock();
    pthread_cond_signal(&bell);
    unlock();
#endif
    if (changed) changed();
    return true;
}
void worker_cancel(void *owner)
{
    lock();
    for (job_t *job = waiting.first; job; job = job->next)
        if (job->owner == owner) job->owner = NULL;
    for (job_t *job = finished.first; job; job = job->next)
        if (job->owner == owner) job->owner = NULL;
    if (running && running->owner == owner) running->owner = NULL;
    unlock();
}
unsigned worker_backlog(void)
{
    unsigned count = 0;
    lock();
    for (job_t *job = waiting.first; job; job = job->next) ++count;
    if (running) ++count;
    unlock();
    return count;
}

/* Self-test: order, the finishing call on this thread, and cancelling. */
static int order[4], ran, finishes;
static void note_work(void *payload) { order[ran++] = *(int *)payload; }
static void note_done(void *payload) { finishes += *(int *)payload; }
static char told[24];
static bool told_trouble;
static unsigned moves;
static bool note_report(const void *payload, char *text, size_t capacity)
{
    snprintf(text, capacity, "job %d", *(const int *)payload);
    return true;
}
static void hear(const char *text, bool trouble) { snprintf(told, sizeof(told), "%s", text); told_trouble = trouble; }
static void moved(void) { ++moves; }
bool worker_selftest(char *message, size_t capacity)
{
#define NEED(condition, text) if (!(condition)) { snprintf(message, capacity, "Worker: %s", text); return false; }
    static int owner_a, owner_b;
    ran = finishes = 0;
    void (*usual_tell)(const char *, bool) = tell;
    void (*usual_changed)(void) = changed;
    worker_attend(hear, moved);
    told[0] = 0;
    moves = 0;
    for (int i = 1; i <= 3; ++i) {
        int *payload = malloc(sizeof(*payload));
        if (payload) *payload = i * 10;
        bool taken = payload && worker_submit_told(i == 2 ? (void *)&owner_b : (void *)&owner_a, payload, note_work, note_done,
                                                   i == 2 ? note_report : NULL);
        if (!taken) worker_attend(usual_tell, usual_changed);
        NEED(payload, "memory");
        NEED(taken, "a job is accepted");
    }
    worker_cancel(&owner_b);
    for (int waited = 0; waited < 400 && (worker_backlog() || ran < 3); ++waited) {
#ifdef ESP_PLATFORM
        vTaskDelay(pdMS_TO_TICKS(5));
#else
        usleep(5000);
#endif
    }
    NEED(ran == 3 && order[0] == 10 && order[1] == 20 && order[2] == 30, "jobs run in the order asked, cancelled or not");
    NEED(finishes == 0, "nothing finishes behind the UI thread's back");
    bool silent = !told[0];
    complete(EVENT_JOB, NULL);
    worker_attend(usual_tell, usual_changed);
    NEED(finishes == 40, "a cancelled owner is not called; the others are, once");
    NEED(silent && !strcmp(told, "job 20") && told_trouble, "a job that outlived its page reports its end");
    NEED(moves >= 4, "every job joining or leaving the line is announced");
    /* A page that waits out of sight is both finished for and reported. */
    void *usual_unseen = unseen;
    worker_attend(hear, moved);
    worker_unseen(&owner_a);
    told[0] = 0;
    finishes = 0;
    int *late = malloc(sizeof(*late));
    if (late) *late = 50;
    bool taken = late && worker_submit_told(&owner_a, late, note_work, note_done, note_report);
    if (!taken) free(late);
    for (int waited = 0; taken && waited < 400 && (worker_backlog() || ran < 4); ++waited) {
#ifdef ESP_PLATFORM
        vTaskDelay(pdMS_TO_TICKS(5));
#else
        usleep(5000);
#endif
    }
    complete(EVENT_JOB, NULL);
    worker_attend(usual_tell, usual_changed);
    worker_unseen(usual_unseen);
    NEED(taken && finishes == 50 && !strcmp(told, "job 50"), "a page out of sight is finished for and its news is told");
    snprintf(message, capacity, "Worker passed: one line, in order, finished on the UI thread, cancel respected, late ends reported.");
    return true;
#undef NEED
}
