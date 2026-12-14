#include <assert.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int pops;
void g_chime(int tone)
{
    assert(tone>=40 && tone<=42);
    ++pops;
}
#include "../main/fidget_wrap.c"

static void wait_for_refill(game_t *g)
{
    for(int n=0;n<100;++n) {
        g->dirty=false;
        event(g,G_TICK,0,0,30);
        if (g->dirty) draw(g);
    }
    assert(!g->dirty);
}

int main(void)
{
    game_t g={.rng=20};
    start(&g);
    draw(&g);
    wrap_t *w=(wrap_t *)g.state.data;
    assert(COUNT==12);
    for (int i=0;i<12;++i) {
        point_t p=cells[i];
        assert(p.x-R>=40 && p.x+R<280 && p.y-R>=0 && p.y+R<240);
        event(&g,G_DOWN,p.x,p.y,0);
        event(&g,G_UP,p.x,p.y,0);
        assert(w->age[i]==1 && pops==i+1);
    }
    wait_for_refill(&g);
    for (int row=0;row<4;++row) {
        int y=33+58*row;
        event(&g,G_DOWN,42,y,0);
        event(&g,G_MOVE,278,y,0);
        event(&g,G_UP,278,y,0);
        assert(pops==15+3*row);
    }
    wait_for_refill(&g);
    event(&g,G_DOWN,75,33,0);
    event(&g,G_MOVE,211,33,0);
    wait_for_refill(&g);
    event(&g,G_MOVE,75,33,0);
    assert(pops==29 && !w->age[2]);
    event(&g,G_CANCEL,0,0,0);
    event(&g,G_MOVE,177,207,0);
    assert(!w->down && pops==29);
}
