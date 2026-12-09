#include "app_list.h"
#include "lang.h"
#include "kit.h"
#include "app_icons.h"

#include <string.h>
#include "pixel_font.h"
#include "touch_input.h"

enum {
    APP_COUNT = 6, LIST_X = 12, LIST_Y = 46, LIST_W = 296, LIST_H = 185,
    ROW_PITCH = 44, HANDLE_W = 50, ROW_W = LIST_W - 6,
};

static const char *const app_names[APP_COUNT] = {
    N_("Home"), N_("Focus timer"), N_("Voice notes"), N_("Clock"), N_("Alarm"), N_("Settings")
};

static struct {
    lv_obj_t *viewport;
    lv_obj_t *rows[APP_COUNT];
    uint8_t order[APP_COUNT];
    int held_id, source, destination;
    lv_point_t start;
    int grab_y;
    bool moving;
    uint32_t scroll_tick;
    void (*open_app)(uint8_t);
    void (*reordered)(const uint8_t order[APP_COUNT]);
} picker = {.held_id = -1};

static lv_obj_t *rectangle(lv_obj_t *parent, int x, int y, int w, int h, int color)
{
    return kit_box(parent, x, y, w, h, color);
}

static void body_tapped(lv_event_t *event)
{
    if (picker.held_id < 0 && picker.open_app)
        picker.open_app((uint8_t)(uintptr_t)lv_event_get_user_data(event));
}

static bool inside(lv_point_t p, const lv_area_t *area)
{
    return p.x >= area->x1 && p.x <= area->x2 && p.y >= area->y1 && p.y <= area->y2;
}

static void position_rows(void)
{
    for (int slot = 0; slot < APP_COUNT; ++slot) {
        int position = slot;
        if (picker.moving) {
            if (slot == picker.source) continue;
            if (picker.source < slot && slot <= picker.destination) --position;
            if (picker.destination <= slot && slot < picker.source) ++position;
        }
        lv_obj_set_y(picker.rows[picker.order[slot]], position * ROW_PITCH);
    }
}

void app_list_cancel_drag(void)
{
    if (!picker.viewport || picker.held_id < 0) return;
    lv_obj_set_style_bg_color(picker.rows[picker.held_id], lv_color_hex(KIT_PANEL), 0);
    picker.held_id = -1;
    picker.moving = false;
    position_rows();
}

static void track_drag(lv_point_t point, const lv_area_t *area)
{
    if (!picker.moving) {
        int32_t dy = point.y - picker.start.y;
        if (dy > -6 && dy < 6) return;
        picker.moving = true;
        lv_obj_move_to_index(picker.rows[picker.held_id], -1);
        lv_obj_set_style_bg_color(picker.rows[picker.held_id], lv_color_hex(KIT_ROYAL), 0);
        picker.scroll_tick = lv_tick_get();
    }

    uint32_t elapsed = lv_tick_elaps(picker.scroll_tick);
    if (elapsed >= 12) {
        int step = (int)(elapsed > 64 ? 64 : elapsed) / 6;
        int offset = lv_obj_get_scroll_y(picker.viewport);
        if (point.y <= area->y1 + 18) lv_obj_scroll_to_y(picker.viewport, offset - step, LV_ANIM_OFF);
        if (point.y >= area->y2 - 18) lv_obj_scroll_to_y(picker.viewport, offset + step, LV_ANIM_OFF);
        picker.scroll_tick = lv_tick_get();
    }

    int y = point.y - area->y1 + lv_obj_get_scroll_y(picker.viewport) - picker.grab_y;
    if (y < 0) y = 0;
    if (y > (APP_COUNT - 1) * ROW_PITCH) y = (APP_COUNT - 1) * ROW_PITCH;
    int destination = (y + ROW_PITCH / 2) / ROW_PITCH;
    if (destination != picker.destination) {
        picker.destination = destination;
        position_rows();
    }
    lv_obj_set_y(picker.rows[picker.held_id], y);
}

static void finish_drag(void)
{
    int from = picker.source, to = picker.destination;
    bool changed = picker.moving && from != to;
    if (changed) {
        uint8_t id = picker.order[from];
        if (from < to) memmove(&picker.order[from], &picker.order[from + 1], (size_t)(to - from));
        else memmove(&picker.order[to + 1], &picker.order[to], (size_t)(from - to));
        picker.order[to] = id;
    }
    app_list_cancel_drag();
    if (changed && picker.reordered) picker.reordered(picker.order);
}

static void handle_pointer(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
        code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    int id = (int)(uintptr_t)lv_event_get_user_data(event);
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input) return;
    lv_point_t point;
    lv_area_t area;
    lv_indev_get_point(input, &point);
    lv_obj_get_coords(picker.viewport, &area);

    if (code == LV_EVENT_PRESSED) {
        app_list_cancel_drag();
        picker.held_id = id;
        picker.start = point;
        lv_area_t row_area;
        lv_obj_get_coords(picker.rows[id], &row_area);
        picker.grab_y = point.y - row_area.y1;
        for (int i = 0; i < APP_COUNT; ++i)
            if (picker.order[i] == id) picker.source = i;
        picker.destination = picker.source;
        return;
    }
    if (picker.held_id != id) return;
    if (code == LV_EVENT_PRESS_LOST || !inside(point, &area)) {
        app_list_cancel_drag();
        return;
    }
    track_drag(point, &area);
    if (code == LV_EVENT_RELEASED) finish_drag();
}

static void clear_picker(lv_event_t *event)
{
    if (lv_event_get_target(event) == picker.viewport) {
        picker.viewport = NULL;
        picker.held_id = -1;
        picker.moving = false;
    }
}

void app_list_create(lv_obj_t *screen, const uint8_t order[APP_COUNT], unsigned active_slot,
                     void (*open_app)(uint8_t), void (*reordered)(const uint8_t order[APP_COUNT]))
{
    if (picker.viewport) lv_obj_delete(picker.viewport);
    unsigned seen = 0;
    for (int i = 0; order && i < APP_COUNT; ++i)
        if (order[i] < APP_COUNT) seen |= 1u << order[i];
    for (int i = 0; i < APP_COUNT; ++i)
        picker.order[i] = seen == (1u << APP_COUNT) - 1 ? order[i] : (uint8_t)i;
    picker.open_app = open_app;
    picker.reordered = reordered;
    picker.viewport = lv_obj_create(screen);
    lv_obj_remove_style_all(picker.viewport);
    lv_obj_set_pos(picker.viewport, LIST_X, LIST_Y);
    lv_obj_set_size(picker.viewport, LIST_W, LIST_H);
    lv_obj_add_flag(picker.viewport, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_remove_flag(picker.viewport, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scroll_dir(picker.viewport, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(picker.viewport, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_width(picker.viewport, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(picker.viewport, lv_color_hex(KIT_LINE), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(picker.viewport, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_add_event_cb(picker.viewport, clear_picker, LV_EVENT_DELETE, NULL);

    for (int i = 0; i < APP_COUNT; ++i) {
        int id = picker.order[i];
        lv_obj_t *row = rectangle(picker.viewport, 0, i * ROW_PITCH, ROW_W, ROW_PITCH - 3, KIT_PANEL);
        picker.rows[id] = row;
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, 2, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(KIT_LINE), 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        ui_bind_tap(row, body_tapped, (void *)(uintptr_t)id);
        static const uint8_t program_ids[] = {1,13,51,11,12,2};
        app_icon_create(row, program_ids[id], 8, 4, 2);
        lv_obj_t *name = lv_label_create(row);
        lv_obj_remove_style_all(name);
        lv_label_set_text_static(name, tr(app_names[id]));
        lv_obj_set_style_text_font(name, &day_pixel_body, 0);
        lv_obj_set_style_text_color(name, lv_color_hex(KIT_PAPER), 0);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 49, 0);
        lv_obj_remove_flag(name, LV_OBJ_FLAG_CLICKABLE);

        if((unsigned)id == active_slot) {
            rectangle(row, 0, 3, 3, ROW_PITCH - 11, KIT_ROYAL);
            lv_obj_t *current = lv_label_create(row);
            lv_obj_remove_style_all(current);
            lv_label_set_text_static(current, tr("OPEN"));
            lv_obj_set_style_text_font(current, &day_pixel_small, 0);
            lv_obj_set_style_text_color(current, lv_color_hex(KIT_MUTED), 0);
            lv_obj_align(current, LV_ALIGN_RIGHT_MID, -HANDLE_W - 9, 0);
        }
        lv_obj_t *handle = rectangle(row, ROW_W - HANDLE_W, 0, HANDLE_W, ROW_PITCH - 5, KIT_RAISED);
        lv_obj_add_flag(handle, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_remove_flag(handle, LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_set_style_bg_color(handle, lv_color_hex(KIT_ROYAL), LV_STATE_PRESSED);
        lv_obj_add_event_cb(handle, handle_pointer, LV_EVENT_ALL, (void *)(uintptr_t)id);
        for (int stripe = 0; stripe < 3; ++stripe)
            rectangle(handle, (HANDLE_W - 18) / 2, 12 + stripe * 6, 18, 3, KIT_MUTED);
    }
}
