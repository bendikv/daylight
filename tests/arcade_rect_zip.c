#include <assert.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int clicks,stops;
void g_chime(int tone)
{
    assert(tone==20 || tone==21);
    if (tone==20) ++clicks; else ++stops;
}
#include "../main/fidget_zip.c"

int main(void)
{
    game_t g={0};
    start(&g);
    zip_t *z=(zip_t *)g.state.data;
    assert(z->y==72 && CX==160 && TOP==24 && BOTTOM==216);
    draw(&g);
    // Offset grip inside the pull. A drift over the side controls never
    // takes the zipper off its rail or releases it.
    event(&g,G_DOWN,149,91,0);
    for(int i=0;i<12;++i) event(&g,G_MOVE,156,91+i%4,0);
    assert(!clicks && !stops);
    event(&g,G_MOVE,297,238,0);
    assert(z->held && z->tooth==24 && z->y==216 && clicks==17 && stops==1);
    draw(&g);
    event(&g,G_UP,297,238,0);
    for(int direction=-1;direction<=1;direction+=2) {
        int old=clicks, at=z->y;
        event(&g,G_DOWN,160,at,0);
        for(int i=0;i<=192;++i) {
            int y=at+direction*i;
            event(&g,G_MOVE,160,y,0);
            assert(z->y==y && abs(y-(24+8*z->tooth))<=5);
            draw(&g);
        }
        event(&g,G_UP,160,z->y,0);
        assert(clicks-old==23);
    }
    assert(stops==3 && !z->held);
    event(&g,G_DOWN,160,114,0);
    assert(z->y==114);
    event(&g,G_CANCEL,0,0,0);
    for(int i=0;i<8;++i) {
        g.dirty=false;
        event(&g,G_TICK,0,0,30);
    }
    assert(!g.dirty && !z->held && z->y==112);
}
