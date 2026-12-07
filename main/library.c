#include "library.h"
#include "settings.h"
#include "kit.h"
#include "app_icons.h"
#include "os_stage.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <stdint.h>

static const char *const names[101] = {
    [0] = "Library",
    [1] = "Daylight Home",
    [2] = "Settings",
    [3] = "App Finder",
    [5] = "Power Monitor",
    [6] = "Resource Monitor",
    [11] = "Clock",
    [12] = "Daily Alarm",
    [13] = "Focus Timer",
    [14] = "Stopwatch",
    [15] = "Multi-Timer",
    [21] = "Files",
    [22] = "SD Manager",
    [23] = "SD App Library",
    [24] = "Text Editor",
    [27] = "File Integrity",
    [30] = "Book Reader",
    [31] = "Tasks",
    [32] = "Packing Lists",
    [33] = "Expenses",
    [41] = "Calculator",
    [42] = "Unit Converter",
    [51] = "Voice Notes",
    [52] = "Audio Player",
    [53] = "Metronome",
    [58] = "Image Viewer",
    [59] = "Pixel Paint",
    [71] = "Wi-Fi Manager",
    [72] = "Connection Check",
    [73] = "Bluetooth",
    [76] = "File Transfer",
    [80] = "Clock Sync",
};
static const char *const groups[] = {
    "System", "Time and focus", "Files and storage", "Organizer", "Calculators",
    "Sound and media", "Field instruments", "Network", "Reference", "Workshop"
};
static int category = -1;
static lv_obj_t *panel;
static void (*launch_app)(uint8_t);
const char *library_name(unsigned id) { return id <= 100 && names[id] ? names[id] : ""; }
const char *library_group(unsigned id) { return id && id<=100 ? groups[(id-1)/10] : ""; }
bool library_available(unsigned id)
{
    switch (id) {
        case 1: case 2: case 11: case 12: case 13: case 21: case 22: case 51: return true;
        case 71: return DAYLIGHT_STAGE >= 2;
        case 23: return DAYLIGHT_STAGE >= 3;
        default: return id>0 && id<101 && names[id] && DAYLIGHT_STAGE>=4;
    }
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
            if (category == group) row(index++, names[id], id);
        }
        if (present && category == -1) row(index++, groups[group], -(group + 1));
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
