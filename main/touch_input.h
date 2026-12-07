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
/* Qualification only. The caller holds the display lock outside input dispatch. */
bool ui_check_pointer_idle(lv_indev_t *pointer);
bool ui_check_pointer_stroke(lv_indev_t *pointer, lv_point_t from, lv_point_t to);
#ifdef __cplusplus
}
#endif
