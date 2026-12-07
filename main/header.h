#pragma once
#include "lvgl.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The one header: every page below Home has the same 42-pixel row with the
   same things in the same places, left to right:

     [<] Title ............ [action] [action]  Wi-Fi Bluetooth battery  [icon]

   Back is always the first 49 pixels. The status icons are always there and
   always end at the same place, so the eye finds them without looking. A page
   has room for two actions; they shrink to the small font before the title
   gives way, and the title ends in dots before anything overlaps. */

enum { HEADER_TALL = 42 };

typedef struct {
    const char *text; /* NULL leaves the slot empty */
    int fill, ink;    /* kit colours */
    lv_event_cb_t tapped;
    void *user;
} header_action_t;

typedef struct {
    const char *title;
    lv_event_cb_t back; /* what the back button does */
    void *back_user;
    header_action_t action[2];
    unsigned app; /* the app whose small icon closes the row, or 0 */
    bool clock;   /* keep room for the time of day at the right */
} header_t;

typedef struct {
    lv_obj_t *back, *title, *action[2], *status, *clock;
} header_parts_t;

header_parts_t header_create(lv_obj_t *parent, const header_t *header);

#ifdef __cplusplus
}
#endif
