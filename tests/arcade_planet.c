#include <assert.h>
#include <stdio.h>
#include <string.h>
#define g_cat stub_cat
#define g_chime stub_chime
#define g_text stub_text
#include "arcade_draw_stub.h"
#undef g_cat
#undef g_chime
#undef g_text

// g_cat is the renderer that resolves the owner's saved look on both boards.
static int cats,cat_x,cat_y,cat_scale;
static cat_pose_t pose;
void g_cat(int x,int y,int scale,cat_pose_t p,bool mirror)
{
    (void)mirror;
    assert(p<CAT_POSES && scale>0);
    ++cats;
    cat_x=x;
    cat_y=y;
    cat_scale=scale;
    pose=p;
}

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
#include "../main/cat_art.c"
#include "../main/fidget_planet.c"

static void runner(const game_t *g)
{
    cats=0;
    fidget_planet.draw(g);
    assert(cats==1 && cat_x>=CX-RADIUS && cat_x<=CX+RADIUS);
    assert(cat_y>=CAT_ART_H*cat_scale/2 && cat_y<GROUND);
}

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
    runner(&g);
    assert(pose!=CAT_LEAP && pose!=CAT_FLAT);
    int idle_y=cat_y;
    event(&g,G_DOWN,-1,4,0);
    assert(!p->running);
    event(&g,G_DOWN,4,4,0);
#ifdef CONFIG_DAYLIGHT_EMODOT
    assert(!p->running); // off the round face
    tap(&g);
#else
    assert(p->running); // usable corner of the CoreS3 playfield
    event(&g,G_UP,4,4,0);
#endif
    assert(p->running);
    advance(&g,JUMP_MS/2,frame);
    assert(lift(p)==HEIGHT);
    runner(&g);
    assert(pose==CAT_LEAP && cat_y<idle_y);
    tap(&g);
    assert(lift(p)==HEIGHT); // no double jump
    advance(&g,PASS_MS-JUMP_MS/2,frame);
    assert(!p->running && p->stumble && !g.score && !g.finish);
    runner(&g);
    assert(pose==CAT_FLAT);
    advance(&g,400,frame);
    assert(!p->stumble);
    tap(&g);
    for (int j=0;j<101;++j) {
        advance(&g,p->to_peak-JUMP_MS/2,frame);
        tap(&g);
        advance(&g,JUMP_MS/2,frame);
        assert(lift(p)==HEIGHT && p->to_peak==0);
        runner(&g);
        assert(pose==CAT_LEAP);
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

// Deliver taps on whole display frames without shortening the last tick
// to line up with the obstacle. Even the slowest cadence must be playable.
static void timed_taps(unsigned frame)
{
    game_t g={.freeplay=true,.rng=frame};
    start(&g);
    tap(&g);
    unsigned next=PASS_MS-JUMP_MS/2;
    while (g.ms<10*PASS_MS+CONTACT_MS+frame) {
        if (g.ms+frame/2>=next) {
            tap(&g);
            next+=PASS_MS;
        }
        advance(&g,frame,frame);
        assert(((planet_t*)g.state.data)->running);
    }
    assert(g.score==10 && !g.finish);
}

int main(void)
{
    const int frames[]={7,16,25,33,40,50};
    for (unsigned i=0;i<sizeof(frames)/sizeof(frames[0]);++i) attempts(frames[i]);
    assert(tones[0]==6*104 && tones[1]==6*101 && tones[2]==12);
    for (unsigned i=0;i<sizeof(frames)/sizeof(frames[0]);++i) timed_taps(frames[i]);
    game_t g={.ms=UINT32_MAX-1000};
    start(&g);
    event(&g,G_DOWN,120,120,0);
    event(&g,G_CANCEL,0,0,0);
    advance(&g,1220,33);
    tap(&g);
    advance(&g,440,33);
    assert(g.score==1 && !g.finish && !g.lives);
    draw(&g);
    cats=0;
    fidget_planet.icon(24,21);
    assert(cats==1 && cat_x>=CAT_ART_W*cat_scale/2 && cat_x+CAT_ART_W*cat_scale/2<=48);
    assert(cat_y>=CAT_ART_H*cat_scale/2 && cat_y+CAT_ART_H*cat_scale/2<=42);
    puts("Orbit passed saved cat poses and icon, timed jumps, retry, counter wrap and cancellation.");
}
