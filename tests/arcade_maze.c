#include <assert.h>
#include <stdio.h>
#define g_chime unused_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int ticks,wins;
void g_chime(int n)
{
    assert(n==35 || n==36);
    if (n==35) ++ticks;
    else ++wins;
}
#include "../boards/emodot/fidget_maze.c"

static maze_t *state(game_t *g) { return (maze_t *)g->state.data; }
static void tick(game_t *g,int ms)
{
    g->ms+=ms;
    fidget_maze.event(g,G_TICK,0,0,ms);
    maze_t *m=state(g);
    float r=sqrtf(square(m->p));
    assert(isfinite(r) && r<=m->ring[0].radius-CONTACT+.002f);
    assert(isfinite(square(m->v)) && square(m->v)<651.f*651);
    for (int i=1;i<WALLS;++i) {
        const wall_t *w=m->ring+i;
        assert(fabsf(r-w->radius)>=CONTACT-.002f || inside_gate(w,m->p));
        assert(square(sub(m->p,w->a))>CONTACT*CONTACT-.1f);
        assert(square(sub(m->p,w->b))>CONTACT*CONTACT-.1f);
    }
    if (g->dirty) fidget_maze.draw(g);
    g->dirty=false;
}

/* Solve a full maze solely with finger events. The coordinates trace
   the actual channels, including the turn through the oblique gate. */
static void guide(game_t *g,int dx,int dy,int count)
{
    event(g,G_MOVE,MID+dx,MID+dy,0);
    for (int i=0;i<count && !state(g)->pulse;++i) tick(g,20);
}
static void solve(game_t *g)
{
    maze_t *m=state(g);
    event(g,G_DOWN,180,64,0);
    guide(g,0,-115,27);
    assert(m->p.y<-109 && m->p.y>-119);
    guide(g,115,0,42);
    guide(g,0,115,42);
    guide(g,0,85,24);
    assert(m->p.y<90 && m->p.y>80);
    guide(g,87,0,42);
    guide(g,79,-33,24);
    guide(g,54,-23,24);
    assert(square(m->p)<62*62);
    guide(g,0,-59,37);
    guide(g,-59,0,37);
    guide(g,0,0,33);
    assert(m->pulse && wins==1);
    /* A lingering finger must not claim the next run. */
    for (int i=0;i<21;++i) tick(g,50);
    assert(!m->pulse && !m->steering && m->p.y<-100);
}
int main(void)
{
    game_t g={.rng=881};
    fidget_maze.start(&g);
    fidget_maze.icon(24,21);
    maze_t *m=state(&g);
    solve(&g);
    /* A steady tilt against a solid wall lets it roll along the wall,
       never through it. Reversing that tilt produces the opposite motion. */
    m->p=(vec_t){145,0};
    m->v=(vec_t){0};
    g.tilt=true;
    g.tilt_x=-1000;
    for (int i=0;i<90;++i) tick(&g,35);
    assert(m->p.x>141 && m->p.x<143);
    int quiet=ticks;
    for (int i=0;i<40;++i) tick(&g,35);
    assert(ticks==quiet);
    g.tilt_x=1000;
    for (int i=0;i<40;++i) tick(&g,35);
    assert(m->p.x>146);
    m->p=(vec_t){0,-145};
    g.tilt_x=0;
    g.tilt_y=750;
    for (int i=0;i<30;++i) tick(&g,40);
    assert(m->p.y>-119 && m->p.y<-112 && ticks>quiet);
    event(&g,G_DOWN,66,180,0);
    for (int i=0;i<20;++i) tick(&g,30);
    assert(m->p.x<-70 && m->steering);
    event(&g,G_CANCEL,0,0,0);
    event(&g,G_MOVE,260,20,0);
    assert(!m->steering);
    for (int i=0;i<6000;++i) {
        if (i%8==0) {
            g.tilt_x=g_rand(&g,2001)-1000;
            g.tilt_y=g_rand(&g,2001)-1000;
        }
        if (i%17<9) event(&g,i%17==0 ? G_DOWN : i%17==8 ? G_UP : G_MOVE,
                          g_rand(&g,360),g_rand(&g,360),0);
        tick(&g,1+g_rand(&g,50));
    }
    assert(!g.finish && !g.lives && !g.score);
    puts("Ring Maze passed a touch-only win, reset, wall and gate geometry, simulated tilt and 6000 mixed frames.");
}
