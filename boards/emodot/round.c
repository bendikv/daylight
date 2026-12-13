#include "round.h"

#define RGB(c) ((((c) >> 8) & 0xf800) | (((c) >> 5) & 0x07e0) | (((c) >> 3) & 0x1f))
enum { INK = RGB(0x060810), NIGHT = RGB(0x0a1030), DEEP = RGB(0x162e94),
       BLUE = RGB(0x2848f5), SKY = RGB(0x94b0ff), SUN = RGB(0xffeb58), PAPER = 0xffff };

int round_hit(int x, int y)
{
    int dx = x - 180, dy = y - 180;
    if ((unsigned)x >= FACE || (unsigned)y >= FACE || dx*dx + dy*dy > 180*180) return OUTSIDE;
    if (x >= VIEW_X && x < VIEW_X + VIEW_W && y >= VIEW_Y && y < VIEW_Y + VIEW_H) return PAGE;
    if (y > 10 && y < 65 && x >= 98 && x < 262) return CONTROLS;
    if (y >= KEY_Y - 26 && y < KEY_Y + 26 && x >= KEY_LEFT && x < KEY_RIGHT)
        return BACK + (x - KEY_LEFT) / KEY_STEP;
    return OUTSIDE;
}

int page_coordinate(int coordinate, int limit)
{
    if (coordinate <= 0) return 0;
    if (coordinate >= limit * 9 / 10 - 1) return limit - 1;
    return (coordinate * 10 + 5) / 9;
}

// A nearest-neighbour shrink deletes entire strokes of the small pixel fonts.
// Average the footprint in each direction, keeping component lanes separate.
static inline uint16_t mix(uint32_t a, uint32_t b, unsigned w)
{
    uint32_t rb = (a & 0xf81f)*(16-w) + (b & 0xf81f)*w + 0x4008;
    uint32_t g = (a & 0x07e0)*(16-w) + (b & 0x07e0)*w + 0x100;
    return ((rb >> 4) & 0xf81f) | ((g >> 4) & 0x07e0);
}

static const uint8_t weights[] = {2,3,5,6,8,10,11,13,14};

uint16_t round_pixel(const uint16_t *page, int x, int y)
{
    const uint16_t *p = page + (y + y/9)*PAGE_W + x + x/9;
    unsigned w = weights[x%9];
    return mix(mix(p[0],p[1],w), mix(p[PAGE_W],p[PAGE_W+1],w), weights[y%9]);
}

static bool glyph(const uint8_t *rows, int x, int y)
{
    return (unsigned)x < 8 && (unsigned)y < 8 && (rows[y] & (128 >> x));
}

// Use the exact filter and subpixel phase of the central 320x240 page.
// A two-pixel cell needs a second sample only across an odd boundary.
static uint16_t landscape(const uint16_t *cells, int x, int y)
{
    int u = x + x/9, v = y + y/9;
    const uint16_t *row = cells + (v/2)*RIM_W + u/2;
    unsigned w = weights[x%9];
    uint16_t top = u&1 ? mix(row[0],row[1],w) : row[0];
    if (!(v&1)) return top;
    if (v == 267) return mix(top,INK,weights[y%9]);
    row += RIM_W;
    uint16_t bottom = u&1 ? mix(row[0],row[1],w) : row[0];
    return mix(top,bottom,weights[y%9]);
}

uint16_t round_frame(int x, int y, int pressed, const round_wallpaper_t *wallpaper)
{
    static const uint8_t back[] = {0x0c,0x18,0x30,0x60,0x60,0x30,0x18,0x0c};
    static const uint8_t house[] = {0x18,0x3c,0x7e,0xff,0x7e,0x66,0x66,0x66};
    static const uint8_t grid[] = {0xe7,0xe7,0xe7,0,0,0xe7,0xe7,0xe7};
    static const uint8_t sun[] = {0x18,0x42,0x3c,0x7e,0xff,0,0x7e,0x3c};
    static const uint8_t logo[][7] = {
        {30,17,17,17,17,17,30}, {14,17,17,31,17,17,17}, {17,17,10,4,4,4,4},
        {16,16,16,16,16,16,31}, {14,4,4,4,4,4,14}, {14,17,16,23,17,17,14},
        {17,17,17,31,17,17,17}, {31,4,4,4,4,4,4}
    };
    if (y < VIEW_Y) {
        int lx = x - 147;
        if (lx >= 0 && lx < 96 && y >= 31 && y < 45 && lx%12 < 10 &&
            (logo[lx/12][(y-31)/2] & (16 >> ((lx%12)/2)))) return PAPER;
        if (x >= 117 && y >= 26 && glyph(sun,(x-117)/3,(y-26)/3)) return SUN;
        if (y >= 53 && y <= 58 && x >= 175 && x < 185 &&
            ((x-175)/2 == (y-53)/2 || (184-x)/2 == (y-53)/2)) return PAPER;
        if (pressed == CONTROLS && round_hit(x,y) == CONTROLS) return BLUE;
    }
    if (y >= VIEW_Y + VIEW_H && x >= KEY_LEFT && x < KEY_RIGHT) {
        int column = (x-KEY_LEFT)/KEY_STEP;
        int key = BACK + column, cx = KEY_LEFT + KEY_STEP/2 + column*KEY_STEP;
        int u = x-cx+12-(key == BACK), v = y-KEY_Y+12;
        if (u >= 0 && v >= 0 && glyph(key == BACK ? back : key == SWITCH ? grid : house, u/3, v/3))
            return pressed == key ? INK : PAPER;
        // Even-sized pixel circles share the exact centres of the touch zones.
        int a = (x-cx) | 1, b = (y-KEY_Y) | 1;
        if (a*a+b*b <= KEY_RADIUS*KEY_RADIUS)
            return pressed == key ? SUN : key == HOME_KEY ? BLUE : DEEP;
    }
    if (wallpaper && wallpaper->cells && y < SCENERY_H) {
        int shift = wallpaper->shift, sx = x-shift;
        // Stop at the moving seam, including the curved margins. Never
        // draw a strip of sky on the far side of an incoming app shelf.
        if (x >= sky_start(shift) && x < sky_end(shift))
            return landscape(wallpaper->cells, y < VIEW_Y ? x : sx, y);
    }
    return y < VIEW_Y ? NIGHT : INK;
}
