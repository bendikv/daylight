/* Simulate real touch sequences and wall time. State is read for assertions
   and to steer toward a moving target. No writes except clock and fresh boot. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_face.c"

static game_t new_face(unsigned seed,bool freeplay)
{
    game_t g={.rng=seed,.freeplay=freeplay};
    game_face.start(&g);
    game_face.icon(24,21);
    game_face.draw(&g);
    assert(g.level==1 && g.score==0 && g.lives==(freeplay?0:3));
    return g;
}

static const face_t *read_state(const game_t *g)
{
    return (const face_t *)g->state.data;
}

static void touch(game_t *g,g_event_t action,int x,int y)
{
    assert(!g->finish);
    game_face.event(g,action,x,y,0);
    game_face.draw(g);
}

static void step(game_t *g,int ms)
{
    while (ms>0 && !g->finish) {
        int dt=ms>43?43:ms;
        ms-=dt;
        g->ms+=dt;
        game_face.event(g,G_TICK,0,0,dt);
        game_face.draw(g);
    }
}

static void test_fidget(void)
{
    game_t g=new_face(44,true);
    const face_t *s=read_state(&g);
    for (int i=0; i<2; ++i) {
        int x=home_x(i);
        touch(&g,G_DOWN,x,EYE_Y);
        step(&g,50);
        assert(s->blink && s->eye==i && !s->popped);
        touch(&g,G_UP,x,EYE_Y);
        assert(s->wink);
        step(&g,700);
        assert(!s->blink && !s->wink && !s->popped);
        /* Hold the eye without moving, then re-grab the bouncing eye. */
        touch(&g,G_DOWN,x,EYE_Y);
        step(&g,650);
        assert(s->popped && abs(s->eye_x-x)>=65);
        touch(&g,G_UP,x,EYE_Y);
        assert(s->spring>0);
        step(&g,400);
        int ax=s->eye_x, ay=s->eye_y;
        step(&g,124);
        assert(s->eye_x!=ax || s->eye_y!=ay);
        touch(&g,G_DOWN,s->eye_x,s->eye_y);
        assert(s->contact==EYE && s->eye==i && !s->spring);
        touch(&g,G_MOVE,180,292);
        assert(s->popped && s->eye_x==180 && s->eye_y==292);
        touch(&g,G_UP,180,292);
        step(&g,1600);
        assert(!s->popped && s->eye_x==x && s->eye_y==EYE_Y);
    }
    touch(&g,G_DOWN,125,151);
    touch(&g,G_MOVE,74,139);
    assert(s->popped && s->eye_x==74);
    touch(&g,G_CANCEL,0,0);
    assert(s->contact==RELEASED && !s->popped && !s->spring);
    touch(&g,G_DOWN,180,256);
    assert(s->tongue>0);
    touch(&g,G_MOVE,202,297);
    touch(&g,G_UP,202,297);
    step(&g,1400);
    assert(!s->tongue);
    touch(&g,G_DOWN,106,247);
    touch(&g,G_MOVE,60,213);
    assert(s->purr);
    touch(&g,G_UP,60,213);
    for (int n=0; n<3; ++n) {
        touch(&g,G_DOWN,EYE_RIGHT,EYE_Y);
        touch(&g,G_UP,EYE_RIGHT,EYE_Y);
        step(&g,140);
    }
    assert(s->popped && s->spring);
    step(&g,120000);
    assert(!g.finish && !g.score && !g.lives && !s->racing && !s->popped);
}

static unsigned test_sweep(unsigned seed,bool chain)
{
    game_t g=new_face(seed,false);
    const face_t *s=read_state(&g);
    step(&g,30000);
    assert(!s->racing && g.lives==3);
    int hand_x=126,hand_y=151;
    touch(&g,G_DOWN,hand_x,hand_y);
    int hits=0;
    while (hits<20) {
        if (hits && !chain) {
            touch(&g,G_UP,hand_x,hand_y);
            hand_x=hits%2 ? EYE_RIGHT:EYE_LEFT;
            hand_y=EYE_Y;
            touch(&g,G_DOWN,hand_x,hand_y);
        }
        for (int i=0; i<40 && s->caught==hits; i++) {
            assert(dist2(180,180,s->star_x,s->star_y)<162*162);
            hand_x+=limit(s->star_x-hand_x,-24,24);
            hand_y+=limit(s->star_y-hand_y,-24,24);
            touch(&g,G_MOVE,hand_x,hand_y);
            step(&g,39);
        }
        assert(s->caught==++hits);
        if (hits<20) assert(!g.finish && g.level==1+hits/4);
    }
    assert(g.finish==2 && g.lives==3 && g.level==5 && g.score>1000);
    return g.score;
}

static void test_timeout(void)
{
    game_t g=new_face(71,false);
    touch(&g,G_DOWN,EYE_LEFT,EYE_Y);
    touch(&g,G_UP,EYE_LEFT,EYE_Y);
    step(&g,budget(1));
    assert(g.lives==2 && read_state(&g)->timeout && !g.finish);
    step(&g,budget(1)*2+50);
    assert(g.finish==1 && g.lives==0 && g.score==0);
}

int main(void)
{
    test_fidget();
    test_timeout();
    for (unsigned k=1; k<=36; k++) {
        unsigned chain=test_sweep(k,true);
        unsigned separate=test_sweep(k,false);
        assert(chain>separate);
    }
    puts("Star Wink petting, poses, spring, cancel, 72 challenge wins, timeout and score chains passed.");
    return 0;
}
