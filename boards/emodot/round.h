#pragma once
#include <stdbool.h>
#include <stdint.h>

// Each 10×10 logical tile contributes to exactly 9×9 physical pixels.
enum { FACE = 360, VIEW_X = 36, VIEW_Y = 72, VIEW_W = 288, VIEW_H = 216, PAGE_W = 320, PAGE_H = 240 };
enum { OUTSIDE, PAGE, BACK, HOME_KEY, SWITCH, CONTROLS };
enum { KEY_STEP = 60, KEY_Y = 316, KEY_RADIUS = 22,
       KEY_LEFT = (FACE - 3 * KEY_STEP)/2, KEY_RIGHT = FACE - KEY_LEFT,
       RIM_W = 200, RIM_TOP = 40, RIM_SIDE = 20, SCENERY_H = 242 };
typedef struct round_wallpaper {
    const uint16_t *cells;
    int shift;
    int palette;
} round_wallpaper_t;
static inline int sky_start(int shift) { return shift > 0 ? VIEW_X + shift : 0; }
static inline int sky_end(int shift) { return shift < 0 ? VIEW_X + VIEW_W + shift : FACE; }
int round_hit(int x, int y);
int page_coordinate(int coordinate, int limit);
uint16_t round_pixel(const uint16_t *page, int x, int y);
uint16_t round_frame(int x, int y, int pressed, const round_wallpaper_t *wallpaper);
