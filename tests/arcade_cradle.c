#include <assert.h>
#include <stdio.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime

static unsigned hits;
void g_chime(int tone)
{
    assert(tone==50);
    ++hits;
}
#include "../main/fidget_cradle.c"

static void touch(game_t *g,g_event_t e,int x)
{
    fidget_cradle.event(g,e,x,BASE,0);
    fidget_cradle.draw(g);
}

static bool tick(game_t *g,int dt)
{
    g->dirty=false;
    g->ms+=dt;
    fidget_cradle.event(g,G_TICK,0,0,dt);
    if (g->dirty) fidget_cradle.draw(g);
    const cradle_t *c=(const cradle_t *)g->state.data;
    for (int i=0;i<2;i++) {
        const swing_t *a=&c->arm[i];
        assert(a->angle>=0 && span(a->angle)<=REACH && isfinite(a->speed));
        assert(a->count>=0 && a->count<=2);
    }
    return g->dirty;
}

int main(void)
{
    game_t g={.freeplay=true};
    const cradle_t *c=(const cradle_t *)g.state.data;
    fidget_cradle.icon(24,21);
    for (int side=0;side<2;side++) for (int count=1;count<=2;count++) {
        int dir=side ? 1 : -1, x=CX+dir*(3-count)*STEP;
        fidget_cradle.start(&g);
        hits=0;
        assert(!tick(&g,30));
        touch(&g,G_DOWN,x);
        touch(&g,G_MOVE,x+dir*100);
        assert(c->held==side && c->arm[side].count==count);
        assert(span(c->arm[side].angle)==REACH);
        for (int i=0;i<12;i++) assert(!tick(&g,30));
        touch(&g,G_UP,x+dir*100);
        assert(!hits);
        unsigned elapsed=0, last=0;
        for (;elapsed<24000;elapsed+=10) {
            tick(&g,10);
            if (hits==last) continue;
            assert(hits==last+1);
            int target=side^(hits&1);
            assert(!c->arm[1-target].count && c->arm[target].count==count);
            if (hits==1) assert(elapsed>=225 && elapsed<=275);
            if (hits==2) assert(elapsed>=695 && elapsed<=790);
            last=hits;
        }
        assert(hits>=15 && hits<40 && !tick(&g,50));
        assert(!c->arm[0].count && !c->arm[1].count);
    }

    int x=CX+2*STEP;
    hits=0;
    // Tap, catch the moving ball, hold it and bring it back without a tick.
    touch(&g,G_DOWN,x);
    touch(&g,G_UP,x+3);
    for (int j=0;j<7;j++) assert(tick(&g,30));
    int reach=span(c->arm[1].angle);
    assert(reach>REACH/2);
    touch(&g,G_DOWN,x+reach);
    assert(c->held==1 && c->caught && !tick(&g,30));
    touch(&g,G_MOVE,x);
    touch(&g,G_UP,x);
    assert(!tick(&g,50) && !hits);

    // A lost contact never generates a strike or leaves a stuck finger.
    touch(&g,G_DOWN,x);
    touch(&g,G_MOVE,x+45);
    touch(&g,G_CANCEL,x+45);
    touch(&g,G_UP,x);
    assert(c->held==-1 && !tick(&g,30) && !hits);
    touch(&g,G_DOWN,x);
    touch(&g,G_UP,x+40);
    touch(&g,G_DOWN,CX-STEP);
    for (int j=0;j<10;j++) tick(&g,35);
    assert(hits==1 && c->held==0 && c->arm[0].count==2 && c->arm[1].count==1);
    touch(&g,G_UP,CX-STEP);
    assert(!c->arm[0].count);

    // An outward flick carries beyond the lift point. Holding the same
    // displacement removes the launch speed. Neither can cross the edge.
    for (int dx=6;dx<=REACH;dx++) {
        fidget_cradle.start(&g);
        touch(&g,G_DOWN,x);
        tick(&g,16);
        touch(&g,G_MOVE,x+dx);
        touch(&g,G_UP,x+dx);
        if (dx==REACH/2) assert(c->arm[1].speed>1.f);
        for (int i=0;i<20;i++) tick(&g,23);
    }
    fidget_cradle.start(&g);
    touch(&g,G_DOWN,x); tick(&g,20);
    touch(&g,G_MOVE,x+REACH/2); tick(&g,150);
    touch(&g,G_UP,x+REACH/2);
    assert(c->arm[1].speed==0);
    // Many mixed taps and pulls, including occasional cancellations.
    g.rng=43179;
    for (int i=0;i<3000;++i) {
        int at=CX+g_rand(&g,2*STEP*3)-STEP*3;
        touch(&g,G_DOWN,at);
        if (g_rand(&g,2)) at+=g_rand(&g,180)-90;
        touch(&g,g_rand(&g,8) ? G_UP : G_CANCEL,at);
        for (int j=0;j<7;j++) tick(&g,1+g_rand(&g,50));
    }
    for (int j=0;j<480;j++) tick(&g,50);
    assert(!tick(&g,50) && !g.finish && !g.score && !g.lives);
    puts("Cradle: single and double transfers, damping, catch, cancel and idle passed.");
    return 0;
}
