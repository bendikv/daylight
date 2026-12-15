#include <assert.h>
#include <stdio.h>
#include <string.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
#include "../main/settings.h"
static int last,writes,value;
void g_chime(int tone)
{
    assert(tone==20 || tone==36 || (tone>=10 && tone<=14));
    last=tone;
}
int32_t settings_int(const char *a,const char *k,int32_t fallback)
{
    assert(!strcmp(a,"dl_arcade") && !strcmp(k,"hatch_v1") && !fallback);
    return value;
}
bool settings_set_int(const char *a,const char *k,int32_t n)
{
    assert(!strcmp(a,"dl_arcade") && !strcmp(k,"hatch_v1"));
    assert(n>value && n<=63 && (n&value)==value);
    ++writes;
    value=n;
    return true;
}
#include "../main/fidget_hatch.c"

static game_t g={.rng=37693};
static void touch(g_event_t e,int x,int y)
{
    event(&g,e,x,y,0);
    draw(&g);
}
static void tap(int x,int y)
{
    touch(G_DOWN,x,y);
    touch(G_UP,x,y);
}
static bool tick(void)
{
    g.ms+=30;
    g.dirty=false;
    event(&g,G_TICK,0,0,30);
    if (g.dirty) draw(&g);
    return g.dirty;
}
int main(void)
{
    hatch_t *h=(hatch_t *)g.state.data;
    value=-1;
    start(&g);
    icon(24,21);
    assert(!h->found && !tick());
    value=0;
    tap(CX,TOP);
    tap(CX,ROW);
    assert(h->album && !tick());
    touch(G_DOWN,CX,TOP);
    touch(G_CANCEL,0,0);
    assert(h->album);
    tap(CX,TOP);
    assert(!h->album);
    for (int i=0;i<8;i++) {
        int before=value;
        if (i&1) {
            touch(G_DOWN,CX-5*SCALE,CY);
            for(int j=0;j<5;j++) touch(G_MOVE,CX+(j%2?-5:5)*SCALE,CY);
            touch(G_UP,CX+5*SCALE,CY);
        } else {
            for (int j=1;j<=TAPS;j++) {
                tap(CX,CY);
                assert(h->taps==j && tick());
                if (j<TAPS) assert(last==20 && value==before);
            }
        }
        assert(h->taps==TAPS && last==36 && h->anim>0);
        assert(h->pet>=0 && h->pet<COUNT && (value&(1<<h->pet)));
        if (i<COUNT) assert(!(before&(1<<h->pet)));
        for (int j=0;j<31;j++) tick();
        assert(!h->anim);
        tap(CX,CY);
        assert(last>=10 && last<=14 && h->anim==PET);
        tap(CX,BAR);
        assert(!h->taps && !h->anim && !tick());
        start(&g);
        assert(h->found==(unsigned)value);
    }
    assert(writes==6 && value==63);
    for (int j=0;j<COUNT;j++) {
        tap(CX,TOP);
        tap(CX+(j%3-1)*76,ROW+j/3*DY);
        assert(!h->album && h->pet==j && h->taps==TAPS);
    }
    assert(!g.score && !g.finish && !g.lives && writes==6);
    puts("Hatch: six unique friends, persisted album, tap, rub, pet, cancel and replay passed.");
    return 0;
}
