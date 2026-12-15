#include <assert.h>
#include "arcade_draw_stub.h"
#include "../main/fidget_pool.c"

static void tick(game_t *g,int n)
{
    while(n-->0) {
        g->dirty=false;
        event(g,G_TICK,0,0,42);
        pool_t *p=(pool_t *)g->state.data;
        for (int i=0;i<N;++i) {
            marble_t *b=p->b+i;
            assert(sq(b->x,b->y)<170*170 && sq(b->vx,b->vy)<1100*1100);
        }
        if (g->dirty) draw(g);
    }
}
int main(void)
{
    game_t g={.rng=5342};
    pool_t *p=(pool_t *)g.state.data;
    start(&g);
    icon(24,21);
    tick(&g,1);
    assert(!g.dirty);
    event(&g,G_DOWN,188,265,0);
    event(&g,G_UP,193,265,0);
    assert(!p->b[0].vx && !p->b[0].vy);
    event(&g,G_DOWN,205,265,0);
    event(&g,G_UP,205,265,0);
    assert(p->b[0].vx>750);
    start(&g);
    event(&g,G_DOWN,188,265,0);
    event(&g,G_MOVE,188,315,0);
    assert(!p->dx && p->dy<-.99f);
    event(&g,G_CANCEL,188,315,0);
    event(&g,G_DOWN,180,265,0);
    event(&g,G_MOVE,180,321,0);
    assert(p->aim && p->dy<-.99f);
    draw(&g);
    event(&g,G_CANCEL,0,0,0);
    assert(!p->aim && !p->b[0].vy);
    event(&g,G_DOWN,180,103,0);
    event(&g,G_UP,180,103,0);
    assert(p->b[0].vy<-750);
    tick(&g,5);
    assert(p->b[10].x>42 && p->b[7].x<-42);
    tick(&g,140);
    assert(!g.dirty);
    for (int i=0;i<60;i++) {
        int x=g_rand(&g,360), y=g_rand(&g,360);
        event(&g,G_DOWN,x,y,0);
        event(&g,G_UP,x,y,0);
        tick(&g,24);
    }
    start(&g);
    p->b[0].x=141; p->b[0].y=0; p->b[0].vx=50;
    // A moving ball can still knock the held cue into a pocket.
    p->b[1]=(marble_t){.x=119,.y=0,.vx=80};
    event(&g,G_DOWN,320,180,0);
    tick(&g,1); assert(p->b[0].sunk && !p->aim);
    tick(&g,10); assert(!p->b[0].sunk && p->b[0].y==85);
    for (int i=1;i<N;i++) p->b[i].sunk=1;
    tick(&g,20);
    assert(!p->clear && !p->b[1].sunk);
    return 0;
}
