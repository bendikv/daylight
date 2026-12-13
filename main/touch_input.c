#include "touch_input.h"
#include "app_list.h"
#include "lvgl_private.h"
#include <stdatomic.h>
#ifdef ESP_PLATFORM
#include "core_touch.h"
#include "io_wake.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

// The CoreS3 has a single touch surface. Keep the first point for the entire
// contact, even when the finger slowly crosses several samples or changes direction.
enum { SLOP = 9, CONTACT_MS = 16, IDLE_MS = 32, DARK_MS = 150 };
/* The edge stroke: where it may start, when it takes the touch, how far is far enough. */
enum { EDGE_WIDTH = 16, EDGE_TAKE = 12, EDGE_FAR = 60 };
static lv_indev_read_cb_t read_pointer;
static lv_point_t origin;
static bool down, canceled;
static lv_obj_t *target;
static ui_stroke_cb_t watcher;
static atomic_int asleep;
static bool waking;
static unsigned wakes;
static atomic_uint polls;
static uint32_t period = IDLE_MS;
static void (*woken)(void);
static void (*bezel_handler)(bezel_action_t action);
static bool bezel_pressed;
static bezel_action_t bezel_action;
static lv_timer_t *bezel_voice_timer;
static bezel_action_t queued_voice;
static bool bezel_voice_active;

int ui_touch_set_asleep(int level) { return atomic_exchange(&asleep, level); }
unsigned ui_touch_polls(bool reset) { return reset ? atomic_exchange(&polls, 0) : atomic_load(&polls); }
void ui_touch_on_wake(void (*callback)(void)) { woken = callback; }
unsigned ui_touch_wakes(void) { return wakes; }

void ui_touch_on_bezel(void (*handler)(bezel_action_t action)) { bezel_handler = handler; }

/* Deliver voice actions outside LVGL's pointer dispatch. The timer is reused,
   so a pending begin can be withdrawn and a delivered begin can always end. */
static void dispatch_bezel_voice(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    bezel_action_t action = queued_voice;
    queued_voice = BEZEL_NONE;
    if (action == BEZEL_VOICE) {
        if (!bezel_pressed || down || waking || atomic_load(&asleep) || !bezel_handler) return;
        bezel_voice_active = true;
    } else {
        bezel_voice_active = false;
    }
    if (action && bezel_handler) bezel_handler(action);
}

static void queue_bezel_voice(bezel_action_t action)
{
    if (!bezel_voice_timer) return;
    if (action == BEZEL_VOICE) {
        if (bezel_voice_active) return;
    } else if (!bezel_voice_active) {
        queued_voice = BEZEL_NONE;
        lv_timer_pause(bezel_voice_timer);
        return;
    }
    queued_voice = action;
    lv_timer_resume(bezel_voice_timer);
    lv_timer_ready(bezel_voice_timer);
}

void ui_touch_cancel_bezel_start(void)
{
    if (queued_voice != BEZEL_VOICE) return;
    queued_voice = BEZEL_NONE;
    lv_timer_pause(bezel_voice_timer);
}

void ui_touch_note_bezel(bool pressed, bezel_action_t action)
{
    bezel_pressed = pressed;
    if (action == BEZEL_VOICE_END || action == BEZEL_VOICE_CANCEL) {
        bezel_action = BEZEL_NONE;
        queue_bezel_voice(action);
    } else {
        bezel_action = action;
    }
}

static void bezel_dispatch(void *value)
{
    if (bezel_handler && !down && !waking && !atomic_load(&asleep)) bezel_handler((bezel_action_t)(intptr_t)value);
}

static const ui_edge_t *edge;
static enum { EDGE_NONE, EDGE_MAYBE, EDGE_HELD } edging;
static bool edge_far;
void ui_touch_edge(const ui_edge_t *handlers) { edge = handlers; edging = EDGE_NONE; }

enum { CONTACTS_UNREPORTED = UI_TOUCH_CONTACTS_INVALID + 1 };
static unsigned contact_count;
static lv_point_t contacts[2];
static struct {
    lv_obj_t *canvas;
    void (*handler)(const lv_point_t points[2]);
    bool latched, active;
} pinch;

void ui_touch_note_contacts(const lv_point_t points[2], unsigned count)
{
    if (count == 2 && points) {
        contacts[0] = points[0];
        contacts[1] = points[1];
    } else if (count >= 2) count = UI_TOUCH_CONTACTS_INVALID;
    contact_count = count;
}

static void pinch_canvas_deleted(lv_event_t *event)
{
    if (pinch.canvas == lv_event_get_current_target(event)) ui_touch_bind_pinch(NULL, NULL);
}

void ui_touch_bind_pinch(lv_obj_t *canvas, void (*handler)(const lv_point_t points[2]))
{
    if (pinch.canvas == canvas && pinch.handler == handler) return;
    if (pinch.canvas) lv_obj_remove_event_cb(pinch.canvas, pinch_canvas_deleted);
    pinch.canvas = canvas;
    pinch.handler = canvas ? handler : NULL;
    pinch.active = false;
    if (canvas) lv_obj_add_event_cb(canvas, pinch_canvas_deleted, LV_EVENT_DELETE, NULL);
}

static bool hits_canvas(lv_indev_t *pointer, lv_point_t point)
{
    lv_display_t *display = lv_indev_get_display(pointer);
    if (!display || !pinch.canvas) return false;
    lv_obj_t *hit = lv_indev_search_obj(lv_display_get_layer_sys(display), &point);
    if (!hit) hit = lv_indev_search_obj(lv_display_get_layer_top(display), &point);
    if (!hit) hit = lv_indev_search_obj(lv_display_get_screen_active(display), &point);
    for (; hit; hit = lv_obj_get_parent(hit)) if (hit == pinch.canvas) return true;
    return false;
}

static bool canvas_uncovered(lv_indev_t *pointer)
{
    if (!pinch.canvas) return false;
    lv_area_t bounds;
    lv_obj_get_coords(pinch.canvas, &bounds);
    return hits_canvas(pointer, (lv_point_t){(bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2});
}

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

void ui_touch_watch(ui_stroke_cb_t watch)
{
    watcher = watch;
}

void ui_cancel_touch(void)
{
    canceled = true;
    target = NULL;
    app_list_cancel_drag();
}

static void set_poll_period(lv_indev_t *pointer, bool touched)
{
    bool dark = atomic_load(&asleep) == 2;
    uint32_t idle = dark ? DARK_MS : IDLE_MS;
#ifdef ESP_PLATFORM
    /* Keep the fast fallback until real input has proved the interrupt path. */
    if (io_wake_touch_seen()) idle = dark ? 350 : 96;
#endif
    uint32_t wanted = touched ? CONTACT_MS : idle;
    if (wanted != period && lv_indev_get_mode(pointer) == LV_INDEV_MODE_TIMER) {
        lv_timer_set_period(lv_indev_get_read_timer(pointer), wanted);
        period = wanted;
    }
}

static bool route_pinch(lv_indev_t *pointer, lv_indev_data_t *data, bool awake_only)
{
    if (contact_count < 2 && !pinch.latched) return false;
    if (!pinch.latched) {
        pinch.latched = true;
        pinch.active = contact_count == 2 && !awake_only && !watcher && edging != EDGE_HELD &&
                       pinch.handler && hits_canvas(pointer, contacts[0]) && hits_canvas(pointer, contacts[1]);
        bool cancel_edge = edging == EDGE_HELD;
        edging = EDGE_NONE;
        if (cancel_edge && edge && edge->end) edge->end(false);
        ui_cancel_touch();
        if (down && watcher) watcher(data->point, STROKE_CANCEL);
        down = false;
        /* The LVGL pointer must lose the first press without emitting a tap. */
        lv_indev_wait_release(pointer);
    }
    if (pinch.active) {
        if (contact_count == 2 && !awake_only && !watcher && canvas_uncovered(pointer)) {
            lv_display_trigger_activity(lv_indev_get_display(pointer));
            pinch.handler(contacts);
        } else {
            pinch.active = false;
            pinch.handler(NULL);
        }
    }
    /* A remaining finger is still part of the pinch. Wait for real all-up. */
    if (!contact_count) pinch.latched = false;
    data->state = LV_INDEV_STATE_RELEASED;
    set_poll_period(pointer, contact_count == 1 || contact_count == 2);
    return true;
}

static void sample(lv_indev_t *pointer, lv_indev_data_t *data)
{
    contact_count = CONTACTS_UNREPORTED;
    ui_touch_note_bezel(false, BEZEL_NONE);
    read_pointer(pointer, data);
    atomic_fetch_add(&polls, 1);
    bool touched = data->state == LV_INDEV_STATE_PRESSED;
    if (contact_count == CONTACTS_UNREPORTED) contact_count = touched ? 1 : 0;
    bool awake_only = waking;
    /* A pair may wake a sleeping display just like a single finger. Neither
       finger can start a gesture until both lift. */
    if ((touched || bezel_pressed || contact_count == 2) && !down && !waking && edging != EDGE_HELD &&
        atomic_exchange(&asleep, 0)) {
        awake_only = waking = true;
        ++wakes;
        lv_display_trigger_activity(lv_indev_get_display(pointer));
        if (woken) woken();
    }
    if (waking) waking = contact_count != 0;
    if (route_pinch(pointer, data, awake_only)) return;
    if (bezel_action && !awake_only && !down && edging == EDGE_NONE && bezel_handler) {
        if (bezel_action == BEZEL_VOICE) queue_bezel_voice(bezel_action);
        else lv_async_call(bezel_dispatch, (void *)(intptr_t)bezel_action);
    }
    if (bezel_pressed) lv_display_trigger_activity(lv_indev_get_display(pointer));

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
    if (awake_only) {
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
    set_poll_period(pointer, touched || bezel_pressed || contact_count == 1);
    down = pressed;
    // A page that follows the finger needs every sample; LVGL only reports
    // press and release at the input-device level.
    if (watcher) watcher(data->point, pressed ? STROKE_DOWN : STROKE_UP);
}

void ui_configure_touch(lv_indev_t *pointer)
{
    if (!pointer || lv_indev_get_read_cb(pointer) == sample) return;
    read_pointer = lv_indev_get_read_cb(pointer);
    if (!read_pointer) return;
    lv_indev_set_scroll_limit(pointer, SLOP);
    lv_indev_set_scroll_throw(pointer, 14);
    lv_indev_set_long_press_time(pointer, 550);
    if (!bezel_voice_timer) {
        bezel_voice_timer = lv_timer_create(dispatch_bezel_voice, 1, NULL);
        if (bezel_voice_timer) lv_timer_pause(bezel_voice_timer);
    }
    if (lv_indev_get_mode(pointer) == LV_INDEV_MODE_TIMER)
        lv_timer_set_period(lv_indev_get_read_timer(pointer), period = IDLE_MS);
    lv_indev_set_read_cb(pointer, sample);
}

/* Qualification uses the installed pointer, its normal guard and LVGL's real
   hit-testing/release path. Only the underlying coordinate reader is swapped. */
static lv_point_t check_point;
static lv_indev_state_t check_state;
#ifndef ESP_PLATFORM
static unsigned check_contact_count = CONTACTS_UNREPORTED;
static lv_point_t check_contacts[2];
#endif
static void read_check_point(lv_indev_t *pointer, lv_indev_data_t *data)
{
    (void)pointer;
#ifndef ESP_PLATFORM
    if (check_contact_count != CONTACTS_UNREPORTED) ui_touch_note_contacts(check_contacts, check_contact_count);
#endif
    data->point=check_point;
    data->state=check_state;
    data->continue_reading=false;
}

bool ui_check_pointer_idle(lv_indev_t *pointer)
{
    if(!pointer || lv_indev_active() || lv_indev_get_read_cb(pointer)!=sample ||
       !read_pointer || read_pointer==read_check_point || down || pinch.latched ||
       lv_indev_get_state(pointer)==LV_INDEV_STATE_PRESSED)
        return false;
    lv_indev_data_t real={0};
    contact_count = CONTACTS_UNREPORTED;
    read_pointer(pointer,&real);
    /* Rapid injected strokes still sample the physical panel between actions.
       Retry one unreadable report, never a real touch. Only an explicit
       all-up report can resume a check after a failed sample. */
    if (contact_count == UI_TOUCH_CONTACTS_INVALID && real.state != LV_INDEV_STATE_PRESSED) {
#ifdef ESP_PLATFORM
        vTaskDelay(pdMS_TO_TICKS(CONTACT_MS) + 1);
#endif
        read_pointer(pointer, &real);
    }
    if(real.state!=LV_INDEV_STATE_PRESSED && (!contact_count || contact_count == CONTACTS_UNREPORTED)) return true;
    lv_indev_wait_release(pointer);
    ui_cancel_touch();
    return false;
}

/* A check's stroke is not the owner's touch: whether it meets a dimmed
   display is said by the check, and the real setting comes back afterwards. */
static void move_check_pointer(lv_indev_t *pointer, lv_point_t from, lv_point_t to)
{
    for (int i = 0; i <= 8; ++i) {
        check_point.x = from.x + (to.x - from.x) * i / 8;
        check_point.y = from.y + (to.y - from.y) * i / 8;
        lv_indev_read(pointer);
    }
}

static bool check_stroke(lv_indev_t *pointer, lv_point_t from, lv_point_t to, bool dimmed,
                         void (*inspect)(void *), void *context)
{
    if(!ui_check_pointer_idle(pointer))return false;
    int really=atomic_exchange(&asleep,dimmed);
    lv_indev_read_cb_t original=read_pointer;
    lv_point_t previous;
    lv_indev_get_point(pointer,&previous);
    read_pointer=read_check_point;
    check_state=LV_INDEV_STATE_PRESSED;
    move_check_pointer(pointer, from, to);
    if (inspect) {
        inspect(context);
        move_check_pointer(pointer, to, from);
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
    return check_stroke(pointer, from, to, false, NULL, NULL);
}

bool ui_check_pointer_return(lv_indev_t *pointer, lv_point_t from, lv_point_t to, void (*inspect)(void *), void *context)
{
    return inspect && check_stroke(pointer, from, to, false, inspect, context);
}

static void check_pinch_frame(lv_indev_t *pointer, const lv_point_t points[2], unsigned count)
{
#ifdef ESP_PLATFORM
    daylight_check_touch_contacts(pointer, points, count);
#else
    check_contact_count = count;
    check_contacts[0] = points[0];
    check_contacts[1] = points[1];
    check_point = points[0];
    check_state = count == 1 ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
#endif
}

bool ui_check_pointer_pinch(lv_indev_t *pointer, const lv_point_t from[2], const lv_point_t to[2])
{
    if (!ui_check_pointer_idle(pointer)) return false;
    int real = atomic_exchange(&asleep, 0);
#ifndef ESP_PLATFORM
    lv_indev_read_cb_t original = read_pointer;
    read_pointer = read_check_point;
#endif
    check_pinch_frame(pointer, from, 1);
    for (int i = 0; i <= 8; ++i) {
        lv_point_t sample_points[2];
        for (unsigned finger = 0; finger < 2; ++finger) {
            sample_points[finger].x = from[finger].x + (to[finger].x - from[finger].x) * i / 8;
            sample_points[finger].y = from[finger].y + (to[finger].y - from[finger].y) * i / 8;
        }
        check_pinch_frame(pointer, sample_points, 2);
    }
    check_pinch_frame(pointer, to, 1);
    check_pinch_frame(pointer, to, 0);
#ifndef ESP_PLATFORM
    check_contact_count = CONTACTS_UNREPORTED;
    read_pointer = original;
#endif
    atomic_store(&asleep, real);
    return !down && !pinch.latched && lv_indev_get_state(pointer) == LV_INDEV_STATE_RELEASED;
}

bool ui_check_pointer_wake(lv_indev_t *pointer, lv_point_t at)
{
    unsigned before=wakes;
    return check_stroke(pointer, at, at, true, NULL, NULL) && wakes == before + 1;
}

bool ui_touch_is_stationary(lv_obj_t *obj)
{
    return target == obj && !canceled;
}

bool ui_touch_is_target(lv_obj_t *obj)
{
    return obj && target == obj;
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
