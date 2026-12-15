#include <assert.h>
#include <stdio.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int clicks, strikes, lit;
void g_chime(int tone)
{
    assert(tone>=51 && tone<=53);
    if (tone==51) ++clicks;
    if (tone==52) ++strikes;
    if (tone==53) ++lit;
}
#include "../main/fidget_spark.c"

static game_t g;
static void touch(g_event_t e,int x,int y)
{
    fidget_spark.event(&g,e,x,y,0);
    fidget_spark.draw(&g);
}
static void tap(int x,int y)
{
    touch(G_DOWN,x,y);
    touch(G_UP,x,y);
}
static bool step(int ms)
{
    g.ms+=ms;
    g.dirty=false;
    fidget_spark.event(&g,G_TICK,0,0,ms);
    if (g.dirty) fidget_spark.draw(&g);
    return g.dirty;
}

int main(void)
{
    fidget_spark.start(&g);
    fidget_spark.icon(24,21);
    fidget_spark.draw(&g);
    const spark_t *s=(const spark_t *)g.state.data;
    assert(!step(30));
    // A partial drag turns the lid and cancellation returns it without a click.
    touch(G_DOWN,CX,CY);
    touch(G_MOVE,CX,CY-45);
    assert(!s->open && s->angle>0 && s->angle<SWING);
    touch(G_CANCEL,0,0);
    touch(G_UP,CX,CY-45);
    for (int i=0;i<6;i++) step(30);
    assert(!s->angle && !s->open && !clicks && !step(30));

    // A down stroke on a shut case has no effect. Flick up, then release.
    touch(G_DOWN,CX,CY-60);
    touch(G_UP,CX,CY);
    assert(!s->open && !s->fire);
    touch(G_DOWN,CX,CY);
    touch(G_MOVE,CX,CY-40);
    touch(G_UP,CX,CY-40);
    assert(s->open && clicks==1);
    for (int i=0;i<6;i++) step(30);
    assert(s->angle==SWING && !step(30));

    // A cancelled strike cannot ignite on a late release.
    touch(G_DOWN,WHEEL,JET-10);
    touch(G_MOVE,WHEEL,CY);
    assert(s->roll>0);
    touch(G_CANCEL,0,0);
    touch(G_UP,WHEEL,CY);
    assert(!s->roll && !s->fire && !strikes);
    touch(G_DOWN,WHEEL,JET);
    touch(G_UP,WHEEL,CY);
    assert(s->fire && strikes==1 && !lit);
    for (int i=0;i<30;i++) assert(step(28));
    assert(lit==1 && s->fire>FLASH);

    // Steering the flame from above does not close it on release.
    touch(G_DOWN,CX,CY-90);
    touch(G_MOVE,CX+100,CY-90);
    step(30);
    assert(s->wind>0);
    touch(G_MOVE,CX-100,CY-90);
    for (int i=0;i<6;i++) step(30);
    assert(s->wind<0);
    touch(G_UP,CX-100,CY-90);
    for (int i=0;i<20;i++) step(30);
    assert(!s->wind && s->fire && s->open);
    tap(HINGE-W/2,CY-20);
    assert(!s->open && !s->fire && s->smoke && clicks==2);
    for (int i=0;i<16;i++) step(30);
    assert(!step(30) && !s->angle && !s->smoke);

    // Rapid taps are a complete alternative to all three gestures.
    g.ms=UINT32_MAX-50;
    tap(CX,CY);
    tap(CX,CY);
    step(50);
    assert(s->fire && strikes==2 && lit==2);
    step(50);
    tap(CX,CY);
    assert(!s->open && !s->fire && clicks==4);
    assert(!g.score && !g.finish && !g.lives);
    puts("Spark: lid travel, interrupted stroke, strike, flame, taps and idle passed.");
}
