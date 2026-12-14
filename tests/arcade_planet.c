#include <assert.h>
#include <stdio.h>
#include <string.h>
#define g_chime stub_chime
#define g_text stub_text
#include "arcade_draw_stub.h"
#undef g_chime
#undef g_text

static int tones[3];
static char counter[3];
void g_chime(int tone)
{
    assert(tone>=43 && tone<=45);
    ++tones[tone-43];
}
void g_text(int x,int y,int scale,int color,const char *s)
{
    assert(x==180 && y>=308 && y+7*scale<=340 && color>0);
    assert(strlen(s)==2);
    memcpy(counter,s,3);
}
#include "../boards/emodot/fidget_planet.c"

static void advance(game_t *g,int ms,int frame)
{
    while (ms>0) {
        int dt=ms<frame ? ms : frame;
        ms-=dt;
        g->dirty=false;
        g->ms+=dt;
        event(g,G_TICK,0,0,dt);
    }
}

static void tap(game_t *g)
{
    event(g,G_DOWN,268,239,0);
    event(g,G_UP,268,239,0);
}

static void attempts(int frame)
{
    game_t g={.freeplay=true,.rng=frame};
    planet_t *p=(planet_t*)g.state.data;
    start(&g);
    assert(!p->running);
    event(&g,G_DOWN,4,4,0); // off the round face
    assert(!p->running);
    tap(&g);
    assert(p->running);
    advance(&g,JUMP_MS/2,frame);
    assert(lift(p)==HEIGHT);
    tap(&g);
    assert(lift(p)==HEIGHT); // no double jump
    advance(&g,PASS_MS-JUMP_MS/2,frame);
    assert(!p->running && p->stumble && !g.score && !g.finish);
    draw(&g);
    advance(&g,400,frame);
    assert(!p->stumble);
    tap(&g);
    for (int j=0;j<101;++j) {
        advance(&g,p->to_peak-JUMP_MS/2,frame);
        tap(&g);
        advance(&g,JUMP_MS/2,frame);
        assert(lift(p)==HEIGHT && p->to_peak==0);
        draw(&g);
        advance(&g,CONTACT_MS+8,frame);
        assert(g.score==(unsigned)(j+1)%100 && p->running && !g.finish);
        if (j==0) {
            draw(&g);
            assert(!strcmp(counter,"01"));
        }
    }
    // The last count is visible through the stumble. A fresh tap restarts.
    advance(&g,2*PASS_MS,frame);
    assert(!p->running && g.score==1 && !g.finish);
    draw(&g);
    assert(!strcmp(counter,"01"));
    tap(&g);
    draw(&g);
    assert(p->running && !strcmp(counter,"00"));
}

int main(void)
{
    const int fps[]={7,16,25,33,40,50};
    for (unsigned i=0;i<sizeof(fps)/sizeof(fps[0]);++i) attempts(fps[i]);
    assert(tones[0]==6*104 && tones[1]==6*101 && tones[2]==12);
    game_t g={.ms=UINT32_MAX-1000};
    start(&g);
    event(&g,G_DOWN,120,120,0);
    event(&g,G_CANCEL,0,0,0);
    advance(&g,1220,33);
    tap(&g);
    advance(&g,440,33);
    assert(g.score==1 && !g.finish && !g.lives);
    draw(&g);
    icon(24,21);
    puts("Dino Orbit passed 606 jumps, six frame cadences, retry, counter wrap and cancellation.");
}
