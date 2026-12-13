// Drive the production games through the same DOWN / UP / TICK events as
// the device. No state is written to bypass a puzzle or score a round.
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_logic.c"
#include <assert.h>
#include <stdio.h>

static void tap(const game_def_t *def,game_t *g,int x,int y)
{
    def->event(g,G_DOWN,x,y,0);
    def->event(g,G_UP,x,y,0);
    def->draw(g);
}

static void advance(const game_def_t *def,game_t *g,int level)
{
    assert(g->level==level && g->score>0);
    for (int i=0;i<15;++i) {
        g->ms+=50;
        def->event(g,G_TICK,0,0,50);
    }
    if (level<ROUNDS) assert(g->level==level+1 && !g->finish);
    else assert(g->finish==2);
}

static void circuits(unsigned seed)
{
    game_t g={.rng=seed};
    const game_def_t *def=&game_circuit;
    def->start(&g);
    circuit_t *s=(circuit_t*)g.state.data;
    for (int level=1;level<=ROUNDS;++level) {
        int cells=s->w*s->h;
        assert(s->lit!=BIT(cells)-1);
        for (int p=0;p<cells && !s->t.delay;++p) {
            int x=s->left+(p%s->w)*s->pitch+s->pitch/2;
            int y=s->top+(p/s->w)*s->pitch+s->pitch/2;
            if (p==0) {
                int old=s->wires[p];
                tap(def,&g,x,y);
                assert(s->wires[p]==spin(old));
                tap(def,&g,MID,104);
                assert(s->wires[p]==old && !s->turns);
            }
            for (int n=0;n<3 && s->wires[p]!=s->goal[p] && !s->t.delay;++n)
                tap(def,&g,x,y);
        }
        assert(s->lit==BIT(cells)-1 && s->t.delay);
        advance(def,&g,level);
    }
}

static void parcels(unsigned seed)
{
    // Original solutions at minimum push count. Match the mirror in play.
    static const char *const moves[]={
        "RR", "RDRRURD", "LLLLDRRRURD", "RUUDLLLLUURLDDRRUU", "RURDRUDDDRUULUR",
        "UUUDDLLLULURRURDD", "RRUUULDRDDLLURLLURRRURDD", "RRURDLDDRRULDLLUDRRUULLRRDLDLUUDLU",
        "LLDRRDRDLLLULDRRRULDLU", "LDDRDURRURRDDLURULDLURULRDDDDLUUU"
    };
    game_t g={.rng=seed};
    const game_def_t *def=&game_parcel;
    def->start(&g);
    parcel_t *s=(parcel_t*)g.state.data;
    tap(def,&g,22,22); // walk around the box
    assert(!s->current.cat);
    tap(def,&g,MID,104);
    assert(s->current.cat==13);
    tap(def,&g,102,102);
    assert(s->current.push==1 && s->current.cat==14);
    tap(def,&g,MID,163);
    assert(s->current.push==0 && s->current.cat==13);
    for (int level=1;level<=ROUNDS;++level) {
        for (const char *p=moves[level-1];*p;++p) {
            int x=(*p=='R')-(*p=='L'), y=(*p=='D')-(*p=='U');
            if (s->flip&1) x=-x;
            if (s->flip&2) y=-y;
            int start=s->current.cat;
            def->event(&g,G_DOWN,102,102,0);
            def->event(&g,G_MOVE,102+x*24,102+y*24,0);
            def->event(&g,G_UP,102+x*46,102+y*46,0);
            def->draw(&g);
            assert(s->current.cat==start+x+y*6);
        }
        assert(s->current.boxes==s->marks && s->current.push==depots[level-1].par);
        advance(def,&g,level);
    }
}

static void touch_boundaries(void)
{
    game_t g={.rng=2891};
    game_circuit.start(&g);
    circuit_t *c=(circuit_t*)g.state.data;
    for (int k=0;k<20 && !c->t.delay;++k) tap(&game_circuit,&g,MID,166);
    assert(c->t.delay && c->hints>0 && !c->turns);
    game_circuit.event(&g,G_DOWN,42,42,0);
    advance(&game_circuit,&g,1);
    game_circuit.event(&g,G_UP,42,42,0);
    assert(!c->turns);

    g=(game_t){.rng=510};
    game_parcel.start(&g);
    parcel_t *p=(parcel_t*)g.state.data;
    game_parcel.event(&g,G_DOWN,80,98,0);
    game_parcel.event(&g,G_MOVE,132,98,0);
    game_parcel.draw(&g);
    game_parcel.event(&g,G_CANCEL,0,0,0);
    game_parcel.event(&g,G_UP,132,98,0);
    assert(!p->current.push && p->current.cat==13);
    tap(&game_parcel,&g,22,22);
    game_parcel.event(&g,G_DOWN,80,98,0);
    game_parcel.event(&g,G_UP,12,98,0);
    assert(!p->current.cat && p->used==1); // Can't walk through edge.
}

int main(void)
{
    touch_boundaries();
    for (unsigned seed=1;seed<=128;++seed) {
        circuits(seed);
        parcels(seed);
    }
    puts("2,560 puzzle stages cleared by taps and swipes, including undo and reset.");
}
