#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Services say when something changed, and the pages that show it are told
   at once. No page asks a service every few hundred milliseconds whether
   anything happened.

   A service posts from its own task. The main loop wakes, takes the display
   lock and delivers: watchers always run on the UI thread, where they may
   touch LVGL. Several posts before a delivery arrive as one call. */

enum {
    EVENT_WIFI = 1,      /* wf_read() would return something new */
    EVENT_BLUETOOTH = 2, /* dl_ble_snapshot() would */
    EVENT_CARD = 4,      /* the SD card was mounted, removed or failed */
    EVENT_NETWORK = 8,   /* a network check, transfer or phone test moved on */
    EVENT_JOB = 16,      /* a background job made progress or finished (worker.h) */
    EVENT_UPDATE = 32    /* netupdate_view() would return something new */
};

typedef void (*events_watcher_t)(unsigned which, void *user);

/* From any task, but not from an interrupt or inside a critical section. */
void events_post(unsigned which);
/* The rest is for the UI thread. One watcher per (function, user) pair. */
bool events_watch(unsigned mask, events_watcher_t changed, void *user);
void events_unwatch(events_watcher_t changed, void *user);
bool events_pending(void);
/* Calls the watchers of everything posted since the last delivery. */
void events_deliver(void);
/* How a post wakes the thread that delivers. */
void events_set_waker(void (*wake)(void));
bool events_selftest(char *message, unsigned capacity);

#ifdef __cplusplus
}
#endif
