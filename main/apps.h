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
} app_host_t;

/* The host that draws an app; NULL for the shell's own pages and unknown numbers. */
const app_host_t *apps_host(unsigned id);
/* False when two hosts claim one number, or a Library app has no host. */
bool apps_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
