#include "kit.h"
#include "lang.h"
#include "lvgl_private.h"
#include "touch_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void kit_battery_text(char *out, size_t size, int percent)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (percent >= 0 && percent < 5) {
        snprintf(out, size, "%s", tr("Low"));
        return;
    }
#endif
    snprintf(out, size, "%d%%", percent);
}

/* Objects the kit made carry MADE and may be reused. STALE marks everything
   that was on the page when a rebuild began and has not been reused yet.
   PAGE marks what a finished rebuild left on its page. Only those objects are
   reused: anything put there outside kit_begin and kit_end belongs to someone else. */
enum { PAGE = LV_OBJ_FLAG_USER_2, MADE = LV_OBJ_FLAG_USER_3, STALE = LV_OBJ_FLAG_USER_4 };

typedef struct { lv_obj_t *obj; uint32_t look; lv_area_t area; } seen_t;
typedef struct { lv_obj_t *parent; uint32_t cursor; } slot_t;

static struct {
    lv_obj_t *root;       /* the page being rebuilt, or NULL */
    lv_obj_t *open_root;  /* the root between kit_begin and kit_end, reused or not */
    lv_obj_t *known_root; /* the page drawn last, and its key */
    uint32_t known_key;
    int depth, held;
    seen_t *seen;
    uint32_t seen_count;
    slot_t *slots;
    uint32_t slot_count, slot_room;
    lv_area_t gone[12];
    uint32_t gone_count;
    uint32_t outside;
    lv_obj_t *pressed;
    uint32_t pressed_as;
    lv_obj_flag_t box_flags, label_flags, image_flags;
    lv_timer_t *guard;
    kit_stats_t stats;
} kit;

static lv_color_t ink_of(int rgb) { return lv_color_hex((uint32_t)rgb); }

/* The looks every control shares are kept once, not copied into each button. */
static lv_style_t pressed_look, disabled_look, edge_line, edge_sky, scrollbar_look;
static void shared_looks(void)
{
    static bool ready;
    if (ready) return;
    ready = true;
    lv_style_init(&pressed_look);
    lv_style_set_bg_opa(&pressed_look, LV_OPA_70);
    lv_style_init(&disabled_look);
    lv_style_set_bg_color(&disabled_look, ink_of(KIT_PANEL));
    lv_style_set_text_opa(&disabled_look, LV_OPA_50);
    lv_style_set_text_color(&disabled_look, ink_of(KIT_MUTED));
    lv_style_t *edges[] = {&edge_line, &edge_sky};
    for (int i = 0; i < 2; ++i) {
        lv_style_init(edges[i]);
        lv_style_set_border_side(edges[i], LV_BORDER_SIDE_BOTTOM);
        lv_style_set_border_width(edges[i], 2);
        lv_style_set_border_color(edges[i], ink_of(i ? KIT_SKY : KIT_LINE));
    }
    lv_style_init(&scrollbar_look);
    lv_style_set_bg_color(&scrollbar_look, ink_of(KIT_LINE));
    lv_style_set_bg_opa(&scrollbar_look, LV_OPA_COVER);
    lv_style_set_width(&scrollbar_look, 3);
}

/* ---- what an object looks like, as one number ---- */
static uint32_t mix(uint32_t h, const void *bytes, size_t count)
{
    const uint8_t *p = bytes;
    while (count--) h = (h ^ *p++) * 16777619u;
    return h;
}
static uint32_t mix_word(uint32_t h, uintptr_t value) { return mix(h, &value, sizeof(value)); }
static uint32_t events_of(lv_obj_t *obj, uint32_t h)
{
    for (uint32_t i = 0, n = lv_obj_get_event_count(obj); i < n; ++i) {
        lv_event_dsc_t *e = lv_obj_get_event_dsc(obj, i);
        if (e->filter & LV_EVENT_MARKED_DELETING) continue;
        h = mix_word(h, (uintptr_t)e->cb);
        h = mix_word(h, (uintptr_t)e->user_data);
        h = mix_word(h, e->filter);
    }
    return h;
}
static uint32_t look_of(lv_obj_t *obj)
{
    uint32_t h = 2166136261u;
    h = mix(h, &obj->coords, sizeof(obj->coords));
    h = mix_word(h, (uintptr_t)obj->class_p);
    h = mix_word(h, obj->state);
    h = mix_word(h, obj->flags & ~(lv_obj_flag_t)(STALE | PAGE));
    for (uint32_t i = 0; i < obj->style_cnt; ++i) {
        const lv_obj_style_t *entry = &obj->styles[i];
        h = mix_word(h, entry->selector);
        const lv_style_t *style = entry->style;
        if (!entry->is_local || style->prop_cnt == 255) { h = mix_word(h, (uintptr_t)style); continue; }
        const uint8_t *values = style->values_and_props;
        const lv_style_prop_t *props = (const lv_style_prop_t *)values + style->prop_cnt * sizeof(lv_style_value_t);
        for (uint32_t p = 0; p < style->prop_cnt; ++p) {
            h = mix(h, &props[p], sizeof(props[p]));
            lv_style_value_t value;
            memcpy(&value, values + p * sizeof(lv_style_value_t), sizeof(value));
            /* Numbers and colours fill the low four bytes; a pointer may need all of them. */
            h = mix(h, &value.num, sizeof(value.num));
            if (props[p] == LV_STYLE_TEXT_FONT || props[p] == LV_STYLE_BG_IMAGE_SRC) h = mix_word(h, (uintptr_t)value.ptr);
        }
    }
    h = events_of(obj, h);
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *text = lv_label_get_text(obj);
        h = mix(h, text, strlen(text));
        h = mix_word(h, lv_label_get_long_mode(obj));
    }
    if (lv_obj_check_type(obj, &lv_image_class)) h = mix_word(h, (uintptr_t)lv_image_get_src(obj));
    h = mix_word(h, (uintptr_t)lv_obj_get_scroll_x(obj));
    h = mix_word(h, (uintptr_t)lv_obj_get_scroll_y(obj));
    return h;
}
/* What a pressed control does and says: a rebuild may keep the press only when both are the same. */
static uint32_t meaning_of(lv_obj_t *obj)
{
    uint32_t h = events_of(obj, 2166136261u);
    h = mix_word(h, (uintptr_t)obj->user_data);
    for (uint32_t i = 0, n = lv_obj_get_child_count(obj); i < n; ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, (int32_t)i);
        if (!lv_obj_check_type(child, &lv_label_class)) continue;
        const char *text = lv_label_get_text(child);
        h = mix(h, text, strlen(text));
    }
    return h;
}

/* ---- the rebuild ---- */
static bool rebuilding(void) { return kit.root != NULL; }
static uint32_t count_below(lv_obj_t *obj)
{
    uint32_t n = lv_obj_get_child_count(obj), total = n;
    for (uint32_t i = 0; i < n; ++i) total += count_below(lv_obj_get_child(obj, (int32_t)i));
    return total;
}
static void remember_below(lv_obj_t *obj)
{
    for (uint32_t i = 0, n = lv_obj_get_child_count(obj); i < n; ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, (int32_t)i);
        child->flags |= STALE;
        kit.seen[kit.seen_count++] = (seen_t){child, look_of(child), child->coords};
        remember_below(child);
    }
}
static slot_t *slot_of(lv_obj_t *parent)
{
    for (uint32_t i = kit.slot_count; i-- > 0;)
        if (kit.slots[i].parent == parent) return &kit.slots[i];
    return NULL;
}
static slot_t *add_slot(lv_obj_t *parent)
{
    if (kit.slot_count == kit.slot_room) {
        uint32_t room = kit.slot_room ? kit.slot_room * 2 : 32;
        slot_t *grown = realloc(kit.slots, room * sizeof(slot_t));
        if (!grown) return NULL;
        kit.slots = grown;
        kit.slot_room = room;
    }
    kit.slots[kit.slot_count] = (slot_t){parent, 0};
    return &kit.slots[kit.slot_count++];
}
static void note_gone(const lv_area_t *area)
{
    if (kit.gone_count < sizeof(kit.gone) / sizeof(kit.gone[0])) kit.gone[kit.gone_count++] = *area;
    else lv_area_join(&kit.gone[0], &kit.gone[0], area);
}
static void drop(lv_obj_t *obj)
{
    note_gone(&obj->coords);
    ++kit.stats.removed;
    lv_obj_delete(obj);
}
/* Returns an object of this class to reuse at the parent's next place, or NULL. */
static lv_obj_t *take(lv_obj_t *parent, const lv_obj_class_t *wanted)
{
    slot_t *slot = rebuilding() ? slot_of(parent) : NULL;
    if (!slot) return NULL;
    /* Anything the app made itself since the last call keeps its place in the order. */
    for (uint32_t i = slot->cursor, n = lv_obj_get_child_count(parent); i < n; ++i) {
        lv_obj_t *child = lv_obj_get_child(parent, (int32_t)i);
        if (child->flags & STALE) continue;
        if (i != slot->cursor) lv_obj_move_to_index(child, (int32_t)slot->cursor);
        ++slot->cursor;
    }
    for (;;) {
        lv_obj_t *child = lv_obj_get_child(parent, (int32_t)slot->cursor);
        if (!child) return NULL;
        if ((child->flags & MADE) && (child->flags & PAGE) && child->class_p == wanted) {
            ++slot->cursor;
            return child;
        }
        drop(child);
    }
}
/* Puts a new object where the rebuild has got to. */
static void place(lv_obj_t *parent, lv_obj_t *obj)
{
    slot_t *slot = rebuilding() ? slot_of(parent) : NULL;
    if (!slot) return;
    lv_obj_move_to_index(obj, (int32_t)slot->cursor);
    ++slot->cursor;
}
/* Returns a reused object to the state of a new one, keeping its place, its
   scroll position and a press in progress. */
static void renew(lv_obj_t *obj, lv_obj_flag_t flags)
{
    for (uint32_t i = lv_obj_get_event_count(obj); i-- > 0;) lv_obj_remove_event(obj, i);
    lv_obj_remove_style_all(obj);
    lv_state_t extra = obj->state & (lv_state_t)~LV_STATE_PRESSED;
    if (extra) lv_obj_remove_state(obj, extra);
    lv_obj_flag_t have = obj->flags & ~(lv_obj_flag_t)(STALE | PAGE);
    obj->flags &= ~(lv_obj_flag_t)(STALE | PAGE);
    if (have & ~flags) lv_obj_remove_flag(obj, have & ~flags);
    if (flags & ~have) lv_obj_add_flag(obj, flags & ~have);
    obj->user_data = NULL;
    if (obj->spec_attr) {
        lv_obj_set_scroll_dir(obj, LV_DIR_ALL);
        lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_set_ext_click_area(obj, 0);
    }
    ++kit.stats.reused;
    add_slot(obj);
}

static void drop_stale(lv_obj_t *obj);
/* One refresh for an object and everything below it: what LVGL would have
   done after each property, once. */
static void settle(lv_obj_t *obj)
{
    lv_obj_mark_layout_as_dirty(obj);
    lv_obj_update_layer_type(obj);
    lv_obj_refresh_ext_draw_size(obj);
    lv_obj_send_event(obj, LV_EVENT_STYLE_CHANGED, NULL);
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) settle(lv_obj_get_child(obj, (int32_t)i));
}
static void start_guard(void);
/* LVGL switches refreshing back on whenever it has made an object. */
static void hold_again(void)
{
    if (kit.held) lv_obj_enable_style_refresh(false);
}
void kit_hold(void)
{
    if (!kit.held++) {
        lv_obj_enable_style_refresh(false);
        /* Nor does every object ask for its own repaint while the page is in pieces. */
        lv_display_enable_invalidation(lv_display_get_default(), false);
    }
    start_guard();
}
/* below: what the caller built, settled even when an outer hold continues. */
static void release(lv_obj_t *below, bool repaint)
{
    if (!kit.held) return;
    if (--kit.held) {
        if (below) settle(below);
        return;
    }
    lv_obj_enable_style_refresh(true);
    settle(lv_screen_active());
    settle(lv_layer_top());
    settle(lv_layer_sys());
    /* An app kept out of sight is parked on the bottom layer, and may rebuild itself there. */
    settle(lv_layer_bottom());
    /* Everything takes its place before anything is asked to be painted. */
    lv_obj_update_layout(lv_screen_active());
    lv_obj_update_layout(lv_layer_top());
    lv_obj_update_layout(lv_layer_bottom());
    lv_display_enable_invalidation(lv_display_get_default(), true);
    if (repaint) {
        lv_obj_invalidate(lv_screen_active());
        lv_obj_invalidate(lv_layer_top());
        lv_obj_invalidate(lv_layer_sys());
    }
    if (kit.guard && !kit.depth) lv_timer_pause(kit.guard);
}
void kit_release(bool repaint) { release(NULL, repaint); }
static void abandon(void)
{
    lv_obj_t *root = kit.root;
    drop_stale(root);
    lv_display_enable_invalidation(lv_obj_get_display(root), true);
    lv_obj_invalidate(root);
    free(kit.seen);
    kit.seen = NULL;
    kit.slot_count = 0;
    kit.root = NULL;
}
static void overdue(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    /* A page that returned without kit_end or kit_release would leave the display frozen. */
    while (kit.depth) kit_end(kit.root);
    while (kit.held) release(NULL, true);
}
static void start_guard(void)
{
    if (!kit.guard) kit.guard = lv_timer_create(overdue, 1, NULL);
    if (kit.guard) {
        lv_timer_resume(kit.guard);
        lv_timer_reset(kit.guard);
    }
}
void kit_forget(lv_obj_t *root)
{
    if (kit.known_root == root) kit.known_root = NULL;
}
static void forgotten(lv_event_t *event)
{
    kit_forget(lv_event_get_target(event));
}
void kit_begin(lv_obj_t *root, uint32_t key)
{
    if (kit.depth++) {
        /* A page inside a page is simply emptied, and the outer page stops
           reusing: what it had not yet reused goes now. */
        if (kit.root) abandon();
        lv_obj_clean(root);
        return;
    }
    kit_hold();
    kit.stats = (kit_stats_t){.serial = kit.stats.serial + 1};
    kit.open_root = root;
    bool same = key != KIT_FRESH && kit.known_root == root && kit.known_key == key;
    if (kit.known_root != root) {
        /* Remember the root only while it exists. */
        bool watched = false;
        for (uint32_t i = 0, n = lv_obj_get_event_count(root); i < n; ++i)
            watched |= lv_obj_get_event_dsc(root, i)->cb == forgotten;
        if (!watched) lv_obj_add_event_cb(root, forgotten, LV_EVENT_DELETE, NULL);
    }
    kit.known_root = root;
    kit.known_key = key;
    uint32_t total = same ? count_below(root) : 0;
    if (total) kit.seen = malloc(total * sizeof(seen_t));
    if (!total || !kit.seen) {
        kit.seen = NULL;
        lv_obj_clean(root);
        return;
    }
    kit.root = root;
    kit.seen_count = kit.slot_count = kit.gone_count = 0;
    kit.outside = lv_obj_get_child_count(lv_obj_get_screen(root)) + lv_obj_get_child_count(lv_layer_top());
    kit.pressed = NULL;
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER || !indev->pointer.act_obj) continue;
        kit.pressed = indev->pointer.act_obj;
        kit.pressed_as = meaning_of(kit.pressed);
    }
    lv_display_enable_invalidation(lv_obj_get_display(root), false);
    remember_below(root);
    add_slot(root);
}
static void drop_stale(lv_obj_t *obj)
{
    for (uint32_t i = lv_obj_get_child_count(obj); i-- > 0;) {
        lv_obj_t *child = lv_obj_get_child(obj, (int32_t)i);
        if (child->flags & STALE) drop(child);
        else drop_stale(child);
    }
}
static const seen_t *seen_before(lv_obj_t *obj)
{
    for (uint32_t i = 0; i < kit.seen_count; ++i)
        if (kit.seen[i].obj == obj) return &kit.seen[i];
    return NULL;
}
/* Paints an object again when it is new or looks different. Its children are
   painted with it, so they need no check of their own. */
static void repaint_changed(lv_obj_t *obj)
{
    for (uint32_t i = 0, n = lv_obj_get_child_count(obj); i < n; ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, (int32_t)i);
        const seen_t *before = seen_before(child);
        if (before && before->look == look_of(child)) { repaint_changed(child); continue; }
        if (before) lv_obj_invalidate_area(kit.root, &before->area);
        lv_obj_invalidate(child);
        ++kit.stats.repainted;
    }
}
static void stamp(lv_obj_t *obj)
{
    for (uint32_t i = 0, n = lv_obj_get_child_count(obj); i < n; ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, (int32_t)i);
        child->flags |= PAGE;
        stamp(child);
    }
}
static void finish(void)
{
    lv_obj_t *root = kit.root;
    lv_display_t *display = lv_obj_get_display(root);
    drop_stale(root);
    lv_obj_update_layout(root);
    for (uint32_t i = 0; i < kit.slot_count; ++i) {
        lv_obj_t *obj = kit.slots[i].parent;
        if (lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_x(obj) || lv_obj_get_scroll_y(obj)))
            lv_obj_readjust_scroll(obj, LV_ANIM_OFF);
    }
    lv_obj_update_layout(root);
    lv_display_enable_invalidation(display, true);
    for (uint32_t i = 0; i < kit.gone_count; ++i) lv_obj_invalidate_area(root, &kit.gone[i]);
    repaint_changed(root);
    /* Something appeared or left elsewhere on the screen, such as the keyboard. */
    if (kit.outside != lv_obj_get_child_count(lv_obj_get_screen(root)) + lv_obj_get_child_count(lv_layer_top()))
        lv_obj_invalidate(lv_obj_get_screen(root));
    /* A finger resting on a control that now means something else lets go. */
    for (lv_indev_t *indev = kit.pressed ? lv_indev_get_next(NULL) : NULL; indev; indev = lv_indev_get_next(indev))
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER && indev->pointer.act_obj == kit.pressed &&
            meaning_of(kit.pressed) != kit.pressed_as) {
            ui_cancel_touch();
            lv_indev_wait_release(indev);
        }
    free(kit.seen);
    kit.seen = NULL;
    kit.root = NULL;
}
void kit_end(lv_obj_t *root)
{
    (void)root;
    if (!kit.depth) return;
    if (--kit.depth) return;
    /* An update in place repaints only what changed (finish); a page built
       anew is repainted as a whole. */
    bool in_place = kit.root != NULL;
    lv_obj_t *built = kit.open_root;
    release(built, !in_place);
    if (in_place) finish();
    if (built) stamp(built);
    kit.open_root = NULL;
}
bool kit_rebuilding(const lv_obj_t *root) { return kit.depth && kit.open_root == root; }
kit_stats_t kit_last(void) { return kit.stats; }
uint32_t kit_key(uint32_t key, uint32_t part)
{
    key = mix(key ? key : 2166136261u, &part, sizeof(part));
    return key == KIT_FRESH ? 1 : key;
}
uint32_t kit_key_text(uint32_t key, const char *part)
{
    key = mix(key ? key : 2166136261u, part, strlen(part) + 1);
    return key == KIT_FRESH ? 1 : key;
}

/* ---- widgets ---- */
lv_obj_t *kit_box(lv_obj_t *parent, int x, int y, int w, int h, int fill)
{
    lv_obj_t *obj = take(parent, &lv_obj_class);
    if (obj) renew(obj, kit.box_flags);
    else {
        obj = lv_obj_create(parent);
        hold_again();
        lv_obj_remove_style_all(obj);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(obj, MADE);
        kit.box_flags = obj->flags;
        place(parent, obj);
        ++kit.stats.made;
    }
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    /* While refreshes are held, a page that measures itself half-way still can. */
    if (kit.held) lv_obj_mark_layout_as_dirty(obj);
    if (fill != KIT_CLEAR) {
        lv_obj_set_style_bg_color(obj, ink_of(fill), 0);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    }
    return obj;
}
lv_obj_t *kit_label(lv_obj_t *parent, int x, int y, const char *text, const lv_font_t *font, int ink)
{
    lv_obj_t *obj = take(parent, &lv_label_class);
    if (obj) {
        renew(obj, kit.label_flags);
        if (lv_label_get_long_mode(obj) != LV_LABEL_LONG_MODE_WRAP) lv_label_set_long_mode(obj, LV_LABEL_LONG_MODE_WRAP);
    } else {
        obj = lv_label_create(parent);
        hold_again();
        lv_obj_remove_style_all(obj);
        lv_obj_add_flag(obj, MADE);
        kit.label_flags = obj->flags;
        place(parent, obj);
        ++kit.stats.made;
    }
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, ink_of(ink), 0);
    lv_obj_set_pos(obj, x, y);
    if (strcmp(lv_label_get_text(obj), text)) lv_label_set_text(obj, text);
    if (kit.held) lv_obj_mark_layout_as_dirty(obj);
    return obj;
}
lv_obj_t *kit_image(lv_obj_t *parent, int x, int y, const void *source)
{
    lv_obj_t *obj = take(parent, &lv_image_class);
    if (obj) renew(obj, kit.image_flags);
    else {
        obj = lv_image_create(parent);
        hold_again();
        lv_obj_remove_style_all(obj);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(obj, MADE);
        kit.image_flags = obj->flags;
        place(parent, obj);
        ++kit.stats.made;
    }
    if (lv_image_get_src(obj) != source) lv_image_set_src(obj, source);
    lv_obj_set_pos(obj, x, y);
    return obj;
}
lv_obj_t *kit_slider(lv_obj_t *parent, int x, int y, int w, int range)
{
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_remove_style_all(slider);
    lv_obj_set_pos(slider, x, y);
    lv_obj_set_size(slider, w, 8);
    lv_obj_set_ext_click_area(slider, 10);
    lv_slider_set_range(slider, 0, range);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_RAISED), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_ROYAL), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_PAPER), LV_PART_KNOB);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_YELLOW), LV_PART_KNOB | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_LINE), LV_PART_KNOB | LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(slider, lv_color_hex(KIT_LINE), LV_PART_INDICATOR | LV_STATE_DISABLED);
    lv_obj_set_style_pad_all(slider, 4, LV_PART_KNOB);
    return slider;
}
lv_obj_t *kit_fitted(lv_obj_t *parent, int x, int y, int w, const char *text, const lv_font_t *font, int ink)
{
    lv_obj_t *obj = kit_label(parent, x, y, text, font, ink);
    lv_obj_set_size(obj, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(obj, LV_LABEL_LONG_MODE_DOTS);
    return obj;
}

void kit_fill(lv_layer_t *layer, const lv_area_t *origin, int x, int y, int w, int h, int color)
{
    lv_area_t area = {origin->x1 + x, origin->y1 + y, origin->x1 + x + w - 1, origin->y1 + y + h - 1};
    const lv_area_t *clip = &layer->_clip_area;
    if (area.x2 < clip->x1 || area.x1 > clip->x2 || area.y2 < clip->y1 || area.y1 > clip->y2) return;
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = ink_of(color);
    dsc.bg_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &dsc, &area);
}
/* Two small stepped cuts keep controls crisp at the display's native resolution. */
static void cut_corners(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    /* The colour behind the button: the nearest thing under it that is painted. */
    lv_obj_t *behind = lv_obj_get_parent(obj);
    while (behind && lv_obj_get_style_bg_opa(behind, LV_PART_MAIN) < LV_OPA_COVER) behind = lv_obj_get_parent(behind);
    int under = behind ? (int)(lv_color_to_u32(lv_obj_get_style_bg_color(behind, LV_PART_MAIN)) & 0xffffff) : KIT_INK;
    lv_layer_t *layer = lv_event_get_layer(event);
    int w = lv_area_get_width(&area), h = lv_area_get_height(&area);
    kit_fill(layer, &area, 0, 0, 5, 2, under);
    kit_fill(layer, &area, 0, 2, 2, 3, under);
    kit_fill(layer, &area, w - 5, h - 2, 5, 2, under);
    kit_fill(layer, &area, w - 2, h - 5, 2, 3, under);
}
void kit_bevel(lv_obj_t *box)
{
    int fill = (int)(lv_color_to_u32(lv_obj_get_style_bg_color(box, LV_PART_MAIN)) & 0xffffff);
    shared_looks();
    lv_obj_add_style(box, fill == KIT_ROYAL ? &edge_sky : &edge_line, 0);
    lv_obj_add_event_cb(box, cut_corners, LV_EVENT_DRAW_POST, NULL);
}
void kit_on_tap(lv_obj_t *obj, lv_event_cb_t callback, void *user)
{
    shared_looks();
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(obj, &pressed_look, LV_STATE_PRESSED);
    lv_obj_add_style(obj, &disabled_look, LV_STATE_DISABLED);
    ui_bind_tap(obj, callback, user);
}
lv_obj_t *kit_button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, int fill, int ink,
                     lv_event_cb_t callback, void *user)
{
    lv_obj_t *obj = kit_box(parent, x, y, w, h, fill);
    if (fill != KIT_INK && fill != KIT_CLEAR) kit_bevel(obj);
    kit_on_tap(obj, callback, user);
    const lv_font_t *font = KIT_BODY;
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x > w - 10 || size.y > h - 2) font = KIT_SMALL;
    lv_obj_t *caption = kit_label(obj, 0, 0, text, font, ink);
    /* The caption takes its colour from the button, so a disabled button can dim it. */
    lv_obj_remove_local_style_prop(caption, LV_STYLE_TEXT_COLOR, LV_PART_MAIN);
    lv_obj_set_style_text_color(obj, ink_of(ink), 0);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    if (font == KIT_SMALL) {
        /* A caption too long even in the small font ends in dots. */
        lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x > w - 6) {
            lv_obj_set_width(caption, w - 6);
            lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_DOTS);
        }
    }
    lv_obj_center(caption);
    return obj;
}
void kit_enable(lv_obj_t *control, bool enabled)
{
    if (lv_obj_has_state(control, LV_STATE_DISABLED) == !enabled) return;
    if (enabled) lv_obj_remove_state(control, LV_STATE_DISABLED);
    else lv_obj_add_state(control, LV_STATE_DISABLED);
}
lv_obj_t *kit_scroll(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = kit_box(parent, x, y, w, h, KIT_CLEAR);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_scroll_dir(obj, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_AUTO);
    shared_looks();
    lv_obj_add_style(obj, &scrollbar_look, LV_PART_SCROLLBAR);
    return obj;
}

/* ---- long lists ---- */
enum { ROWS_SPARE = 2 };
/* The list's first child stands for its whole length and remembers the
   window: the first item built, the number of rows and the pitch. */
static void rows_scrolled(lv_event_t *event);
static bool rows_state(lv_obj_t *list, unsigned *first, unsigned *pool, int *pitch, unsigned *total)
{
    bool is_long = false;
    for (uint32_t i = 0, n = lv_obj_get_event_count(list); i < n; ++i)
        is_long |= lv_obj_get_event_dsc(list, i)->cb == rows_scrolled;
    if (!is_long) return false;
    lv_obj_t *length = lv_obj_get_child(list, 0);
    uintptr_t packed = length ? (uintptr_t)length->user_data : 0;
    if (!(packed & 255)) return false;
    *first = (unsigned)(packed >> 16);
    *pool = (unsigned)(packed >> 8 & 255);
    *pitch = (int)(packed & 255);
    *total = (unsigned)(lv_obj_get_style_height(length, 0) / *pitch);
    return true;
}
static unsigned rows_first(lv_obj_t *list, unsigned total, int pitch, unsigned pool)
{
    int first = lv_obj_get_scroll_y(list) / pitch - ROWS_SPARE, last = (int)total - (int)pool;
    if (first > last) first = last;
    return first < 0 ? 0 : (unsigned)first;
}
/* True when every item in view is among the pool rows from first. */
static bool rows_cover(lv_obj_t *list, unsigned first, unsigned pool, int pitch, unsigned total)
{
    int y = lv_obj_get_scroll_y(list);
    int top = y / pitch, bottom = (y + lv_obj_get_style_height(list, 0) - 1) / pitch;
    if (y < 0) top = 0;
    if (bottom >= (int)total) bottom = (int)total - 1;
    return first + pool <= total && top >= (int)first && bottom < (int)(first + pool);
}
static void rows_scrolled(lv_event_t *event)
{
    /* While the page is being built the window is being decided anyway. */
    if (kit.depth || kit.root) return;
    lv_obj_t *list = lv_event_get_target(event);
    void (*again)(void) = (void (*)(void))(uintptr_t)lv_event_get_user_data(event);
    unsigned first, pool, total;
    int pitch;
    if (!again || !rows_state(list, &first, &pool, &pitch, &total) || total <= pool) return;
    /* Everything in view is built: nothing to do until the finger goes further. */
    if (rows_cover(list, first, pool, pitch, total)) return;
    again();
}
kit_rows_t kit_rows(lv_obj_t *list, unsigned total, int pitch, int start, void (*again)(void))
{
    int height = lv_obj_get_style_height(list, 0);
    if (pitch < 1) pitch = 1;
    if (pitch > 255) pitch = 255;
    if (total > 65535) total = 65535;
    /* What the window was, when this list is being rebuilt in place. */
    lv_obj_t *old = lv_obj_get_child(list, 0);
    uintptr_t kept = old && (old->flags & STALE) ? (uintptr_t)old->user_data : 0;
    lv_obj_t *length = kit_box(list, 0, 0, 1, (int)total * pitch, KIT_CLEAR);
    int scroll = lv_obj_get_scroll_y(list), end = (int)total * pitch - height;
    if (end < 0) end = 0;
    int wanted = scroll > 0 ? scroll : start;
    if (wanted > end) wanted = end;
    if (wanted != scroll && wanted >= 0) {
        lv_obj_update_layout(list);
        lv_obj_scroll_to_y(list, wanted, LV_ANIM_OFF);
    }
    unsigned pool = (unsigned)((height + pitch - 1) / pitch) + 1 + 2 * ROWS_SPARE;
    if (pool > 255) pool = 255;
    kit_rows_t rows = {.list = list, .pool = pool, .pitch = pitch, .count = total < pool ? total : pool};
    rows.first = rows_first(list, total, pitch, pool);
    /* A rebuild for another reason leaves the window where it was, so that
       only what changed is painted. */
    if ((int)(kept & 255) == pitch && (unsigned)(kept >> 8 & 255) == pool && total > pool &&
        rows_cover(list, (unsigned)(kept >> 16), pool, pitch, total))
        rows.first = (unsigned)(kept >> 16);
    length->user_data = (void *)((uintptr_t)rows.first << 16 | (uintptr_t)pool << 8 | (uintptr_t)pitch);
    lv_obj_add_event_cb(list, rows_scrolled, LV_EVENT_SCROLL, (void *)(uintptr_t)again);
    return rows;
}
lv_obj_t *kit_row(const kit_rows_t *rows, unsigned n, unsigned *item)
{
    /* Row n always shows an item that is n more than a multiple of the pool,
       so an item keeps its row, and a finger its button, while it is in the window. */
    unsigned at = rows->first + n;
    if (rows->count == rows->pool) {
        at = rows->first - rows->first % rows->pool + n;
        if (at < rows->first) at += rows->pool;
    }
    if (item) *item = at;
    return kit_box(rows->list, 0, (int)at * rows->pitch, lv_obj_get_style_width(rows->list, 0), rows->pitch, KIT_CLEAR);
}
void kit_rows_show(lv_obj_t *list, unsigned item)
{
    unsigned first, pool, total;
    int pitch;
    if (!rows_state(list, &first, &pool, &pitch, &total)) return;
    lv_obj_scroll_to_y(list, (int)item * pitch, LV_ANIM_OFF);
}
bool kit_rows_of(lv_obj_t *list, unsigned *total, unsigned *first)
{
    unsigned pool;
    int pitch;
    return rows_state(list, first, &pool, &pitch, total);
}

/* ---- self-test: a rebuild keeps what it can and paints only what changed ---- */
static int painted_areas;
static void count_paint(lv_event_t *event) { (void)event; ++painted_areas; }
static void nothing(lv_event_t *event) { (void)event; }
static lv_obj_t *test_rows[3], *test_list, *test_note;
static void test_page(lv_obj_t *root, const char *second, int rows, const char *note)
{
    kit_begin(root, 7);
    kit_label(root, 4, 2, "Heading", KIT_BODY, KIT_PAPER);
    test_list = kit_scroll(root, 0, 24, 200, 60);
    for (int i = 0; i < rows; ++i)
        test_rows[i] = kit_button(test_list, 0, i * 40, 190, 36, i == 1 ? second : "Row", KIT_PANEL, KIT_PAPER, nothing,
                                  (void *)(intptr_t)i);
    test_note = kit_label(root, 4, 90, note, KIT_SMALL, KIT_MUTED);
    kit_end(root);
}
static lv_obj_t *long_root, *long_list;
static unsigned long_total, long_builds, long_made;
static void long_page(void)
{
    ++long_builds;
    kit_begin(long_root, 9);
    long_list = kit_scroll(long_root, 0, 0, 200, 100);
    kit_rows_t rows = kit_rows(long_list, long_total, 40, 0, long_page);
    for (unsigned n = 0; n < rows.count; ++n) {
        unsigned item;
        lv_obj_t *box = kit_row(&rows, n, &item);
        char name[12];
        snprintf(name, sizeof(name), "Item %u", item);
        kit_button(box, 0, 0, 190, 36, name, KIT_PANEL, KIT_PAPER, nothing, (void *)(uintptr_t)item);
    }
    kit_end(long_root);
    long_made += kit_last().made;
}
static lv_obj_t *long_item(unsigned item)
{
    char name[12];
    snprintf(name, sizeof(name), "Item %u", item);
    for (uint32_t i = 1; i < lv_obj_get_child_count(long_list); ++i) {
        lv_obj_t *button = lv_obj_get_child(lv_obj_get_child(long_list, (int32_t)i), 0);
        if (button && !strcmp(lv_label_get_text(lv_obj_get_child(button, 0)), name)) return button;
    }
    return NULL;
}
static const char *long_list_test(lv_obj_t *parent)
{
    const char *failed = NULL;
    long_root = lv_obj_create(parent);
    lv_obj_remove_style_all(long_root);
    lv_obj_set_size(long_root, 200, 100);
    long_total = 100;
    long_builds = long_made = 0;
    long_page();
    lv_obj_update_layout(long_root);
    /* 100 px of 40 px rows: three in view at most, and two spare either side. */
    uint32_t rows = lv_obj_get_child_count(long_list) - 1;
    if (rows != 8 || !long_item(0) || !long_item(7) || long_item(8)) failed = "A long list built rows out of view";
    else if (lv_obj_get_scroll_bottom(long_list) != 100 * 40 - 100) failed = "A long list lost its length";
    /* A finger on item 4 drags it up: it stays the same button while others change hands. */
    lv_obj_t *held = long_item(4);
    long_made = 0;
    for (int y = 10; y <= 150 && !failed; y += 10) {
        lv_obj_scroll_to_y(long_list, y, LV_ANIM_OFF);
        for (unsigned item = (unsigned)y / 40; item <= (unsigned)(y + 99) / 40; ++item)
            if (!long_item(item)) failed = "Scrolling showed an item that was not built";
    }
    if (!failed && long_item(4) != held) failed = "An item in view changed its button";
    if (!failed && (long_made || lv_obj_get_child_count(long_list) - 1 != rows)) failed = "Scrolling made new rows";
    unsigned builds = long_builds;
    lv_obj_scroll_to_y(long_list, 155, LV_ANIM_OFF);
    if (!failed && long_builds != builds) failed = "A small scroll rebuilt the list";
    kit_rows_show(long_list, 99);
    unsigned total = 0, first = 0;
    if (!failed && (!long_item(99) || !long_item(97) || !kit_rows_of(long_list, &total, &first) || total != 100 || first != 92))
        failed = "The end of a long list was not built";
    /* A list that got shorter is not left past its end. */
    long_total = 20;
    long_page();
    if (!failed && (lv_obj_get_scroll_y(long_list) != 20 * 40 - 100 || !long_item(19))) failed = "A shorter long list kept its place";
    long_total = 3;
    long_page();
    if (!failed && (lv_obj_get_child_count(long_list) != 4 || lv_obj_get_scroll_y(long_list) != 20)) failed = "A short list is not whole";
    lv_obj_delete(long_root);
    long_root = long_list = NULL;
    return failed;
}
bool kit_selftest(char *message, size_t capacity)
{
    const char *failed = NULL;
    lv_obj_t *root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, 220, 120);
    lv_display_t *display = lv_obj_get_display(root);
    lv_display_add_event_cb(display, count_paint, LV_EVENT_INVALIDATE_AREA, NULL);
    test_page(root, "Second", 3, "one");
    lv_obj_update_layout(root);
    lv_obj_t *list = test_list, *row = test_rows[1], *note = test_note;
    lv_obj_scroll_to_y(list, 30, LV_ANIM_OFF);
    lv_refr_now(display);

    painted_areas = 0;
    test_page(root, "Second", 3, "one");
    if (test_list != list || test_rows[1] != row || test_note != note) failed = "A rebuild made new objects";
    else if (lv_obj_get_scroll_y(list) != 30) failed = "A rebuild lost the scroll position";
    else if (painted_areas || kit_last().repainted || kit_last().made) failed = "An unchanged rebuild painted";
    lv_refr_now(display);

    painted_areas = 0;
    test_page(root, "Second", 3, "two");
    if (!failed && (kit_last().repainted != 1 || !painted_areas || strcmp(lv_label_get_text(test_note), "two")))
        failed = "A changed label was not the only thing painted";
    lv_refr_now(display);

    test_page(root, "Other", 2, "two");
    if (!failed && (lv_obj_get_child_count(test_list) != 2 || strcmp(lv_label_get_text(lv_obj_get_child(test_rows[1], 0)), "Other") ||
                    kit_last().removed != 1))
        failed = "A shorter list kept a row";
    if (!failed && lv_obj_get_scroll_y(test_list) != 16) failed = "A shorter list was left scrolled past its end";

    /* Something the app made itself is replaced, and keeps its place in the order. */
    kit_begin(root, 7);
    kit_label(root, 4, 2, "Heading", KIT_BODY, KIT_PAPER);
    lv_obj_t *own = lv_obj_create(root);
    lv_obj_t *after = kit_label(root, 4, 90, "after", KIT_SMALL, KIT_MUTED);
    kit_end(root);
    if (!failed && (lv_obj_get_child_count(root) != 3 || lv_obj_get_index(own) != 1 || lv_obj_get_index(after) != 2))
        failed = "An app's own object lost its place";

    /* A new key starts from nothing. */
    kit_begin(root, 8);
    lv_obj_t *fresh = kit_label(root, 0, 0, "x", KIT_SMALL, KIT_PAPER);
    kit_end(root);
    if (!failed && (lv_obj_get_child_count(root) != 1 || kit_last().reused || fresh == NULL)) failed = "A new page reused the old one";

    for (uint32_t i = lv_display_get_event_count(display); i-- > 0;)
        if (lv_event_dsc_get_cb(lv_display_get_event_dsc(display, i)) == count_paint) lv_display_delete_event(display, i);
    lv_obj_delete(root);
    if (!failed && kit.known_root == root) failed = "A deleted page was remembered";
    if (!failed) failed = long_list_test(lv_layer_top());
    if (failed) snprintf(message, capacity, "%s", failed);
    return !failed;
}
