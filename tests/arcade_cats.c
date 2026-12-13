/* End-to-end game logic tests. State is observed to steer a virtual player,
   never modified to skip a round or manufacture a win. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
#include "../boards/emodot/arcade_cats.c"

static game_t start(const game_def_t *def, unsigned seed)
{
    game_t game = {.rng=seed};
    def->start(&game);
    def->icon(24,21);
    def->draw(&game);
    assert(game.level==1 && game.score==0 && game.lives==3);
    return game;
}

static void tick(const game_def_t *def, game_t *g, int dt)
{
    assert(dt<=50 && !g->finish);
    unsigned before=g->score;
    g->ms+=dt;
    def->event(g,G_TICK,0,0,dt);
    def->draw(g);
    assert(g->score>=before && g->lives>=0 && g->lives<=4);
}

static void tap(const game_def_t *def, game_t *g, int x, int y)
{
    def->event(g,G_DOWN,x,y,0);
    def->event(g,G_UP,x,y,0);
}

static void test_sky(unsigned seed, int dt)
{
    game_t g=start(&game_glide,seed);
    const sky_t *s=(const sky_t *)g.state.data;
    for (int i=0; i<90; ++i) tick(&game_glide,&g,50);
    assert(!s->started && !g.score && g.lives==3);
    tap(&game_glide,&g,100,85);
    for (int i=0; i<40000/dt && !g.finish; ++i) {
        const island_t *target=NULL;
        for (int j=0; j<3; ++j) {
            const island_t *a=&s->gate[j];
            if (!a->passed && a->gap && (!target || a->x<target->x)) target=a;
        }
        assert(target);
        sky_event(&g,G_MOVE,28,target->y,0);
        tick(&game_glide,&g,dt);
    }
    assert(g.finish==2 && g.lives==3 && g.level==5 && s->crossed==25 && g.score==1625);
    g=start(&game_glide,seed);
    tap(&game_glide,&g,40,0);
    while (!g.finish && g.ms<20000) tick(&game_glide,&g,dt);
    assert(g.finish==1 && g.lives==0);
}

static void test_yarn(unsigned seed, int dt)
{
    game_t g=start(&game_paws,seed);
    const yarn_t *b=(const yarn_t *)g.state.data;
    unsigned catches=0, served=0;
    for (int i=0; i<90; ++i) tick(&game_paws,&g,50);
    assert(g.lives==3 && b->serve && !g.score);
    int offset=7;
    for (int n=0; n<300000/dt && !g.finish; ++n) {
        if (b->serve) {
            tap(&game_paws,&g,160,132);
            served++;
        }
        if (b->dy<0 && b->y<100000) {
            for (int j=0; j<2; ++j)
                if (b->leaves_y[j]) yarn_event(&g,G_MOVE,b->leaves_x[j],121,0);
        } else if (b->dy>0) {
            if (b->y<120000) offset=(int)(((unsigned)n*37+seed)%63)-31;
            yarn_event(&g,G_MOVE,bound(b->x/1000+offset,0,319),120,0);
        }
        if (b->wide>0) ++catches;
        tick(&game_paws,&g,dt);
        assert(b->flowers>=0 && b->flowers<=FLOWERS);
    }
    printf("Yarn seed %u dt %dms, time %us, leaves %u frames, %u serves, stage %d, remaining %d, score %u\n",
           seed,dt,g.ms/1000,catches,served,g.level,b->flowers,g.score);
    assert(g.finish==2 && g.level==5 && g.score>=1000 && served==5 && catches>0);
    g=start(&game_paws,seed);
    while (!g.finish && g.ms<30000) {
        if (b->serve) tap(&game_paws,&g,160,132);
        if (b->dy>0) yarn_event(&g,G_MOVE,b->x<160000 ? 295 : 22,120,0);
        tick(&game_paws,&g,dt);
    }
    assert(g.finish==1 && !g.lives);
}

int main(void)
{
    for (int n=0; n<8; ++n) {
        int dt=15+n*5;
        test_sky(n+1,dt);
        test_yarn(n+1,dt);
    }
    puts("Cat arcade wins, losses, progression, timing, serves, powerups and replay passed.");
    return 0;
}
