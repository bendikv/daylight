/* Trace the published boards with the touch and clock interface. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_magnet.c"

static magnet_t *state(game_t *g) { return (magnet_t *)g->state.data; }

static void tick(game_t *g,int dt)
{
    g->ms+=dt;
    game_magnet.event(g,G_TICK,0,0,dt);
    magnet_t *m=state(g);
    assert(isfinite(m->x) && isfinite(m->y));
    float dx=m->x-180,dy=m->y-180;
    assert(dx*dx+dy*dy < 121*121+0.1f);
    if (g->dirty) { game_magnet.draw(g); g->dirty=false; }
}

static void tap(game_t *g,int x,int y)
{
    game_magnet.event(g,G_DOWN,x,y,0);
    game_magnet.draw(g);
    game_magnet.event(g,G_UP,x,y,0);
    game_magnet.draw(g);
}

static void pad(game_t *g,int n) { tap(g,node[n].x,node[n].y); }

static void sandbox(void)
{
    game_t g={.freeplay=true,.rng=10};
    game_magnet.start(&g);
    magnet_t *m=state(&g);
    assert(m->active==0);
    pad(&g,1);
    assert(m->active==1 && m->x==180);
    tick(&g,40);
    assert(m->x>180 && m->x<274 && m->pulse>0);
    float peak=m->x;
    for (int i=0;i<40;i++) {
        tick(&g,25);
        if (m->x>peak) peak=m->x;
    }
    assert(peak>274 && peak<292 && m->x==274 && m->y==180);
    game_magnet.event(&g,G_DOWN,274,180,0);
    for (int i=2; i<=7; i++) {
        point_t p=node[i%7];
        game_magnet.event(&g,G_MOVE,p.x,p.y,0);
        assert(m->active==i%7);
        tick(&g,50);
    }
    /* No chatter at the boundary between the centre and the right dot. */
    for (int x=226;x<=228;x++) {
        game_magnet.event(&g,G_MOVE,x,180,0);
        assert(m->active==0);
    }
    game_magnet.event(&g,G_MOVE,257,180,0);
    game_magnet.event(&g,G_CANCEL,0,0,0);
    assert(m->active==1 && !m->held && m->goal_x==274);
    for (int i=0;i<2000;i++) {
        tap(&g,g_rand(&g,360),g_rand(&g,360));
        tick(&g,10+g_rand(&g,41));
    }
    assert(g.finish==0 && g.lives==0 && g.score==0);
}

static void trace(void)
{
    game_t g={.rng=22};
    game_magnet.start(&g);
    magnet_t *m=state(&g);
    pad(&g,6);
    assert(m->rejected==6 && !m->length && !g.score);
    pad(&g,1);
    assert(m->length==1);
    pad(&g,0);
    assert(!m->length && m->left==m->all);
    game_magnet.event(&g,G_DOWN,180,180,0);
    for (int i=1;i<=3;i++) {
        game_magnet.event(&g,G_MOVE,node[i].x,node[i].y,0);
        tick(&g,40);
        assert(m->length==i);
    }
    game_magnet.event(&g,G_UP,133,261,0);
    assert(m->complete>0 && m->left==0 && g.score>0);

    /* Stage three has a triangle and a spoke. The spoke strands the loop. */
    g.level=3;
    reset_board(&g);
    int dead=-1;
    for (int i=1;i<NODES;i++) {
        int e=link_bit(m->active,i);
        if ((m->left&e) && !connected(m->left^e,i)) dead=i;
    }
    assert(dead>0);
    pad(&g,dead);
    assert(m->rewind && m->hint==0);
    tap(&g,180,316);
    assert(!m->rewind && !m->length && m->left==m->all);

    for (unsigned seed=1;seed<=64;seed++) {
        g=(game_t){.rng=seed};
        game_magnet.start(&g);
        for (int level=1;level<=STAGES;level++) {
            assert(g.level==level && !g.finish);
            assert(m->count==(int)strlen(patterns[level-1])-1);
            unsigned before=g.score;
            for (int step=1;step<=m->count;step++) {
                tap(&g,180,316);
                assert(!m->rewind && m->hint>=0 && m->hint<NODES);
                pad(&g,m->hint);
                assert(m->length==step);
            }
            assert(!m->left && g.score>before && m->complete>0);
            for (int i=0;i<23;i++) tick(&g,50);
        }
        assert(g.finish==2);
    }
}

int main(void)
{
    sandbox();
    trace();
    puts("Magnet: spring, snap hysteresis, drag, undo, stranded loop and 768 solved constellations.");
}
