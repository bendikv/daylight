/* Exercise both modes through the same events as the touch driver. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_bounce.c"

static bounce_t *state(game_t *g) { return (bounce_t *)g->state.data; }
static void tick(game_t *g,int dt)
{
    g->ms += dt;
    game_bounce.event(g,G_TICK,0,0,dt);
    bounce_t *b=state(g);
    assert(isfinite(b->p.x) && isfinite(b->p.y));
    assert(square(b->p) <= LIMIT*LIMIT+0.1f);
    assert(square(b->velocity) < 1200*1200);
    if (!g->finish && g->dirty) game_bounce.draw(g);
    g->dirty=false;
}

static void tap(game_t *g,int x,int y)
{
    bounce_event(g,G_DOWN,x,y,0);
    bounce_event(g,G_UP,x,y,0);
}

static void play(void)
{
    game_t g = {.rng=7711,.freeplay=true};
    game_bounce.start(&g);
    bounce_t *b=state(&g);
    assert(g.lives==0 && square(b->velocity)>0);
    bounce_event(&g,G_DOWN,180,180,0);
    assert(b->held && square(b->velocity)==0);
    tick(&g,42);
    bounce_event(&g,G_MOVE,240,180,0);
    assert(b->p.x==60 && b->p.y==0);
    bounce_event(&g,G_UP,240,180,0);
    assert(b->velocity.x>1000 && !b->held);
    tick(&g,50);
    tick(&g,50);
    assert(b->velocity.x<0 && b->sparks>0 && b->normal.x>0.99f);
    assert(b->p.x<LIMIT && b->p.x>70);
    bounce_event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
    bounce_event(&g,G_MOVE,180,180,0);
    for (int i=0;i<8;i++) tick(&g,50);
    bounce_event(&g,G_UP,180,180,0);
    assert(square(b->velocity)==0);
    /* A fast stroke with no intermediate sample still hits the orb. */
    bounce_event(&g,G_DOWN,68,180,0);
    tick(&g,48);
    bounce_event(&g,G_MOVE,310,180,0);
    assert(b->struck && b->velocity.x>900);
    bounce_event(&g,G_UP,310,180,0);
    bounce_event(&g,G_DOWN,180,180,0);
    bounce_event(&g,G_CANCEL,0,0,0);
    bounce_event(&g,G_UP,280,180,0);
    assert(!b->held && !b->touching && square(b->velocity)==0);
    for (int i=0;i<9000;i++) {
        if (i%10==0) tap(&g,g_rand(&g,360),g_rand(&g,360));
        tick(&g,15+g_rand(&g,36));
    }
    assert(!g.finish && !g.score && !g.lives);
}

static void challenge(void)
{
    game_t g={.rng=372};
    game_bounce.start(&g);
    bounce_t *b=state(&g);
    for (int i=0;i<200;i++) tick(&g,50);
    assert(!b->started && g.lives==3);
    tap(&g,320,180);
    bounce_event(&g,G_DOWN,180,180,0);
    assert(b->held);
    for (int i=0;i<500 && !g.finish;i++) tick(&g,50);
    assert(g.finish==1 && !g.lives && g.score==0);

    for (unsigned seed=1;seed<=32;seed++) {
        g=(game_t){.rng=seed};
        game_bounce.start(&g);
        for (int shot=0;shot<36 && !g.finish;shot++) {
            /* Aim from a known central position, then catch and return. */
            vec_t arc=mul(bearing(b->target),RIM);
            tap(&g,px(arc.x),px(arc.y));
            unsigned before=g.score;
            for (int i=0;i<6 && g.score==before && !g.finish;i++) tick(&g,40);
            if (g.finish) break;
            bounce_event(&g,G_DOWN,px(b->p.x),px(b->p.y),0);
            assert(b->held);
            tick(&g,40);
            bounce_event(&g,G_MOVE,180,180,0);
            for (int i=0;i<5;i++) tick(&g,40);
            bounce_event(&g,G_UP,180,180,0);
        }
        assert(g.finish==2 && g.lives==3 && g.level==WAVES && g.score>=6300);
    }
}
int main(void)
{
    play();
    challenge();
    puts("Bounce: grab, throw, swept bat, spring rebound, cancel, 9000-frame sandbox, timeout and 32 six-wave wins.");
}
