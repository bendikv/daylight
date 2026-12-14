// Two untimed games. Short feedback bursts and a four-frame-per-second
// idle pulse keep rendering inexpensive. Positions are row-major bits.
#include "arcade_game.h"
#include <stdlib.h>
#include <string.h>

#define BIT(n) (UINT32_C(1) << (n))
enum { ROUNDS = 10, RAIL = 246, MID = 282, FLASH_MS = 210 };
typedef struct {
    int x, y, finger_x, finger_y;
    bool down;
    unsigned delay, flash;
    int mark;
} touch_t;

static int step(int p, int dir, int w, int h)
{
    switch (dir) {
    case 0: return p < w ? -1 : p - w;
    case 1: return p % w == w - 1 ? -1 : p + 1;
    case 2: return p >= w * (h - 1) ? -1 : p + w;
    default:return p % w ? p - 1 : -1;
    }
}

static void flash(touch_t *t, int n)
{
    t->mark = n;
    t->flash = FLASH_MS;
}

// Keep releases from a previous stage and cancelled presses out of play.
static bool release(game_t *g, touch_t *t, g_event_t e, int x, int y, int dt, void (*load)(game_t *))
{
    if (g->finish) return false;
    if (e == G_TICK) {
        if (g->ms%230 < (unsigned)dt) g->dirty=true;
        if (t->flash) {
            t->flash = (unsigned)dt < t->flash ? t->flash - dt : 0;
            g->dirty = true;
        }
        if (t->delay) {
            if ((unsigned)dt < t->delay) t->delay -= dt;
            else {
                t->delay = 0;
                g->dirty = true;
                if (g->level == ROUNDS) g->finish = 2;
                else { ++g->level; load(g); }
            }
        }
    } else if (e == G_CANCEL) {
        t->down = false;
    } else if (!t->delay && e == G_DOWN) {
        t->x = t->finger_x = x;
        t->y = t->finger_y = y;
        t->down = true;
    } else if (e == G_MOVE && t->down) {
        t->finger_x = x;
        t->finger_y = y;
    } else if (e == G_UP && t->down) {
        t->down = false;
        g->dirty = true;
        return (unsigned)x < 320 && (unsigned)y < 204;
    }
    return false;
}

static void complete(game_t *g, touch_t *t, int penalty)
{
    t->delay = 720;
    g->score += 100 + g->level * 20 + (penalty < 100 ? 100 - penalty : 0);
}

static void rail(const touch_t *t, int n, const char *caption, const char *action, bool undo, int tone)
{
    g_box(RAIL, 2, 72, 66, G_NAVY);
    g_text(MID, 12, 1, G_SKY, caption);
    g_num(MID, 32, 3, G_WHITE, n > 999 ? 999 : n);
    g_box(RAIL, 73, 72, 58, undo ? G_TILE : G_NAVY);
    g_text(MID, 95, 2, undo ? G_WHITE : 0x7282af, g_ru() ? "Назад" : "Undo");
    g_box(RAIL, 136, 72, 65, t->delay ? G_MINT : tone);
    g_text(MID, 162, 2, G_INK, t->delay ? (g_ru() ? "Да!" : "OK!") : action);
}

static void glow(int x, int y, int r, int c)
{
    g_rect(x-1,y-r,3,2*r+1,c);
    g_rect(x-r,y-1,2*r+1,3,c);
}

// Circuit. Grow one spanning tree, then rotate individual cells. A spanning
// tree has exactly 2*(N-1) contacts, so powering every cell leaves no leaks.
typedef struct {
    touch_t t;
    int w, h, pitch, left, top, root, turns, hints, used;
    int8_t history[96];
    uint8_t wires[20], goal[20], initial[20];
    uint32_t lit;
} circuit_t;
_Static_assert(sizeof(circuit_t) <= sizeof(((game_t*)0)->state), "Circuit state");

static unsigned spin(unsigned shape) { return ((shape << 1) & 15u) | (shape >> 3); }

static void energize(circuit_t *s)
{
    int q[20], last=1;
    q[0]=s->root;
    s->lit = BIT(s->root);
    for (int i=0; i<last; ++i) {
        int p=q[i];
        for (int d=0; d<4; ++d) {
            if (!(s->wires[p]&BIT(d))) continue;
            int n=step(p,d,s->w,s->h);
            if (n<0 || (s->lit&BIT(n)) || !(s->wires[n]&BIT(d^2))) continue;
            s->lit |= BIT(n);
            q[last++]=n;
        }
    }
}

static void circuit_load(game_t *g)
{
    circuit_t *s=(circuit_t*)g->state.data;
    memset(s,0,sizeof(*s));
    s->w = g->level<=2 ? 3 : g->level<=6 ? 4 : 5;
    s->h = g->level<=4 ? 3 : 4;
    s->pitch = s->w==3 ? 64 : s->w==4 && s->h==3 ? 59 : 48;
    s->left=(244-s->w*s->pitch)/2;
    s->top=(204-s->h*s->pitch)/2;
    s->root=s->w*(s->h/2)+s->w/2;
    int count=s->w*s->h;
    uint32_t used=BIT(s->root);
    for (int i=1; i<count; ++i) {
        int edges=0, from=0, link=0, to=0;
        for (int p=0; p<count; ++p) if (used&BIT(p)) {
            for (int d=0; d<4; ++d) {
                int n=step(p,d,s->w,s->h);
                if (n>=0 && !(used&BIT(n)) && !g_rand(g,++edges)) {
                    from=p; to=n; link=d;
                }
            }
        }
        s->goal[from] |= BIT(link);
        s->goal[to] |= BIT(link^2);
        used |= BIT(to);
    }
    memcpy(s->wires,s->goal,count);
    int order[20], available=0;
    for (int i=0; i<count; ++i) if (s->wires[i]!=15) order[available++]=i;
    int changes=2*g->level+1;
    while (available && changes-->0) {
        int at=g_rand(g,available);
        int p=order[at];
        order[at]=order[--available];
        int rotations=g->level==1 ? 3 : g_rand(g,3)+1;
        while (rotations--) s->wires[p]=spin(s->wires[p]);
        if (s->wires[p]==s->goal[p]) s->wires[p]=spin(s->wires[p]);
    }
    energize(s);
}

static void circuit_start(game_t *g)
{
    g->level=g->versus ? 3 : 1;
    circuit_load(g);
    if (g->versus) {
        circuit_t *s=(circuit_t*)g->state.data;
        memcpy(s->initial,s->wires,sizeof(s->initial));
        g->score=__builtin_popcount(s->lit);
    }
}

static void circuit_event(game_t *g, g_event_t e, int x, int y, int dt)
{
    circuit_t *s=(circuit_t*)g->state.data;
    if (!release(g,&s->t,e,x,y,dt,circuit_load)) return;
    if (abs(x-s->t.x)>14 || abs(y-s->t.y)>14) return;
    int p;
    if (x>=RAIL && s->t.x>=RAIL) {
        if (y<70) return;
        if (y<134) {
            if (!s->used) return;
            p=s->history[--s->used];
            for (int j=0; j<3; ++j) s->wires[p]=spin(s->wires[p]);
            --s->turns;
        } else if (g->versus) {
            // A paid hint would let a player skip the race. Restart the
            // identical layout instead, without touching the shared seed.
            memcpy(s->wires,s->initial,sizeof(s->wires));
            s->turns=s->used=0;
            energize(s);
            g->score=__builtin_popcount(s->lit);
            flash(&s->t,s->root);
            return;
        } else {
            // A hint fixes one tile. Keep the cost even if the player resets it.
            for (p=0; p<s->w*s->h && s->wires[p]==s->goal[p]; ++p) {}
            if (p==s->w*s->h) return;
            s->wires[p]=s->goal[p];
            ++s->hints;
            s->used=0;
        }
    } else {
        if (x<s->left || y<s->top || x>=s->left+s->w*s->pitch || y>=s->top+s->h*s->pitch) return;
        p=(y-s->top)/s->pitch*s->w+(x-s->left)/s->pitch;
        if (s->wires[p]==15) return;
        if (s->used==(int)sizeof(s->history)) {
            --s->used;
            memmove(s->history,s->history+1,s->used);
        }
        s->history[s->used++]=p;
        ++s->turns;
        s->wires[p]=spin(s->wires[p]);
    }
    flash(&s->t,p);
    energize(s);
    if (g->versus) {
        g->score=__builtin_popcount(s->lit);
        if (s->lit==BIT(s->w*s->h)-1) g->finish=2;
    } else if (s->lit==BIT(s->w*s->h)-1) complete(g,&s->t,s->turns+12*s->hints);
}

static void bulb(int x, int y, int color)
{
    g_disc(x,y,10,G_INK);
    g_disc(x,y,8,color);
    g_rect(x-4,y-5,4,4,G_WHITE);
}
static void circuit_icon(int x, int y)
{
    g_line(x-14,y+10,x+12,y+10,6,G_MINT);
    g_line(x+12,y+10,x+12,y-10,6,G_MINT);
    bulb(x-14,y+10,G_MINT);
    bulb(x+12,y-10,G_GOLD);
    glow(x-11,y-11,6,G_WHITE);
}
// Recessed switches with insulated channels, solder pads and illuminated glass.
static void lamp(int x,int y,bool live,unsigned phase)
{
    g_disc(x,y+2,13,G_INK);
    g_disc(x,y,12,live ? 0xc07828 : 0x5969a0);
    g_disc(x,y,10,live ? 0xfeaa2a : 0x182349);
    g_disc(x,y-2,8,live ? G_GOLD : 0x374776);
    g_rect(x-5,y-6,6,4,live ? G_WHITE : 0x8194c3);
    if (live && phase<2) glow(x+9,y-8,phase ? 3 : 5,G_WHITE);
}

static void circuit_draw(const game_t *g)
{
    const circuit_t *s=(const circuit_t*)g->state.data;
    const int size=s->pitch;
    unsigned phase=(g->ms/230)%6;
    // Fine traces under the tile grid remain visible on the smaller boards.
    g_box(2,2,240,200,0x101437);
    for (int k=0;k<3;++k) {
        int x=7+k*6;
        for (int side=0;side<2;++side) {
            int at=side ? 244-x : x, y=30+43*k;
            g_rect(at,5,2,y,0x303571);
            g_rect(at,201-y,2,y-4,0x303571);
            g_box(at-2,5+y,6,6,0x6f67c3);
            g_box(at-2,197-y,6,6,0x6f67c3);
        }
    }
    for (int i=0; i<s->w*s->h; ++i) {
        int x=s->left+(i%s->w)*size, y=s->top+(i/s->w)*size;
        bool live=(s->lit&BIT(i))!=0;
        int wire=live ? G_MINT : G_SKY;
        bool pulse=(s->t.flash && s->t.mark==i) ||
                   (s->t.down && s->t.finger_x>=x && s->t.finger_x<x+size &&
                    s->t.finger_y>=y && s->t.finger_y<y+size);
        g_box(x+1,y+1,size-2,size-2,live ? 0x102770 : 0x181339);
        g_box(x+1,y+1,size-2,size-6,pulse ? G_WHITE : live ? 0x4caaff : 0x5863ae);
        g_box(x+3,y+4,size-6,size-9,pulse ? G_BLUE : live ? 0x153d9f : 0x282858);
        int cx=x+size/2,cy=y+size/2;
        g_rect(x+6,y+7,5,3,live ? 0x48c9fb : 0x6674aa);
        g_rect(x+size-11,y+size-12,5,3,0x12163d);
        for (int d=0; d<4; ++d) if (s->wires[i]&BIT(d)) {
            int dx=d==1 ? 1 : d==3 ? -1 : 0;
            int dy=d==2 ? 1 : d==0 ? -1 : 0;
            int endx=cx+dx*(size/2-2),endy=cy+dy*(size/2-2);
            g_line(cx,cy,endx,endy,12,G_INK);
            g_line(cx,cy,endx,endy,8,live ? 0x00aeae : 0x515894);
            g_line(cx,cy,endx,endy,4,wire);
            if (live) {
                int pos=11+(size/2-13)*((phase+i)%6)/5;
                g_rect(cx+dx*pos-2,cy+dy*pos-2,5,5,G_WHITE);
            }
        }
        if (i==s->root) {
            g_box(cx-17,cy-16,34,35,G_INK);
            g_box(cx-15,cy-15,30,31,0xff872a);
            g_box(cx-15,cy-15,30,27,G_GOLD);
            g_rect(cx-10,cy-14,20,3,G_WHITE);
            g_line(cx+3,cy-9,cx-5,cy,5,0x281758);
            g_line(cx-5,cy,cx+5,cy,5,0x281758);
            g_line(cx+5,cy,cx-3,cy+9,5,0x281758);
        } else if (!(s->wires[i]&(s->wires[i]-1))) lamp(cx,cy,live,(phase+i)%6);
        else {
            g_disc(cx,cy,11,G_INK);
            g_disc(cx,cy,9,live ? 0x0498c8 : 0x5f68ab);
            g_disc(cx,cy-1,7,wire);
            g_disc(cx,cy-1,4,live ? G_WHITE : 0x191343);
        }
    }
    const char *action=g->versus ? (g_ru()?"Сброс":"Reset") : (g_ru()?"Помощь":"Hint");
    rail(&s->t,s->turns,g_ru()?"ПОВОРОТЫ":"TURNS",action,s->used,g->versus?G_GOLD:G_MINT);
}
const game_def_t game_circuit = {
    "Circuit", "Цепь",
    "Tap to rotate the wires.\nLight every tile from the bolt.\nHint fixes one for 12 points.",
    "Поворачивай провода касанием.\nЗажги все клетки от молнии.\nПомощь стоит 12 очков.",
    G_MINT,circuit_icon,circuit_start,circuit_event,circuit_draw
};


// Parcel Cat. Sokoban-style play on a 6x5 warehouse. Each marked square
// needs a package. A floor tap takes a walk without disturbing any boxes.
typedef struct {
    uint32_t wall, boxes, marks;
    int cat, par;
} depot_t;
static const depot_t depots[ROUNDS]={
    {0x00000000,0x00004000,0x00010000,13,2},
    {0x00120000,0x00004000,0x00400000, 6,3},
    {0x04401020,0x00000080,0x00010000, 4,4},
    {0x00002808,0x00400080,0x00000404,27,4},
    {0x01900040,0x00400100,0x00000808,12,5},
    {0x04844800,0x00002400,0x00200010,28,6},
    {0x04040003,0x00000180,0x00408000,19,7},
    {0x01080801,0x00004400,0x00000006, 7,8},
    {0x000000a0,0x00408200,0x02000900, 4,8},
    {0x00100180,0x00288000,0x0200000c, 1,9}
};
typedef struct {
    uint32_t boxes;
    int cat,push;
} load_t;

typedef struct {
    touch_t t;
    uint32_t wall, marks;
    int flip, used;
    bool left;
    load_t current, history[128];
} parcel_t;
_Static_assert(sizeof(parcel_t) <= sizeof(((game_t*)0)->state), "Parcel state");

static int reflect(int pos, int flip)
{
    if (flip&1) pos+=5-2*(pos%6);
    if (flip&2) pos+=6*(4-2*(pos/6));
    return pos;
}

static void arrange(parcel_t *s,int level,int flip)
{
    const depot_t *map=&depots[level-1];
    memset(s,0,sizeof(*s));
    s->flip=flip;
    s->current.cat=reflect(map->cat,flip);
    s->left=(flip&1)!=0;
    for (int i=0;i<30;++i) {
        uint32_t flag=BIT(reflect(i,flip));
        if (map->wall&BIT(i)) s->wall |= flag;
        if (map->boxes&BIT(i)) s->current.boxes |= flag;
        if (map->marks&BIT(i)) s->marks |= flag;
    }
}

static void parcel_load(game_t *g)
{
    arrange((parcel_t*)g->state.data,g->level,g->level==1 ? 0 : g_rand(g,4));
}
static void parcel_start(game_t *g)
{
    g->level=g->versus ? 2+g_rand(g,5) : 1;
    parcel_load(g);
}

static bool floor_path(parcel_t *s, int tile)
{
    uint32_t blocked=s->wall|s->current.boxes;
    uint32_t wave=BIT(s->current.cat),seen=wave|blocked;
    while (wave) {
        int p=__builtin_ctz(wave);
        wave &= wave-1;
        if (p==tile) return true;
        for (int d=0;d<4;++d) {
            int n=step(p,d,6,5);
            if (n<0 || (seen&BIT(n))) continue;
            seen|=BIT(n);
            wave|=BIT(n);
        }
    }
    return false;
}
static void parcel_event(game_t *g,g_event_t e,int x,int y,int dt)
{
    parcel_t *s=(parcel_t*)g->state.data;
    if (!release(g,&s->t,e,x,y,dt,parcel_load)) return;
    int dx=x-s->t.x,dy=y-s->t.y;
    int old=s->current.cat,dir=-1;
    if (s->t.x>=RAIL) {
        if (abs(dx)>15 || abs(dy)>15 || x<RAIL) return;
        if (y>=134) arrange(s,g->level,s->flip);
        else if (y>=70 && s->used) {
            s->current=s->history[--s->used];
            flash(&s->t,s->current.cat);
        }
        if (g->versus) g->score=__builtin_popcount(s->current.boxes&s->marks);
        return;
    }
    int tile;
    if (abs(dx)>=16 || abs(dy)>=16) {
        dir=abs(dx)>abs(dy) ? (dx>0 ? 1 : 3) : (dy>0 ? 2 : 0);
        tile=step(old,dir,6,5);
    } else {
        if (x>=242 || y>=202 || x<2 || y<2) return;
        tile=(y-2)/40*6+(x-2)/40;
        if (tile==old) return;
        for (int d=0;d<4;++d) if (step(old,d,6,5)==tile) dir=d;
    }
    load_t next=s->current;
    flash(&s->t,-1);
    if (tile<0 || (s->wall&BIT(tile))) return;
    if (next.boxes&BIT(tile)) {
        if (dir<0) return;
        int n=step(tile,dir,6,5);
        if (n<0 || ((s->wall|next.boxes)&BIT(n))) return;
        next.boxes^=BIT(n)|BIT(tile);
        ++next.push;
        // Count actual pushes. Walking is free. Undo and Reset rescue a
        // blocked position but cannot erase the cost of a bad push.
        if (g->versus) ++g->out[0];
    } else if (dir<0 && !floor_path(s,tile)) return;
    if (s->used==128) {
        --s->used;
        memmove(s->history,s->history+1,s->used*sizeof(load_t));
    }
    s->history[s->used++]=s->current;
    if (tile%6!=old%6) s->left=tile%6<old%6;
    next.cat=tile;
    s->current=next;
    flash(&s->t,tile);
    if (g->versus) {
        g->score=__builtin_popcount(next.boxes&s->marks);
        if (next.boxes==s->marks) g->finish=2;
    } else if (next.boxes==s->marks) complete(g,&s->t,5*(next.push-depots[g->level-1].par));
}

static void crate(int x,int y,bool packed)
{
    int face=packed ? G_MINT : 0xffae62;
    g_box(x-16,y-16,32,33,packed ? 0x199579 : 0xbe6344);
    g_box(x-16,y-16,32,27,face);
    g_rect(x-4,y-16,8,11,packed ? G_WHITE : G_GOLD);
    if (packed) {
        g_line(x-7,y,x-2,y+5,4,G_INK);
        g_line(x-2,y+5,x+8,y-5,4,G_INK);
    } else {
        g_rect(x-11,y+1,12,7,G_WHITE);
        g_rect(x-9,y+3,8,2,G_INK);
    }
}

static void parcel_icon(int x,int y)
{
    crate(x+7,y+2,false);
    g_cat(x-10,y-3,1,CAT_LEAP,false);
}
static void cargo(int x,int y,bool packed)
{
    // Tape across both faces, a perforated label and one folded corner.
    g_box(x-17,y-13,34,32,0x140e2b);
    g_box(x-17,y-17,34,33,packed ? 0x007878 : 0xbc4e30);
    g_box(x-17,y-17,34,14,packed ? 0x91ffe1 : 0xffda83);
    g_rect(x-17,y-6,32,18,packed ? G_MINT : 0xff9347);
    g_rect(x-16,y-6,2,18,packed ? G_WHITE : 0xffbd6c);
    g_rect(x-4,y-17,8,11,packed ? G_WHITE : G_GOLD);
    g_rect(x-4,y-6,8,7,packed ? 0x12b189 : 0xd14d3a);
    if (packed) {
        g_line(x-8,y+1,x-2,y+7,4,G_INK);
        g_line(x-2,y+7,x+9,y-4,4,G_INK);
    } else {
        g_rect(x-12,y+2,13,9,G_WHITE);
        for (int k=0;k<4;++k) g_rect(x-10+3*k,y+4,1+(k%2),5,G_INK);
        g_rect(x+8,y+6,5,4,0xad3b29);
        g_rect(x+4,y+8,4,2,0xad3b29);
    }
}

static void parcel_draw(const game_t *g)
{
    const parcel_t *s=(const parcel_t*)g->state.data;
    const int beat=(g->ms/230)%6;
    // An oak loading dock at dusk. The lamps at the perimeter indicate
    // the ends of the lanes without resembling obstacles.
    g_box(1,1,242,202,0x19122b);
    for (int i=0;i<30;++i) {
        int x=22+40*(i%6), y=22+40*(i/6);
        if (s->wall&BIT(i)) {
            g_box(x-20,y-20,40,40,0x100b2e);
            g_box(x-19,y-19,38,35,0x174094);
            g_box(x-19,y-19,38,21,G_BLUE);
            g_rect(x-16,y-17,32,3,G_SKY);
            g_rect(x-17,y-4,34,10,G_INK);
            for (int k=0;k<3;++k) g_line(x-13+k*10,y+4,x-7+k*10,y-3,4,0xffa442);
            g_rect(x-15,y+10,4,3,G_AQUA);g_rect(x+11,y+10,4,3,G_AQUA);
            continue;
        }
        int c=((i+i/6)&1) ? 0x483563 : 0x553d69;
        g_box(x-19,y-19,38,38,0x302040);
        g_box(x-19,y-19,38,35,c);
        g_rect(x-16,y-18,32,2,0x80608a);
        g_rect(x-18,y,36,1,0x33254c);
        g_rect(x-17,y+1,34,1,0x6e507d);
        for (int k=0;k<2;++k) {
            int d=(i*11+k*9)%14;
            g_rect(x-12+d,y-8+k*17,7+d/3,2,0x38274f);
            g_rect(x-15+30*k,y-12+k*23,2,2,0xa88892);
        }
        if (i<6 || i>=24) {
            int line=y+(i<6 ? -18 : 15);
            g_rect(x-10,line,20,3,0x19112e);
            g_rect(x-7,line,14,2,i%6==beat ? G_AQUA : 0x7c96c5);
        }
        if (s->marks&BIT(i)) {
            g_box(x-19,y-19,38,38,0xe77334);
            g_box(x-19,y-19,38,34,G_GOLD);
            g_box(x-16,y-16,32,28,0x46205d);
            int top=y-3+(beat<3 ? 0 : 2);
            for (int k=-12;k<=12;++k) {
                int m=abs(k);
                int w=m<4 ? 12-2*m : (12-m)/2;
                g_rect(x-w,top+k,2*w+1,1,k>2 ? 0xffa543 : G_GOLD);
            }
            glow(x,top,4,G_WHITE);
        }
    }
    int pos=s->current.cat,dx=0,dy=0,box=-1;
    if (s->t.flash && s->t.mark==pos && s->used) {
        const load_t *old=&s->history[s->used-1];
        int a=old->cat%6-pos%6,b=old->cat/6-pos/6;
        if (abs(a)+abs(b)==1) {
            int travel=30*(int)s->t.flash*(int)s->t.flash/(FLASH_MS*FLASH_MS);
            dx=a*travel;dy=b*travel;
            if (s->current.push>old->push) box=pos-a-6*b;
        }
    }
    for (int i=0;i<30;++i) if (s->current.boxes&BIT(i)) {
        int x=22+40*(i%6),y=22+40*(i/6);
        if (box==i) { x+=dx; y+=dy; }
        bool packed=(s->marks&BIT(i)) && (box!=i || (!dx && !dy));
        cargo(x,y,packed);
        if (packed) glow(x+10,y-11,beat<3 ? 6 : 3,G_WHITE);
    }
    int pet_x=22+40*(pos%6)+dx,pet_y=22+40*(pos/6)+dy;
    int pulse=s->t.flash ? s->t.mark<0 ? -1 : 1 : 0;
    g_box(pet_x-15,pet_y+9,30,9,0x251533);
    cat_pose_t pose=CAT_STAND;
    if (dx || dy) pose=s->t.flash>100 ? CAT_WALK_A : CAT_WALK_B;
    else if (s->t.delay) pose=CAT_SIT_HAPPY;
    else if (pulse<0) pose=CAT_SIT_WIDE;
    g_cat(pet_x,pet_y,2,pose,s->left);
    if (pulse<0) g_text(pet_x+11,pet_y-19,2,G_PINK,"!");
    // Point to the next square during a swipe, before committing the step.
    if (s->t.down && s->t.x<RAIL) {
        int dx=s->t.finger_x-s->t.x,dy=s->t.finger_y-s->t.y;
        if (abs(dx)>=16 || abs(dy)>=16) {
            int a=abs(dx)>abs(dy) ? (dx>0 ? 1 : -1) : 0;
            int b=a ? 0 : dy>0 ? 1 : -1;
            int x=22+40*(s->current.cat%6)+a*18,y=22+40*(s->current.cat/6)+b*18;
            int dir=a ? (a>0 ? 1 : 3) : (b>0 ? 2 : 0);
            int tile=step(s->current.cat,dir,6,5);
            if (tile>=0 && (s->current.boxes&BIT(tile))) tile=step(tile,dir,6,5);
            int c=tile<0 || ((s->current.boxes|s->wall)&BIT(tile)) ? G_PINK : G_MINT;
            for (int side=-1;side<=1;side+=2) {
                int tx=x-a*8+b*side*8,ty=y-b*8+a*side*8;
                g_line(x,y,tx,ty,7,G_INK);
                g_line(x,y,tx,ty,4,c);
            }
        }
    }
    int pushes=g->versus ? (int)g->out[0] : s->current.push;
    rail(&s->t,pushes,g_ru()?"ТОЛЧКИ":"PUSHES",g_ru()?"Сброс":"Reset",s->used,G_GOLD);
}
const game_def_t game_parcel={
    "Parcel Cat", "Кот-курьер",
    "Push boxes onto gold stars.\nTap the floor to walk.\nSwipe to push. Undo if stuck.",
    "Сдвинь коробки на звёзды.\nКасание пола ведёт кота.\nСмахни, чтобы толкнуть.",
    0xffae62,parcel_icon,parcel_start,parcel_event,parcel_draw
};
