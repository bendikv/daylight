#include "arcade_draw.h"
#include "cat.h"
#include "cat_look.h"
#include "lang.h"
#include "pixel_font.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t *dst;
static int stride, rows;

void arcade_target(uint16_t *pixels, int width, int height)
{
    dst = pixels;
    stride = width; rows = height;
}

bool g_ru(void) { return lang() == LANG_RUSSIAN; }

void g_rect(int x, int y, int w, int h, int c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w > stride - x) w = stride - x;
    if (h > rows - y) h = rows - y;
    if (w <= 0 || h <= 0) return;
    int pitch=stride;
#ifndef CONFIG_DAYLIGHT_EMODOT
    if (stride==ARC_ARENA) {
        // Map clipped edges once per span, without an intermediate surface
        // or a second pass over the frame. Keep single-pixel stars visible.
        int right=((x+w)*2+1)/3, bottom=((y+h)*2+1)/3;
        x=(x*2+1)/3;
        y=(y*2+1)/3;
        w=right>x ? right-x : 1;
        h=bottom>y ? bottom-y : 1;
        x+=ARC_RAIL;
        pitch=320;
    }
#endif
    const uint16_t pixel = ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
    for (int j = 0; j < h; ++j) {
        uint16_t *p = dst + (y+j) * pitch + x;
        for (int i = 0; i < w; ++i) p[i] = pixel;
    }
}

void g_box(int x, int y, int w, int h, int c)
{
    if (w < 10 || h < 10) { g_rect(x,y,w,h,c); return; }
    g_rect(x+4,y,w-8,2,c);
    g_rect(x+2,y+2,w-4,2,c);
    g_rect(x,y+4,w,h-8,c);
    g_rect(x+2,y+h-4,w-4,2,c);
    g_rect(x+4,y+h-2,w-8,2,c);
}

void g_line(int x, int y, int x2, int y2, int size, int c)
{
    int dx = abs(x2-x), sx = x < x2 ? 1 : -1;
    int dy = -abs(y2-y), sy = y < y2 ? 1 : -1, err = dx + dy;
    for (;;) {
        g_rect(x-size/2,y-size/2,size,size,c);
        if (x == x2 && y == y2) break;
        int test = 2*err;
        if (test >= dy) { err += dy; x += sx; }
        if (test <= dx) { err += dx; y += sy; }
    }
}

void g_disc(int cx, int cy, int r, int color)
{
    int x = r;
    for (int y = 0; y <= r; ++y) {
        while (x*x + y*y > r*r) --x;
        g_rect(cx-x,cy+y,2*x+1,1,color);
        if (y) g_rect(cx-x,cy-y,2*x+1,1,color);
    }
}

typedef struct { int x, y, color; } pen_t;
static void dot(int x, int y, int w, int h, void *data)
{
    if (!data) return;
    const pen_t *p = data;
    g_rect(x+p->x,y+p->y,w,h,p->color);
}

int arcade_width(const char *text)
{
    return pixel_font_plot(text,1,1,dot,NULL);
}

void arcade_fit(int cx, int y, int width, int scale, int color, const char *text)
{
    int unit = arcade_width(text), sx = scale;
    while (sx > 1 && unit*sx > width) --sx;
    pen_t pen = {cx-(unit*sx-sx)/2,y,color};
    pixel_font_plot(text,sx,scale,dot,&pen);
}

void g_text(int cx, int y, int scale, int c, const char *text)
{
    arcade_fit(cx,y,stride,scale,c,text);
}

void g_num(int cx, int y, int scale, int c, int num)
{
    char buf[16];
    snprintf(buf,sizeof(buf),"%d",num);
    g_text(cx,y,scale,c,buf);
}

static void sprite(int x, int y, int scale, int w, int h, const uint8_t *cells, bool mirror)
{
    const int coat = cat_coat();
    int palette[] = {0, G_INK, G_WHITE, 0xcbdaff, G_GOLD, G_SKY, 0x162e94, G_PINK, 0xff397a, 0xff9ab5};
    if (coat == CAT_GINGER) { palette[2] = G_GOLD; palette[3] = 0xffb44c; palette[4] = G_SKY; }
    if (coat == CAT_BLUE) { palette[2] = G_SKY; palette[3] = 0x3855c2; }
    x -= w*scale/2;
    y -= h*scale/2;
    for (int i = 0; i < w*h; ++i) {
        int ink = (cells[i/2] >> (i%2*4)) & 15;
        if (ink && ink < 10)
            g_rect(x + (mirror ? w-1-i%w : i%w)*scale,y+i/w*scale,scale,scale,palette[ink]);
    }
}

void g_cat(int x, int y, int scale, cat_pose_t pose, bool mirror)
{
    cat_look_t look = cat_look_current();
    g_cat_look(x,y,scale,pose,mirror,&look);
}

void g_cat_look(int x,int y,int scale,cat_pose_t pose,bool mirror,const cat_look_t *look)
{
    if ((unsigned)pose >= CAT_POSES || !cat_look_valid(look)) return;
    cat_sprite_t pet;
    cat_look_sprite(&pet,pose,look);
    x -= CAT_ART_W*scale/2;
    y -= CAT_ART_H*scale/2;
    for (int r=0; r<CAT_ART_H; ++r) {
        for (int c=0; c<CAT_ART_W;) {
            int ink=pet.cells[r][c], n=1;
            while(c+n<CAT_ART_W && pet.cells[r][c+n]==ink) ++n;
            if (ink) g_rect(x+(mirror?CAT_ART_W-c-n:c)*scale,y+r*scale,n*scale,scale,pet.palette[ink]);
            c+=n;
        }
    }
}

void g_prop(int x, int y, int scale, cat_prop_t prop)
{
    if ((unsigned)prop >= CAT_PROPS) return;
    const cat_prop_art_t *art = &cat_props[prop];
    sprite(x,y,scale,art->w,art->h,art->cells,false);
}
