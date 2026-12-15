#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../main/arcade_game.h"

static bool russian;
static int clicks, arrivals;
bool g_ru(void) { return russian; }
void g_chime(int tone)
{
    assert(tone==20 || tone==21);
    if (tone==20) ++clicks;
    else ++arrivals;
}

// Exercise card projection without including LVGL in the host rule tests.
// Print a distinct, full-height pattern for each of the one-cell strings.
static int plot(const char *glyph,int sx,int sy,
                void (*dot)(int,int,int,int,void*),void *arg)
{
    const unsigned char *p=(const unsigned char *)glyph;
    assert(*p && sx==1 && sy==1);
    if (*p==' ') return 4;
    unsigned n=*p;
    if (n>=128) {
        assert((n==0xd0 || n==0xd1) && (p[1]&0xc0)==0x80);
        n=p[1]+(n==0xd0?0:64);
    }
    for (int y=0;y<7;y++) {
        dot(0,y,1,1,arg);
        dot(1+((n>>y)&3),y,1,1,arg);
    }
    return 6;
}
#define FLIP_FONT_PLOT plot
#include "../main/fidget_flip.c"

static unsigned drawing;
void g_rect(int x,int y,int w,int h,int color)
{
    assert(w>0 && h>0);
#ifdef CONFIG_DAYLIGHT_EMODOT
    for (int i=0;i<4;++i) {
        int dx=x+((i&1) ? w-1 : 0)-CX, dy=y+((i&2) ? h-1 : 0)-180;
        assert(dx*dx+dy*dy<180*180 && y+h<=332);
    }
#else
    assert(x>=40 && x+w<=280 && y>=0 && y+h<=240);
#endif
    drawing=(drawing*31u+(unsigned)color) ^ (unsigned)(x+y*360+w*13+h*11);
}
void g_box(int x,int y,int w,int h,int color) { g_rect(x,y,w,h,color); }
void g_text(int x,int y,int scale,int color,const char *label)
{
    assert(label && *label);
    g_rect(x,y,scale,scale,color);
}

static bool tick(game_t *g,unsigned ms)
{
    g->dirty=false;
    g->ms+=ms;
    fidget_flip.event(g,G_TICK,0,0,ms>50 ? 50 : (int)ms);
    if (g->dirty) fidget_flip.draw(g);
    return g->dirty;
}

static void tap(game_t *g,int x,int y)
{
    fidget_flip.event(g,G_DOWN,x,y,0);
    fidget_flip.draw(g);
    fidget_flip.event(g,G_UP,x,y,0);
    fidget_flip.draw(g);
}

static void settle(game_t *g)
{
    for (int i=0;i<16;++i) tick(g,30);
    assert(!tick(g,30));
}

static void exercise(void)
{
    game_t game={.freeplay=true},*g=&game;
    flip_t *f=(flip_t *)g->state.data;
    int left=CX-58, right=CX+58,button_y=BY+22;
    fidget_flip.start(g);
    fidget_flip.draw(g);
    fidget_flip.icon(CX,TOP);
    assert(!tick(g,2000) && f->mode==READY && f->left==1800000);
    assert(!fidget_flip_running(g));
    int before=clicks;
    fidget_flip.event(g,G_DOWN,left,button_y,0);
    fidget_flip.event(g,G_CANCEL,0,0,0);
    fidget_flip.event(g,G_UP,left,button_y,0);
    fidget_flip.event(g,G_DOWN,right,button_y,0);
    fidget_flip.event(g,G_MOVE,left,button_y,0);
    fidget_flip.event(g,G_UP,right,button_y,0);
    assert(f->mode==READY && clicks==before);

    for (int i=1;i<=4;i++) {
        tap(g,CX,TOP);
        assert(f->topic==i%4);
        settle(g);
    }
    for (int i=0;i<9;++i) {
        tap(g,CX-3*DX,TIME_Y);
        assert(f->left==1000*seconds[8-i]);
    }
    tap(g,CX,TIME_Y);
    assert(f->left==5000);
    drawing=0; tick(g,43);
    unsigned first=drawing;
    drawing=0; tick(g,49);
    assert(first!=drawing);
    settle(g);
    assert(clicks>before);

    // The animation step is capped at 50 ms. The wall clock can advance
    // by more, and wrapping the unsigned active clock still counts once.
    g->ms=(unsigned)-100;
    tap(g,left,button_y);
    assert(fidget_flip_running(g));
    settle(g);
    assert(!tick(g,489) && f->left==4001);
    assert(tick(g,1) && f->left==4000 && f->span==TURN);
    tap(g,CX,TIME_Y);
    assert(f->mode==PAUSED);
    assert(!fidget_flip_running(g));
    settle(g);
    assert(!tick(g,60000) && f->left==4000);
    tap(g,CX,TIME_Y);
    tick(g,3999);
    assert(f->left==1 && fidget_flip_running(g));
    int stops=arrivals;
    fidget_flip.event(g,G_DOWN,right,button_y,0);
    tick(g,1);
    fidget_flip.event(g,G_UP,right,button_y,0);
    assert(f->mode==DONE && !f->left);
    assert(!fidget_flip_running(g));
    settle(g);
    assert(arrivals==stops+1);
    tap(g,right,button_y);
    assert(fidget_flip_running(g) && f->left==5000);
    tick(g,2950);
    assert(f->left==2050);
    tap(g,left,button_y);
    assert(f->mode==READY && f->left==5000);
    assert(!fidget_flip_running(g));
    tap(g,right,button_y);
    settle(g);
    assert(f->mode==DONE && arrivals==stops+2);
    assert(!fidget_flip_running(g));
    tap(g,left,button_y);
    settle(g);
    assert(f->mode==READY && !g->finish && !g->score);

    // The default preset must remain live past the system's 60s auto-dim.
    fidget_flip.start(g);
    tap(g,left,button_y);
    tick(g,61000);
    assert(fidget_flip_running(g) && f->left==1739000);
    tick(g,f->left);
    assert(!fidget_flip_running(g) && f->mode==DONE);
}

int main(void)
{
    exercise();
    russian=true;
    exercise();
    puts("Flip Timer passed in both languages: presets, cancel, expiry, pause, replay and idle.");
    return 0;
}
