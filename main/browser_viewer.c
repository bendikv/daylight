#include "browser_viewer.h"
#include "kit.h"
#include "lang.h"
#include "touch_input.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "src/misc/lv_area_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    WIDTH = 320, HEIGHT = 240,
    VIEW_Y = 32, VIEW_HEIGHT = 174,
    FOOTER_Y = VIEW_Y + VIEW_HEIGHT,
    ACTION_Y = FOOTER_Y + 4,
    FIT_ZOOM = 100, MAX_ZOOM = 800,
    DOUBLE_TAP_MS = 300, DOUBLE_TAP_RADIUS = 20, MIN_PINCH_SPAN = 10,
    SWIPE_DISTANCE = 54,
};
static const unsigned zoom_levels[] = {FIT_ZOOM, 150, 200, 300, 400, 600, MAX_ZOOM};

typedef struct {
    lv_point_t focus;
    int x, y, width, height;
} image_anchor_t;

typedef struct {
    lv_obj_t *panel, *picture, *placeholder;
    lv_image_dsc_t descriptor;
    int width, height;
} swipe_neighbor_t;

static struct {
    lv_obj_t *root, *picture, *title, *status, *placeholder, *zoom_label, *counter;
    lv_obj_t *controls[BROWSER_VIEWER_LINK + 1];
    void (*dismiss)(void), (*follow)(void);
    void (*navigate)(int direction);
    lv_image_dsc_t descriptor;
    swipe_neighbor_t neighbors[2];
    unsigned zoom, labeled_zoom, ordinal, total;
    int x, y, draw_width, draw_height, swipe_x;
    lv_point_t origin, last, tap_point;
    uint32_t tap_time;
    bool pressed, dragging, paging, tap_waiting;
    struct {
        image_anchor_t anchor;
        unsigned span, zoom;
    } pinch;
} view;

static bool can_navigate(int direction)
{
    return view.navigate && (direction > 0 ? view.ordinal < view.total : view.ordinal > 1);
}

static unsigned fit_scale(unsigned width, unsigned height)
{
    unsigned x = WIDTH * LV_SCALE_NONE / width;
    unsigned y = VIEW_HEIGHT * LV_SCALE_NONE / height;
    return x < y ? x : y;
}

static lv_image_dsc_t describe_image(const browser_image_t *image)
{
    return (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = image->width, .h = image->height, .stride = image->width * 2u},
        .data_size = (uint32_t)image->width * image->height * 2u,
        .data = (const uint8_t *)image->pixels,
    };
}

static void show_status(void)
{
    bool has_message = lv_label_get_text(view.status)[0] != 0;
    bool in_header = has_message && view.descriptor.data;
    bool second_line = in_header || view.total > 1;
    lv_obj_set_flag(view.status, LV_OBJ_FLAG_HIDDEN, !in_header);
    lv_obj_set_flag(view.placeholder, LV_OBJ_FLAG_HIDDEN, !has_message || view.descriptor.data);
    lv_obj_set_y(view.title, second_line ? 2 : 6);
    lv_obj_set_y(view.zoom_label, second_line ? 2 : 7);
}

static int pan_offset(int wanted, int image, int window)
{
    if (image <= window) return 0;
    int over = image - window;
    int upper = over / 2, lower = upper - over;
    if (wanted < lower) return lower;
    return wanted > upper ? upper : wanted;
}

static void place_picture(void)
{
    view.x = pan_offset(view.x, view.draw_width, WIDTH);
    view.y = pan_offset(view.y, view.draw_height, VIEW_HEIGHT);
    lv_obj_set_pos(view.picture, (WIDTH - view.draw_width) / 2 + view.x + view.swipe_x,
                   (VIEW_HEIGHT - view.draw_height) / 2 + view.y);
}

static int exposed_neighbor(void)
{
    if (!view.swipe_x) return 0;
    int direction = view.swipe_x < 0 ? 1 : -1;
    return can_navigate(direction) ? direction : 0;
}

static void place_neighbors(void)
{
    int exposed = exposed_neighbor();
    for (int direction = -1; direction <= 1; direction += 2) {
        swipe_neighbor_t *neighbor = &view.neighbors[direction > 0];
        if (exposed == direction) lv_obj_set_x(neighbor->panel, direction * WIDTH + view.swipe_x);
        lv_obj_set_flag(neighbor->panel, LV_OBJ_FLAG_HIDDEN, exposed != direction);
    }
}

static void slide_picture(int x)
{
    if (view.swipe_x == x) return;
    view.swipe_x = x;
    if (view.descriptor.data) place_picture();
    else lv_obj_set_x(view.placeholder, 8 + x);
    place_neighbors();
}

static void stop_drag(void)
{
    view.pressed = view.dragging = view.paging = false;
    slide_picture(0);
}

static image_anchor_t anchor_at(lv_point_t focus)
{
    return (image_anchor_t){focus, view.x, view.y, view.draw_width, view.draw_height};
}

static void reframe_at(image_anchor_t before, lv_point_t focus)
{
    unsigned width = view.descriptor.header.w, height = view.descriptor.header.h;
    bool ready = width && height;
    kit_enable(view.controls[BROWSER_VIEWER_ZOOM_OUT], ready && view.zoom > FIT_ZOOM);
    kit_enable(view.controls[BROWSER_VIEWER_FIT], ready && view.zoom > FIT_ZOOM);
    kit_enable(view.controls[BROWSER_VIEWER_ZOOM_IN], ready && view.zoom < MAX_ZOOM);
    if (view.labeled_zoom != view.zoom) {
        lv_label_set_text_fmt(view.zoom_label, "%u%%", view.zoom);
        view.labeled_zoom = view.zoom;
    }
    if (!ready) return;

    unsigned scale = fit_scale(width, height) * view.zoom / FIT_ZOOM;
    lv_image_set_antialias(view.picture, scale < LV_SCALE_NONE);
    lv_image_set_scale(view.picture, scale ? scale : 1);

    view.draw_width = lv_image_get_transformed_width(view.picture);
    view.draw_height = lv_image_get_transformed_height(view.picture);
    /* Keep the same point on the image beneath the gesture focus. */
    if (before.width > 0) view.x = focus.x + (before.x - before.focus.x) * view.draw_width / before.width;
    if (before.height > 0) view.y = focus.y + (before.y - before.focus.y) * view.draw_height / before.height;
    place_picture();
}

static void reframe(void)
{
    lv_point_t center = {0, 0};
    reframe_at(anchor_at(center), center);
}

static lv_point_t canvas_focus(lv_point_t point)
{
    return (lv_point_t){point.x - WIDTH / 2, point.y - VIEW_Y - VIEW_HEIGHT / 2};
}

static uint32_t distance_squared(lv_point_t a, lv_point_t b)
{
    int dx = a.x - b.x, dy = a.y - b.y;
    return (uint32_t)(dx * dx + dy * dy);
}

static void pinch_picture(const lv_point_t points[2])
{
    stop_drag();
    view.tap_waiting = false;
    if (!points || !view.descriptor.data) {
        view.pinch.span = 0;
        return;
    }
    unsigned span = (unsigned)lv_sqrt32(distance_squared(points[0], points[1]));
    lv_point_t focus = canvas_focus((lv_point_t){(points[0].x + points[1].x) / 2,
                                                 (points[0].y + points[1].y) / 2});
    if (!view.pinch.span) {
        if (span < MIN_PINCH_SPAN) return;
        view.pinch.span = span;
        view.pinch.zoom = view.zoom;
        view.pinch.anchor = anchor_at(focus);
        return;
    }
    unsigned zoom = (view.pinch.zoom * span + view.pinch.span / 2) / view.pinch.span;
    view.zoom = zoom < FIT_ZOOM ? FIT_ZOOM : zoom > MAX_ZOOM ? MAX_ZOOM : zoom;
    reframe_at(view.pinch.anchor, focus);
}

static void tap_picture(lv_event_t *event)
{
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input || !view.descriptor.data) return;
    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (view.tap_waiting && lv_tick_elaps(view.tap_time) <= DOUBLE_TAP_MS &&
        distance_squared(point, view.tap_point) <= DOUBLE_TAP_RADIUS * DOUBLE_TAP_RADIUS) {
        view.tap_waiting = false;
        lv_point_t focus = canvas_focus(point);
        view.zoom = view.zoom <= MAX_ZOOM / 2 ? view.zoom * 2 : MAX_ZOOM;
        reframe_at(anchor_at(focus), focus);
    } else {
        view.tap_point = point;
        view.tap_time = lv_tick_get();
        view.tap_waiting = true;
    }
}

static int swipe_direction(lv_point_t point, int threshold)
{
    int dx = point.x - view.origin.x, dy = point.y - view.origin.y;
    if (abs(dx) < threshold || abs(dx) < 2 * abs(dy)) return 0;
    return dx < 0 ? 1 : -1;
}

static void drag_picture(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESS_LOST) {
        stop_drag();
        view.tap_waiting = false;
        return;
    }
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input) return;

    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (code == LV_EVENT_RELEASED) {
        int direction = view.pressed && view.paging ? swipe_direction(point, SWIPE_DISTANCE) : 0;
        stop_drag();
        if (direction && can_navigate(direction)) {
            view.tap_waiting = false;
            ui_cancel_touch();
            view.navigate(direction);
        }
    } else if (code == LV_EVENT_PRESSED) {
        view.origin = view.last = point;
        view.pressed = true;
        view.dragging = false;
        view.paging = view.zoom == FIT_ZOOM && view.total > 1 && view.navigate;
    } else if (view.pressed && (point.x != view.last.x || point.y != view.last.y)) {
        if (!view.dragging && ui_touch_is_stationary(view.controls[BROWSER_VIEWER_IMAGE])) return;
        view.dragging = true;
        view.tap_waiting = false;
        if (view.paging) {
            int direction = swipe_direction(point, 1);
            int dx = point.x - view.origin.x;
            slide_picture(!direction ? 0 : can_navigate(direction) ? dx : dx / 4);
        } else if (view.descriptor.data && view.zoom > FIT_ZOOM) {
            view.x += point.x - view.last.x;
            view.y += point.y - view.last.y;
            place_picture();
        }
        view.last = point;
    }
}

static void action(lv_event_t *event)
{
    browser_viewer_control_t control = (browser_viewer_control_t)(intptr_t)lv_event_get_user_data(event);
    view.tap_waiting = false;
    switch (control) {
    case BROWSER_VIEWER_BACK:
        if (view.dismiss) view.dismiss();
        return;
    case BROWSER_VIEWER_LINK:
        if (view.follow) view.follow();
        return;
    case BROWSER_VIEWER_ZOOM_OUT:
        for (size_t i = sizeof(zoom_levels) / sizeof(*zoom_levels); i-- > 0;)
            if (zoom_levels[i] < view.zoom) { view.zoom = zoom_levels[i]; break; }
        break;
    case BROWSER_VIEWER_FIT:
        view.zoom = FIT_ZOOM;
        view.x = view.y = 0;
        break;
    case BROWSER_VIEWER_ZOOM_IN:
        for (size_t i = 0; i < sizeof(zoom_levels) / sizeof(*zoom_levels); ++i)
            if (zoom_levels[i] > view.zoom) { view.zoom = zoom_levels[i]; break; }
        break;
    default:
        return;
    }
    reframe();
}

static void button(browser_viewer_control_t control, int x, int y, int width, const char *title, int fill)
{
    view.controls[control] = kit_button(view.root, x, y, width, 28, title, fill, KIT_PAPER,
                                        action, (void *)(intptr_t)control);
}

static void place_zoom_button(browser_viewer_control_t control, int x, int width)
{
    lv_obj_t *obj = view.controls[control];
    lv_obj_t *caption = lv_obj_get_child(obj, 0);
    lv_obj_set_x(obj, x);
    lv_obj_set_width(obj, width);
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(caption), KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(caption, size.x > width - 10 || size.y > 26 ? KIT_SMALL : KIT_BODY, 0);
    lv_obj_set_width(caption, width - 6);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_DOTS);
}

static void make_neighbor(lv_obj_t *canvas, swipe_neighbor_t *neighbor)
{
    neighbor->panel = kit_box(canvas, 0, 0, WIDTH, VIEW_HEIGHT, KIT_INK);
    neighbor->picture = kit_image(neighbor->panel, 0, 0, NULL);
    lv_image_set_pivot(neighbor->picture, 0, 0);
    neighbor->placeholder = kit_fitted(neighbor->panel, 8,
        (VIEW_HEIGHT - lv_font_get_line_height(KIT_BODY)) / 2,
        WIDTH - 16, tr("Loading image..."), KIT_BODY, KIT_MUTED);
    lv_obj_set_style_text_align(neighbor->placeholder, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_add_flag(neighbor->panel, LV_OBJ_FLAG_HIDDEN);
}

bool browser_viewer_open(void (*dismiss)(void), void (*follow)(void), void (*navigate)(int direction))
{
    if (view.root || !dismiss) return false;
    view.dismiss = dismiss;
    view.follow = follow;
    view.navigate = navigate;
    view.zoom = FIT_ZOOM;

    kit_hold();
    view.root = kit_box(lv_layer_top(), 0, 0, WIDTH, HEIGHT, KIT_INK);
    lv_obj_add_flag(view.root, LV_OBJ_FLAG_CLICKABLE);
    kit_box(view.root, 0, VIEW_Y - 1, WIDTH, 1, KIT_LINE);
    kit_box(view.root, 0, FOOTER_Y, WIDTH, 1, KIT_LINE);
    button(BROWSER_VIEWER_BACK, 6, 2, 62, tr("Back"), KIT_PANEL);

    view.title = kit_fitted(view.root, 77, 6, 170, tr("Image"), KIT_BODY, KIT_PAPER);
    view.zoom_label = kit_fitted(view.root, 250, 7, 64, "", KIT_BODY, KIT_SKY);
    lv_obj_set_style_text_align(view.zoom_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    view.status = kit_fitted(view.root, 77, 21, 237, "", KIT_SMALL, KIT_MUTED);
    view.counter = kit_fitted(view.root, 254, 21, 60, "", KIT_SMALL, KIT_SKY);
    lv_obj_set_style_text_align(view.counter, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_add_flag(view.counter, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *canvas = kit_box(view.root, 0, VIEW_Y, WIDTH, VIEW_HEIGHT, KIT_INK);
    lv_obj_add_flag(canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    view.controls[BROWSER_VIEWER_IMAGE] = canvas;
    lv_obj_add_event_cb(canvas, drag_picture, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(canvas, drag_picture, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(canvas, drag_picture, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(canvas, drag_picture, LV_EVENT_PRESS_LOST, NULL);
    ui_bind_tap(canvas, tap_picture, NULL);
    ui_touch_bind_pinch(canvas, pinch_picture);
    view.picture = kit_image(canvas, 0, 0, NULL);
    lv_image_set_pivot(view.picture, 0, 0);
    lv_obj_add_flag(view.picture, LV_OBJ_FLAG_HIDDEN);
    view.placeholder = kit_fitted(canvas, 8, (VIEW_HEIGHT - lv_font_get_line_height(KIT_BODY)) / 2,
                                  WIDTH - 16, "", KIT_BODY, KIT_MUTED);
    lv_obj_set_style_text_align(view.placeholder, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    make_neighbor(canvas, &view.neighbors[0]);
    make_neighbor(canvas, &view.neighbors[1]);
    browser_viewer_set_status(tr("Loading image..."));

    button(BROWSER_VIEWER_ZOOM_OUT, 6, ACTION_Y, 98, tr("Zoom -"), KIT_PANEL);
    button(BROWSER_VIEWER_FIT, 110, ACTION_Y, 100, tr("Fit"), KIT_PANEL);
    button(BROWSER_VIEWER_ZOOM_IN, 216, ACTION_Y, 98, tr("Zoom +"), KIT_ROYAL);
    button(BROWSER_VIEWER_LINK, 221, ACTION_Y, 93, tr("Open link"), KIT_PANEL);
    lv_obj_add_flag(view.controls[BROWSER_VIEWER_LINK], LV_OBJ_FLAG_HIDDEN);
    reframe();
    kit_release(true);
    return true;
}

void browser_viewer_set_entry(const char *description, bool linked, unsigned ordinal, unsigned total)
{
    if (!view.root) return;
    stop_drag();
    browser_viewer_set_neighbor(-1, NULL);
    browser_viewer_set_neighbor(1, NULL);
    view.tap_waiting = false;
    view.pinch.span = 0;
    view.zoom = FIT_ZOOM;
    view.x = view.y = 0;
    view.ordinal = ordinal;
    view.total = total;
    browser_viewer_set_image(NULL);
    browser_viewer_set_status(tr("Loading image..."));

    char title[256] = "";
    if (description && *description)
        pixel_font_clean((const uint8_t *)description, strlen(description), title, sizeof(title));
    lv_label_set_text(view.title, title[0] ? title : tr("Image"));
    lv_obj_set_width(view.status, total > 1 ? 173 : 237);
    lv_obj_set_flag(view.counter, LV_OBJ_FLAG_HIDDEN, total <= 1);
    if (total > 1) lv_label_set_text_fmt(view.counter, "%u/%u", ordinal, total);

    linked = linked && view.follow;
    lv_obj_set_flag(view.controls[BROWSER_VIEWER_LINK], LV_OBJ_FLAG_HIDDEN, !linked);
    place_zoom_button(BROWSER_VIEWER_ZOOM_OUT, 6, linked ? 70 : 98);
    place_zoom_button(BROWSER_VIEWER_FIT, linked ? 82 : 110, linked ? 57 : 100);
    place_zoom_button(BROWSER_VIEWER_ZOOM_IN, linked ? 145 : 216, linked ? 70 : 98);
}

void browser_viewer_set_status(const char *text)
{
    if (!view.status) return;
    lv_label_set_text(view.status, text ? text : "");
    lv_label_set_text(view.placeholder, text ? text : "");
    show_status();
}

void browser_viewer_set_image(const browser_image_t *image)
{
    if (!view.picture) return;
    lv_image_set_src(view.picture, NULL);
    lv_image_cache_drop(&view.descriptor);
    if (!image || !image->pixels || !image->width || !image->height) {
        view.descriptor = (lv_image_dsc_t){0};
        view.draw_width = view.draw_height = 0;
        lv_obj_add_flag(view.picture, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_x(view.placeholder, 8 + view.swipe_x);
        show_status();
        reframe();
        return;
    }
    view.descriptor = describe_image(image);
    lv_image_set_src(view.picture, &view.descriptor);
    reframe();
    lv_obj_remove_flag(view.picture, LV_OBJ_FLAG_HIDDEN);
    show_status();
}

void browser_viewer_set_neighbor(int direction, const browser_image_t *preview)
{
    if (!view.root || (direction != -1 && direction != 1)) return;
    swipe_neighbor_t *neighbor = &view.neighbors[direction > 0];
    bool ready = preview && preview->pixels && preview->width && preview->height;
    if (ready && neighbor->descriptor.data == (const uint8_t *)preview->pixels &&
        neighbor->descriptor.header.w == preview->width && neighbor->descriptor.header.h == preview->height) return;
    lv_image_set_src(neighbor->picture, NULL);
    lv_image_cache_drop(&neighbor->descriptor);
    neighbor->descriptor = ready ? describe_image(preview) : (lv_image_dsc_t){0};
    if (ready) {
        unsigned scale = fit_scale(preview->width, preview->height);
        lv_image_set_src(neighbor->picture, &neighbor->descriptor);
        lv_image_set_antialias(neighbor->picture, scale < LV_SCALE_NONE);
        lv_image_set_scale(neighbor->picture, scale ? scale : 1);
        neighbor->width = lv_image_get_transformed_width(neighbor->picture);
        neighbor->height = lv_image_get_transformed_height(neighbor->picture);
        lv_obj_set_pos(neighbor->picture, (WIDTH - neighbor->width) / 2, (VIEW_HEIGHT - neighbor->height) / 2);
    } else {
        neighbor->width = neighbor->height = 0;
    }
    lv_obj_set_flag(neighbor->picture, LV_OBJ_FLAG_HIDDEN, !ready);
    lv_obj_set_flag(neighbor->placeholder, LV_OBJ_FLAG_HIDDEN, ready);
}

bool browser_viewer_active(void)
{
    return view.root != NULL;
}

void browser_viewer_close(void)
{
    if (!view.root) return;
    browser_viewer_set_neighbor(-1, NULL);
    browser_viewer_set_neighbor(1, NULL);
    lv_image_set_src(view.picture, NULL);
    lv_image_cache_drop(&view.descriptor);
    lv_obj_delete(view.root);
    memset(&view, 0, sizeof(view));
}

bool browser_viewer_report(unsigned *zoom_percent, int *x, int *y, unsigned *width, unsigned *height)
{
    if (!view.root) return false;
    if (zoom_percent) *zoom_percent = view.zoom;
    if (x) *x = view.x;
    if (y) *y = view.y;
    if (width) *width = view.descriptor.header.w;
    if (height) *height = view.descriptor.header.h;
    return true;
}

bool browser_viewer_control_area(browser_viewer_control_t control, lv_area_t *area)
{
    if (!area || (unsigned)control > BROWSER_VIEWER_LINK || !view.controls[control]) return false;
    if (lv_obj_has_flag(view.controls[control], LV_OBJ_FLAG_HIDDEN)) return false;
    lv_obj_update_layout(view.controls[control]);
    lv_obj_get_coords(view.controls[control], area);
    return true;
}

bool browser_viewer_neighbor_area(lv_area_t *area)
{
    if (!area || !view.root) return false;
    int direction = exposed_neighbor();
    if (!direction) return false;
    swipe_neighbor_t *neighbor = &view.neighbors[direction > 0];
    if (!neighbor->descriptor.data) return false;
    lv_area_t canvas;
    lv_obj_get_coords(view.controls[BROWSER_VIEWER_IMAGE], &canvas);
    int x = canvas.x1 + direction * WIDTH + view.swipe_x + (WIDTH - neighbor->width) / 2;
    int y = canvas.y1 + (VIEW_HEIGHT - neighbor->height) / 2;
    lv_area_t image = {x, y, x + neighbor->width - 1, y + neighbor->height - 1};
    return lv_area_intersect(area, &canvas, &image);
}

bool browser_viewer_swipe_state(int *offset, int *direction, bool *preview_visible)
{
    if (!view.root) return false;
    if (offset) *offset = view.swipe_x;
    if (direction) *direction = exposed_neighbor();
    if (preview_visible) {
        lv_area_t area;
        *preview_visible = browser_viewer_neighbor_area(&area);
    }
    return true;
}
