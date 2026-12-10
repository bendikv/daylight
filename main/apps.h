#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The app registry. Every Library app belongs to a host: the module that
   draws it. The shell opens, closes and sends Back to an app through its host
   and knows no app by number. A new app is one host in its own file and one
   line in apps.c. */
typedef struct {
    /* True for the Library numbers this host draws. */
    bool (*serves)(unsigned id);
    /* Draws the app into content, the 320x198 area under the header. launch
       opens another app by number. */
    void (*open)(unsigned id, lv_obj_t *content, void (*launch)(uint8_t id));
    /* Called before content is deleted: stop timers, drop object pointers. */
    void (*close)(void);
    /* Back was pressed. True when the app went back one step inside itself. */
    bool (*back)(void);
    /* Optional. The app is being left for Home. True and it stays as it is,
       out of sight, and is shown again when it is next opened: the same page
       at the same place, with what was typed. It may be closed at any time
       while it waits. Absent or false,
       the app is closed, as on Back: right for an app that would go on making
       sound, using a radio or running a program unseen. */
    bool (*keep)(void);
    /* Optional. Called after kept content becomes visible again. */
    void (*resume)(void);
    /* Optional. The owner of this host's worker jobs. While the app waits out
       of sight, what its jobs have to tell is shown as a notice. */
    void *jobs;
} app_host_t;

/* The host that draws an app; NULL for the shell's own pages and unknown numbers. */
const app_host_t *apps_host(unsigned id);
/* False when two hosts claim one number, or a Library app has no host. */
bool apps_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
