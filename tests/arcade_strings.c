#include <assert.h>
#include <stdio.h>
#define g_chime silent_chime
#include "arcade_draw_stub.h"
#undef g_chime
static int notes[20], count;
void g_chime(int tone)
{
    assert(tone>=10 && tone<15 && count<20);
    notes[count++]=tone;
}
#include "../main/fidget_strings.c"

static void touch(game_t *g,g_event_t e,int x,int y)
{
    fidget_strings.event(g,e,x,y,0);
    fidget_strings.draw(g);
}

static bool step(game_t *g,int dt)
{
    g->dirty=false;
    g->ms+=dt;
    fidget_strings.event(g,G_TICK,0,0,dt);
    if (g->dirty) fidget_strings.draw(g);
    return g->dirty;
}

int main(void)
{
    game_t g={.freeplay=true};
    fidget_strings.start(&g);
    fidget_strings.icon(24,21);
    fidget_strings.draw(&g);
    const harp_t *harp=(const harp_t *)g.state.data;
    assert(!step(&g,40));
    // Single-sample sweeps in either direction, with a turnaround while held.
    touch(&g,G_DOWN,15,180);
    touch(&g,G_MOVE,345,180);
    assert(count==5);
    for (int i=0;i<5;++i) {
        assert(notes[i]==10+i);
        assert(displacement(&harp->wire[i],i)>0);
    }
    touch(&g,G_MOVE,15,180);
    touch(&g,G_UP,15,180);
    assert(count==10);
    for (int i=0;i<5;++i) assert(notes[5+i]==14-i && displacement(&harp->wire[i],i)<0);
    assert(step(&g,50) && step(&g,50));
    for (int i=0;i<5;++i) assert(displacement(&harp->wire[i],i)>0);
    for (int i=0;i<30;++i) step(&g,36);
    assert(!step(&g,36));
    for (int i=0;i<5;++i) assert(!displacement(&harp->wire[i],i));

    // Endpoints constrain the playable length. The outer strings end earlier.
    count=0;
    touch(&g,G_DOWN,50,55);
    touch(&g,G_MOVE,310,55);
    touch(&g,G_UP,310,55);
    assert(count==3 && notes[0]==11 && notes[1]==12 && notes[2]==13);
    for (int i=0;i<24;++i) step(&g,45);
    count=0;
    touch(&g,G_DOWN,180,180);
    for (int i=0;i<60;++i) touch(&g,G_MOVE,180+i%3,175+i%6);
    touch(&g,G_MOVE,202,185);
    assert(count==1 && notes[0]==12 && harp->wire[2].caught);
    assert(displacement(&harp->wire[2],2)==22 && !step(&g,36));
    touch(&g,G_CANCEL,0,0);
    touch(&g,G_MOVE,84,180);
    touch(&g,G_UP,84,180);
    assert(count==1 && !harp->down && !harp->wire[2].caught && !step(&g,40));
    touch(&g,G_DOWN,180,180);
    touch(&g,G_UP,180,180);
    assert(count==2 && notes[1]==12 && step(&g,40));
    touch(&g,G_DOWN,180,83);
    touch(&g,G_MOVE,202,83);
    const wire_t *held=harp->wire+2;
    assert(held->pick==-97 && profile(-97,138,held->pick,held->bend,0)==22);
    assert(!profile(-138,138,held->pick,held->bend,0) && !profile(138,138,held->pick,held->bend,0));
    touch(&g,G_UP,202,83);
    assert(!g.score && !g.finish && !g.lives);
    puts("Strings: five ordered notes both ways, chord lengths, bending, damping, cancel and idle passed.");
    return 0;
}
