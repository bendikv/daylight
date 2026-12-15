#include <assert.h>
#include <stdio.h>
#define g_chime unused_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int hits,last_note;
void g_chime(int n) { assert(n>=30 && n<=34); ++hits; last_note=n; }
#include "../main/fidget_ball.c"

static orb_t *state(game_t *g) { return (orb_t *)g->state.data; }
static void tick(game_t *g,int ms)
{
    g->ms+=ms;
    fidget_ball.event(g,G_TICK,0,0,ms);
    orb_t *b=state(g);
    assert(isfinite(sq(b->p)) && sq(b->p)<=LIMIT*LIMIT+.1f);
    assert(isfinite(sq(b->v)) && sq(b->v)<=MAX_SPEED*MAX_SPEED+1.f);
    if (g->dirty) fidget_ball.draw(g);
    g->dirty=false;
}

int main(void)
{
    game_t g={.rng=4621};
    orb_t *b=state(&g);
    fidget_ball.start(&g);
    fidget_ball.icon(24,21);
    event(&g,G_DOWN,180,180,0);
    assert(b->held && !sq(b->v));
    tick(&g,30);
    event(&g,G_MOVE,240,180,0);
    assert(b->p.x==60 && b->p.y==0);
    event(&g,G_UP,240,180,0);
    assert(!b->held && b->v.x>1500);
    tick(&g,50);
    assert(hits==1 && b->v.x<0 && b->hit[0].normal.x>.99f);
    assert(last_note==34 && b->contact && b->p.x>LIMIT-.01f);
    lens_t pressed=shape(b);
    assert(pressed.a<.8f && fabsf(pressed.a*pressed.c-1.f)<.001f);
    assert(fabsf(pressed.center.x+pressed.a*BALL-RIM)<.01f);
    tick(&g,40); tick(&g,40);
    assert(!b->contact && shape(b).a>1 && hits==1);
    /* Multiple, simultaneous light trails retain separate impact points. */
    for (int i=0;i<3 && hits==1;++i) tick(&g,40);
    assert(hits>1 && b->hit[1].ms>0 && b->hit[0].normal.x<-.99f);
    event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
    event(&g,G_MOVE,180,180,0);
    for (int i=0;i<12;++i) tick(&g,50);
    event(&g,G_UP,180,180,0);
    assert(!b->held && !sq(b->v));
    tick(&g,50);
    assert(sq(b->p)<1);
    /* Holding still before a one-sample flick shouldn't weaken it. */
    event(&g,G_DOWN,180,180,0);
    for (int i=0;i<24;++i) tick(&g,50);
    event(&g,G_MOVE,180,182,0);
    assert(!sq(b->impulse));
    event(&g,G_UP,240,180,0);
    assert(b->v.x>1200);
    event(&g,G_DOWN,240,180,0);
    event(&g,G_MOVE,180,180,0);
    event(&g,G_CANCEL,0,0,0);
    /* One sample on each side still hits the ball. */
    event(&g,G_DOWN,60,180,0);
    tick(&g,30);
    event(&g,G_MOVE,295,180,0);
    assert(b->struck && b->v.x>1000);
    event(&g,G_UP,295,180,0);
    event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
    event(&g,G_CANCEL,0,0,0);
    event(&g,G_UP,280,180,0);
    assert(!b->touching && !b->held && !sq(b->v));
    event(&g,G_DOWN,180,20,0);
    event(&g,G_UP,180,20,0);
    assert(b->v.y<-900);

    b->p=b->v=(vec_t){0};
    event(&g,G_DOWN,180,50,0);
    tick(&g,30);
    event(&g,G_UP,185,50,0);
    assert(b->v.y<-900);
    /* Quiet near level. A vertical screen must settle, without rim chatter.
       Rotate it 90 degrees and the ball should roll to its new low point. */
    g.tilt=true;
    g.tilt_x=12;
    g.tilt_y=-16;
    event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
    event(&g,G_UP,px(b->p.x),px(b->p.y),0);
    tick(&g,45);
    assert(!sq(b->v));
    g.tilt_y=1000;
    g.tilt_x=0;
    for (int i=0;i<180;++i) tick(&g,40);
    assert(b->p.y>119.f);
    int quiet=hits;
    for (int i=0;i<120;++i) tick(&g,40);
    assert(hits==quiet);
    g.tilt_x=-750;
    g.tilt_y=0;
    for (int i=0;i<160;++i) tick(&g,40);
    assert(b->p.x<-119.f);
    /* Touch takes priority over gravity. */
    event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
    event(&g,G_MOVE,180,180,0);
    for (int i=0;i<12;++i) tick(&g,30);
    assert(sq(b->p)<1 && b->held);
    event(&g,G_UP,180,180,0);
    for (int i=0;i<6000;++i) {
        if (i%23==0) {
            g.tilt_x=g_rand(&g,2001)-1000;
            g.tilt_y=g_rand(&g,2001)-1000;
        }
        if (i%17<4) event(&g,i%17==0 ? G_DOWN : i%17==3 ? G_UP : G_MOVE,
                          g_rand(&g,360),g_rand(&g,360),0);
        tick(&g,1+g_rand(&g,50));
    }
    assert(!g.finish && !g.lives && !g.score);
    // An isolated, diagonal soft bounce plays the quietest note exactly once.
    g.tilt=false;
    fidget_ball.start(&g);
    int before=hits;
    b->p=(vec_t){71.7f,95.6f};
    b->v=(vec_t){72.f,96.f};
    tick(&g,10);
    assert(last_note==30 && hits==before+1 && b->contact);
    assert(b->v.x<0 && b->v.y<0 && sq(b->v)<100*100);
    tick(&g,50);
    assert(hits==before+1 && !b->contact);
    // Holding the ball into a wall gives a single knock, without a second
    // sound on immediate release or a stream of sounds as the finger rests.
    fidget_ball.start(&g);
    before=hits;
    event(&g,G_DOWN,180,180,0);
    tick(&g,30);
    event(&g,G_MOVE,314,180,0);
    assert(b->held && !b->contact && hits==before+1);
    event(&g,G_UP,314,180,0);
    tick(&g,30);
    assert(hits==before+1 && b->v.x<0);
    fidget_ball.start(&g);
    event(&g,G_DOWN,180,180,0);
    event(&g,G_MOVE,314,180,0);
    for (int i=0;i<18;++i) {
        tick(&g,30);
        event(&g,G_MOVE,315,184+i*2,0);
    }
    assert(hits==before+2 && b->held);
    puts("Glow Ball passed tilt, quiet settling, contact, flicks, rim impulses and 6000 mixed frames.");
}
