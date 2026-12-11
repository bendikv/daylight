#include "library.h"
#include "lang.h"
#include "settings.h"
#include "kit.h"
#include "app_icons.h"
#include "browser.h"
#include "voice_shortcut_app.h"
#include "os_stage.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <stdint.h>

static const char *const names[101] = {
    [0] = N_("Library"),
    [1] = N_("Daylight Home"),
    [2] = N_("Settings"),
    [3] = N_("App Finder"),
    [5] = N_("Power Monitor"),
    [6] = N_("Resource Monitor"),
    [11] = N_("Clock"),
    [12] = N_("Daily Alarm"),
    [13] = N_("Focus Timer"),
    [14] = N_("Stopwatch"),
    [15] = N_("Multi-Timer"),
    [21] = N_("Files"),
    [22] = N_("SD Manager"),
    [23] = N_("SD App Library"),
    [24] = N_("Text Editor"),
    [27] = N_("File Integrity"),
    [30] = N_("Book Reader"),
    [31] = N_("Tasks"),
    [32] = N_("Packing Lists"),
    [33] = N_("Expenses"),
    [41] = N_("Calculator"),
    [42] = N_("Unit Converter"),
    [51] = N_("Voice Notes"),
    [52] = N_("Audio Player"),
    [53] = N_("Metronome"),
    [VOICE_SHORTCUT_APP_ID] = N_("Voice Shortcuts"),
    [58] = N_("Image Viewer"),
    [59] = N_("Pixel Paint"),
    [71] = N_("Wi-Fi Manager"),
    [72] = N_("Connection Check"),
    [73] = N_("Bluetooth"),
    [BROWSER_APP_ID] = N_("Browser"),
    [76] = N_("File Transfer"),
    [80] = N_("Clock Sync"),
};
static const char *const groups[] = {
    N_("System"), N_("Time and focus"), N_("Files and storage"), N_("Organizer"), N_("Calculators"),
    N_("Sound and media"), N_("Field instruments"), N_("Network"), N_("Reference"), N_("Workshop")
};
static int category = -1;
static lv_obj_t *panel;
static void (*launch_app)(uint8_t);
const char *library_name(unsigned id) { return id <= 100 && names[id] ? tr(names[id]) : ""; }
const char *library_name_english(unsigned id) { return id <= 100 && names[id] ? names[id] : ""; }
const char *library_group(unsigned id) { return id && id<=100 ? tr(groups[(id-1)/10]) : ""; }
bool library_available(unsigned id)
{
    switch (id) {
        case 1: case 2: case 11: case 12: case 13: case 21: case 22: case 51: return true;
        case 71: return DAYLIGHT_STAGE >= 2;
        case 23: return DAYLIGHT_STAGE >= 3;
        default: return id>0 && id<101 && names[id] && DAYLIGHT_STAGE>=4;
    }
}
unsigned library_count(void)
{
    unsigned count = 0;
    for (unsigned id = 1; id <= 100; ++id) count += library_available(id);
    return count;
}
static void draw(void);
static void remember(void)
{
    int8_t group = (int8_t)category;
    resume_save(2, &group, sizeof(group));
}
static void select_item(lv_event_t *e)
{
    int item = (int)(intptr_t)lv_event_get_user_data(e);
    if (item < 0) {
        category = -item-1;
        remember();
        draw();
    } else if (launch_app) launch_app((uint8_t)item);
}
static void row(int index, const char *name, int target)
{
    lv_obj_t *button = kit_button(panel, 10, index * 44 + 2, 296, 41, name, index == 0 ? KIT_DEEP : KIT_PANEL, KIT_PAPER,
                                  select_item, (void *)(intptr_t)target);
    if (target > 0) app_icon_create(button, (unsigned)target, 8, 4, 2);
    lv_obj_align(lv_obj_get_child(button, 0), LV_ALIGN_LEFT_MID, target > 0 ? 49 : 13, 0);
    lv_obj_t *arrow = kit_label(button, 0, 0, ">", LV_FONT_DEFAULT, KIT_SKY);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -12, 0);
}
static void draw(void)
{
    kit_begin(panel, kit_key(0, (uint32_t)category));
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    int index = 0;
    for (int group = 0; group < 10; group++) {
        bool present = false;
        for (int id = group*10 + 1; id <= group*10+10; id++) {
            if (!library_available(id)) continue;
            present = true;
            if (category == group) row(index++, tr(names[id]), id);
        }
        if (present && category == -1) row(index++, tr(groups[group]), -(group + 1));
    }
    kit_end(panel);
    lv_obj_scroll_to_y(panel, 0, LV_ANIM_OFF);
}
void library_open(lv_obj_t *parent, void (*launch)(uint8_t))
{
    panel = parent;
    launch_app = launch;
    /* The group that was open is open again, also after a restart. */
    static bool resumed;
    int8_t group;
    if (!resumed && resume_load(2, &group, sizeof(group)) && group >= -1 && group < (int)(sizeof(groups) / sizeof(groups[0])))
        category = group;
    resumed = true;
    draw();
}
bool library_up(void)
{
    if (category < 0) return false;
    category = -1;
    remember();
    draw();
    return true;
}
