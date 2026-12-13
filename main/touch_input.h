#pragma once
#include "bezel.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
void ui_configure_touch(lv_indev_t *pointer);
void ui_bind_tap(lv_obj_t *obj, lv_event_cb_t callback, void *user_data);
bool ui_touch_is_stationary(lv_obj_t *obj);
/* A hold can allow finger movement while LVGL keeps this press on the control. */
bool ui_touch_is_target(lv_obj_t *obj);
void ui_cancel_touch(void);
/* A broken contact must never finish a gesture as though the finger lifted. */
typedef enum { STROKE_UP, STROKE_DOWN, STROKE_CANCEL } ui_stroke_t;
typedef void (*ui_stroke_cb_t)(lv_point_t point, ui_stroke_t event);
/* One observer receives each pointer sample before LVGL dispatches it. Pass NULL to stop. */
void ui_touch_watch(ui_stroke_cb_t watch);
/* A pinch can start when both fingers hit this canvas. The handler sees both
   positions, then NULL when either finger lifts. Pass NULL to unbind. */
void ui_touch_bind_pinch(lv_obj_t *canvas, void (*handler)(const lv_point_t points[2]));
/* The pointer driver publishes its physical contacts during the read callback.
   An invalid report never stands in for a confirmed release. */
enum { UI_TOUCH_CONTACTS_INVALID = 3 };
void ui_touch_note_contacts(const lv_point_t points[2], unsigned count);
/* The off-screen strip supplies samples. Voice release and cancellation
   can also arrive during a driver reset outside the current sample. */
void ui_touch_note_bezel(bool pressed, bezel_action_t action);
void ui_touch_on_bezel(void (*handler)(bezel_action_t action));
void ui_touch_cancel_bezel_start(void);
/* A stroke that starts at the left edge and runs right, as a way Back. begin
   is asked when a finger lands there; false leaves the touch alone. Once the
   stroke is under way nothing on the page is pressed any more, and track
   hears how far the finger has come and at what height. end hears whether it
   lifted far enough out. The stroke is left alone when what is under the
   finger follows the finger itself: a slider, a canvas, the keyboard, a list
   that scrolls sideways, or a page that slides (ui_touch_watch). */
typedef struct {
    bool (*begin)(void);
    void (*track)(int out, int y, bool far);
    void (*end)(bool far);
} ui_edge_t;
void ui_touch_edge(const ui_edge_t *edge);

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
/* Inspect a held stroke, then return to its start before releasing. */
bool ui_check_pointer_return(lv_indev_t *pointer, lv_point_t from, lv_point_t to, void (*inspect)(void *), void *context);
bool ui_check_pointer_pinch(lv_indev_t *pointer, const lv_point_t from[2], const lv_point_t to[2]);
/* A tap as it meets a dimmed display. True when it was spent on waking. */
bool ui_check_pointer_wake(lv_indev_t *pointer, lv_point_t at);
#ifdef __cplusplus
}
#endif
