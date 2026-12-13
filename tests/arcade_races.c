// Run two independent arcade clients. Exchange snapshots only and steer both
// with touch events. No state injection, even when solving generated puzzles.
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#define wave bubble_wave
#define glint bubble_glint
#define GAP BUBBLE_GAP
#include "../boards/emodot/arcade_bubbles.c"
#undef GAP
#undef glint
#undef wave
#include "../boards/emodot/arcade_smart.c"
#include "../boards/emodot/arcade_logic.c"
#include "../boards/emodot/arcade_cats.c"

static game_t a, b;
static const game_def_t *def;

static void link_players(void)
{
    memcpy(a.peer,b.out,sizeof(a.peer));
    memcpy(b.peer,a.out,sizeof(b.peer));
    a.peer_score=b.score;
    b.peer_score=a.score;
    a.peer_ms=b.ms;
    b.peer_ms=a.ms;
    a.peer_finish=b.finish;
    b.peer_finish=a.finish;
}

static void pair_up(const game_def_t *d, unsigned seed)
{
    def=d;
    a=b=(game_t){.versus=true,.rng=seed};
    a.left=true;
    def->start(&a);
    def->start(&b);
    link_players();
    assert(!memcmp(a.state.data,b.state.data,sizeof(a.state.data)));
    assert(!a.lives && !b.lives);
}

static void tick(game_t *g,int dt)
{
    g->ms+=dt;
    def->event(g,G_TICK,0,0,dt);
    def->draw(g);
}

static void tap(game_t *g,int x,int y)
{
    def->event(g,G_DOWN,x,y,0);
    def->event(g,G_UP,x,y,0);
    def->draw(g);
}

static void bubble_race(void)
{
    pair_up(&game_bubbles,3457);
    bubbles_t *aa=(bubbles_t*)a.state.data, *bb=(bubbles_t*)b.state.data;
    for (int n=0; n<20; ++n) {
        assert(a.level==n+1 && b.level==a.level && aa->stars && aa->stars==bb->stars);
        for (int i=0; i<(int)CELLS; ++i) if (bb->stars & BIT(i)) {
            tap(&a,centers[i].x,centers[i].y);
            tap(&a,centers[i].x,centers[i].y); // duplicate hit
        }
        link_players();
        assert(!aa->stars && b.peer[0]==bb->stars && b.peer[1]==(unsigned)n+1);
        for (int i=0; i<26; ++i) { tick(&a,50); tick(&b,20); tick(&b,30); }
        for (int i=0; i<(int)CELLS; ++i) tap(&b,centers[i].x,centers[i].y);
        assert(!b.score);
        for (int i=0; i<4; ++i) { tick(&a,50); tick(&b,50); }
    }
    assert(a.finish && b.finish && a.score==39);
}

static void fish_race(void)
{
    pair_up(&game_glide,349);
    sky_t *aa=(sky_t*)a.state.data, *bb=(sky_t*)b.state.data;
    tap(&b,100,188);
    for (int frame=0; frame<600; ++frame) {
        island_t *next=NULL;
        for (int i=0; i<3; ++i) {
            island_t *p=aa->gate+i;
            if (p->gap && !p->passed && (!next || p->x<next->x)) next=p;
        }
        if (next) def->event(&a,G_MOVE,100,next->y,0);
        if (frame%5) link_players();
        tick(&a,50);
        tick(&b,17);
        tick(&b,33);
        assert(aa->distance==bb->distance && aa->crossed==bb->crossed);
        assert(!a.finish && !b.finish);
        if (frame>20) assert(aa->ghost==188 && b.out[0]==188);
    }
    assert(aa->crossed==25 && a.score==1325 && a.score>b.score);
}

static void yarn_race(bool dodge)
{
    pair_up(&game_paws,111);
    yarn_t *aa=(yarn_t*)a.state.data, *bb=(yarn_t*)b.state.data;
    // No snapshots until the first two flowers have been cleared.
    while (a.out[0]<2) {
        assert(a.ms<10000);
        if (aa->serve) tap(&a,160,132);
        else def->event(&a,G_MOVE,aa->x/1000-9,120,0);
        tick(&a,25);
        tick(&b,25);
    }
    assert(a.out[0]==4); // the first sunburst clears four flowers
    tap(&b,160,132);
    for (int n=0; n<45; ++n) {
        link_players();
        tick(&b,25);
        if (n==2) {
            assert(bb->thorn_x==160 && bb->thorn_y>0);
            if (dodge) def->event(&b,G_MOVE,40,120,0);
        }
    }
    assert(bb->received==1 && !b.finish);
    assert(dodge ? reach(bb)==40 : reach(bb)==25);
    for (int n=0; n<500; ++n) {
        if (bb->serve) tap(&b,160,132);
        tick(&b,25);
        assert(!b.finish && bb->received<=2);
    }
    assert(bb->received==2 && !bb->shrink);
}

static void pad(game_t *g,int id)
{
    tap(g,id%2 ? 264 : 56,id/2 ? 161 : 79);
}

static void echo_race(void)
{
    pair_up(&game_echo,19876);
    echo_t *aa=(echo_t*)a.state.data, *bb=(echo_t*)b.state.data;
    for (int i=0; i<4; ++i) {
        while (bb->phase!=INPUT) {
            assert(b.ms<20000 && !b.finish);
            link_players();
            tick(&a,50);
            tick(&b,17);
            tick(&b,33);
            if (!i) {
                assert(aa->phase==bb->phase && aa->step==bb->step);
                if (aa->phase!=INPUT) assert(aa->left==bb->left);
            }
        }
        if (!i) {
            assert(aa->phase==INPUT && !memcmp(aa->tune,bb->tune,sizeof(aa->tune)));
            pad(&a,expected(aa));
            tick(&a,50);
            link_players();
            tick(&b,50);
            assert(bb->rival_level==1 && bb->rival_steps==1);
            pad(&a,expected(aa));
        }
        pad(&b,(expected(bb)+1)%4);
    }
    assert(!b.finish && !b.score && a.score==40 && a.level==2);
}

static void circuit_race(unsigned seed)
{
    pair_up(&game_circuit,seed);
    circuit_t *s=(circuit_t*)a.state.data;
    int cells=s->w*s->h;
    tap(&a,s->left+10,s->top+10);
    tap(&a,MID,166);
    assert(!memcmp(s->wires,s->initial,sizeof(s->wires)) && !s->turns);
    for (int p=0; p<cells && !a.finish; ++p) {
        int x=s->left+(p%s->w)*s->pitch+s->pitch/2;
        int y=s->top+(p/s->w)*s->pitch+s->pitch/2;
        for (int n=0; n<3 && s->wires[p]!=s->goal[p] && !a.finish; ++n) tap(&a,x,y);
    }
    assert(a.finish==2 && a.score==12 && !b.finish && a.score>b.score);
}

static void parcel_race(unsigned seed)
{
    static const char *const solutions[]={
        "RDRRURD", "LLLLDRRRURD", "RUUDLLLLUURLDDRRUU", "RURDRUDDDRUULUR", "UUUDDLLLULURRURDD"
    };
    pair_up(&game_parcel,seed);
    const char *path=solutions[a.level-2];
    // B takes an extra push, undoes it, then resets and plays the same route.
    for (int i=0; i<3; ++i) {
        game_t *g=i==1 ? &a : &b;
        parcel_t *s=(parcel_t*)g->state.data;
        for (const char *m=path; *m; ++m) {
            int x=(*m=='R')-(*m=='L'), y=(*m=='D')-(*m=='U');
            if (s->flip&1) x=-x;
            if (s->flip&2) y=-y;
            def->event(g,G_DOWN,102,102,0);
            def->event(g,G_MOVE,102+x*24,102+y*24,0);
            def->event(g,G_UP,102+x*46,102+y*46,0);
            def->draw(g);
            if (!i && g->out[0]) break;
        }
        if (!i) {
            tap(g,MID,104);
            tap(g,MID,163);
            assert(g->out[0]==1 && s->current.push==0 && !g->score);
        } else assert(g->finish==2 && g->score>0);
    }
    link_players();
    assert(a.score==b.score && a.out[0]==(unsigned)depots[a.level-1].par && a.peer[0]==a.out[0]+1);
}

static void forge_race(unsigned seed)
{
    pair_up(&game_fold,seed);
    forge_t *f=(forge_t*)a.state.data;
    for (int i=0; i<f->count+2; ++i) {
        join_t m=f->recipe[f->count-f->turn-1];
        tap(&a,tile_x(m.from),tile_y(m.from));
        tap(&a,tile_x(m.to),tile_y(m.to));
        if (i<2) {
            assert(a.score==1);
            tap(&a,260,i ? 180 : 120);
            assert(!a.score && !f->turn);
        }
    }
    assert(a.finish==2 && a.score==(unsigned)f->count && !b.finish);
}

int main(void)
{
    bubble_race();
    fish_race();
    yarn_race(false);
    yarn_race(true);
    echo_race();
    for (unsigned n=1; n<=128; ++n) {
        unsigned seed=n*0x9e3779b9u;
        circuit_race(seed);
        parcel_race(seed);
        forge_race(seed);
    }
    puts("Seven linked game modes passed, including 384 paired puzzle races.");
}
