#include "voice_shortcut_app.h"

#include "app_icons.h"
#include "kit.h"
#include "lang.h"
#include "library.h"
#include "lock.h"
#include "toast.h"
#include "touch_input.h"
#include "voice_shortcut_capture.h"
#include "voice_shortcut_profiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { CHECK_MS = 40, TAP_MS = 150, PROPOSAL_MS = 12000, BEZEL_BADGE_SIZE = 156, BEZEL_WAVE_MS = 1440 };
typedef enum { MAIN, TEACH, FORGET, PROPOSAL } page_t;
typedef enum { TALK_READY, TALK_STARTING, TALK_LISTENING, TALK_RELEASE, TALK_CHECKING } talk_state_t;
static const uint8_t targets[VOICE_SHORTCUT_ACTIONS] = {13, 12, 31, 51};
static const char *const prompts[VOICE_SHORTCUT_ACTIONS] = {
    N_("Try 'focus now'"), N_("Try 'morning bell'"), N_("Try 'show tasks'"), N_("Try 'new note'")
};

typedef struct {
    voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS];
    voice_shortcut_profile_t draft;
    voice_shortcut_clip_t probe;
} workspace_t;

static struct {
    lv_obj_t *content, *status, *hold, *talk_title, *talk_tip;
    lv_timer_t *timer;
    void (*launch)(uint8_t);
    workspace_t *work;
    const char *message;
    uint32_t started, context;
    unsigned slot, examples;
    page_t page;
    talk_state_t talk;
    bool pending, held;
} ui;

static struct {
    lv_obj_t *overlay, *circle, *status;
    lv_timer_t *timer;
    workspace_t *work;
    void (*launch)(uint8_t);
    uint32_t started, context;
    talk_state_t talk;
    int16_t wave;
    bool held;
} bezel;

static void draw(void);

static workspace_t *load_workspace(void)
{
#ifdef ESP_PLATFORM
    workspace_t *work = heap_caps_calloc(1, sizeof(*work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    workspace_t *work = calloc(1, sizeof(*work));
#endif
    if (work) for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i) voice_profile_load(i, &work->profiles[i]);
    return work;
}

static void free_workspace(workspace_t *work)
{
    if (work) {
        memset(work, 0, sizeof(*work));
        free(work);
    }
}

static bool trained(const workspace_t *work)
{
    for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i)
        if (work->profiles[i].limit) return true;
    return false;
}

static void status(const char *message)
{
    if (ui.message == message) return;
    ui.message = message;
    if (ui.status) lv_label_set_text(ui.status, tr(message));
}

static void talk_state(talk_state_t state)
{
    if (!ui.hold || ui.talk == state) return;
    static const char *const title[] = {
        N_("Hold to talk"), N_("Opening microphone..."), N_("Listening"), N_("Release to finish"), N_("Checking phrase...")
    };
    static const char *const tip[] = {
        N_("Wait for Listening. Speak, then lift."), N_("Keep holding."), N_("Say your phrase, then lift."),
        N_("Lift your finger now."), ""
    };
    ui.talk = state;
    bool listening = state == TALK_LISTENING;
    lv_obj_set_style_bg_color(ui.hold, lv_color_hex(listening ? KIT_SKY : KIT_ROYAL), LV_PART_MAIN);
    lv_obj_set_style_text_color(ui.hold, lv_color_hex(listening ? KIT_INK : KIT_PAPER), LV_PART_MAIN);
    lv_obj_set_style_text_color(ui.talk_tip, lv_color_hex(listening ? KIT_INK : KIT_PAPER), LV_PART_MAIN);
    lv_label_set_text(ui.talk_title, tr(title[state]));
    lv_label_set_text(ui.talk_tip, *tip[state] ? tr(tip[state]) : "");
}

static void discard(void)
{
    if (ui.pending) voice_capture_cancel();
    ui.pending = ui.held = false;
    if (ui.timer) lv_timer_pause(ui.timer);
}

static void cancel_hold(const char *message)
{
    discard();
    talk_state(TALK_READY);
    status(message);
}

static void go_main(const char *message)
{
    discard();
    ui.page = MAIN;
    ui.message = message;
    ui.examples = 0;
    memset(&ui.work->draft, 0, sizeof(ui.work->draft));
    memset(&ui.work->probe, 0, sizeof(ui.work->probe));
    draw();
}

void voice_shortcut_interrupt(void)
{
    voice_shortcut_bezel_cancel();
    if (ui.work && (ui.page != MAIN || ui.pending)) go_main(NULL);
}

static void draw_bezel_badge(lv_event_t *event)
{
    lv_obj_t *object = lv_event_get_current_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t bounds;
    lv_obj_get_coords(object, &bounds);
    int centre_x = bounds.x1 + BEZEL_BADGE_SIZE / 2;
    int centre_y = bounds.y1 + BEZEL_BADGE_SIZE / 2;
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = lv_color_hex(KIT_ROYAL);
    fill.radius = LV_RADIUS_CIRCLE;
    /* Three discs share the same fill, so only their overlapping silhouette moves. */
    int radius = 67;
    for (int offset = 0; offset < 360; offset += 120) {
        int angle = bezel.wave + offset;
        int orbit = 6 + 3 * lv_trigo_sin(2 * bezel.wave + offset + 30) / LV_TRIGO_SIN_MAX;
        int x = centre_x + orbit * lv_trigo_cos(angle) / LV_TRIGO_SIN_MAX;
        int y = centre_y + orbit * lv_trigo_sin(angle) / LV_TRIGO_SIN_MAX;
        lv_area_t disc = {x - radius, y - radius, x + radius - 1, y + radius - 1};
        lv_draw_rect(layer, &fill, &disc);
    }
}

static void bezel_state(talk_state_t state)
{
    if (bezel.talk == state) return;
    static const char *const labels[] = {
        N_("Hold to talk"), N_("Opening microphone..."), N_("Listening"), N_("Release to finish"), N_("Checking phrase...")
    };
    bezel.talk = state;
    lv_obj_set_style_text_font(bezel.status, state == TALK_LISTENING ? KIT_BODY : KIT_SMALL, 0);
    lv_label_set_text(bezel.status, tr(labels[state]));
}

void voice_shortcut_bezel_cancel(void)
{
    ui_touch_cancel_bezel_start();
    if (!bezel.work) return;
    voice_capture_cancel();
    if (bezel.timer) lv_timer_delete(bezel.timer);
    if (bezel.overlay) lv_obj_delete(bezel.overlay);
    free_workspace(bezel.work);
    memset(&bezel, 0, sizeof(bezel));
}

static void check_bezel(lv_timer_t *timer)
{
    (void)timer;
    if (lock_locked() || !voice_capture_context_current(bezel.context)) {
        voice_shortcut_bezel_cancel();
        return;
    }
    if (bezel.held) {
        uint32_t elapsed = lv_tick_elaps(bezel.started);
        if (elapsed >= VOICE_SHORTCUT_FRAMES * 20) bezel_state(TALK_RELEASE);
        else if (voice_capture_listening()) {
            bezel_state(TALK_LISTENING);
            bezel.wave = (int16_t)(elapsed % BEZEL_WAVE_MS * 360 / BEZEL_WAVE_MS);
            lv_obj_invalidate(bezel.circle);
        }
        return;
    }
    voice_capture_result_t result = voice_capture_take(&bezel.work->probe);
    if (result == VOICE_CAPTURE_WAITING) return;
    int found = result == VOICE_CAPTURE_READY ?
        voice_shortcut_match(bezel.work->profiles, VOICE_SHORTCUT_ACTIONS, &bezel.work->probe, NULL, NULL) : -1;
    uint32_t context = bezel.context;
    void (*launch)(uint8_t) = bezel.launch;
    voice_shortcut_bezel_cancel();
    if (!voice_capture_context_current(context)) return;
    if (found >= 0) launch(targets[found]);
    else toast_show(TOAST_NOTE, tr(result == VOICE_CAPTURE_EMPTY ? N_("No clear phrase. Try again.") : N_("No shortcut matched")));
}

void voice_shortcut_bezel_begin(void (*launch)(uint8_t))
{
    if (bezel.work || ui.pending || lock_locked()) return;
    workspace_t *work = load_workspace();
    if (!work) {
        toast_show(TOAST_NOTE, tr("Memory unavailable"));
        return;
    }
    if (!trained(work)) {
        free_workspace(work);
        toast_show(TOAST_NOTE, tr("Teach a shortcut first"));
        return;
    }
    uint32_t context = voice_capture_context();
    if (!voice_capture_begin()) {
        free_workspace(work);
        toast_show(TOAST_NOTE, tr("Microphone busy. Try again."));
        return;
    }
    bezel.work = work;
    bezel.context = context;
    bezel.started = lv_tick_get();
    bezel.launch = launch;
    bezel.held = true;
    bezel.timer = lv_timer_create(check_bezel, CHECK_MS, NULL);
    if (!bezel.timer || !voice_capture_context_current(context)) {
        voice_shortcut_bezel_cancel();
        return;
    }
    bezel.overlay = kit_box(lv_layer_top(), 0, 0, 320, 240, KIT_CLEAR);
    lv_obj_add_flag(bezel.overlay, LV_OBJ_FLAG_CLICKABLE);
    bezel.circle = kit_box(bezel.overlay, 82, 42, BEZEL_BADGE_SIZE, BEZEL_BADGE_SIZE, KIT_CLEAR);
    lv_obj_add_event_cb(bezel.circle, draw_bezel_badge, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_t *heading = kit_fitted(bezel.circle, 14, 33, 128, tr("Hold to talk"), KIT_SMALL, KIT_PAPER);
    lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER, 0);
    app_icon_create(bezel.circle, VOICE_SHORTCUT_APP_ID, 62, 52, 2);
    bezel.status = kit_fitted(bezel.circle, 14, 93, 128, "", KIT_BODY, KIT_PAPER);
    lv_obj_set_style_text_align(bezel.status, LV_TEXT_ALIGN_CENTER, 0);
    bezel_state(TALK_STARTING);
}

void voice_shortcut_bezel_release(void)
{
    if (!bezel.held) return;
    bezel.held = false;
    voice_capture_release();
    bezel_state(TALK_CHECKING);
}

static void retry_teach(const char *message)
{
    memset(&ui.work->draft, 0, sizeof(ui.work->draft));
    ui.examples = 0;
    ui.message = message;
    draw();
}

static void check(lv_timer_t *timer)
{
    if (lock_locked() || ((ui.pending || ui.page == PROPOSAL) && !voice_capture_context_current(ui.context))) {
        voice_shortcut_interrupt();
        return;
    }
    if (ui.page == PROPOSAL) {
        if (lv_tick_elaps(ui.started) >= PROPOSAL_MS) go_main(N_("Shortcut expired"));
        return;
    }
    if (ui.held && !ui_touch_is_target(ui.hold)) {
        cancel_hold(N_("Hold canceled"));
        return;
    }
    if (ui.held) {
        if (lv_tick_elaps(ui.started) >= VOICE_SHORTCUT_FRAMES * 20) talk_state(TALK_RELEASE);
        else if (voice_capture_listening()) talk_state(TALK_LISTENING);
    }
    if (ui.held || !ui.pending) return;
    voice_capture_result_t result = voice_capture_take(&ui.work->probe);
    if (result == VOICE_CAPTURE_WAITING) return;
    if (!voice_capture_context_current(ui.context)) { go_main(NULL); return; }
    ui.pending = false;
    lv_timer_pause(timer);
    talk_state(TALK_READY);
    if (result == VOICE_CAPTURE_EMPTY) { status(N_("No clear phrase. Try again.")); return; }
    if (ui.page == TEACH) {
        ui.work->draft.examples[ui.examples++] = ui.work->probe;
        memset(&ui.work->probe, 0, sizeof(ui.work->probe));
        if (ui.examples < VOICE_SHORTCUT_EXAMPLES) {
            ui.message = N_("Repeat the same phrase");
            draw();
            return;
        }
        if (!voice_shortcut_enroll(&ui.work->draft, ui.work->draft.examples)) {
            retry_teach(N_("Phrases differed. Try again."));
            return;
        }
        if (voice_shortcut_conflicts(&ui.work->draft, ui.work->profiles, ui.slot)) {
            retry_teach(N_("Too similar. Try a different phrase."));
            return;
        }
        if (!voice_capture_context_current(ui.context)) { go_main(NULL); return; }
        if (!voice_profile_save(ui.slot, &ui.work->draft)) {
            go_main(N_("Could not save the phrase"));
            return;
        }
        ui.work->profiles[ui.slot] = ui.work->draft;
        go_main(N_("Phrase saved"));
        return;
    }
    int found = voice_shortcut_match(ui.work->profiles, VOICE_SHORTCUT_ACTIONS, &ui.work->probe, NULL, NULL);
    memset(&ui.work->probe, 0, sizeof(ui.work->probe));
    if (!voice_capture_context_current(ui.context)) { go_main(NULL); return; }
    if (found < 0) { status(N_("No shortcut matched")); return; }
    ui.slot = (unsigned)found;
    ui.page = PROPOSAL;
    ui.started = lv_tick_get();
    lv_timer_resume(timer);
    draw();
}

static void hold_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        lv_indev_t *pointer = lv_event_get_indev(event);
        if (!pointer || lv_indev_get_type(pointer) != LV_INDEV_TYPE_POINTER ||
            (ui.page != MAIN && ui.page != TEACH) || !ui.work || !ui.timer || ui.pending ||
            lock_locked() || !ui_touch_is_stationary(ui.hold) || (ui.page == MAIN && !trained(ui.work))) return;
        uint32_t context = voice_capture_context();
        if (!voice_capture_begin()) { status(N_("Microphone busy. Try again.")); return; }
        if (!voice_capture_context_current(context)) { voice_capture_cancel(); return; }
        ui.context = context;
        ui.pending = ui.held = true;
        ui.started = lv_tick_get();
        lv_timer_resume(ui.timer);
        status(ui.page == TEACH ? N_("Say the same words each time.") : N_("Say a taught phrase"));
        talk_state(TALK_STARTING);
    } else if (code == LV_EVENT_RELEASED && ui.held && ui_touch_is_target(ui.hold)) {
        lv_point_t point;
        lv_indev_get_point(lv_event_get_indev(event), &point);
        if (!lv_obj_hit_test(ui.hold, &point)) {
            cancel_hold(N_("Hold canceled"));
        } else if (lv_tick_elaps(ui.started) < TAP_MS) {
            cancel_hold(N_("Keep holding while you speak."));
        } else {
            ui.held = false;
            voice_capture_release();
            talk_state(TALK_CHECKING);
        }
    } else if (ui.held) {
        cancel_hold(N_("Hold canceled"));
    }
}

static void teach(lv_event_t *event)
{
    discard();
    ui.slot = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    ui.page = TEACH;
    ui.examples = 0;
    memset(&ui.work->draft, 0, sizeof(ui.work->draft));
    ui.message = NULL;
    draw();
}

static void cancel(lv_event_t *event)
{
    (void)event;
    go_main(NULL);
}

static void ask_forget(lv_event_t *event)
{
    (void)event;
    discard();
    ui.page = FORGET;
    draw();
}

static void forget(lv_event_t *event)
{
    (void)event;
    if (ui.page != FORGET || lock_locked()) return;
    if (!voice_profile_forget(ui.slot)) { go_main(N_("Could not forget the phrase")); return; }
    memset(&ui.work->profiles[ui.slot], 0, sizeof(ui.work->profiles[ui.slot]));
    go_main(N_("Phrase forgotten"));
}

static void confirm(lv_event_t *event)
{
    (void)event;
    if (ui.page != PROPOSAL || lock_locked() || lv_tick_elaps(ui.started) >= PROPOSAL_MS) return;
    uint32_t context = ui.context;
    if (!voice_capture_context_current(context)) { go_main(NULL); return; }
    uint8_t target = targets[ui.slot];
    void (*launch)(uint8_t) = ui.launch;
    go_main(NULL);
    if (voice_capture_context_current(context)) launch(target);
}

static void hold(int y)
{
    lv_obj_t *button = kit_button(ui.content, 8, y, 304, 58, tr("Hold to talk"), KIT_ROYAL, KIT_PAPER, NULL, NULL);
    ui.hold = button;
    ui.talk_title = lv_obj_get_child(button, 0);
    lv_obj_align(ui.talk_title, LV_ALIGN_TOP_MID, 0, 8);
    ui.talk_tip = kit_fitted(button, 10, 34, 284, "", KIT_SMALL, KIT_PAPER);
    lv_obj_set_style_text_align(ui.talk_tip, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    ui.talk = TALK_CHECKING;
    talk_state(TALK_READY);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_INDEV_RESET, NULL);
}

static void option(unsigned slot, bool ready)
{
    const char *name = library_name(targets[slot]);
    int x = 8 + (int)(slot % 2) * 154;
    int y = (ready ? 88 : 60) + (int)(slot / 2) * (ready ? 46 : 57);
    int height = ready ? 42 : 50;
    bool set = ui.work->profiles[slot].limit != 0;
    lv_obj_t *button = kit_button(ui.content, x, y, 150, height, "", KIT_PANEL, KIT_PAPER, teach, (void *)(uintptr_t)slot);
    app_icon_create(button, targets[slot], 9, (height - 16) / 2, 1);
    lv_point_t size;
    lv_text_get_size(&size, name, KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    kit_fitted(button, 33, ready ? 4 : 8, 110, name, size.x <= 110 ? KIT_BODY : KIT_SMALL, KIT_PAPER);
    kit_fitted(button, 33, ready ? 24 : 29, 110, set ? tr("Edit phrase") : tr("Teach phrase"),
               KIT_SMALL, set ? KIT_SKY : KIT_MUTED);
}

static void draw(void)
{
    kit_begin(ui.content, KIT_FRESH);
    ui.status = ui.hold = NULL;
    switch (ui.page) {
    case MAIN: {
        bool ready = trained(ui.work);
        if (ready) {
            ui.status = kit_fitted(ui.content, 8, 4, 304, tr(ui.message ? ui.message : N_("Say a taught phrase")),
                                   KIT_SMALL, KIT_SKY);
            hold(22);
        } else {
            kit_fitted(ui.content, 8, 6, 304, tr("Teach a shortcut"), KIT_BODY, KIT_SKY);
            kit_fitted(ui.content, 8, 32, 304, tr(ui.message ? ui.message : N_("Pick an app. Say a phrase 3 times.")),
                       KIT_SMALL, KIT_PAPER);
        }
        for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i) option(i, ready);
        kit_fitted(ui.content, 8, 183, 304, ready ? tr("Hold the circle below the screen to use a shortcut") :
                   tr("Works offline"), KIT_SMALL, ready ? KIT_SKY : KIT_MUTED);
        break;
    }
    case TEACH: {
        char progress[48];
        snprintf(progress, sizeof(progress), tr("Example %u of 3"), ui.examples + 1);
        app_icon_create(ui.content, targets[ui.slot], 8, 9, 1);
        kit_fitted(ui.content, 33, 4, 279, library_name(targets[ui.slot]), KIT_TITLE, KIT_PAPER);
        kit_fitted(ui.content, 8, 34, 240, progress, KIT_BODY, KIT_SKY);
        for (unsigned i = 0; i < VOICE_SHORTCUT_EXAMPLES; ++i)
            kit_box(ui.content, 245 + (int)i * 22, 42, 16, 4,
                    i < ui.examples ? KIT_SKY : i == ui.examples ? KIT_ROYAL : KIT_PANEL);
        const char *prompt = tr(prompts[ui.slot]);
        lv_point_t extent;
        lv_text_get_size(&extent, prompt, KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        kit_fitted(ui.content, 8, 55, 304, prompt, extent.x <= 304 ? KIT_BODY : KIT_SMALL, KIT_PAPER);
        ui.status = kit_fitted(ui.content, 8, 79, 304,
                               tr(ui.message ? ui.message : N_("Say the same words each time.")), KIT_SMALL, KIT_SKY);
        hold(96);
        kit_button(ui.content, 8, 161, 139, 36, tr("Cancel"), KIT_PANEL, KIT_PAPER, cancel, NULL);
        if (ui.work->profiles[ui.slot].limit)
            kit_button(ui.content, 154, 161, 158, 36, tr("Forget phrase"), KIT_PANEL, KIT_PAPER, ask_forget, NULL);
        break;
    }
    case PROPOSAL:
    case FORGET: {
        bool proposal = ui.page == PROPOSAL;
        kit_fitted(ui.content, 9, 10, 302, proposal ? tr("Heard a shortcut") : tr("Forget this phrase?"), KIT_BODY, KIT_SKY);
        lv_obj_t *card = kit_box(ui.content, 8, 44, 304, 64, KIT_PANEL);
        app_icon_create(card, targets[ui.slot], 10, 16, 2);
        kit_fitted(card, 54, 20, 237, library_name(targets[ui.slot]), KIT_TITLE, KIT_PAPER);
        kit_button(ui.content, 8, 134, 142, 47, tr("Cancel"), KIT_PANEL, KIT_PAPER, cancel, NULL);
        kit_button(ui.content, 158, 134, 154, 47, proposal ? tr("Open app") : tr("Forget phrase"),
                   KIT_ROYAL, KIT_PAPER, proposal ? confirm : forget, NULL);
        break;
    }
    }
    kit_end(ui.content);
}

static void open_app(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id;
    ui.content = content;
    ui.launch = launch;
    ui.work = load_workspace();
    if (!ui.work) {
        kit_fitted(content, 8, 8, 304, tr("Memory unavailable"), KIT_BODY, KIT_PAPER);
        return;
    }
    ui.timer = lv_timer_create(check, CHECK_MS, NULL);
    if (ui.timer) lv_timer_pause(ui.timer);
    draw();
}

static void close(void)
{
    discard();
    if (ui.timer) lv_timer_delete(ui.timer);
    free_workspace(ui.work);
    memset(&ui, 0, sizeof(ui));
}

static bool back(void)
{
    if (!ui.work || (ui.page == MAIN && !ui.pending)) return false;
    go_main(NULL);
    return true;
}
static bool serves(unsigned id) { return id == VOICE_SHORTCUT_APP_ID; }
const app_host_t voice_shortcut_host = {.serves = serves, .open = open_app, .close = close, .back = back};
