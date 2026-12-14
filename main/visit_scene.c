#include "visit_scene.h"
#include "kit.h"
#include "lang.h"
#include "lvgl_private.h"

enum { ROSE = 0xFF659C, MINT = 0x46FBC4, AMBER = 0xFF9B29, BLUE = 0x477DFF };
typedef struct {
    lv_layer_t *layer;
    const lv_area_t *page;
} canvas_t;

static void rect(canvas_t c, int x, int y, int w, int h, int color)
{
    kit_fill(c.layer, c.page, x, y, w, h, color);
}

// Keep the whole scene to the right of the time on the clock card.
static bool compact(int floor) { return floor < 100; }

static lv_area_t bell_box(int floor)
{
    int left = compact(floor) ? 178 : 79;
    int right = compact(floor) ? 305 : 240;
    return (lv_area_t){left, floor - 56, right, floor - 3};
}

bool visit_scene_bell(int x, int y, int floor)
{
    lv_area_t b = bell_box(floor);
    return x >= b.x1 && x <= b.x2 && y >= b.y1 && y <= b.y2;
}

static void caption(canvas_t c, int left, int right, int y, const lv_font_t *font,
                    int ink, const char *text)
{
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.text = text;
    label.font = font;
    label.align = LV_TEXT_ALIGN_CENTER;
    label.color = lv_color_hex(ink);
    lv_area_t at = {c.page->x1 + left, c.page->y1 + y, c.page->x1 + right,
                    c.page->y1 + y + font->line_height - 1};
    lv_draw_label(c.layer, &label, &at);
}

static void paw(canvas_t c, int x, int y, int color)
{
    rect(c, x - 6, y - 4, 3, 4, color);
    rect(c, x - 1, y - 7, 3, 5, color);
    rect(c, x + 4, y - 4, 3, 4, color);
    rect(c, x - 2, y, 5, 5, color);
    rect(c, x - 4, y + 2, 9, 4, color);
}

static void call_home(canvas_t c, int floor, uint32_t elapsed)
{
    lv_area_t b = bell_box(floor);
    int x = b.x1, y = b.y1, w = b.x2 - x + 1;
    if (!compact(floor)) {
        // Footprints run out of the landscape while the cat is visiting.
        int step = (elapsed / 375) % 6;
        for (int n = 0; n < 4; ++n) {
            int tx = n < 2 ? 42 + 20 * n : 258 + 20 * (n - 2);
            paw(c, tx, floor - 20 - 12 * (n % 2), n == step ? KIT_YELLOW : KIT_SKY);
        }
    }
    rect(c, x + 4, y, w - 8, 54, KIT_INK);
    rect(c, x, y + 4, w, 46, KIT_INK);
    rect(c, x + 5, y + 2, w - 10, 48, KIT_DEEP);
    rect(c, x + 2, y + 5, w - 4, 42, KIT_DEEP);
    rect(c, x + 5, y + 2, w - 10, 44, KIT_ROYAL);
    rect(c, x + 2, y + 5, w - 4, 38, KIT_ROYAL);
    rect(c, x + 6, y + 2, w - 12, 2, BLUE);
    rect(c, x + 10, y + 2, 16, 2, KIT_SKY);

    bool ru = lang() == LANG_RUSSIAN;
    int cx = x + (compact(floor) ? 20 : 27);
    int left = cx + 15, right = b.x2 - 5;
    caption(c, left, right, y + 9, KIT_SMALL, KIT_YELLOW, ru ? "В ГОСТЯХ" : "VISITING");
    caption(c, left, right, y + 21, KIT_BODY, KIT_PAPER, ru ? "Домой" : "Call home");

    // Swing the lip and clapper farther than the loop at the top.
    int t = (elapsed / 125) % 20;
    int sway = t < 6 ? (int[]){-1, 0, 1, 0, -1, 0}[t] : 0;
    int cy = y + 25;
    int lip = cx + 3 * sway;
    rect(c, cx - 2, cy - 14, 4, 5, AMBER);
    rect(c, cx - 2, cy - 14, 4, 2, KIT_PAPER);
    rect(c, cx - 6, cy - 10, 12, 4, KIT_YELLOW);
    rect(c, cx + sway - 8, cy - 7, 16, 12, AMBER);
    rect(c, cx + sway - 8, cy - 7, 13, 12, KIT_YELLOW);
    rect(c, cx + sway - 6, cy - 6, 3, 6, KIT_PAPER);
    rect(c, lip - 10, cy + 3, 20, 4, KIT_YELLOW);
    rect(c, lip - 12, cy + 6, 24, 3, AMBER);
    rect(c, lip - 12, cy + 5, 24, 2, KIT_YELLOW);
    rect(c, lip - 3 - 4 * sway, cy + 10, 6, 3, KIT_YELLOW);
    if (sway) {
        rect(c, cx + 14 * sway - 1, cy - 8, 3, 6, KIT_PAPER);
        rect(c, cx + 12 * sway - 1, cy - 11, 3, 3, KIT_PAPER);
    }
}

static void pet(canvas_t c, int x, int floor, int scale, const cat_look_t *look,
                cat_pose_t pose, bool mirror)
{
    cat_sprite_t sprite;
    cat_look_sprite(&sprite, pose, look);
    int left = x - scale * CAT_ART_W / 2;
    int top = floor - scale * CAT_ART_H;
    for (int y = 0; y < CAT_ART_H; ++y) {
        for (int col = 0; col < CAT_ART_W;) {
            int ink = sprite.cells[y][col], end = col + 1;
            while (end < CAT_ART_W && sprite.cells[y][end] == ink) ++end;
            if (ink) rect(c, left + (mirror ? CAT_ART_W - end : col) * scale, top + y * scale,
                          (end - col) * scale, scale, sprite.palette[ink]);
            col = end;
        }
    }
}

void visit_portrait(lv_event_t *event)
{
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_current_target(event),&box);
    canvas_t c={lv_event_get_layer(event),&box};
    const cat_look_t *look=lv_event_get_user_data(event);
    if(cat_look_valid(look))pet(c,32,52,3,look,CAT_SIT_HAPPY,true);
}

static void charm(canvas_t c, int x, int y, int scale, cat_prop_t prop, int fill)
{
    const cat_prop_art_t *art = &cat_props[prop];
    x -= scale * art->w / 2;
    y -= scale * art->h / 2;
    for (int i = 0; i < art->w * art->h; ++i) {
        int ink = (art->cells[i / 2] >> (4 * (i % 2))) & 15;
        if (ink) rect(c, x + (i % art->w) * scale, y + (i / art->w) * scale,
                      scale, scale, ink == 1 ? KIT_INK : ink == 5 ? KIT_SKY : fill);
    }
}

// One second per pass. A parabolic flight brings the yarn back to paw height
// just as the receiving cat bats it, regardless of dropped animation frames.
static int lift(int t, int height)
{
    return 4 * t * (1000 - t) * height / 1000000;
}

static int action_at(const visit_care_t *care, int i)
{
    if (!care) return -1;
    int action = care->action[i];
    return action == CAT_NAP || care->age[i] < 3000 ? action : -1;
}

static void marker(canvas_t c, int x, int y)
{
    // A dark outline keeps the arrow legible against snowy peaks and daylight.
    rect(c, x - 9, y - 2, 18, 2, KIT_INK);
    for (int i = 0; i < 4; ++i) {
        int w = 7 - 2 * i;
        rect(c, x - w - 2, y + 2 * i, 2 * w + 4, 4, KIT_INK);
        rect(c, x - w, y + 2 * i, 2 * w, 2, i == 3 ? AMBER : KIT_YELLOW);
    }
}

static void brush(canvas_t c, int x, int y, int s)
{
    rect(c, x - 5*s, y - 2*s, 9*s, 4*s, KIT_INK);
    rect(c, x - 4*s, y - s, 7*s, 2*s, ROSE);
    rect(c, x - 3*s, y - s, 2*s, s, KIT_PAPER);
    rect(c, x + 2*s, y - 3*s, 4*s, 3*s, KIT_INK);
    rect(c, x + 3*s, y - 2*s, 2*s, s, KIT_YELLOW);
    for (int i = -4; i <= 0; i += 2) rect(c, x + i*s, y + 2*s, s, 2*s, KIT_PAPER);
}

static void zed(canvas_t c, int x, int y, int s)
{
    rect(c, x - 2*s, y - 2*s, 4*s, s, KIT_PAPER);
    rect(c, x, y - s, s, s, KIT_PAPER);
    rect(c, x - s, y, s, s, KIT_PAPER);
    rect(c, x - 2*s, y + s, 4*s, s, KIT_PAPER);
}

// Each cat and its props stay on its own half of the clock, even when both
// play at once. Side is -1 for the guest, +1 for the host.
static void individual(canvas_t c, int x, int floor, int s, int side, int room,
                       const cat_look_t *look, int action, uint32_t age)
{
    int t = age % 1000;
    int inward = -side * s;
    switch (action) {
    case CAT_FEED: {
        cat_prop_t bowl = age < 1000 ? CAT_BOWL_FULL : age < 2250 ? CAT_BOWL_HALF : CAT_BOWL_EMPTY;
        cat_pose_t bite = (age / 250) % 2 ? CAT_EAT_B : CAT_EAT_A;
        pet(c, x, floor, s, look, age < 2500 ? bite : CAT_SIT_HAPPY, age < 2500 ? side > 0 : side < 0);
        int reach=room-4*s-1;
        if (reach>11*s) reach=11*s;
        charm(c, x - side*reach, floor - 3*s, s, bowl, KIT_YELLOW);
        break;
    }
    case CAT_PLAY: {
        cat_pose_t pose = t < 250 ? CAT_PAT_B : t > 750 ? CAT_PAT_A : CAT_STAND;
        pet(c, x, floor, s, look, pose, side > 0);
        int reach = t < 500 ? t : 1000 - t;
        int travel=13*s+reach*4*s/500;
        if (travel>room-3*s-1) travel=room-3*s-1;
        int bx = x - side * travel;
        int by = floor - 4*s - lift(t, 10*s);
        charm(c, bx, by, s, (cat_prop_t)(CAT_YARN_A + (age / 125) % 4), KIT_YELLOW);
        break;
    }
    case CAT_PET:
        pet(c, x, floor - lift(t, s), s, look, t < 625 ? CAT_SIT_HAPPY : CAT_SIT_SHUT, side < 0);
        charm(c, x - 8 * inward, floor - 11*s - t * 5*s / 1000, 2, CAT_HEART, ROSE);
        break;
    case CAT_BRUSH: {
        bool stroke = t < 625;
        pet(c, x, floor, s, look, stroke ? CAT_RUB_A : CAT_RUB_B, side > 0);
        int sweep = stroke ? t * 5 / 625 : (1000 - t) * 5 / 375;
        brush(c, x - sweep * inward, floor - (stroke ? 10 : 13)*s, s - 1);
        break;
    }
    case CAT_NAP:
        pet(c, x, floor, s, look, (age / 875) % 2 ? CAT_SLEEP_A : CAT_SLEEP_B, side < 0);
        zed(c, x + (5 + t / 200) * inward, floor - 12*s - t * 4*s / 1000, t < 500 ? 1 : 2);
        break;
    default:
        pet(c, x, floor, s, look, age % 3250 < 125 ? CAT_SIT_BLINK :
            (cat_pose_t)(CAT_SIT_A + (age / 375) % 4), side < 0);
        break;
    }
}

static void play(canvas_t c, int floor, const cat_look_t *peer, uint32_t elapsed,
                 uint32_t cheer, const visit_care_t *care)
{
    bool small = compact(floor);
    int center = small ? 242 : 160, half = small ? 41 : 78;
    if (small && care) {
        if (care->pile[0]) { center+=8; half-=8; }
        if (care->pile[1]) { center-=8; half-=8; }
    }
    int scale = small ? 2 : 3;
    int t = elapsed % 1000;
    int direction = (elapsed / 1000) % 2 ? -1 : 1;
    bool happy = cheer < 2000;
    int action[2] = {action_at(care, 0), action_at(care, 1)};
    bool paired = action[0] < 0 && action[1] < 0 && !(care && (care->squat[0] || care->squat[1]));
    cat_look_t local = cat_look_current();
    for (int side = -1; side <= 1; side += 2) {
        int x = center + side * half;
        int i = side < 0 ? 0 : 1;
        const cat_look_t *look = side < 0 ? peer : &local;
        rect(c, x - 9 * scale, floor - 3, 18 * scale, 3, KIT_INK);
        if (care && care->guest == (side < 0))
            marker(c, x, floor - 16 * scale - 16 + (int)(elapsed / 375 % 2));
        if (care && care->squat[i] && action[i]<0) {
            pet(c, x+side*scale*2, floor, scale, look,
                (elapsed/250)%2 ? CAT_SQUAT : CAT_SQUAT_B, side>0);
        } else if (!paired) {
            individual(c, x, floor, scale, side, half, look, action[i],
                       action[i] < 0 ? elapsed : care->age[i]);
        } else if (happy) {
            int beat = (cheer + (side < 0 ? 0 : 250)) % 1000;
            int hop = beat < 500 ? lift(beat * 2, scale * 2) : 0;
            pet(c, x, floor - hop, scale, look, CAT_SIT_HAPPY, side < 0);
            charm(c, x - side * scale * 8, floor - 16 * scale - 9 - beat / 160,
                  2, CAT_HEART, ROSE);
        } else {
            int age = t + (side == direction ? 1000 : 0);
            cat_pose_t pose = age < 180 ? CAT_PAT_B : age < 375 || age >= 830 ? CAT_PAT_A : CAT_STAND;
            pet(c, x, floor, scale, look, pose, side > 0);
        }
    }
    if (!paired) return;
    if (care && !happy && elapsed < 5000) {
        rect(c, center - 38, floor - 68, 76, 13, KIT_INK);
        caption(c, center - 37, center + 36, floor - 67, KIT_SMALL, KIT_PAPER,
                lang() == LANG_RUSSIAN ? "Выбери кота" : "Tap a cat");
    }
    int span = half - 12 * scale;
    if (span<9) span=9;
    int height = (small ? 22 : 28) + (happy ? 8 : 0);
    int base = floor - 4 * scale;
    for (int k = 2; k >= 1; --k) {
        int prev = t - k * 70;
        if (prev < 0) continue;
        rect(c, center + direction * (span * (2 * prev - 1000) / 1000) - 2,
             base - lift(prev, height) - 1, 5 - k, 5 - k, k == 1 ? KIT_YELLOW : MINT);
    }
    int bx = center + direction * (span * (2 * t - 1000) / 1000);
    int by = base - lift(t, height);
    charm(c, bx, by, scale, (cat_prop_t)(CAT_YARN_A + (elapsed / 125) % 4), KIT_YELLOW);
    rect(c, bx - 2 * scale, by - scale, scale, scale, KIT_PAPER);
}

static void away_badge(canvas_t c, int floor, int action, uint32_t age)
{
    int s = compact(floor) ? 1 : 2;
    int x = compact(floor) ? 242 : 265;
    int y = floor - (compact(floor) ? 61 : 48) - (int)(age / 375 % 2) * s;
    switch (action) {
    case CAT_FEED:  charm(c, x, y, s, CAT_BOWL_FULL, KIT_YELLOW); break;
    case CAT_PLAY:  charm(c, x, y, s, (cat_prop_t)(CAT_YARN_A + (age / 125) % 4), KIT_YELLOW); break;
    case CAT_PET:   charm(c, x, y, s, CAT_HEART, ROSE); break;
    case CAT_BRUSH: brush(c, x, y, s); break;
    case CAT_NAP:   zed(c, x, y, s); break;
    }
}

void visit_scene_draw(lv_layer_t *layer, const lv_area_t *page, int floor, bool away,
                      const cat_look_t *peer, uint32_t elapsed, uint32_t cheer_ms,
                      const visit_care_t *care)
{
    const lv_area_t *clip = &layer->_clip_area;
    if (page->y1 + floor <= clip->y1 || page->y1 + floor - 68 > clip->y2) return;
    canvas_t c = {layer, page};
    if (away) {
        call_home(c, floor, elapsed);
        int guest_action = action_at(care, 0);
        if (guest_action >= 0) {
            away_badge(c, floor, guest_action, care->age[0]);
        } else if(cheer_ms<2000) {
            int lift_px=cheer_ms%1000/150;
            if(compact(floor))charm(c,242,floor-59-lift_px,1,CAT_HEART,ROSE);
            else for(int side=-1;side<=1;side+=2)
                charm(c,160+side*105,floor-47-lift_px,2,CAT_HEART,ROSE);
        }
    }
    else if (cat_look_valid(peer)) play(c, floor, peer, elapsed, cheer_ms, care);
}
