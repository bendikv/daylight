// The housing follows a finger continuously while the teeth click one
// position at a time. The opened ends flare apart above the slider.
#include "arcade_game.h"
#include "fidget_rim.h"
#include <stdlib.h>

enum { TOP=60, PITCH=10, LAST=24, BOTTOM=TOP+PITCH*LAST, SETTLE=84, FLASH=130 };
typedef struct {
    int y, tooth, offset;
    int settle, from, flash;
    bool held;
} zip_t;
_Static_assert(sizeof(zip_t)<=sizeof(((game_t *)0)->state),"zipper state");

static void start(game_t *g)
{
    zip_t *z=(zip_t *)g->state.data;
    *z=(zip_t){.tooth=6,.y=TOP+6*PITCH};
    g->dirty=true;
}

static void move(zip_t *z,int y)
{
    z->y=y<TOP ? TOP : y>BOTTOM ? BOTTOM : y;
    // Two pixels of hysteresis keep a resting thumb quiet over a notch.
    int delta=z->y-(TOP+z->tooth*PITCH);
    int step=delta>0 ? 1 : -1;
    while (abs(delta)>=PITCH/2+2) {
        z->tooth+=step;
        delta-=step*PITCH;
        bool stop=!z->tooth || z->tooth==LAST;
        g_chime(stop ? 21 : 20);
        if (stop) z->flash=FLASH;
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    zip_t *z=(zip_t *)g->state.data;
    if (e==G_TICK) {
        if (z->flash>0) {
            z->flash=dt>=z->flash ? 0 : z->flash-dt;
            g->dirty=true;
        }
        if (z->settle>0) {
            z->settle=dt>=z->settle ? 0 : z->settle-dt;
            int goal=TOP+z->tooth*PITCH;
            z->y=goal+(z->from-goal)*z->settle*z->settle/(SETTLE*SETTLE);
            g->dirty=true;
        }
        return;
    }
    if (e==G_DOWN) {
        if (abs(x-180)>80 || y<TOP-34 || y>BOTTOM+34) return;
        z->held=true;
        z->settle=0;
        z->offset=abs(y-z->y)<30 ? y-z->y : 0;
    }
    if (!z->held) return;
    if (e!=G_CANCEL) move(z,y-z->offset);
    if (e==G_UP || e==G_CANCEL) {
        z->held=false;
        z->from=z->y;
        if (z->from!=TOP+z->tooth*PITCH) z->settle=SETTLE;
    }
    g->dirty=true;
}

static int gap(int above)
{
    if (above<=0) return 10;
    if (above>=104) return 42;
    return 10+(above*32+52)/104;
}

static void tooth(int x,int y,bool lit)
{
    g_rect(x-7,y-4,14,9,0x174269);
    g_rect(x-6,y-4,12,8,0x5eade7);
    g_rect(x-7,y-3,14,6,0x7ccfff);
    g_rect(x-6,y-3,12,5,lit ? G_WHITE : 0xc8f0ff);
    g_rect(x-4,y-3,7,2,G_WHITE);
}

static void draw(const game_t *g)
{
    const zip_t *z=(const zip_t *)g->state.data;
    fidget_rim();
    int y=z->y;
    for (int i=0;i<=LAST;++i) {
        int row=TOP+PITCH*i, d=gap(y-row);
        bool bright=(z->held || z->flash) && abs(y-row)<=38;
        g_rect(180-d,row,2*d,1,bright ? 0x80d6ff : 0x456696);
        tooth(180-d,row,bright);
        tooth(180+d,row,bright);
    }
    // Enamel pull, with a recessed eye and an edge that lights at a stop.
    int a=z->flash;
    if (a) {
        int expand=4*(FLASH-a)/FLASH;
        int halo=0x061122+0x061122*(a*5/FLASH);
        g_box(152-expand,y-21-expand,56+2*expand,42+2*expand,halo);
    }
    g_box(152,y-21,56,43,0x123454);
    g_box(153,y-20,54,41,0x509cd9);
    g_box(154,y-20,52,38,0x94d8ff);
    g_box(155,y-19,50,35,z->held || a ? G_WHITE : 0xd9f6ff);
    g_box(157,y-18,46,22,G_WHITE);
    g_rect(161,y+14,38,2,0xb7e7ff);
    g_disc(180,y+1,9,G_WHITE);
    g_disc(180,y-1,9,0x67b6ed);
    g_disc(180,y-1,7,z->held ? 0x1c649c : 0x14365d);
    g_rect(177,y+3,6,2,0x3971a0);
}

static void icon(int cx,int cy)
{
    for (int i=-4;i<=4;++i) {
        int d=i<0 ? 4-2*i : 4;
        g_rect(cx-d,cy+4*i,2*d,1,0x537eb4);
        g_rect(cx-d-2,cy+4*i-1,5,3,0x92dfff);
        g_rect(cx+d-2,cy+4*i-1,5,3,0x92dfff);
    }
    g_box(cx-9,cy-5,18,12,G_WHITE);
    g_disc(cx,cy,3,0x184b85);
}

const game_def_t fidget_zip={
    "Zipper","Молния","Slide the zip up and down.\nTap the track to jump.",
    "Веди бегунок вверх или вниз.\nКоснись зубцов для скачка.",
    0x9ee6ff,icon,start,event,draw
};
