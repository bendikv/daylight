#include <assert.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int notes[16],count;
void g_chime(int tone)
{
    assert(count<16 && tone>=10 && tone<15);
    notes[count++]=tone;
}
#include "../main/fidget_strings.c"

int main(void)
{
    game_t g={0};
    start(&g);
    harp_t *harp=(harp_t *)g.state.data;
    draw(&g);
    // A full stroke can start and turn around without touching a side button.
    event(&g,G_DOWN,41,113,0);
    event(&g,G_MOVE,278,113,0);
    draw(&g);
    event(&g,G_MOVE,41,113,0);
    event(&g,G_UP,41,113,0);
    assert(count==10);
    for (int i=0;i<5;++i) {
        assert(notes[i]==10+i && notes[5+i]==14-i);
        assert(chord(i)==72+44*i && CY-half[i]==14 && CY+half[i]==212);
        assert(chord(i)+displacement(&harp->wire[i],i)>40);
        // Every note label also plays its string exactly once.
        event(&g,G_DOWN,chord(i),234,0);
        event(&g,G_MOVE,chord(i)+3,238,0);
        event(&g,G_UP,chord(i)+3,238,0);
        assert(count==11+i && notes[count-1]==10+i);
    }
    event(&g,G_DOWN,160,113,0);
    event(&g,G_MOVE,182,113,0);
    assert(harp->wire[2].caught && displacement(&harp->wire[2],2)==22);
    event(&g,G_CANCEL,0,0,0);
    assert(!harp->down && !harp->wire[2].caught);
    for (int n=0;n<35;++n) {
        g.dirty=false;
        event(&g,G_TICK,0,0,30);
        draw(&g);
    }
    assert(!g.dirty && count==16);
}
