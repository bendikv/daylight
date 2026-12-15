#include <assert.h>
#include <stdio.h>
#define g_chime stub_chime
#define g_rect stub_rect
#include "arcade_draw_stub.h"
#undef g_rect
#undef g_chime

static unsigned tones;
static int last;
static int screen[360][360];
void g_chime(int tone) { assert(tone>=40 && tone<=42 && tone!=last); last=tone; ++tones; }
void g_rect(int x,int y,int w,int h,int c)
{
    assert(w>0 && h>0 && (unsigned)c<=0xffffffu);
    for (int row=y;row<y+h;++row) if ((unsigned)row<360)
        for (int col=x;col<x+w;++col) if ((unsigned)col<360) screen[row][col]=c;
}
#include "../main/fidget_wrap.c"

static void advance(game_t *g,int ms)
{
    while (ms>0) {
        int dt=ms<33 ? ms : 33;
        ms-=dt;
        g->dirty=false;
        g->ms+=dt;
        event(g,G_TICK,0,0,dt);
    }
}

int main(void)
{
    game_t g={.freeplay=true,.rng=12};
    wrap_t *w=(wrap_t*)g.state.data;
    start(&g);
    draw(&g);
    int inflated=screen[149][93];
    assert(inflated!=0 && screen[149-R][93]!=inflated && screen[149+R/2][93]!=inflated);
    event(&g,G_DOWN,2,149,0);
    event(&g,G_MOVE,356,149,0);
    event(&g,G_UP,356,149,0);
    assert(tones==4);
    for (int n=3;n<=6;++n) assert(w->age[n]);
    draw(&g);
    point_t d=w->dent[4];
    assert(d.x<93 && d.y==149 && screen[d.y][d.x]==G_WHITE);
    for (int n=0;n<12;++n) { advance(&g,30); draw(&g); }
    assert(!g.dirty && screen[149][93]!=inflated);
    int fold=screen[137][78];
    advance(&g,1700);
    draw(&g);
    assert(!g.dirty && screen[137][78]==fold);
    event(&g,G_DOWN,93,149,0);
    event(&g,G_CANCEL,0,0,0);
    event(&g,G_MOVE,160,265,0);
    event(&g,G_UP,160,265,0);
    assert(tones==4 && !w->age[8]);
    for (int n=0;n<34;++n) { advance(&g,32); draw(&g); }
    assert(!w->age[4] && !g.dirty && screen[149][93]==inflated);
    const point_t cap[]={
        {66,69},{160,39},{284,69},
        {12,149},{93,149},{227,149},{345,149},
        {42,265},{160,265},{294,265},
        {105,329},{227,330}
    };
    for (int i=0;i<(int)COUNT;++i) {
        point_t p=cap[i];
        event(&g,G_DOWN,p.x,p.y,0);
        event(&g,G_UP,p.x,p.y,0);
        assert(w->age[i]);
    }
    assert(tones==4+COUNT);
    advance(&g,162);
    draw(&g);
    advance(&g,4000);
    assert(!g.dirty && !g.finish && !g.score && !g.lives);
    event(&g,G_DOWN,160,265,0);
    for (int i=0;i<250;++i) {
        advance(&g,30);
        event(&g,G_MOVE,160,265,0);
    }
    assert(tones==5+COUNT); // no repeats under a stationary finger
    event(&g,G_UP,160,265,0);
    event(&g,G_DOWN,160,265,0);
    assert(tones==6+COUNT);
    event(&g,G_UP,160,265,0);
    event(&g,G_DOWN,93,149,0);
    event(&g,G_MOVE,227,149,0);
    advance(&g,3300);
    assert(!w->age[4] && !w->age[5]);
    event(&g,G_MOVE,93,149,0);
    assert(w->age[4] && !w->age[5]);
    icon(24,21);
    puts("Bubble Wrap passed rim, sweep, burst, film, refill, hold and cancellation checks.");
}
