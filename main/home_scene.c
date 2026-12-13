#include "home_scene.h"
#include "kit.h"
#include "pixel_font.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { WIDE = 160, TALL = HOME_SCENE_TALL / 2 }; /* in cells */
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "round.h"
enum { LEFT_EDGE = -RIM_SIDE, RIGHT_EDGE = WIDE + RIM_SIDE, TOP_EDGE = -RIM_TOP,
       RIM_CELLS = RIM_W * (RIM_TOP + TALL) };
_Static_assert(RIM_W == WIDE + 2 * RIM_SIDE && RIM_W * 9 == FACE * 5 &&
               RIM_TOP * 9 == VIEW_Y * 5 && TALL == 94, "round viewport");
#else
enum { LEFT_EDGE = 0, RIGHT_EDGE = WIDE, TOP_EDGE = 0, RIM_CELLS = 0 };
#endif
enum { STEPS = 16 };                             /* between one set of colours and the next */
typedef struct { uint8_t x, tall; } peak_t;
typedef struct { uint32_t sky[5], light, core, cloud, far, snow, mid, ridge, near, star; } looks_t;
enum { NIGHT, DAWN, DAY, LOOKS };
/* The sky's bands from the top down; a star has the colour of the sky behind it where there are none. */
static const looks_t looks[LOOKS] = {
    [NIGHT] = {{KIT_INK, 0x0A0F22, 0x0E1630, KIT_PANEL, 0x16214A}, KIT_MUTED, KIT_PAPER, KIT_LINE, KIT_RAISED, KIT_MUTED, 0x16214A, KIT_RAISED, 0x0A0F22, KIT_MUTED},
    [DAWN] = {{0x232A7A, 0x5A3A98, 0xA8508E, 0xEE7A62, 0xFFB65C}, 0xFF9A3C, 0xFFD060, 0xFFC9B8, 0x5B458F, 0xFFD8C8, 0x33246A, 0x7C55A8, 0x1A1238, 0x5A3A98},
    [DAY] = {{KIT_DEEP, 0x1E3AC4, KIT_ROYAL, 0x4868FA, 0x6E8CFD}, KIT_YELLOW, 0xFFF7AA, KIT_PAPER, 0x344ECE, KIT_PAPER, KIT_DEEP, KIT_ROYAL, KIT_PANEL, 0x1E3AC4},
};
/* The colours at each of these minutes; between two of them, a mixture. */
static const struct { int16_t minute; uint8_t look; } hours[] = {{0, NIGHT}, {300, NIGHT}, {375, DAWN}, {480, DAY}, {960, DAY}, {1065, DAWN}, {1140, NIGHT}, {1440, NIGHT}};
static const uint8_t seams[5] = {0, 12, 26, 44, 58};
static const peak_t far_range[] = {{22, 20}, {58, 25}, {100, 19}, {142, 26}}, mid_range[] = {{8, 22}, {44, 18}, {84, 26}, {126, 20}, {158, 26}},
                    near_range[] = {{30, 10}, {72, 7}, {112, 12}, {150, 9}};
static const uint8_t stars[][2] = {{9, 6}, {24, 16}, {37, 4}, {52, 21}, {66, 9}, {79, 30}, {92, 5}, {104, 18}, {146, 8}, {153, 27}, {17, 34}, {60, 38}, {118, 12}, {131, 33}};
enum { SUN_R = 9, MOON_R = 8, REACH = 50 };
#ifdef CONFIG_DAYLIGHT_EMODOT
/* Keep the entire arc in open sky on the round face. Including the sun's
   radius, cells x=102..146, y=14..42 clear the clock, clouds, status icons
   and the line above the mountains, even at sunrise and moonrise. */
enum { EAST = 111, TRAVEL = 26, LOW = 33, HIGH = 10 };
#else
enum { EAST = 10, TRAVEL = 140, LOW = 64, HIGH = 46 };
#endif

/* The lines on the sky: where each starts, its letters' size and its shadow's depth. */
enum { LINES = 3, SHADE = 0x0A1238, BRIGHT = 164 };
static const struct { uint8_t x, y, scale, depth; } lines[LINES] = {{14, 19, 6, 3}, {16, 67, 2, 2}, {16, 91, 1, 1}};
static char said[LINES][160];

static uint16_t *pixels;
static lv_image_dsc_t picture;
static struct { int key, x, y, r; bool moon; } now = {.key = -1};
#ifdef CONFIG_DAYLIGHT_EMODOT
// One colour per two-by-two cell, without text or sprites. The same artwork
// can continue into the rim while the launcher is moving under the finger.
static uint16_t *rim;
const uint16_t *home_scene_rim(int *palette)
{
    *palette = now.key;
    return rim;
}
#endif

static uint32_t mix(uint32_t a, uint32_t b, int step)
{
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        int from = (int)(a >> shift & 255), to = (int)(b >> shift & 255);
        out |= (uint32_t)(from + (to - from) * step / STEPS) << shift;
    }
    return out;
}
static void put(int x, int y, uint32_t rgb)
{
    if (x < LEFT_EDGE || x >= RIGHT_EDGE || y < TOP_EDGE || y >= TALL) return;
    uint16_t ink = (uint16_t)(((rgb >> 19) & 31) << 11 | ((rgb >> 10) & 63) << 5 | ((rgb >> 3) & 31));
#ifdef CONFIG_DAYLIGHT_EMODOT
    rim[(y - TOP_EDGE) * RIM_W + x - LEFT_EDGE] = ink;
    if (x < 0 || x >= WIDE || y < 0) return;
#endif
    uint16_t *at = pixels + (size_t)y * 2 * 320 + (size_t)x * 2;
    at[0] = at[1] = at[320] = at[321] = ink;
}
static int height_at(const peak_t *peaks, unsigned count, int x, int rise, int run, int *summit)
{
    int best = 0;
    *summit = peaks[0].x;
    for (unsigned n = 0; n < count; ++n) {
        int here = peaks[n].tall - abs(x - peaks[n].x) * rise / run;
        if (here > best) best = here, *summit = peaks[n].x;
    }
    return best;
}
static void range(const peak_t *peaks, unsigned count, int base, int rise, int run, int least, uint32_t fill, int cap, uint32_t snow, bool lit, uint32_t ridge)
{
    for (int x = LEFT_EDGE; x < RIGHT_EDGE; ++x) {
        int summit, tall = height_at(peaks, count, x, rise, run, &summit);
        if (tall < least) tall = least;
        int top = base - tall;
        for (int y = top < 0 ? 0 : top; y < TALL; ++y) put(x, y, fill);
        if (lit && tall > least && x < summit) /* the side the light falls on */
            for (int y = top; y < top + 3; ++y) put(x, y, ridge);
        int depth = cap - abs(x - summit);
        for (int y = top; depth > 0 && y < top + depth - (x & 1); ++y) put(x, y, snow);
    }
}
bool home_scene_bright(int x, int y)
{
    if (!pixels || x < 0 || x >= 320 || y < 0 || y >= HOME_SCENE_TALL) return false;
    uint16_t ink = pixels[(size_t)y * 320 + x];
    return (((ink >> 11) << 3) * 77 + ((ink >> 5 & 63) << 2) * 150 + ((ink & 31) << 3) * 29) >> 8 >= BRIGHT;
}
/* One pixel of a letter or of its shadow. Over something bright the letter is dark and has no shadow. */
typedef struct { int x, y; bool shadow; } pen_t;
static void dot(int x, int y, int w, int h, void *context)
{
    const pen_t *pen = context;
    for (int row = pen->y + y; row < pen->y + y + h; ++row)
        for (int col = pen->x + x; col < pen->x + x + w; ++col) {
            if (col < 0 || col >= 320 || row < 0 || row >= HOME_SCENE_TALL) continue;
            uint16_t *at = pixels + (size_t)row * 320 + col;
            bool bright = home_scene_bright(col, row);
            if (pen->shadow && bright) continue;
            uint32_t rgb = pen->shadow || bright ? SHADE : KIT_PAPER;
            *at = (uint16_t)(((rgb >> 19) & 31) << 11 | ((rgb >> 10) & 63) << 5 | ((rgb >> 3) & 31));
        }
}
static void write_lines(void)
{
    for (int n = 0; n < LINES; ++n)
        for (int pass = 0; pass < 2; ++pass) { /* the shadows first, so a letter lies on its neighbour's shadow */
            pen_t pen = {lines[n].x + (pass ? 0 : lines[n].depth), lines[n].y + (pass ? 0 : lines[n].depth), !pass};
            pixel_font_plot(said[n], lines[n].scale, lines[n].scale, dot, &pen);
        }
}
static void cloud(int x, int y, int wide, uint32_t ink)
{
    for (int i = 0; i < wide; ++i) put(x + i, y, ink);
    for (int i = 2; i < wide - 3; ++i) put(x + i, y - 1, ink);
    for (int i = 4; i < wide - 6; ++i) put(x + i, y - 2, ink);
}
static void paint(const looks_t *look, int starlight)
{
    for (int y = 0; y < TALL; ++y) {
        int band = 0;
        while (band < 4 && y >= seams[band + 1]) ++band;
        for (int x = LEFT_EDGE; x < RIGHT_EDGE; ++x) put(x, y, look->sky[band]);
    }
    for (int band = 1; band < 5; ++band) /* each band starts with a loose row or two of its own colour */
        for (int x = LEFT_EDGE; x < RIGHT_EDGE; x += 2) {
            put(x, seams[band] - 1, look->sky[band]);
            if (!(x & 3)) put(x, seams[band] - 2, look->sky[band]);
        }
    if (starlight > STEPS / 4)
        for (unsigned n = 0; n < sizeof(stars) / sizeof(*stars); ++n) put(stars[n][0], stars[n][1], n % 3 ? look->star : mix(look->star, KIT_PAPER, starlight));
#ifdef CONFIG_DAYLIGHT_EMODOT
    // Extend the sky in steps above the clock and keep the logo clear.
    for (int y = TOP_EDGE; y < 0; ++y) {
        uint32_t color = mix(look->sky[0], KIT_INK, y < -29 ? 9 : y < -14 ? 5 : 0);
        for (int x = LEFT_EDGE; x < RIGHT_EDGE; ++x) put(x, y, color);
    }
    if (starlight > STEPS / 4) {
        static const int16_t dots[][2] = {{33,-19},{21,-7},{58,-30},{71,-34},{98,-29},
                                          {125,-21},{114,-7},{-7,14},{-12,43},{140,-9},{166,26}};
        for (unsigned i = 0; i < sizeof(dots)/sizeof(*dots); ++i)
            put(dots[i][0], dots[i][1], i%3 ? look->star : mix(look->star,KIT_PAPER,starlight));
    } else {
        cloud(25, -8, 13, mix(look->sky[0], look->cloud, 9));
        cloud(119, -13, 11, mix(look->sky[0], look->cloud, 8));
        cloud(-12, 39, 15, look->cloud);
        cloud(155, 34, 12, look->cloud);
    }
#endif
    int X = now.x, Y = now.y, R = now.r;
    for (int y = Y - R; y <= Y + R; ++y)
        for (int x = X - R; x <= X + R; ++x) {
            if ((x - X) * (x - X) + (y - Y) * (y - Y) > R * R) continue;
            if (now.moon) { /* the disc less a disc set off to one side */
                if ((x - X - 5) * (x - X - 5) + (y - Y + 3) * (y - Y + 3) > 7 * 7) put(x, y, (x - X + 3) * (x - X + 3) + (y - Y - 2) * (y - Y - 2) <= 9 ? KIT_PAPER : KIT_MUTED);
            } else put(x, y, (x - X + 2) * (x - X + 2) + (y - Y + 3) * (y - Y + 3) <= 16 ? look->core : look->light);
        }
#ifdef CONFIG_DAYLIGHT_EMODOT
    cloud(88, 37, 13, look->cloud);
    cloud(92, 14, 10, look->cloud);
#else
    cloud(132, 46, 16, look->cloud);
    cloud(96, 24, 10, look->cloud);
#endif
    range(far_range, 4, 80, 1, 1, 0, look->far, 6, look->snow, false, 0);
    range(mid_range, 5, 88, 2, 3, 0, look->mid, 0, 0, true, look->ridge);
    range(near_range, 4, 94, 1, 3, 4, look->near, 0, 0, false, 0); /* at least a strip of ground along the foot */
}

static void include_area(lv_area_t *changes, lv_area_t here)
{
    if (changes->x2 < changes->x1) {
        *changes = here;
        return;
    }
    if (here.x1 < changes->x1) changes->x1 = here.x1;
    if (here.y1 < changes->y1) changes->y1 = here.y1;
    if (here.x2 > changes->x2) changes->x2 = here.x2;
    if (here.y2 > changes->y2) changes->y2 = here.y2;
}

static lv_area_t light_area(int x, int y, int radius)
{
    /* Each scene cell occupies two pixels in each direction. */
    return (lv_area_t){2 * (x - radius), 2 * (y - radius), 2 * (x + radius) + 1, 2 * (y + radius) + 1};
}

const lv_image_dsc_t *home_scene(int minute, const char *time, const char *date, const char *line, lv_area_t *changed)
{
    lv_area_t none = {0, 0, -1, -1}, changes = none;
    if (changed) *changed = none;
    if (!pixels) {
        size_t size = (size_t)320 * HOME_SCENE_TALL * sizeof(uint16_t);
#ifdef ESP_PLATFORM
        pixels = heap_caps_malloc(size + RIM_CELLS * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        pixels = malloc(size + RIM_CELLS * sizeof(uint16_t));
#endif
        if (!pixels) return NULL;
#ifdef CONFIG_DAYLIGHT_EMODOT
        rim = pixels + size / sizeof(uint16_t);
#endif
        memset(&picture, 0, sizeof(picture));
        picture.header.magic = LV_IMAGE_HEADER_MAGIC;
        picture.header.cf = LV_COLOR_FORMAT_RGB565;
        picture.header.w = 320;
        picture.header.h = HOME_SCENE_TALL;
        picture.header.stride = 320 * sizeof(uint16_t);
        picture.data_size = (uint32_t)size;
        picture.data = (const uint8_t *)pixels;
    }
    const char *wanted[LINES] = {time ? time : "", date ? date : "", line ? line : ""};
    for (int n = 0; n < LINES; ++n) {
        if (!strncmp(said[n], wanted[n], sizeof(said[n]) - 1)) continue;
        snprintf(said[n], sizeof(said[n]), "%s", wanted[n]);
        /* The line, a letter's tail below it, and its shadow. */
        include_area(&changes, (lv_area_t){0, lines[n].y, 319, lines[n].y + 8 * lines[n].scale + lines[n].depth - 1});
    }
    if (minute < 0 || minute >= 1440) minute = 600;
    unsigned part = 0;
    while (minute >= hours[part + 1].minute) ++part;
    int step = (minute - hours[part].minute) * STEPS / (hours[part + 1].minute - hours[part].minute);
    bool moon = minute < 360 || minute >= 1080;
    float along = (float)((minute + (moon ? 360 : 1080)) % 1440) / 720.0f;
    int x = EAST + (int)lroundf(along * TRAVEL), y = LOW - (int)lroundf(HIGH * sinf(3.14159265f * along));
    int key = (int)part * STEPS + step;
    int radius = moon ? MOON_R : SUN_R;
    if (key != now.key) changes = (lv_area_t){0, 0, 319, HOME_SCENE_TALL - 1};
    else if (x != now.x || y != now.y || moon != now.moon) {
        include_area(&changes, light_area(now.x, now.y, now.r));
        include_area(&changes, light_area(x, y, radius));
    }
    if (changes.x2 < changes.x1) return &picture;
    now.key = key;
    now.x = x;
    now.y = y;
    now.r = radius;
    now.moon = moon;
    const looks_t *from = &looks[hours[part].look], *to = &looks[hours[part + 1].look];
    looks_t look;
    uint32_t *out = (uint32_t *)&look;
    const uint32_t *a = (const uint32_t *)from, *b = (const uint32_t *)to;
    for (unsigned n = 0; n < sizeof(look) / sizeof(uint32_t); ++n) out[n] = mix(a[n], b[n], step);
    int starlight = (hours[part].look == NIGHT ? STEPS - step : 0) + (hours[part + 1].look == NIGHT ? step : 0);
    paint(&look, starlight);
    write_lines();
    if (changed) *changed = changes;
    return &picture;
}
bool home_scene_light(int *x, int *y, int *radius)
{
    if (now.key < 0) return false;
    *x = now.x * 2 + 1;
    *y = now.y * 2 + 1;
    *radius = now.r * 2;
    return now.y <= REACH;
}
