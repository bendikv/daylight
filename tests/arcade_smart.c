/* Run the actual games through their touch and clock interface. */
#include <assert.h>
#include <stdio.h>
#include "arcade_draw_stub.h"
static int tones[256], tone_count;
static void capture_chime(int tone)
{
    assert(tone_count < 256 && tone >= 0 && tone <= 7);
    tones[tone_count++] = tone;
}
#define g_chime capture_chime
#include "../boards/emodot/arcade_smart.c"
#undef g_chime

static void tick(game_t *g, const game_def_t *d, int dt)
{
    g->ms += dt;
    d->event(g, G_TICK, 0, 0, dt);
    if (g->dirty) { d->draw(g); g->dirty = false; }
}

static void tap(game_t *g, const game_def_t *d, int x, int y)
{
    d->event(g, G_DOWN, x, y, 0);
    d->draw(g);
    d->event(g, G_UP, x, y, 0);
    d->draw(g);
}

static void tap_pad(game_t *g, int id)
{
    tap(g, &game_echo, id % 2 ? 264 : 56, id / 2 ? 161 : 79);
}

static int watch(game_t *g, uint8_t *seen)
{
    const echo_t *e = (const echo_t *)g->state.data;
    int n = 0, prev = -1;
    for (int guard = 0; !g->finish && e->phase != INPUT; ++guard) {
        assert(guard < 600);
        if (e->phase == SHOW && prev != SHOW) {
            assert(n < 9);
            seen[n++] = e->tune[e->step];
        }
        prev = e->phase;
        tick(g, &game_echo, 17 + guard%34);
    }
    return n;
}

static void echo_test(void)
{
    game_t g = {.rng = 21};
    game_echo.start(&g);
    echo_t *e = (echo_t *)g.state.data;
    uint8_t seen[9], again[9];
    tap_pad(&g, 0);
    assert(watch(&g, seen) == 2 && e->step == 0);
    echo_event(&g, G_DOWN, 50, 90, 0);
    echo_event(&g, G_CANCEL, 0, 0, 0);
    echo_event(&g, G_UP, 50, 90, 0);
    assert(e->step == 0 && g.lives == 3 && tone_count == 2);
    assert(tones[0] != tones[1]);
    tap_pad(&g, seen[0]);
    assert(tone_count == 3 && tones[2] == tones[0]);
    tap(&g, &game_echo, 160, 175);
    assert(watch(&g, again) == 2 && memcmp(seen, again, 2) == 0);
    tap(&g, &game_echo, 160, 175);
    assert(e->phase == INPUT && e->replayed && tone_count == 5);
    assert(tones[3] == tones[0] && tones[4] == tones[1]);
    for (int i = 2; i >= 0; i--) {
        tap_pad(&g, (seen[0]+1)%4);
        assert(g.lives == i && g.score == 0 && tones[tone_count-1] == 0);
        assert(watch(&g, again) == (i ? 2 : 0));
    }
    assert(g.finish == 1);

    g = (game_t){.rng = 178};
    game_echo.start(&g);
    for (int level = 1; level <= 12; level++) {
        int start = tone_count;
        int n = watch(&g, seen);
        assert(g.level == level && n == lengths[level-1]);
        unsigned before = g.score;
        if (level % 4 == 0) assert(seen[0] != seen[n-1]);
        for (int i = 0; i < n; ++i)
            tap_pad(&g, seen[level%4 ? i : n-1-i]);
        assert(g.score > before && g.lives == 3 && tone_count == start+2*n);
        for (int i = 0; i < n; ++i)
            assert(tones[start+n+i] == tones[start+(level%4 ? i : n-1-i)]);
    }
    assert(!watch(&g, seen) && g.finish == 2);
}

static void swipe(game_t *g, join_t move)
{
    int x = tile_x(move.from), y = tile_y(move.from);
    int tx = tile_x(move.to), ty = tile_y(move.to);
    forge_event(g, G_DOWN, x, y, 0);
    forge_event(g, G_MOVE, tx, ty, 0);
    forge_draw(g);
    forge_event(g, G_UP, tx, ty, 0);
    tick(g, &game_fold, 40);
}

static void forge_test(void)
{
    game_t g = {.rng = 7};
    game_fold.start(&g);
    forge_t *f = (forge_t *)g.state.data;
    forge_event(&g, G_DOWN, 26, 77, 0);
    forge_event(&g, G_MOVE, 75, 77, 0);
    forge_event(&g, G_CANCEL, 0, 0, 0);
    forge_event(&g, G_UP, 75, 77, 0);
    assert(f->turn == 0);
    /* Reverse the tutorial move, leaving two diagonally separated 2s. */
    swipe(&g, (join_t){5,4});
    assert(f->turn == 1 && !can_move(f->board[1]));
    tap(&g, &game_fold, 260, 128);
    assert(f->rewind);
    tap(&g, &game_fold, 260, 180);
    assert(f->turn == 0 && f->board[0][4] == 1);
    /* Taps are an alternative to swiping. */
    tap(&g, &game_fold, 26, 77);
    tap(&g, &game_fold, 75, 77);
    assert(f->turn == 1 && f->board[1][5] == 2);
    tap(&g, &game_fold, 260, 180);
    for (int stage = 1; stage <= FORGE_STAGES; ++stage) {
        assert(g.level == stage && !g.finish);
        unsigned before = g.score;
        while (!f->clear) {
            int old = f->turn;
            tap(&g, &game_fold, 260, 128);
            assert(f->guiding && !f->rewind);
            swipe(&g, f->arrow);
            assert(f->turn == old+1);
        }
        assert(g.score > before);
        for (int i = 0; i < 28; i++) tick(&g, &game_fold, 40);
    }
    assert(g.finish == 2);

    /* Every generated board must clear via its recorded sequence of real swipes. */
    for (unsigned seed = 1; seed <= 128; seed++) {
        g = (game_t){.rng = seed};
        game_fold.start(&g);
        for (int stage = 1; stage <= FORGE_STAGES; ++stage) {
            assert(g.level == stage && f->count >= f->stars);
            unsigned stars = 0;
            for (int i = f->count-1; i >= 0; --i) {
                join_t m = f->recipe[i];
                stars += f->board[f->turn][m.from] == 3;
                int old = f->turn;
                swipe(&g, m);
                assert(f->turn == old+1);
            }
            assert((int)stars == f->stars);
            for (int i = 0; i < 16; ++i) assert(!f->board[f->turn][i]);
            for (int i = 0; i < 20; i++) tick(&g, &game_fold, 50);
        }
        assert(g.finish == 2);
    }
}

int main(void)
{
    echo_test();
    forge_test();
    puts("Paw Echo, forward, reverse, recovery and defeat. Star Forge, undo, hints and 1536 solved boards.");
    return 0;
}
