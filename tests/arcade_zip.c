#include <assert.h>
#include <stdio.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int stops, clicks;
void g_chime(int tone)
{
    assert(tone==20 || tone==21);
    if (tone==21) ++stops; else ++clicks;
}
#include "../boards/emodot/fidget_zip.c"

static void touch(game_t *g,g_event_t e,int x,int y)
{
    fidget_zip.event(g,e,x,y,0);
    fidget_zip.draw(g);
}

static bool step(game_t *g)
{
    g->dirty=false;
    g->ms+=36;
    fidget_zip.event(g,G_TICK,0,0,36);
    if (g->dirty) fidget_zip.draw(g);
    return g->dirty;
}

int main(void)
{
    game_t g={.freeplay=true};
    fidget_zip.start(&g);
    fidget_zip.icon(24,21);
    fidget_zip.draw(&g);
    const zip_t *z=(const zip_t *)g.state.data;
    int initial=z->y;
    assert(!step(&g) && initial==120 && z->tooth==6);
    // Grip slightly off-centre. Keep following even if the thumb drifts
    // sideways as it goes. A press outside the track never steals a drag.
    touch(&g,G_DOWN,25,180);
    touch(&g,G_MOVE,180,50);
    touch(&g,G_UP,180,50);
    assert(z->y==initial && !z->held);
    touch(&g,G_DOWN,185,initial+12);
    assert(z->held && z->y==initial);
    touch(&g,G_MOVE,242,initial+17);
    assert(z->y==initial+5);
    for (int i=0;i<100;++i) touch(&g,G_MOVE,248,initial+16+i%3);
    assert(!clicks && !stops);
    touch(&g,G_MOVE,265,305);
    touch(&g,G_MOVE,207,330);
    assert(z->y==BOTTOM && z->tooth==LAST && stops==1 && clicks==LAST-7);
    touch(&g,G_MOVE,180,329);
    assert(stops==1);
    int last=clicks;
    touch(&g,G_MOVE,155,34);
    assert(z->y==TOP && !z->tooth && stops==2 && clicks-last==LAST-1);
    touch(&g,G_UP,155,34);
    assert(!z->held && step(&g));
    for(int i=0;i<6;++i) step(&g);
    assert(!step(&g));

    touch(&g,G_DOWN,189,202);
    assert(z->held && z->y==202);
    touch(&g,G_CANCEL,0,0);
    touch(&g,G_MOVE,180,290);
    touch(&g,G_UP,180,290);
    assert(!z->held);
    for(int i=0;i<4;++i) step(&g);
    assert(z->y==200 && !step(&g));
    assert(gap(-5)==10 && gap(52)==26 && gap(105)==42);

    // All 25 stops and all transfer thresholds in each direction.
    for(int sign=-1;sign<=1;sign+=2) {
        touch(&g,G_DOWN,180,sign<0 ? BOTTOM : TOP);
        last=clicks;
        int before=stops;
        for(int i=0;i<=240;++i) {
            int y=(sign<0 ? BOTTOM : TOP)+sign*i;
            touch(&g,G_MOVE,180,y);
            assert(z->y==y && abs(z->y-(TOP+z->tooth*PITCH))<=6);
        }
        touch(&g,G_UP,180,z->y);
        assert(stops==before+1 && clicks-last==LAST-1);
    }
    assert(!g.score && !g.finish && !g.lives);
    puts("Zipper: grip offset, jitter, all 25 stops, reverse pull, rail tap, cancel, settle and idle passed.");
    return 0;
}
