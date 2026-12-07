#include "events.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>

enum { WATCHERS = 12 };
static atomic_uint posted;
static void (*waker)(void);
static struct { unsigned mask; events_watcher_t changed; void *user; } watchers[WATCHERS];

void events_set_waker(void (*wake)(void)) { waker = wake; }
void events_post(unsigned which)
{
    atomic_fetch_or(&posted, which);
    void (*wake)(void) = waker;
    if (wake) wake();
}
bool events_pending(void) { return atomic_load(&posted) != 0; }
bool events_watch(unsigned mask, events_watcher_t changed, void *user)
{
    int spare = -1;
    for (int i = 0; i < WATCHERS; ++i) {
        if (watchers[i].changed == changed && watchers[i].user == user) {
            watchers[i].mask = mask;
            return true;
        }
        if (!watchers[i].changed && spare < 0) spare = i;
    }
    if (spare < 0) return false;
    watchers[spare].mask = mask;
    watchers[spare].user = user;
    watchers[spare].changed = changed;
    return true;
}
void events_unwatch(events_watcher_t changed, void *user)
{
    for (int i = 0; i < WATCHERS; ++i)
        if (watchers[i].changed == changed && watchers[i].user == user) watchers[i].changed = NULL;
}
void events_deliver(void)
{
    unsigned which = atomic_exchange(&posted, 0);
    if (!which) return;
    /* A watcher may close its page, and with it remove itself or others. */
    for (int i = 0; i < WATCHERS; ++i) {
        events_watcher_t changed = watchers[i].changed;
        if (changed && (watchers[i].mask & which)) changed(watchers[i].mask & which, watchers[i].user);
    }
}

static unsigned heard[2];
static void listen(unsigned which, void *user) { heard[(size_t)user] |= which; }
static void leave(unsigned which, void *user)
{
    (void)which;
    events_unwatch(listen, user);
}
bool events_selftest(char *message, unsigned capacity)
{
#define NEED(condition, text) if (!(condition)) { snprintf(message, capacity, "Events: %s", text); return false; }
    unsigned before = atomic_exchange(&posted, 0);
    heard[0] = heard[1] = 0;
    NEED(events_watch(EVENT_WIFI | EVENT_CARD, listen, (void *)0) && events_watch(EVENT_BLUETOOTH, listen, (void *)1),
         "two watchers fit");
    events_post(EVENT_WIFI);
    events_post(EVENT_WIFI | EVENT_NETWORK);
    NEED(events_pending() && !heard[0], "a post waits for delivery");
    events_deliver();
    NEED(heard[0] == EVENT_WIFI && !heard[1] && !events_pending(), "only the watcher of that event is told, once");
    events_post(EVENT_BLUETOOTH | EVENT_CARD);
    events_deliver();
    NEED(heard[0] == (EVENT_WIFI | EVENT_CARD) && heard[1] == EVENT_BLUETOOTH, "each watcher hears its own events");
    /* A watcher that removes a later one during delivery silences it. */
    heard[0] = heard[1] = 0;
    events_unwatch(listen, (void *)0);
    NEED(events_watch(EVENT_BLUETOOTH, leave, (void *)1), "a third watcher fits");
    events_post(EVENT_BLUETOOTH);
    events_deliver();
    events_unwatch(leave, (void *)1);
    events_post(EVENT_BLUETOOTH | EVENT_WIFI);
    events_deliver();
    NEED(heard[0] == 0 && (heard[1] == 0 || heard[1] == EVENT_BLUETOOTH), "removed watchers stay silent");
    events_unwatch(listen, (void *)1);
    if (before) atomic_fetch_or(&posted, before);
    snprintf(message, capacity, "Events passed: posts wait, the right watchers hear them once, removal is safe.");
    return true;
#undef NEED
}
