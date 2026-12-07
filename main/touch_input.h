#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void ui_configure_touch(lv_indev_t *pointer);
void ui_bind_tap(lv_obj_t *obj, lv_event_cb_t callback, void *user_data);
bool ui_touch_is_stationary(lv_obj_t *obj);
void ui_cancel_touch(void);
/* One observer receives each pointer sample before LVGL dispatches it. Pass NULL to stop. */
void ui_touch_watch(void (*watch)(lv_point_t point, bool pressed));
/* While asleep the next touch only wakes the device: the whole contact, until
   the finger lifts, reaches no object and turns no page. 0: awake. 1: the
   display is dimmed. 2: the display is off, and the panel is read 7 times a
   second instead of 31. Any thread may set it; returns the previous level. */
int ui_touch_set_asleep(int level);
/* How often the touch panel has been read; reset starts the count again. */
unsigned ui_touch_polls(bool reset);
/* Called on the LVGL thread when that touch lands. */
void ui_touch_on_wake(void (*woken)(void));
/* How many touches have been spent on waking. */
unsigned ui_touch_wakes(void);
/* Qualification only. The caller holds the display lock outside input dispatch. */
bool ui_check_pointer_idle(lv_indev_t *pointer);
bool ui_check_pointer_stroke(lv_indev_t *pointer, lv_point_t from, lv_point_t to);
/* A tap as it meets a dimmed display. True when it was spent on waking. */
bool ui_check_pointer_wake(lv_indev_t *pointer, lv_point_t at);
#ifdef __cplusplus
}
#endif
