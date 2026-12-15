// The housing follows a finger continuously while the teeth click one
// position at a time. The opened ends flare apart above the slider.
#include "arcade_game.h"
#include <stdlib.h>

#ifdef CONFIG_DAYLIGHT_EMODOT
#include "fidget_rim.h"
enum { CX=180, TOP=60, PITCH=10, FLARE=32, OPEN=104 };
#else
enum { CX=160, TOP=24, PITCH=8, FLARE=60, OPEN=126 };
#endif
enum { LAST=24, BOTTOM=TOP+PITCH*LAST, SETTLE=84, FLASH=130 };
typedef struct {
    int y, tooth, offset;
    int settle, from, flash, tug, spring;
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
        if (z->spring>0) {
            z->spring=dt>=z->spring ? 0 : z->spring-dt;
            g->dirty=true;
        }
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
        if (abs(x-CX)>80 || y<TOP-34 || y>BOTTOM+34) return;
        z->held=true;
        z->settle=z->spring=0;
        z->offset=abs(y-z->y)<30 ? y-z->y : 0;
    }
    if (!z->held) return;
    if (e!=G_CANCEL) {
        move(z,y-z->offset);
        z->tug=x<CX-54 ? -9 : x>CX+54 ? 9 : (x-CX)/6;
    }
    if (e==G_UP || e==G_CANCEL) {
        z->held=false;
        if (z->tug) z->spring=112;
        z->from=z->y;
        if (z->from!=TOP+z->tooth*PITCH) z->settle=SETTLE;
    }
    g->dirty=true;
}

static int gap(int above)
{
    if (above<=0) return 10;
    if (above>=OPEN) return 10+FLARE;
    int t=above*256/OPEN;
    return 10+(FLARE*t*t*(768-2*t)+(1<<23))/(1<<24);
}

static void tooth(int x,int y,bool lit)
{
    int top=y-PITCH/2+1;
    g_rect(x-7,top,14,PITCH-1,0x174269);
    g_rect(x-6,top,12,PITCH-2,0x5eade7);
    g_rect(x-7,top+1,14,PITCH-4,0x7ccfff);
    g_rect(x-6,top+1,12,PITCH-5,lit ? G_WHITE : 0xc8f0ff);
    g_rect(x-4,top+1,7,2,G_WHITE);
}

static void draw(const game_t *g)
{
    const zip_t *z=(const zip_t *)g->state.data;
    int y=z->y;
#ifdef CONFIG_DAYLIGHT_EMODOT
    fidget_rim();
    int first=TOP-10, last=BOTTOM+10;
#else
    int first=0, last=240;
#endif
    // The two stitched tapes fan out above the pull. Follow its position
    // one scanline at a time so the fabric never separates from the teeth.
    for (int row=first;row<last;++row) {
        int d=gap(y-row);
        for (int side=-1;side<=1;side+=2) {
            int edge=CX+side*(d+20);
            // Twill and a warm seam on the royal blue fabric.
            g_rect(edge-16,row,32,1,(row&2)?0x112989:0x132475);
            g_rect(edge-12*side,row,4,1,0x417cfc);
            g_rect(edge+side*14,row,2,1,0x345fd9);
            if ((row&7)<5) g_rect(edge+side*7,row,2,1,0xffce75);
            g_rect(edge+(row&7)-5,row,2,1,0x24419e);
        }
    }
    for (int i=0;i<=LAST;++i) {
        int row=TOP+PITCH*i, d=gap(y-row);
        bool bright=(z->held || z->flash) && abs(y-row)<=38;
        if (row>=y) {
            // Interleave the closed teeth. The open halves have clear air
            // between them all the way up from the grip.
            int left=(i&1) ? CX-5 : CX-2;
            g_rect(CX-5,row-PITCH/2+1,10,PITCH-1,0x215785);
            g_rect(left,row-PITCH/2+2,7,PITCH-3,bright?G_WHITE:0x8fc6e7);
        } else if (i>0) {
            int prev=gap(y-row+PITCH);
            for (int s=-1;s<=1;s+=2)
                g_line(CX+s*(d+8),row,CX+s*(prev+8),row-PITCH,3,0x294b78);
        }
        tooth(CX-d,row,bright);
        tooth(CX+d,row,bright);
    }
    // Enamel pull, with a recessed eye and an edge that lights at a stop.
    int a=z->flash;
    if (a) {
        int expand=4*(FLASH-a)/FLASH;
        int halo=0x061122+0x061122*(a*5/FLASH);
        g_box(CX-28-expand,y-21-expand,56+2*expand,42+2*expand,halo);
    }
    g_box(CX-28,y-21,56,43,0x123454);
    g_box(CX-27,y-20,54,41,0x509cd9);
    g_box(CX-26,y-20,52,38,0x94d8ff);
    g_box(CX-25,y-19,50,35,z->held || a ? G_WHITE : 0xd9f6ff);
    g_box(CX-23,y-18,46,22,G_WHITE);
    g_rect(CX-19,y+14,38,2,0xb7e7ff);
    g_disc(CX,y+1,9,G_WHITE);
    g_disc(CX,y-1,9,0x67b6ed);
    g_disc(CX,y-1,7,z->held ? 0x1c649c : 0x14365d);
    g_rect(CX-3,y+3,6,2,0x3971a0);
    // The raised tab follows the hand and seats flat on release.
    int bottom=y+14-(z->held?6:0);
    if (bottom>BOTTOM) bottom=BOTTOM;
    int x=CX+(z->held?z->tug:z->tug*z->spring*(z->spring-54)/(112*58));
    g_line(CX,y+4,x,bottom+5,6,0x548ac5);
    g_box(x-14,bottom,28,22,0x173569);
    g_box(x-12,bottom+1,24,18,z->held?G_GOLD:0xfab14a);
    g_rect(x-8,bottom+2,16,2,0xfff3ac);
    g_rect(x-6,bottom+7,12,7,0x10223d);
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
