#include <assert.h>
#include <stdio.h>
#define g_chime unused_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int cracks,bursts;
void g_chime(int n)
{
    if (n==59) return;
    assert(n==56 || n==57);
    if (n==57) ++bursts; else ++cracks;
}
#include "../main/fidget_glass.c"

static game_t g={.rng=0xcafe321u};
static glass_t *state(void) { return (glass_t *)g.state.data; }

static void tick(int ms)
{
    g.dirty=false;
    g.ms+=ms;
    fidget_glass.event(&g,G_TICK,0,0,ms);
    if (g.dirty) fidget_glass.draw(&g);
}

static void tap(int x,int y)
{
    fidget_glass.event(&g,G_DOWN,x,y,0);
    fidget_glass.event(&g,G_UP,x,y,0);
}

static void check_pane(void)
{
    glass_t *s=state();
    int revealed=0,area=0;
    for (int i=0;i<CELLS;++i) {
        const shard_t *p=s->shards+i;
        if (p->reveal) ++revealed;
        assert(p->count>=3 && p->count<=CELLS+SIDES);
        const pt_t *v=s->corners+p->first;
        int piece=0;
        for (int j=0;j<p->count;j++) {
            pt_t a=v[j],b=v[(j+1)%p->count];
            assert(length2(a.x-MID,a.y-MID)<=(R+1)*(R+1));
            piece+=a.x*b.y-a.y*b.x;
        }
        assert(piece>0);
        area+=piece;
    }
    // Twice the area of a 36-sided polygon at R=150, rounded to pixels.
    assert(area>139000 && area<142000);
    assert(revealed==s->hits*CELLS/HITS);
}

int main(void)
{
    glass_t *s=state();
    fidget_glass.start(&g);
    fidget_glass.icon(24,21);
    fidget_glass.draw(&g);
    tap(0,0);
    tick(20);
    assert(!g.dirty && !cracks && !bursts);
    fidget_glass.event(&g,G_DOWN,MID,MID,0);
    fidget_glass.event(&g,G_MOVE,MID+13,MID,0);
    fidget_glass.event(&g,G_CANCEL,0,0,0);
    fidget_glass.event(&g,G_MOVE,320,MID,0);
    fidget_glass.event(&g,G_UP,320,MID,0);
    assert(s->hits==1 && cracks==1 && !s->down && s->shards[0].reveal);
    check_pane();
    pt_t original=s->shards[0].center;
    for (int j=0;j<8;j++) tick(35);
    assert(!g.dirty && s->hits==1);

    for (int i=1;i<HITS;++i) {
        tap(MID,MID);
        check_pane();
        tick(20);
        assert(s->hits==i+1 && g.dirty);
    }
    assert(cracks==5 && bursts==1);
    fidget_glass.event(&g,G_DOWN,MID,MID,0);
    for (int i=0;i<25;i++) tick(30);
    fidget_glass.event(&g,G_MOVE,70,MID,0);
    fidget_glass.event(&g,G_UP,70,MID,0);
    assert(!s->hits && !s->down && !g.dirty);
    // A single sweep from edge to edge still visits all six stops.
    fidget_glass.event(&g,G_DOWN,32,MID,0);
    fidget_glass.event(&g,G_MOVE,326,MID,0);
    assert(s->hits==HITS && bursts==2 && cracks==10);
    assert(original.x!=s->shards[0].center.x || original.y!=s->shards[0].center.y);
    for (int i=0;i<15;i++) tick(50);
    assert(!s->hits);
    for (int i=0;i<1024;i++) {
        for (int j=0;j<HITS;j++) tap(MID+g_rand(&g,211)-105,MID+g_rand(&g,211)-105);
        check_pane();
        assert(s->hits==HITS);
        for (int j=0;j<18;j++) tick(43);
        assert(!s->hits);
    }
    // Drawing lives only while Glass is open. Undo restores both strokes
    // and accidental clears. Crossing the palette cannot change the tool.
    fidget_glass.event(&g,G_DOWN,180,38,0);
    fidget_glass.event(&g,G_CANCEL,0,0,0);
    assert(!s->ink);
    tap(180,38);
    assert(s->painting && s->ink && !s->hits);
    ink_t *ink=s->ink;
    tap(180,38);
    assert(ink->guide==1);
    tap(132,298);
    assert(ink->tool==INK_ROSE);
    fidget_glass.event(&g,G_DOWN,55,180,0);
    fidget_glass.event(&g,G_MOVE,310,180,0);
    fidget_glass.event(&g,G_UP,180,298,0);
    assert(ink->tool==INK_ROSE && !ink->contact);
    for (int i=24;i<140;i++) assert(ink->pixels[ink->plane][57][i]==8);
    tap(250,40); tap(250,40);
    tap(228,298); tap(172,180);
    assert(!ink->pixels[ink->plane][57][80]);
    tap(276,298);
    assert(ink->pixels[ink->plane][57][80]==8);
    tap(228,298); tap(172,180);
    assert(!ink->pixels[ink->plane][57][80]);
    tap(276,298); assert(ink->pixels[ink->plane][57][80]==8);
    tap(180,38); tick(33);
    assert(ink->guide==2);
    tap(110,43);
    assert(!s->painting && !s->hits);
    for (int i=0;i<HITS;i++) tap(MID,MID);
    for (int i=0;i<18;i++) tick(43);
    tap(180,38);
    assert(s->painting && s->ink==ink && ink->pixels[ink->plane][57][80]==8);
    for(int i=0;i<128;i++) {
        fidget_glass.event(&g,G_DOWN,180,180,0);
        fidget_glass.event(&g,G_MOVE,g_rand(&g,360),g_rand(&g,360),0);
        fidget_glass.event(&g,G_UP,g_rand(&g,360),g_rand(&g,360),0);
        tick(35);
    }
    fidget_glass_close(&g);
    assert(!s->ink && !s->painting);
    assert(!g.score && !g.finish && !g.lives);
    puts("Glass: shared pane coverage, drag, interruption, burst, refresh and idle passed.");
}
