#include "touch_input.h"
#include "app_list.h"
#include "lvgl_private.h"
#include <stdatomic.h>

// The CoreS3 has a single touch surface. Keep the first point for the entire
// contact, even when the finger slowly crosses several samples or changes direction.
enum { SLOP = 9, CONTACT_MS = 16, IDLE_MS = 32, DARK_MS = 150 };
/* The edge stroke: where it may start, when it takes the touch, how far is far enough. */
enum { EDGE_WIDTH = 16, EDGE_TAKE = 12, EDGE_FAR = 60 };
static lv_indev_read_cb_t read_pointer;
static lv_point_t origin;
static bool down, canceled;
static lv_obj_t *target;
static void (*watcher)(lv_point_t point, bool pressed);
static atomic_int asleep;
static bool waking;
static unsigned wakes;
static atomic_uint polls;
static uint32_t period = IDLE_MS;
static void (*woken)(void);

int ui_touch_set_asleep(int level) { return atomic_exchange(&asleep, level); }
unsigned ui_touch_polls(bool reset) { return reset ? atomic_exchange(&polls, 0) : atomic_load(&polls); }
void ui_touch_on_wake(void (*callback)(void)) { woken = callback; }
unsigned ui_touch_wakes(void) { return wakes; }

static const ui_edge_t *edge;
static enum { EDGE_NONE, EDGE_MAYBE, EDGE_HELD } edging;
static bool edge_far;
void ui_touch_edge(const ui_edge_t *handlers) { edge = handlers; edging = EDGE_NONE; }
/* True when obj or something it sits in moves with a dragging finger. */
static bool follows_finger(lv_obj_t *obj)
{
    for (; obj; obj = lv_obj_get_parent(obj)) {
        if (lv_obj_check_type(obj, &lv_slider_class)) return true;
        if (lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_dir(obj) & LV_DIR_HOR) &&
            (lv_obj_get_scroll_left(obj) > 0 || lv_obj_get_scroll_right(obj) > 0)) return true;
        for (uint32_t i = 0, n = lv_obj_get_event_count(obj); i < n; ++i) {
            lv_event_code_t wanted = lv_obj_get_event_dsc(obj, i)->filter & ~LV_EVENT_PREPROCESS;
            if (wanted == LV_EVENT_PRESSING || wanted == LV_EVENT_ALL) return true;
        }
    }
    return false;
}

void ui_touch_watch(void (*watch)(lv_point_t point, bool pressed))
{
    watcher = watch;
}

void ui_cancel_touch(void)
{
    canceled = true;
    target = NULL;
    app_list_cancel_drag();
}

static void sample(lv_indev_t *pointer, lv_indev_data_t *data)
{
    read_pointer(pointer, data);
    atomic_fetch_add(&polls, 1);
    bool touched = data->state == LV_INDEV_STATE_PRESSED;
    bool pressed = touched;
    if (edging == EDGE_HELD) {
        /* The stroke has the touch. LVGL sees no finger until this one lifts. */
        if (touched) {
            int out = data->point.x - origin.x;
            edge_far = out >= EDGE_FAR;
            if (edge && edge->track) edge->track(out, data->point.y, edge_far);
        } else {
            edging = EDGE_NONE;
            if (edge && edge->end) edge->end(edge_far);
        }
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    /* A touch on a dimmed or dark display brightens it and does nothing else.
       LVGL sees no press for as long as that finger stays down. */
    if (pressed && !down && !waking && atomic_exchange(&asleep, 0)) {
        waking = true;
        ++wakes;
        lv_display_trigger_activity(NULL);
        if (woken) woken();
    }
    if (waking) {
        waking = pressed;
        pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
    if (pressed && !down) {
        origin = data->point;
        canceled = false;
        target = NULL;
        edging = edge && !watcher && origin.x <= EDGE_WIDTH && edge->begin && edge->begin() ? EDGE_MAYBE : EDGE_NONE;
    } else if (down) {
        int dx = data->point.x - origin.x, dy = data->point.y - origin.y;
        if (dx * dx + dy * dy > SLOP * SLOP) canceled = true;
        if (!pressed) edging = EDGE_NONE;
        if (edging == EDGE_MAYBE) {
            int rise = dy < 0 ? -dy : dy;
            if (rise > EDGE_TAKE && rise >= dx) edging = EDGE_NONE; /* a list being scrolled */
            else if (dx >= EDGE_TAKE && dx >= 2 * rise) {
                if (follows_finger(pointer->pointer.act_obj)) edging = EDGE_NONE;
                else {
                    edging = EDGE_HELD;
                    edge_far = false;
                    ui_cancel_touch();
                    lv_indev_wait_release(pointer);
                    data->state = LV_INDEV_STATE_RELEASED;
                    if (edge->track) edge->track(dx, data->point.y, false);
                    down = false;
                    return;
                }
            }
        }
    }
    /* Read often under a finger, less often without one, seldom in the dark. */
    uint32_t wanted = touched ? CONTACT_MS : atomic_load(&asleep) == 2 ? DARK_MS : IDLE_MS;
    if (wanted != period && lv_indev_get_mode(pointer) == LV_INDEV_MODE_TIMER) {
        lv_timer_set_period(lv_indev_get_read_timer(pointer), wanted);
        period = wanted;
    }
    down = pressed;
    // A page that follows the finger needs every sample; LVGL only reports
    // press and release at the input-device level.
    if (watcher) watcher(data->point, pressed);
}

void ui_configure_touch(lv_indev_t *pointer)
{
    if (!pointer || lv_indev_get_read_cb(pointer) == sample) return;
    read_pointer = lv_indev_get_read_cb(pointer);
    if (!read_pointer) return;
    lv_indev_set_scroll_limit(pointer, SLOP);
    lv_indev_set_scroll_throw(pointer, 14);
    lv_indev_set_long_press_time(pointer, 550);
    if (lv_indev_get_mode(pointer) == LV_INDEV_MODE_TIMER)
        lv_timer_set_period(lv_indev_get_read_timer(pointer), period = IDLE_MS);
    lv_indev_set_read_cb(pointer, sample);
}

/* Qualification uses the installed pointer, its normal guard and LVGL's real
   hit-testing/release path. Only the underlying coordinate reader is swapped. */
static lv_point_t check_point;
static lv_indev_state_t check_state;
static void read_check_point(lv_indev_t *pointer, lv_indev_data_t *data)
{
    (void)pointer;
    data->point=check_point;
    data->state=check_state;
    data->continue_reading=false;
}

bool ui_check_pointer_idle(lv_indev_t *pointer)
{
    if(!pointer || lv_indev_active() || lv_indev_get_read_cb(pointer)!=sample ||
       !read_pointer || read_pointer==read_check_point || down || lv_indev_get_state(pointer)==LV_INDEV_STATE_PRESSED)
        return false;
    lv_indev_data_t real={0};
    read_pointer(pointer,&real);
    if(real.state!=LV_INDEV_STATE_PRESSED)return true;
    lv_indev_wait_release(pointer);
    ui_cancel_touch();
    return false;
}

/* A check's stroke is not the owner's touch: whether it meets a dimmed
   display is said by the check, and the real setting comes back afterwards. */
static bool check_stroke(lv_indev_t *pointer, lv_point_t from, lv_point_t to, bool dimmed)
{
    if(!ui_check_pointer_idle(pointer))return false;
    int really=atomic_exchange(&asleep,dimmed);
    lv_indev_read_cb_t original=read_pointer;
    lv_point_t previous;
    lv_indev_get_point(pointer,&previous);
    read_pointer=read_check_point;
    check_state=LV_INDEV_STATE_PRESSED;
    for(int i=0;i<=8;i++) {
        check_point.x=from.x+(to.x-from.x)*i/8;
        check_point.y=from.y+(to.y-from.y)*i/8;
        lv_indev_read(pointer);
    }
    check_state=LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
    check_point=previous;
    lv_indev_read(pointer);
    read_pointer=original;
    atomic_store(&asleep,really);
    return !down && lv_indev_get_state(pointer)==LV_INDEV_STATE_RELEASED;
}
bool ui_check_pointer_stroke(lv_indev_t *pointer, lv_point_t from, lv_point_t to)
{
    return check_stroke(pointer,from,to,false);
}
bool ui_check_pointer_wake(lv_indev_t *pointer, lv_point_t at)
{
    unsigned before=wakes;
    return check_stroke(pointer,at,at,true) && wakes==before+1;
}

bool ui_touch_is_stationary(lv_obj_t *obj)
{
    return target == obj && !canceled;
}

static void guard_tap(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_current_target(event);
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_DELETE || code == LV_EVENT_PRESS_LOST) {
        if (target == obj) target = NULL;
        return;
    }
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input || lv_indev_get_type(input) != LV_INDEV_TYPE_POINTER) return;
    if (code == LV_EVENT_PRESSED) target = obj;
    else if (code == LV_EVENT_SHORT_CLICKED) {
        lv_point_t end;
        lv_indev_get_point(input, &end);
        if (!ui_touch_is_stationary(obj) || !lv_obj_hit_test(obj, &end))
            lv_event_stop_processing(event);
    }
}

void ui_bind_tap(lv_obj_t *obj, lv_event_cb_t callback, void *user_data)
{
    lv_obj_add_flag(obj, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(obj, guard_tap, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(obj, guard_tap, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(obj, guard_tap, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(obj, guard_tap, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(obj, callback, LV_EVENT_SHORT_CLICKED, user_data);
}
