#include "network_tools_ui.h"
#include "settings.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#endif
lv_obj_t *netui_box(lv_obj_t *parent, int x, int y, int w, int h, int color)
{
    return kit_box(parent, x, y, w, h, color);
}
lv_obj_t *netui_text(lv_obj_t *p, int x, int y, int width, const char *s, bool small, int color)
{
    lv_obj_t *l = kit_label(p, x, y, s, small ? KIT_SMALL : KIT_BODY, color);
    if (width > 0)
        lv_obj_set_width(l, width);
    return l;
}
static void tapped(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    netui_tap_fn callback = (netui_tap_fn)lv_event_get_user_data(e);
    callback(id);
}
lv_obj_t *netui_button(lv_obj_t *p, int x, int y, int w, int h, const char *s, int id,
                       netui_tap_fn callback, int color)
{
    lv_obj_t *b = kit_button(p, x, y, w, h, s, color, KIT_PAPER, tapped, (void *)callback);
    lv_obj_set_user_data(b, (void *)(intptr_t)id);
    if (h < 31 && strlen(s) > 1)
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), KIT_SMALL, 0);
    return b;
}
bool netui_load(const char *key, void *data, size_t size) { return settings_read("daynet", key, data, size); }
bool netui_save(const char *key, const void *data, size_t size) { return settings_write("daynet", key, data, size); }
