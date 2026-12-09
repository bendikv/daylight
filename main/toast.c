#include "toast.h"
#include "keyboard.h"
#include "kit.h"
#include <stdio.h>

enum { STAY_MS = 2800, WAIT_MS = 400, PATIENCE_MS = 350, STEP_MS = 110, STEP_PX = 32, RUNNER = 64 };
static struct {
    char text[128];
    toast_kind_t kind;
    lv_obj_t *bar, *runner;
    lv_timer_t *clock, *pace;
    bool busy;
    int at;
} toast;

static void forget_bar(lv_event_t *event) { (void)event; toast.bar = NULL; }
static void forget_runner(lv_event_t *event) { (void)event; toast.runner = NULL; }
/* The line takes no touches: what is under it can still be pressed, and
   pressing anything is the sign that the line has been seen. */
static void pressed(lv_event_t *event) { (void)event; toast_dismiss(); }
static void listen(bool on)
{
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) continue;
        lv_indev_remove_event_cb_with_user_data(in, pressed, &toast);
        if (on) lv_indev_add_event_cb(in, pressed, LV_EVENT_PRESSED, &toast);
    }
}
static void due(lv_timer_t *timer);
static void wait_for(uint32_t milliseconds)
{
    if (!toast.clock) toast.clock = lv_timer_create(due, milliseconds, NULL);
    if (!toast.clock) return;
    lv_timer_set_period(toast.clock, milliseconds);
    lv_timer_reset(toast.clock);
    lv_timer_resume(toast.clock);
}
static void put_up(void)
{
    if (toast.bar) lv_obj_delete(toast.bar);
    /* A card with a mark for the kind of news, then the line itself. */
    toast.bar = kit_box(lv_layer_top(), 8, 206, 304, 28, KIT_RAISED);
    kit_bevel(toast.bar);
    lv_obj_add_event_cb(toast.bar, forget_bar, LV_EVENT_DELETE, NULL);
    listen(true);
    kit_box(toast.bar, 9, 10, 6, 6, toast.kind == TOAST_WARN ? KIT_YELLOW : KIT_SKY);
    /* A long line is set in the small type rather than cut short. */
    lv_point_t size;
    lv_text_get_size(&size, toast.text, KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool fits = size.x <= 272;
    kit_fitted(toast.bar, 23, fits ? 6 : 9, 272, toast.text, fits ? KIT_BODY : KIT_SMALL, KIT_PAPER);
    wait_for(STAY_MS);
}
static void due(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    if (!toast.text[0]) return;
    if (toast.bar) toast_dismiss();
    else if (keyboard_is_open()) wait_for(WAIT_MS);
    else put_up();
}
void toast_show(toast_kind_t kind, const char *text)
{
    if (!text || !text[0]) return;
    snprintf(toast.text, sizeof(toast.text), "%s", text);
    toast.kind = kind;
    if (keyboard_is_open()) {
        if (toast.bar) lv_obj_delete(toast.bar);
        wait_for(WAIT_MS);
    } else put_up();
}
const char *toast_text(void) { return toast.text; }
void toast_dismiss(void)
{
    toast.text[0] = 0;
    listen(false);
    if (toast.bar) lv_obj_delete(toast.bar);
    if (toast.clock) lv_timer_pause(toast.clock);
}

static void run(lv_timer_t *timer)
{
    if (!toast.busy) {
        if (toast.runner) lv_obj_delete(toast.runner);
        lv_timer_pause(timer);
        return;
    }
    if (!toast.runner) {
        toast.runner = kit_box(lv_layer_top(), 0, 0, RUNNER, 2, KIT_YELLOW);
        lv_obj_add_event_cb(toast.runner, forget_runner, LV_EVENT_DELETE, NULL);
        toast.at = 0;
        lv_timer_set_period(timer, STEP_MS);
    } else toast.at = (toast.at + STEP_PX) % (320 + RUNNER);
    lv_obj_move_foreground(toast.runner);
    lv_obj_set_x(toast.runner, toast.at - RUNNER);
}
void toast_working(bool busy)
{
    if (busy == toast.busy) return;
    toast.busy = busy;
    if (!busy) {
        if (toast.runner) lv_obj_delete(toast.runner);
        if (toast.pace) lv_timer_pause(toast.pace);
        return;
    }
    /* Most jobs are over before anyone could look up. */
    if (!toast.pace) toast.pace = lv_timer_create(run, PATIENCE_MS, NULL);
    if (!toast.pace) return;
    lv_timer_set_period(toast.pace, PATIENCE_MS);
    lv_timer_reset(toast.pace);
    lv_timer_resume(toast.pace);
}
bool toast_working_shown(void) { return toast.runner != NULL; }
