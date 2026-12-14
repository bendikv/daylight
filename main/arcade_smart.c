/* Paw Echo and Star Forge. Time advances only through the arcade clock. */
#include "arcade_game.h"
#include <stdlib.h>
#include <string.h>

static void glint(int x, int y, int size, int color)
{
    g_rect(x - size, y - 1, size * 2 + 2, 2, color);
    g_rect(x - 1, y - size, 2, size * 2 + 2, color);
}

/* Hand-drawn tokens. Each 11 x 11 sprite has ink, fill, shade and a highlight. */
enum { STAR, BERRY, FISH, LEAF };
static const int bright[] = {G_GOLD, G_PINK, G_AQUA, G_MINT};
static const int shade[] = {0xf38c21, 0xba2658, 0x2977ec, 0x16a279};
static const int dim[] = {0x62421e, 0x652550, 0x124577, 0x0c5254};
static const char sprites[][11][12] = {
    {".....#.....","....#+#....","....#+#....","...#+++#...",
     "###+*+++###","#+*#+++#++#",".#+#+++#-#.","..#++#++#..",
     "..#++--+#..",".#+-###--#.",".###...###."},
    {"...#.#.#...","..#ggggg#..","..##ggg##..",".#++#g#++#.",
     "#+*++++++-#","#+*++*+++-#","#+-*+++*+-#",".#+*++*+-#.",
     "..#+++--#..","...#+--#...","....###...."},
    {"...........",".....###...","....#+-#...","#..#++++##.",
     "#+#++*++++#","#-++*+++#-#","#-#++++++-#","#..#----##.",
     "....#+-#...",".....##....","..........."},
    {".......####","....###++-#","...#++*++-#","..#++*+++-#",
     ".#+++++#+-#",".#++*+#++-#",".#+++#++-#.",".#+-#++-#..",
     ".#-#---#...","..#####....",".##........"}
};

static void token(int id, int x, int y, int s)
{
    for (int r = 0; r < 11; r++) {
        for (int c = 0; c < 11; c++) {
            char k = sprites[id][r][c];
            if (k == '.') continue;
            int ink = k == '+' ? bright[id] : k == '-' ? shade[id] :
                      k == '*' ? G_WHITE : k == 'g' ? G_MINT : G_INK;
            g_rect(x - s * 11 / 2 + c * s, y - s * 11 / 2 + r * s, s, s, ink);
        }
    }
}

/* Paw Echo. Every fourth phrase is answered from its last pad back to its first. */
enum { READY, SHOW, GAP, INPUT, MISS, CHEER };
enum { REPLAY = 4 };
static const uint8_t pad_tones[4] = {1,3,5,7};
static const uint8_t lengths[] = {2, 3, 4, 3, 5, 6, 7, 5, 7, 8, 9, 7};
typedef struct {
    int phase, left, step, n, down, flash, last, wrong;
    uint8_t tune[9];
    bool reverse, replayed, missed;
    uint32_t rival_level, rival_steps;
} echo_t;
_Static_assert(sizeof(echo_t) <= sizeof(((game_t *)0)->state), "Echo storage");

static void echo_icon(int x, int y)
{
    for (int i = 0; i < 4; i++)
        g_box(x + (i % 2) * 23 - 22, y + (i / 2) * 20 - 19, 21, 18, bright[i]);
    g_cat(x, y, 2, CAT_SIT_HAPPY, false);
}

static void echo_watch(echo_t *e)
{
    e->phase = READY;
    e->left = 700;
    e->step = e->flash = 0;
    e->down = e->wrong = -1;
}

static void echo_round(game_t *g)
{
    echo_t *e = (echo_t *)g->state.data;
    e->n = lengths[g->level - 1];
    e->reverse = g->level % 4 == 0;
    e->replayed = e->missed = false;
    for (int i = 0; i < e->n; i++) {
        int item = g_rand(g, 4);
        /* Avoid triples. Distinct endpoints give reverse rounds a clear cue. */
        if (i && (g->level <= 4 || (i > 1 && e->tune[i-1] == e->tune[i-2])) && item == e->tune[i-1])
            item = (item + 1 + g_rand(g, 3)) % 4;
        if (e->reverse && i == e->n - 1 && item == e->tune[0]) {
            item = (item + 1) % 4;
            if (item == e->tune[i-1]) item = (item + 1) % 4;
        }
        e->tune[i] = (uint8_t)item;
    }
    echo_watch(e);
}

static void echo_start(game_t *g)
{
    g->lives = g->versus ? 0 : 3;
    g->level = 1;
    echo_round(g);
}

static int echo_hit(int x, int y)
{
    if (y < 37 || y > 203 || x < 0 || x > 319) return -1;
    if (x < 110 || x >= 210) return (y >= 120 ? 2 : 0) + (x >= 210);
    return y >= 147 ? REPLAY : -1;
}

static int expected(const echo_t *e)
{
    return e->tune[e->reverse ? e->n - 1 - e->step : e->step];
}

static void echo_tick(game_t *g, echo_t *e, int dt)
{
    if (e->phase == INPUT) {
        /* An occasional blink keeps the pet alive on an untimed turn. */
        if ((g->ms % 3800 < 160) != ((g->ms-(unsigned)dt) % 3800 < 160)) g->dirty = true;
        if (e->flash > 0) {
            e->flash -= dt;
            if (e->flash <= 0) g->dirty = true;
        }
        return;
    }
    e->left -= dt;
    if (e->left > 0) return;
    g->dirty = true;
    switch (e->phase) {
    case MISS:
        if (g->versus || g->lives) echo_watch(e);
        else g->finish = 1;
        return;
    case CHEER:
        if (g->level == (int)sizeof(lengths)) g->finish = 2;
        else { ++g->level; echo_round(g); }
        return;
    case SHOW:
        e->phase = GAP;
        e->left = 170;
        return;
    case GAP:
        if (++e->step == e->n) {
            e->step = 0;
            e->phase = INPUT;
            return;
        }
        break;
    }
    e->phase = SHOW;
    g_chime(pad_tones[e->tune[e->step]]);
    e->left = 620 - 22 * g->level;
}

static void echo_event(game_t *g, g_event_t event, int x, int y, int dt)
{
    echo_t *e = (echo_t *)g->state.data;
    if (g->finish) return;
    if (event == G_TICK) {
        // In a timed duel, carry excess milliseconds into the next cue.
        // Otherwise a slower display stretches the tune by a frame per note.
        int carry=g->versus && e->phase!=INPUT && dt>e->left ? dt-e->left : 0;
        echo_tick(g, e, dt);
        if (g->versus) {
            if (e->phase!=INPUT) e->left-=carry;
            // Share only how far the other player got, never the tune.
            if (e->rival_level!=g->peer[0] || e->rival_steps!=g->peer[1]) {
                e->rival_level=g->peer[0];
                e->rival_steps=g->peer[1];
                g->dirty=true;
            }
            g->out[0]=g->level;
            g->out[1]=e->phase==INPUT || e->phase==CHEER ? e->step : 0;
        }
        return;
    }
    if (e->phase != INPUT) return;
    int hit = echo_hit(x, y);
    if (event == G_DOWN) {
        e->down = (hit == REPLAY && e->replayed) ? -1 : hit;
        e->flash = 0;
        return;
    }
    if (event == G_CANCEL || e->down != hit) e->down = -1;
    if (event != G_UP || e->down < 0) return;
    e->down = -1;
    if (hit == REPLAY) {
        e->replayed = true;
        echo_watch(e);
    } else if (hit != expected(e)) {
        if (!g->versus) --g->lives;
        g_chime(0);
        e->phase = MISS;
        e->left = 1050;
        e->wrong = hit;
        e->missed = true;
    } else {
        /* Echo only accepted releases. A finger sliding off a pad stays silent. */
        g_chime(pad_tones[hit]);
        if (++e->step == e->n) {
            g->score += 10 * e->n + (e->reverse ? 25 : 0) + (!e->missed && !e->replayed ? 20 : 0);
            e->phase = CHEER;
            e->left = 850;
        } else {
            e->last = hit;
            e->flash = 150;
        }
    }
}

/* Treat the instruments as coloured glass keycaps. The depressed key
   lights from below and shows two unambiguous white beats in the corners. */
static void echo_pad(int x, int y, int i, bool on)
{
    static const int surface[]={0x503628,0x5e1f4a,0x113d81,0x124558};
    static const int dark[]={0x281f22,0x301831,0x102155,0x082734};
    g_box(x-50,y-37,100,75,on ? G_WHITE : shade[i]);
    g_box(x-48,y-35,96,69,on ? bright[i] : surface[i]);
    g_box(x-45,y-32,90,63,on ? G_BLUE : dark[i]);
    g_rect(x-39,y-35,78,2,on ? G_WHITE : bright[i]);
    g_rect(x-37,y-35,14,3,G_WHITE);
    g_rect(x-35,y+30,70,2,on ? G_WHITE : surface[i]);
    g_disc(x,y,29,on ? 0x417bff : surface[i]);
    for (int k=0;k<3;k++) {
        g_rect(x-40+3*k,y-19-3*k,3,3,on ? G_WHITE : dim[i]);
        g_rect(x+37-3*k,y+15+3*k,3,3,on ? G_WHITE : dim[i]);
    }
    token(i,x,y-1,on ? 5 : 4);
    if (on) {
        glint(x-34,y+15,5,G_WHITE);
        glint(x+33,y-17,6,G_WHITE);
    }
}

static void music_stage(int cue, unsigned ms, int color)
{
    g_disc(160,94,48,0x132969);
    g_disc(160,94,45,0x193cc1);
    g_disc(160,94,40,0x3565fa);
    for (int k=0;k<12;k++) {
        int h=12+(k*17)%22;
        int x=118+k*7;
        g_rect(x,123-h,7,h,0x1b2888);
        g_rect(x+2,125-h,2,4,G_SKY);
    }
    g_box(115,120,90,20,0x0d1544);
    g_rect(119,121,82,3,cue < 0 ? G_SKY : bright[cue]);
    for (int i=0;i<11;i++) {
        int h=2+(i*5 + (cue<0 ? 1 : ms/100))%8;
        g_rect(122+i*7,137-h,4,h,cue<0 ? 0x3854ac : bright[cue]);
    }
    glint(136,66,4,G_AQUA);
    glint(186,72,3,G_GOLD);
    for (int side=-1;side<=1;side+=2) {
        for (int k=0;k<6;k++) {
            int h=2+(k*5+ms/100)%7;
            g_rect(158+side*(119+k*6),13-h,4,2*h,k<4 ? color : G_TILE);
        }
    }
}

static void echo_draw(const game_t *g)
{
    const echo_t *e = (const echo_t *)g->state.data;
    bool ru = g_ru();
    int cue = -1;
    const char *title;
    int color = e->reverse ? G_GOLD : G_AQUA;
    if (e->phase == MISS) {
        title = ru ? "ВЕРНОЕ СВЕТИТСЯ" : "THIS ONE WAS NEXT";
        cue = expected(e);
        color = G_PINK;
    } else if (e->phase == CHEER) {
        title = ru ? "ОТЛИЧНО!" : "PURRFECT!";
        color = G_MINT;
    } else if (e->phase == INPUT) {
        title = e->reverse ? (ru ? "ЖМИ С КОНЦА" : "TAP LAST TO FIRST") :
                             (ru ? "ПОВТОРИ" : "YOUR TURN");
        color = e->reverse ? G_GOLD : G_MINT;
        cue = e->down >= 0 && e->down < REPLAY ? e->down : e->flash > 0 ? e->last : -1;
    } else {
        title = e->reverse ? (ru ? "ЗАПОМНИ НАОБОРОТ" : "WATCH FOR REVERSE") :
                             (ru ? "ЗАПОМНИ" : "WATCH");
        if (e->phase == SHOW) cue = e->tune[e->step];
    }
    g_rect(0, 0, 320, 204, G_INK);
    music_stage(cue,g->ms,color);
    g_text(160, 8, 2, G_TILE, title);
    g_text(160, 6, 2, color, title);
    for (int i = 0; i < e->n; ++i) {
        bool filled = i < e->step || (i == e->step && (e->phase == SHOW || e->phase == GAP));
        bool backwards = e->reverse && (e->phase == INPUT || e->phase == MISS);
        int at = backwards ? e->n - 1 - i : i;
        int x=162-e->n*13+at*26;
        g_rect(x,27,22,7,filled ? G_BLUE : G_TILE);
        g_rect(x,27,22,4,filled ? color : 0x3e5184);
        if (filled) g_rect(x+2,27,5,2,G_WHITE);
    }
    for (int i = 0; i < 4; ++i) {
        int x = i % 2 ? 264 : 56, y = i / 2 ? 161 : 79;
        bool on = cue == i;
        echo_pad(x,y,i,on);
        if (e->wrong == i) {
            g_line(x-22, y-22, x+22, y+22, 7, G_INK);
            g_line(x+22, y-22, x-22, y+22, 7, G_INK);
            g_line(x-22, y-22, x+22, y+22, 4, G_PINK);
            g_line(x+22, y-22, x-22, y+22, 4, G_PINK);
        }
    }
    static const cat_pose_t action[] = {CAT_LEAP, CAT_PAT_B, CAT_BOW_B, CAT_CAUGHT};
    cat_pose_t pose = e->phase == CHEER ? CAT_SIT_HAPPY : e->phase == MISS ? CAT_SIT_WIDE :
                      cue >= 0 ? action[cue] :
                      e->phase == INPUT && g->ms % 3800 < 160 ? CAT_SIT_BLINK : CAT_SIT_A;
    g_cat(160, cue >= 0 ? 84 : 91, 4, pose, cue < 0 || cue % 2 == 0);
    if (e->phase == CHEER) {
        glint(128, 57, 6, G_GOLD);
        glint(193, 72, 4, G_MINT);
    }
    if (g->versus && g->peer[0]>0 && g->peer[0]<=sizeof(lengths)) {
        int count=lengths[g->peer[0]-1];
        for (int n=0; n<count; n++) {
            int x=160-count*5+n*10;
            bool lit=(unsigned)n<g->peer[1];
            g_box(x,142,8,5,lit ? G_PINK : G_TILE);
            if (lit) g_rect(x+1,142,3,2,G_WHITE);
        }
    }
    if (e->phase == INPUT && !e->replayed) {
        g_box(114,151,92,47,0x122471);
        g_box(114,151,92,42,e->down == REPLAY ? 0x1c3caa : G_BLUE);
        g_rect(120,151,80,2,G_SKY);
        g_text(160,165,2,G_WHITE, ru ? "ЕЩЁ РАЗ" : "REPLAY");
    } else {
        int item = cue >= 0 ? cue : e->phase == CHEER ? STAR : -1;
        if (item >= 0) token(item, 160, 174, 3);
        else {
            g_prop(160,174,5,CAT_HEART);
            for (int i=0;i<3;i++) {
                g_rect(128+5*i,170-2*i,2,8+4*i,G_PINK);
                g_rect(190-5*i,170-2*i,2,8+4*i,G_PINK);
            }
        }
    }
}

const game_def_t game_echo = {
    "Paw Echo", "Эхо лапок",
    "Watch the pads. Tap in order.\nEvery 4th round goes backward.\nOne replay per round.",
    "Повтори вспышки по порядку.\nКаждый 4-й раунд с конца.\nОдин повтор за раунд.",
    G_PINK, echo_icon, echo_start, echo_event, echo_draw
};


/* Star Forge. Only the chosen crystal moves. It travels down an open line
   to meet its twin. Stars leave the board, opening new lines. */
enum { FORGE_HINT = 16, FORGE_UNDO, FORGE_STAGES = 12 };
typedef struct { uint8_t from, to; } join_t;
typedef struct {
    uint8_t board[17][16];            /* small undo stack, one row per turn */
    join_t recipe[16], arrow, last;   /* forward solution and recent touches */
    int stars, count, turn;
    int selected, down, x0, y0, drag, animation, clear;
    bool guiding, rewind, assisted;
} forge_t;
_Static_assert(sizeof(forge_t) <= sizeof(((game_t *)0)->state), "Forge storage");

static int tile_x(int i) { return 26 + i%4 * 49; }
static int tile_y(int i) { return 28 + i/4 * 49; }

static int forge_hit(int x, int y)
{
    if (x < 0 || y < 0 || x > 319 || y > 203) return -1;
    if (x >= 201) return y >= 155 ? FORGE_UNDO : y >= 104 ? FORGE_HINT : -1;
    return (y < 4 ? 0 : y > 199 ? 3 : (y-4)/49)*4 + (x < 2 ? 0 : x > 197 ? 3 : (x-2)/49);
}

static int step_cell(int i, int dir)
{
    int j = i + dir;
    if ((unsigned)j >= 16 || (abs(dir) == 1 && i/4 != j/4)) return -1;
    return j;
}

static const int directions[4] = {1, -1, 4, -4};
static int twin(const uint8_t *cells, int from, int dir)
{
    if ((unsigned)from >= 16 || !cells[from]) return -1;
    int j = from;
    while ((j = step_cell(j, dir)) >= 0) {
        if (cells[j]) return cells[j] == cells[from] ? j : -1;
    }
    return -1;
}

static bool matches(const uint8_t *b, int from, int to)
{
    if (from < 0 || to < 0 || to >= 16) return false;
    for (int d = 0; d < 4; d++)
        if (twin(b, from, directions[d]) == to) return true;
    return false;
}

static void merge(uint8_t *cells, join_t move)
{
    cells[move.from] = 0;
    cells[move.to] = (cells[move.to] + 1) % 4;
}

/* Build backwards from an empty sky. Each split can be reversed by one
   legal swipe even if it crosses other stars' earlier paths. */
static bool split(game_t *g, forge_t *f, bool new_star)
{
    int start = g_rand(g, 16), axis = g_rand(g, 4);
    uint8_t *cells = f->board[0];
    for (int i = 0; i < 16; ++i) {
        int to = (start + i) % 16;
        if (new_star ? cells[to] != 0 : cells[to] < 2) continue;
        for (int j = 0; j < 4; ++j) {
            int dir = directions[(j + axis) % 4];
            int from = step_cell(to, dir);
            if (from < 0 || cells[from]) continue;
            for (int k = g_rand(g, 3); k; --k) {
                int next = step_cell(from, dir);
                if (next < 0 || cells[next]) break;
                from = next;
            }
            cells[to] = new_star ? 3 : cells[to] - 1;
            cells[from] = cells[to];
            f->recipe[f->count++] = (join_t){(uint8_t)from, (uint8_t)to};
            return true;
        }
    }
    return false;
}

static void forge_round(game_t *g)
{
    static const uint8_t targets[FORGE_STAGES] = {1,1,1,2,2,2,2,3,3,3,4,4};
    static const uint8_t tiles[FORGE_STAGES] = {4,6,8,8,10,12,14,12,14,16,15,16};
    forge_t *f = (forge_t *)g->state.data;
    memset(f, 0, sizeof(*f));
    f->selected = f->down = f->drag = -1;
    f->stars = targets[g->level - 1];
    if (g->level == 1) {
        uint8_t *b = f->board[0];
        b[4] = b[5] = 1; b[9] = 2; b[10] = 3;
        f->recipe[0] = (join_t){9,10};
        f->recipe[1] = (join_t){5,9};
        f->recipe[2] = (join_t){4,5};
        f->count = 3;
        f->guiding = true;
        f->arrow = f->recipe[2];
        return;
    }
    for (int n = 0; n < f->stars; ++n) split(g, f, true);
    while (f->count + f->stars < tiles[g->level - 1] && split(g, f, false)) {}
}

static void forge_start(game_t *g)
{
    // A fresh one-star sky for both players. Skip the fixed tutorial.
    g->level = g->versus ? 2 : 1;
    g->lives = 0;
    forge_round(g);
}

static bool can_move(const uint8_t *b)
{
    for (int i = 0; i < 16; ++i)
        if (twin(b, i, 1) >= 0 || twin(b, i, 4) >= 0) return true;
    return false;
}

/* Prefer the guaranteed solution. For alternative lines search a bounded
   number of positions on request. An explicit stack protects the UI task. */
static void forge_guide(forge_t *f)
{
    uint8_t b[17][16], next[17] = {0};
    memcpy(b[0], f->board[f->turn], 16);
    f->guiding = true;
    f->selected = -1;
    f->rewind = false;
    f->assisted = true;
    bool recipe = true;
    for (int i = f->count-f->turn-1; i >= 0; --i) {
        join_t m = f->recipe[i];
        if (!matches(b[0], m.from, m.to)) { recipe = false; break; }
        merge(b[0], m);
    }
    if (recipe) { f->arrow = f->recipe[f->count - f->turn - 1]; return; }
    memcpy(b[0], f->board[f->turn], 16);
    int depth = 0;
    for (int budget = 0; budget < 24000; ++budget) {
        if (next[depth] == 64) {
            if (!depth) break;
            --depth;
            continue;
        }
        int j = next[depth]++, src = j/4;
        int dst = twin(b[depth], src, directions[j%4]);
        if (dst < 0 || (b[depth][src] == 3 && src > dst)) continue;
        join_t move = {(uint8_t)src, (uint8_t)dst};
        if (!depth) f->arrow = move;
        if (depth + f->turn + 1 == f->count) return;
        memcpy(b[depth+1], b[depth], 16);
        merge(b[++depth], move);
        next[depth] = 0;
    }
    f->rewind = true;
}

static int drag_twin(const forge_t *f, int x, int y)
{
    int dx = x-f->x0, dy = y-f->y0;
    if (abs(dx) < 17 && abs(dy) < 17) return -1;
    int dir = abs(dx) > abs(dy) ? (dx > 0 ? 1 : -1) : (dy > 0 ? 4 : -4);
    return twin(f->board[f->turn], f->down, dir);
}

static void forge_merge(game_t *g, forge_t *f, int from, int to)
{
    f->last = (join_t){(uint8_t)from, (uint8_t)to};
    memcpy(f->board[f->turn+1], f->board[f->turn], 16);
    merge(f->board[++f->turn], f->last);
    f->selected = -1;
    f->animation = 280;
    f->guiding = f->rewind = false;
    if (g->versus) {
        g->score=f->turn;
        if (f->turn==f->count) g->finish=2;
    } else if (f->turn == f->count) {
        g->score += 100 * f->stars + 10 * f->count + (f->assisted ? 0 : 50);
        f->clear = 960;
    }
}

static void forge_event(game_t *g, g_event_t event, int x, int y, int dt)
{
    forge_t *f = (forge_t *)g->state.data;
    if (g->finish) return;
    if (event == G_TICK) {
        if (f->animation > 0) {
            f->animation -= dt;
            g->dirty = true;
        }
        if (f->clear > 0) g->dirty = true;
        if (f->clear > 0 && (f->clear -= dt) <= 0) {
            if (g->level == FORGE_STAGES) g->finish = 2;
            else { ++g->level; forge_round(g); }
            g->dirty = true;
        }
        return;
    }
    if (f->clear > 0) return;
    int hit = forge_hit(x,y);
    if (event == G_CANCEL) { f->down = f->drag = -1; return; }
    if (event == G_DOWN) {
        f->down = hit;
        f->animation = 0;
        f->x0 = x; f->y0 = y;
        return;
    }
    if (f->down < 0) return;
    if (event == G_MOVE) { f->drag = drag_twin(f, x, y); return; }
    if (event != G_UP) return;
    int from = f->down, to = drag_twin(f, x, y);
    f->down = f->drag = -1;
    if (from >= FORGE_HINT) {
        if (hit != from) return;
        if (hit==FORGE_HINT && g->versus) {
            f->turn=0;
            f->selected=-1;
            g->score=0;
        } else if (hit == FORGE_HINT) forge_guide(f);
        else if (f->turn) {
            --f->turn;
            if (g->versus) g->score=f->turn;
            f->selected = -1;
            f->assisted = true;
            f->guiding = f->rewind = false;
        }
    } else if (to >= 0) {
        forge_merge(g, f, from, to);
    } else if (hit == from) {
        if (matches(f->board[f->turn], f->selected, hit))
            forge_merge(g, f, f->selected, hit);
        else {
            f->selected = f->selected != hit && f->board[f->turn][hit] ? hit : -1;
            f->guiding = false;
        }
    }
}

static const int jewels[4] = {G_INK, G_AQUA, 0xafa2ff, G_PINK};
/* Each crystal has a different cut, so rank remains legible without colour. */
static void jewel(int x, int y, int rank)
{
    static const uint8_t cuts[3][9] = {
        {5,9,13,17,19,17,13,9,5},
        {10,14,16,18,18,18,16,14,10},
        {13,17,18,18,18,18,18,17,13}
    };
    static const int shadows[] = {G_NAVY, 0x0b58b4, 0x5124b6, 0x9f1245};
    static const int light[] = {G_WHITE,0xacfaff,0xe4d2ff,0xffb4c3};
    for (int row=0;row<9;row++) {
        int w=cuts[rank-1][row], yy=y-19+4*row;
        g_rect(x-w,yy+3,2*w,4,shadows[rank]);
        g_rect(x-w,yy,2*w,4,jewels[rank]);
        int face=row<3 ? 4+row : row>5 ? 8 : 3;
        g_rect(x-w,yy,face,4,row<5 ? light[rank] : jewels[rank]);
        g_rect(x+w-face,yy,face,4,row<3 ? light[rank] : shadows[rank]);
        if (w>=10) g_rect(x-w+face,yy,2*(w-face),4,row<5 ? light[rank] : jewels[rank]);
    }
    g_rect(x-6,y-17,11,3,G_WHITE);
    glint(x-10,y-9,3,G_WHITE);
    g_num(x,y-7,2,G_INK,rank);
}

static void forge_icon(int x, int y)
{
    jewel(x-6, y, 2);
    token(STAR, x+11, y-7, 2);
    glint(x+12, y+10, 4, G_WHITE);
}

static void forge_arrow(int src, int dst)
{
    int sx = tile_x(src), sy = tile_y(src), tx = tile_x(dst), ty = tile_y(dst);
    int x = (sx+tx)/2, y = (sy+ty)/2;
    int dx = (tx > sx) - (tx < sx), dy = (ty > sy) - (ty < sy);
    g_disc(x,y,12,G_INK);
    g_line(x-8*dx,y-8*dy,x+7*dx,y+7*dy,3,G_GOLD);
    for (int side = -1; side <= 1; side += 2)
        g_line(x+7*dx,y+7*dy,x+6*dy*side,y+6*dx*side,3,G_GOLD);
}

static void forge_draw(const game_t *g)
{
    const forge_t *f = (const forge_t *)g->state.data;
    const uint8_t *current = f->board[f->turn];
    bool ru = g_ru(), moving = f->animation > 140;
    const uint8_t *b = moving ? f->board[f->turn-1] : current;
    bool stuck = !f->clear && (!can_move(current) || (f->guiding && f->rewind));
    int picked = (unsigned)f->down < 16 ? f->down : f->selected;
    int units = 0;
    g_rect(0, 0, 320, 204, G_INK);
    for (int i = 0; i < 16; i++) {
        if (current[i]) units += 1 << (current[i]-1);
        int x = tile_x(i), y = tile_y(i);
        int edge = b[i] ? 0x394d91 : 0x1a2d61;
        if (i == picked || i == f->drag) edge = G_GOLD;
        else if (picked >= 0 && matches(b, picked, i)) edge = G_MINT;
        else if (f->guiding && !f->rewind && (i == f->arrow.from || i == f->arrow.to)) edge = G_GOLD;
        g_box(x-23, y-23, 46, 46, edge);
        g_box(x-20, y-20, 40, 40, 0x070d29);
        g_box(x-20, y-16, 40, 36, b[i] ? 0x172e65 : 0x0e1a44);
        if (!b[i]) {
            int c = (i*13)%7==0 ? 0x435b8f : 0x263a79;
            glint(x,y,3+i%2,c);
            g_rect(x-13,y-9,2,2,c);
            g_rect(x+11,y+8,2,2,c);
        } else if (!moving || i != f->last.from) {
            jewel(x,y,b[i]);
        }
    }
    if (moving) {
        int p = 280 - f->animation, from = f->last.from, to = f->last.to;
        int x = tile_x(from) + (tile_x(to)-tile_x(from))*p/140;
        int y = tile_y(from) + (tile_y(to)-tile_y(from))*p/140;
        glint(tile_x(from),tile_y(from),5,jewels[b[from]]);
        glint((x+tile_x(from))/2,(y+tile_y(from))/2,3,G_WHITE);
        jewel(x, y, b[from]);
    } else if (f->animation > 0) {
        int x = tile_x(f->last.to), y = tile_y(f->last.to), r = 18-f->animation/12;
        if (!b[f->last.to]) token(STAR, x, y, 3);
        glint(x-r, y-r, 4, G_GOLD);
        glint(x+r, y+r, 4, G_WHITE);
    }
    if (f->drag >= 0) forge_arrow(f->down, f->drag);
    else if (f->guiding && !f->rewind) forge_arrow(f->arrow.from, f->arrow.to);

    g_box(204,3,112,98,0x23397e);
    g_box(206,5,108,94,0x111d48);
    g_rect(215,29,90,2,0x23397e);
    for (int n = 0; n < f->stars; ++n) {
        int x = 260 - (f->stars-1)*13 + n*26;
        if (n < f->stars-units/8) token(STAR,x,14,2);
        else { g_disc(x,16,10,0x283c7e); glint(x,16,5,G_SKY); }
    }
    for (int n = 1; n <= 3; ++n) {
        int y = 36 + 22*(n-1);
        g_num(226,y,2,jewels[n],n);
        g_text(243,y,2,G_SKY,"+");
        g_num(260,y,2,jewels[n],n);
        g_text(277,y,2,G_SKY,"=");
        if (n == 3) token(STAR,296,y+7,2);
        else g_num(296,y,2,jewels[n+1],n+1);
    }
    if (f->clear) {
        g_box(14,34,172,128,G_SKY);
        g_box(16,36,168,124,G_BLUE);
        for (int k=0;k<8;k++) {
            int side=k%2?1:-1, spread=(1060-f->clear)/68;
            glint(100+side*(43+(k*7)%16+spread),56+(k*23)%60,3+k%4,k%3 ? G_AQUA : G_GOLD);
        }
        token(STAR,100,82,6);
        g_text(100, 127, 2, G_WHITE, ru ? "ГОТОВО!" : "CLEARED!");
    }
    g_box(204,106,112,45,0x211c6e);
    g_box(204,106,112,40,f->down == FORGE_HINT ? G_BLUE : 0x4334b8);
    g_rect(210,106,100,2,0x9787ff);
    glint(ru ? 213 : 222,126,ru ? 2 : 4,G_GOLD);
    glint(ru ? 306 : 298,126,ru ? 2 : 4,G_GOLD);
    const char *action=g->versus ? (ru?"СБРОС":"RESET") : (ru?"ПОМОЩЬ":"HINT");
    g_text(260,119,2,G_WHITE,action);
    g_box(204,156,112,44,stuck ? 0xb26c11 : 0x12225a);
    g_box(204,156,112,39,stuck ? G_GOLD : f->down == FORGE_UNDO ? G_SKY : f->turn ? G_BLUE : G_NAVY);
    g_rect(210,156,100,2,stuck ? G_WHITE : f->turn ? G_AQUA : G_TILE);
    g_text(260,169,2,stuck ? G_INK : f->turn ? G_WHITE : G_SKY,
           stuck ? (ru ? "< НАЗАД" : "< UNDO") : (ru ? "НАЗАД" : "UNDO"));
}

const game_def_t game_fold = {
    "Star Forge", "Звёзды",
    "Swipe a gem to its twin in a\nclear row or column. Merge two\n3s for a star. Clear 12 skies!",
    "Сдвинь камень к такому же\nпо прямой без преград. Две\nтройки дают звезду. 12 небес!",
    G_GOLD, forge_icon, forge_start, forge_event, forge_draw
};
