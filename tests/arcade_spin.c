#include <assert.h>
#include <stdio.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int clicks;
void g_chime(int tone)
{
    assert(tone==58);
    ++clicks;
}
#include "../main/fidget_spin.c"

static void touch(game_t *g,g_event_t e,int x,int y)
{
    fidget_spin.event(g,e,x,y,0);
    fidget_spin.draw(g);
}
static bool tick(game_t *g,int dt)
{
    g->ms+=dt;
    g->dirty=false;
    fidget_spin.event(g,G_TICK,0,0,dt);
    if (g->dirty) fidget_spin.draw(g);
    return g->dirty;
}
int main(void)
{
    game_t g={.freeplay=true};
    const spinner_t *s=(const spinner_t *)g.state.data;
    fidget_spin.icon(24,21);
    for (int dir=-1;dir<=1;dir+=2) {
        fidget_spin.start(&g);
        clicks=0;
        assert(!tick(&g,30));
        touch(&g,G_DOWN,180,82);
        touch(&g,G_MOVE,180+98*dir,180);
        assert(fabsf(s->angle-(dir<0 ? .75f : .25f)*turn)<.001f && !clicks);
        touch(&g,G_MOVE,180,278);
        assert(clicks==1);
        // Cross atan2's branch cut without a large reverse impulse.
        touch(&g,G_MOVE,180-98*dir,180);
        assert(clicks==2 && dir*s->speed>0 && fabsf(s->speed)<=limit);
        touch(&g,G_UP,180,82);
        assert(dir*s->speed>0 && !s->down);
        int elapsed=0;
        while (s->speed && elapsed<10000) {
            float before=dir*s->speed;
            assert(tick(&g,30));
            assert(dir*s->speed<before && dir*s->speed>=0);
            elapsed+=30;
        }
        assert(clicks>10 && elapsed>3500 && elapsed<7000);
        assert(!tick(&g,30));
    }
    // One tick per 120 degrees. No additional impulse after a held drag.
    fidget_spin.start(&g);
    clicks=0;
    touch(&g,G_DOWN,180,82);
    touch(&g,G_UP,181,82);
    assert(s->speed>0);
    float total=0;
    while (s->speed) {
        float old=s->speed;
        tick(&g,20);
        total+=(old+s->speed)*.01f;
        assert(clicks==(int)(total/pitch));
    }
    touch(&g,G_DOWN,278,180);
    touch(&g,G_MOVE,180,278);
    for (int i=0;i<6;i++) tick(&g,30);
    touch(&g,G_UP,180,278);
    assert(!s->speed && !tick(&g,30));
    touch(&g,G_DOWN,180,82);
    touch(&g,G_UP,260,110);
    assert(s->speed>0);
    touch(&g,G_DOWN,180,180);
    assert(!s->speed && s->brake);
    touch(&g,G_UP,180,180);
    assert(!s->speed);
    touch(&g,G_DOWN,180,82);
    touch(&g,G_MOVE,90,175);
    touch(&g,G_CANCEL,0,0);
    touch(&g,G_UP,50,200);
    assert(!s->down && !s->speed);
    // Reverse past north. A slow pass should click again without
    // triggering a burst of repeated sounds when the finger jitters.
    fidget_spin.start(&g);
    clicks=0;
    touch(&g,G_DOWN,180,82);
    touch(&g,G_MOVE,185,82);
    assert(s->moved && s->angle>0.f);
    touch(&g,G_MOVE,214,88);
    touch(&g,G_MOVE,178,82);
    assert(clicks==1 && s->flash);
    for (int i=0;i<10;i++) touch(&g,G_MOVE,i%2 ? 178 : 182,82);
    assert(clicks==1);
    touch(&g,G_CANCEL,0,0);
    assert(!g.finish && !g.score && !g.lives);
    puts("Spinner: both directions, branch crossing, click timing, drag, stop, catch and cancel passed.");
    return 0;
}
