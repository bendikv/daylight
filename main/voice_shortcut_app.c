#include "voice_shortcut_app.h"

#include "app_icons.h"
#include "kit.h"
#include "lang.h"
#include "library.h"
#include "lock.h"
#include "touch_input.h"
#include "voice_shortcut_capture.h"
#include "voice_shortcut_profiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { CHECK_MS = 40, PROPOSAL_MS = 12000 };
typedef enum { MAIN, TEACH, FORGET, PROPOSAL } page_t;
static const uint8_t targets[VOICE_SHORTCUT_ACTIONS] = {13, 12, 31, 51};

typedef struct {
    voice_shortcut_profile_t profiles[VOICE_SHORTCUT_ACTIONS];
    voice_shortcut_profile_t draft;
    voice_shortcut_clip_t probe;
} workspace_t;

static struct {
    lv_obj_t *content, *status, *hold;
    lv_timer_t *timer;
    void (*launch)(uint8_t);
    workspace_t *work;
    const char *message;
    uint32_t started, context;
    unsigned slot, examples;
    page_t page;
    bool pending, held;
} ui;

static void draw(void);

static bool trained(void)
{
    for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i)
        if (ui.work->profiles[i].limit) return true;
    return false;
}

static void status(const char *message)
{
    if (ui.message == message) return;
    ui.message = message;
    if (ui.status) lv_label_set_text(ui.status, tr(message));
}

static void discard(void)
{
    voice_capture_cancel();
    ui.pending = ui.held = false;
    if (ui.timer) lv_timer_pause(ui.timer);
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
    if (ui.work && (ui.page != MAIN || ui.pending)) go_main(NULL);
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
    if (ui.held && !ui_touch_is_stationary(ui.hold)) {
        discard();
        status(N_("Hold canceled"));
        return;
    }
    if (ui.held) {
        if (lv_tick_elaps(ui.started) >= VOICE_SHORTCUT_FRAMES * 20) status(N_("Release to finish"));
        else if (voice_capture_listening()) status(N_("Listening... Release to finish"));
    }
    if (ui.held || !ui.pending) return;
    voice_capture_result_t result = voice_capture_take(&ui.work->probe);
    if (result == VOICE_CAPTURE_WAITING) return;
    if (!voice_capture_context_current(ui.context)) { go_main(NULL); return; }
    ui.pending = false;
    lv_timer_pause(timer);
    if (result == VOICE_CAPTURE_EMPTY) { status(N_("No clear phrase. Try again.")); return; }
    if (ui.page == TEACH) {
        if (ui.work->probe.count > VOICE_PROFILE_MAX_FRAMES) {
            memset(&ui.work->probe, 0, sizeof(ui.work->probe));
            status(N_("Use a shorter phrase"));
            return;
        }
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
            lock_locked() || !ui_touch_is_stationary(ui.hold) || (ui.page == MAIN && !trained())) return;
        uint32_t context = voice_capture_context();
        if (!voice_capture_begin()) { status(N_("Microphone busy. Try again.")); return; }
        if (!voice_capture_context_current(context)) { voice_capture_cancel(); return; }
        ui.context = context;
        ui.pending = ui.held = true;
        ui.started = lv_tick_get();
        lv_timer_resume(ui.timer);
        status(N_("Opening microphone..."));
    } else if (code == LV_EVENT_RELEASED && ui.held && ui_touch_is_stationary(ui.hold)) {
        ui.held = false;
        voice_capture_release();
        status(N_("Checking phrase..."));
    } else if (ui.held) {
        discard();
        status(N_("Hold canceled"));
    }
}

static void teach(lv_event_t *event)
{
    discard();
    ui.slot = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    ui.page = TEACH;
    ui.examples = 0;
    memset(&ui.work->draft, 0, sizeof(ui.work->draft));
    ui.message = N_("Say a short, distinct phrase");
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

static lv_obj_t *hold(int y)
{
    lv_obj_t *button = kit_button(ui.content, 8, y, 304, 46, tr("Hold to talk"), KIT_ROYAL, KIT_PAPER, NULL, NULL);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(button, hold_event, LV_EVENT_INDEV_RESET, NULL);
    return button;
}

static void option(unsigned slot)
{
    const char *name = library_name(targets[slot]);
    int x = 8 + (int)(slot % 2) * 154, y = 86 + (int)(slot / 2) * 45;
    bool set = ui.work->profiles[slot].limit != 0;
    lv_obj_t *button = kit_button(ui.content, x, y, 150, 42, name, KIT_PANEL, KIT_PAPER, teach, (void *)(uintptr_t)slot);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 8, 3);
    kit_fitted(button, 8, 24, 133, set ? tr("Phrase taught") : tr("Teach phrase"), KIT_SMALL, set ? KIT_SKY : KIT_MUTED);
}

static void draw(void)
{
    kit_begin(ui.content, KIT_FRESH);
    ui.status = ui.hold = NULL;
    switch (ui.page) {
    case MAIN:
        ui.status = kit_fitted(ui.content, 8, 5, 304,
                               tr(ui.message ? ui.message : trained() ? N_("Say a taught phrase") : N_("Choose an app to teach a phrase")),
                               KIT_SMALL, KIT_SKY);
        ui.hold = hold(28);
        kit_enable(ui.hold, trained());
        for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i) option(i);
        kit_fitted(ui.content, 8, 179, 304, tr("Offline. Only phrase features are saved."), KIT_SMALL, KIT_MUTED);
        break;
    case TEACH: {
        char progress[48];
        snprintf(progress, sizeof(progress), tr("Example %u of 3"), ui.examples + 1);
        kit_fitted(ui.content, 8, 4, 304, library_name(targets[ui.slot]), KIT_TITLE, KIT_PAPER);
        kit_fitted(ui.content, 8, 32, 304, progress, KIT_SMALL, KIT_MUTED);
        ui.status = kit_fitted(ui.content, 8, 50, 304, tr(ui.message), KIT_SMALL, KIT_SKY);
        ui.hold = hold(74);
        kit_button(ui.content, 8, 144, 139, 42, tr("Cancel"), KIT_PANEL, KIT_PAPER, cancel, NULL);
        if (ui.work->profiles[ui.slot].limit)
            kit_button(ui.content, 154, 144, 158, 42, tr("Forget phrase"), KIT_PANEL, KIT_PAPER, ask_forget, NULL);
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
#ifdef ESP_PLATFORM
    ui.work = heap_caps_calloc(1, sizeof(*ui.work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    ui.work = calloc(1, sizeof(*ui.work));
#endif
    if (!ui.work) {
        kit_fitted(content, 8, 8, 304, tr("Memory unavailable"), KIT_BODY, KIT_PAPER);
        return;
    }
    for (unsigned i = 0; i < VOICE_SHORTCUT_ACTIONS; ++i) voice_profile_load(i, &ui.work->profiles[i]);
    ui.timer = lv_timer_create(check, CHECK_MS, NULL);
    if (ui.timer) lv_timer_pause(ui.timer);
    draw();
}

static void close(void)
{
    discard();
    if (ui.timer) lv_timer_delete(ui.timer);
    if (ui.work) {
        memset(ui.work, 0, sizeof(*ui.work));
        free(ui.work);
    }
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
