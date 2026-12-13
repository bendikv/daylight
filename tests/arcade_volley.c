/* Exercise both players independently. The test wire only delivers snapshots
   and never reaches into either simulation to place a ball or award a point. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_bounce.c"

static const bounce_t *state(const game_t *g) { return (const bounce_t *)g->state.data; }
static game_t player(bool left)
{
    game_t g={.rng=left?513:52,.left=left,.versus=true};
    game_bounce.start(&g);
    assert(!g.score && !g.lives && !g.finish && state(&g)->volley.phase==(left ? SERVE : AWAY));
    game_bounce.draw(&g);
    return g;
}

static void wire(const game_t *from,game_t *to)
{
    memcpy(to->peer,from->out,sizeof(to->peer));
    to->peer_score=from->score;
    to->peer_finish=from->finish;
    to->peer_ms=from->ms;
}

static void tick(game_t *g,unsigned dt)
{
    if (g->finish) return;
    g->ms+=dt;
    game_bounce.event(g,G_TICK,0,0,dt);
    if (g->dirty) game_bounce.draw(g);
    g->dirty=false;
    const bounce_t *b=state(g);
    assert(fabsf(b->p.y)<=Y_LIMIT && fabsf(b->p.x)<=230);
}

static void flick(game_t *g,int dy)
{
    const bounce_t *b=state(g);
    int x=px(b->p.x),y=px(b->p.y);
    int delta=g->left ? 111 : -111;
    assert(b->volley.phase==SERVE || b->volley.phase==INBOUND);
    game_bounce.event(g,G_DOWN,x,y,0);
    assert(b->held);
    tick(g,41);
    game_bounce.event(g,G_MOVE,x+delta/2,y+dy/2,0);
    tick(g,33);
    game_bounce.event(g,G_UP,x+delta,y+dy,0);
    assert(!b->held && b->volley.phase==OUTBOUND);
}

static void hand_over(game_t *from,game_t *to,int dt)
{
    unsigned old=state(from)->volley.serial;
    for (int j=0;j<150 && state(from)->volley.phase!=AWAY;j++) {
        tick(from,dt);
        tick(to,dt);
        assert(state(to)->volley.phase==AWAY);
    }
    assert(from->out[0]==old+1 && from->out[1]==PASS && !from->finish);
    /* Several missed snapshots keep both sides waiting. */
    for (int j=0;j<8;j++) { tick(from,dt);tick(to,dt); }
    assert(from->out[0]==old+1);
    wire(from,to);
    tick(to,dt);
    const bounce_t *b=state(to);
    assert(b->volley.phase==INBOUND && b->volley.serial==old+1);
    assert(fabsf(state(from)->p.y-b->p.y)<=0.501f);
    assert(state(from)->velocity.x*b->velocity.x>0);
    /* A duplicate pass must not teleport the ball back to the rim. */
    float before=b->p.x;
    wire(from,to);
    tick(to,dt);
    assert(b->p.x!=before);
}

static void play(bool win_left,int dt)
{
    game_t a=player(true),b=player(false);
    game_t *from=&a,*to=&b;
    for(int i=0;i<24+(win_left ? 1 : 0);i++){
        if(i) {
            for(int j=0;j<650/dt;j++) tick(from,dt);
            assert(state(from)->volley.phase==INBOUND);
        }
        flick(from,35*(i%5-2));
        hand_over(from,to,dt);
        game_t *tmp=from;from=to;to=tmp;
    }
    assert(from->left!=win_left && to->left==win_left && !from->score && !to->score);
    for (unsigned point=1;point<=5;point++) {
        if (point>1) {
            flick(to,0);
            hand_over(to,from,dt);
        }
        for (int j=0;j<3000/dt && state(from)->volley.phase!=AWAY;j++) tick(from,dt);
        assert(from->out[1]==MISS && !from->score && !to->finish);
        for (int j=0;j<3;j++) { wire(from,to);tick(to,dt); }
        assert(to->score==point);
        wire(to,from);
        assert(from->peer_score==point);
        if (point<5) assert(!from->finish && !to->finish && state(to)->volley.phase==SERVE);
    }
    assert(to->finish==2 && from->finish==1);
}

static void gestures(void)
{
    game_t a=player(true),b=player(false);
    /* Can't steal the opponent's ball or count a cancelled touch. */
    game_bounce.event(&b,G_DOWN,180,180,0);
    game_bounce.event(&b,G_UP,40,180,0);
    assert(!state(&b)->held && state(&b)->volley.phase==AWAY);
    game_bounce.event(&a,G_DOWN,180,180,0);
    game_bounce.event(&a,G_MOVE,270,150,0);
    game_bounce.event(&a,G_CANCEL,0,0,0);
    game_bounce.event(&a,G_UP,285,150,0);
    assert(!state(&a)->held && square(state(&a)->p)==0 && !a.out[0]);
    /* A stroke with sparse samples can still bat the orb across. */
    game_bounce.event(&a,G_DOWN,63,180,0);
    game_bounce.event(&a,G_UP,286,180,0);
    hand_over(&a,&b,36);
    for(int i=0;i<20;i++) tick(&b,35);
    game_bounce.event(&b,G_DOWN,px(state(&b)->p.x),180,0);
    assert(state(&b)->held);
    for(int i=0;i<40;i++) tick(&b,50);
    assert(!state(&b)->held && b.out[1]==MISS);
    wire(&b,&a);
    tick(&a,40);
    assert(a.score==1);
    for(int i=0;i<150;i++) tick(&a,50);
    assert(a.out[1]==MISS);
    wire(&a,&b);
    tick(&b,40);
    assert(b.score==1);
}

int main(void)
{
    gestures();
    for(int dt=15;dt<=50;dt+=5) {
        play(true,dt);
        play(false,dt);
    }
    puts("Bounce Versus: both winners, volleys, drops, duplicate snapshots, holds, misses and cancellations passed.");
}
