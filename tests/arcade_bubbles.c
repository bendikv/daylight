// Run both a raster check and complete touch-driven rounds, including
// touches crossing over multiple bubbles between samples.
#include <assert.h>
#include <stdio.h>
#include "../boards/emodot/arcade_game.h"

static int face[360][360], sounds;
void g_chime(int tone) { assert(tone>=0 && tone<=7); ++sounds; }
void g_rect(int x,int y,int w,int h,int color)
{
    assert(w>=0 && h>=0 && (unsigned)color<=0xffffffu);
    for (int row=y;row<y+h;++row) if ((unsigned)row<360)
        for (int col=x;col<x+w;++col) if ((unsigned)col<360) face[row][col]=color;
}
void g_line(int x,int y,int x2,int y2,int thickness,int color)
{
    int n=0;
    do {
        int half=thickness/2;
        g_rect(x+(x2-x)*n/16-half,y+(y2-y)*n/16-half,thickness,thickness,color);
    } while (++n<=16);
}
void g_disc(int x,int y,int r,int c)
{
    for (int i=-r;i<=r;++i)
        for (int j=-r;j<=r;++j)
            if (i*i+j*j<=r*r) g_rect(x+i,y+j,1,1,c);
}
#include "../boards/emodot/arcade_bubbles.c"

static void advance(game_t *g,int amount)
{
    while (amount>0) {
        int dt=amount>40 ? 40 : amount;
        g->ms+=dt;
        g->dirty=false;
        event(g,G_TICK,0,0,dt);
        amount-=dt;
    }
}

static void play(void)
{
    game_t g={.freeplay=true,.rng=1};
    bubbles_t *b=(bubbles_t*)g.state.data;
    start(&g);
    draw(&g);
    int blue=face[116][189];
    assert(blue==0x274ff4 && face[116-R][189]==0xbbeeff);
    event(&g,G_DOWN,55,98,0);
    event(&g,G_MOVE,323,134,0);
    event(&g,G_UP,323,134,0);
    assert(sounds==3 && b->age[2] && b->age[3] && b->age[4]);
    advance(&g,180);
    draw(&g);
    assert(face[116][189]!=blue && face[116][189+33]==0x314996);
    advance(&g,600);
    draw(&g);
    assert(face[116][189]==0x000107 && face[116+47][189]==0x334980);
    assert(!g.dirty);
    advance(&g,1110);
    draw(&g);
    assert(face[116][189]==blue && face[116-R][189]==0x344575);
    advance(&g,180);
    assert(!b->age[3]);
    event(&g,G_DOWN,185,20,0);
    event(&g,G_CANCEL,0,0,0);
    event(&g,G_MOVE,189,116,0);
    event(&g,G_UP,189,116,0);
    assert(sounds==3);

    // Every clipped cell retains a touchable cap on the glass.
    static const point_t points[]={
        {130,32},{250,32},{55,98},{189,116},{323,134},{16,205},
        {105,223},{239,241},{335,259},{55,300},{156,332},{264,314}
    };
    for (int i=0;i<(int)CELLS;++i) {
        event(&g,G_DOWN,points[i].x,points[i].y,0);
        event(&g,G_UP,points[i].x,points[i].y,0);
        assert(b->age[i]);
    }
    advance(&g,60000);
    assert(!g.finish && !g.lives && !g.score && sounds==3+CELLS);
}

static void challenge(int seed)
{
    game_t g={.rng=seed};
    bubbles_t *b=(bubbles_t*)g.state.data;
    start(&g);
    unsigned prev=0;
    for (int i=0;i<STAGES*WAVES;++i) {
        assert(b->stars && b->stars!=prev && g.level==1+i/WAVES);
        prev=b->stars;
        assert(__builtin_popcount(prev)==1+(g.level-1)/4);
        if (seed==1) draw(&g);
        int score=g.score;
        advance(&g,400);
        point_t last={0,0};
        while (b->stars) {
            int n=__builtin_ctz(b->stars);
            last=centers[n];
            event(&g,b->down ? G_MOVE : G_DOWN,last.x,last.y,0);
            assert(!(b->stars&(1u<<n)));
        }
        event(&g,G_UP,last.x,last.y,0);
        assert((int)g.score>score && b->gap==GAP);
        advance(&g,GAP);
    }
    assert(g.lives==3 && g.finish==2);
}

int main(void)
{
    play();
    for (int i=1;i<=128;++i) challenge(i);
    game_t g={.rng=47};
    start(&g);
    advance(&g,20000);
    assert(g.finish==1 && !g.lives && !g.score);
    puts("Bubble Pop raster, all 12 rim hits, sweep, idle, timeout and 4,608 challenge waves passed.");
}
