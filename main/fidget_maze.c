/* Gravity marble maze. Each gap has two rounded wall ends. The same
   endpoints drive the collision surface and the illuminated stroke. */
#include "arcade_game.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MID=180, MARBLE=10, CONTACT=MARBLE+2, GOAL=15, WALLS=5, PULSE_MS=1000 };
typedef struct { float x,y; } vec_t;
typedef struct {
    int radius;
    vec_t a,b;     /* clockwise from a to b is open; zero for a solid ring */
    unsigned color;
} wall_t;
typedef struct {
    vec_t p,v,point,contact;
    wall_t ring[WALLS];
    bool steering;
    int pulse, tick_ms,roll;
} maze_t;
_Static_assert(sizeof(maze_t) <= sizeof(((game_t *)0)->state), "Maze storage");

static vec_t scale(vec_t v,float s) { return (vec_t){v.x*s,v.y*s}; }
static vec_t sum(vec_t a,vec_t b) { return (vec_t){a.x+b.x,a.y+b.y}; }
static vec_t sub(vec_t a,vec_t b) { return (vec_t){a.x-b.x,a.y-b.y}; }
static float dot(vec_t a,vec_t b) { return a.x*b.x+a.y*b.y; }
static float square(vec_t v) { return dot(v,v); }
static float cross(vec_t a,vec_t b) { return a.x*b.y-a.y*b.x; }
static int px(float d) { return (int)(MID+.5f+d); }
static vec_t limit(vec_t v,float cap)
{
    float d=square(v);
    return d>cap*cap ? scale(v,cap/sqrtf(d)) : v;
}
static bool inside_gate(const wall_t *w,vec_t p)
{
    return cross(w->a,p)>0 && cross(p,w->b)>0;
}
static wall_t gate(int radius,vec_t dir,int half_width,unsigned color)
{
    vec_t offset={-dir.y*half_width,dir.x*half_width};
    vec_t mid=scale(dir,sqrtf(radius*radius-half_width*half_width));
    return (wall_t){radius,sub(mid,offset),sum(mid,offset),color};
}

static void begin(game_t *g)
{
    maze_t *m=(maze_t *)g->state.data;
    memset(m,0,sizeof(*m));
    m->ring[0]=(wall_t){159,{0,0},{0,0},0x5487dd};
    m->ring[1]=gate(130,(vec_t){0,-1},43,0x62baff);
    m->ring[2]=gate(101,(vec_t){0,1},41,0x77ccff);
    m->ring[3]=gate(73,(vec_t){.9238795f,-.3826834f},30,0x74d8ff);
    m->ring[4]=gate(45,(vec_t){-1,0},26,0x87e5ff);
    m->p=(vec_t){-9,-145};
    m->v=(vec_t){195,146};
    g->dirty=true;
}

static void step(maze_t *m,vec_t acceleration,float drag,float dt)
{
    m->v=limit(scale(sum(m->v,scale(acceleration,dt)),1-drag*dt),650.f);
    vec_t p=sum(m->p,scale(m->v,dt));
    float radius=sqrtf(square(p));
    for (int i=0;i<WALLS;++i) {
        const wall_t *w=m->ring+i;
        float d=radius-w->radius;
        if (fabsf(d)>=CONTACT) continue;
        vec_t n;
        if (inside_gate(w,p)) {
            vec_t a=sub(p,w->a), b=sub(p,w->b);
            vec_t near=square(a)<square(b) ? a : b;
            d=sqrtf(square(near));
            if (d>=CONTACT) continue;
            n=d>.001f ? scale(near,1.f/d) : scale(p,-1.f/radius);
        } else {
            n=scale(p,(d<0 ? -1.f : 1.f)/radius);
            d=fabsf(d);
        }
        p=sum(p,scale(n,CONTACT-d));
        float into=-dot(n,m->v);
        if (into>0) {
            /* Keep tangential speed while rolling. A hard hit gets a
               small bounce, but continuous contact must remain quiet. */
            m->v=sum(m->v,scale(n,into*(into>65 ? 1.46f : 1.f)));
            if (into>65 && m->tick_ms<=0) {
                m->contact=sub(p,scale(n,MARBLE));
                g_chime(35);
                m->tick_ms=78;
            }
        }
        /* The distance between adjacent walls exceeds two clearances. */
        break;
    }
    m->p=p;
    if (square(p)<=GOAL*GOAL) {
        m->pulse=PULSE_MS;
        m->v=(vec_t){0};
        m->steering=false;
        g_chime(36);
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    maze_t *m=(maze_t *)g->state.data;
    if (m->pulse>0) {
        if (e==G_TICK) {
            m->pulse-=dt;
            if (m->pulse<=0) begin(g);
            else m->p=scale(m->p,1.f-.017f*dt);
            g->dirty=true;
        }
        return;
    }
    if (e==G_DOWN) m->steering=true;
    if (e==G_UP || e==G_CANCEL) m->steering=false;
    if (e==G_MOVE || e==G_DOWN) m->point=(vec_t){x-MID,y-MID};
    if (e!=G_TICK) return;

    if (m->tick_ms>0) {
        m->tick_ms-=dt;
        g->dirty=true;
    }
    vec_t gravity={0};
    if (g->tilt) {
        vec_t tilt={g->tilt_x,g->tilt_y};
        if (square(tilt)>28*28) gravity=scale(limit(tilt,1000.f),2.55f);
    }
    vec_t old=m->p;
    /* At 650 px/s, 4 ms steps travel at most 2.6 px, well below both
       the marble diameter and the radius of a rounded gate contact. */
    while (dt>0 && !m->pulse) {
        int slice=dt>4 ? 4 : dt;
        dt-=slice;
        vec_t acceleration=m->steering ? limit(scale(sub(m->point,m->p),46.f),2500.f) : gravity;
        step(m,acceleration,m->steering ? 9.f : 1.05f,slice*.001f);
    }
    if (!m->steering && !square(gravity) && square(m->v)<2*2) m->v=(vec_t){0};
    // Roll a bright stripe over the metal as the marble travels.
    m->roll=(m->roll+px(m->p.x)-px(old.x)+px(m->p.y)-px(old.y)+720)%16;
    if (m->pulse || px(m->p.x)!=px(old.x) || px(m->p.y)!=px(old.y)) g->dirty=true;
}

/* Integer circle spans avoid trig and big temporary textures. Each gate
   cuts only one end of a half-scanline. The two most distant points are
   tested first so wide spans need no per-pixel clipping. */
static void arc_span(const wall_t *w,int x,int end,int y,int color)
{
    if (x>end) return;
    if (inside_gate(w,(vec_t){x,y})) {
        if (inside_gate(w,(vec_t){end,y})) return;
        do { ++x; } while (inside_gate(w,(vec_t){x,y}));
    } else if (inside_gate(w,(vec_t){end,y})) {
        do { --end; } while (inside_gate(w,(vec_t){end,y}));
    }
    g_rect(MID+x,MID+y,end-x+1,1,color);
}

static void arc(const wall_t *w,int width,int color)
{
    int inner=w->radius-width,outer=w->radius+width;
    int near=inner-1,far=outer;
    for (int y=0;y<=outer;++y) {
        while (far*far+y*y>outer*outer) --far;
        while (near>=0 && near*near+y*y>=inner*inner) --near;
        for (int side=1;side>=-1;side-=2) {
            arc_span(w,-far,-near-1,y*side,color);
            arc_span(w,near+1,far,y*side,color);
            if (!y) break;
        }
    }
    if (w->a.x || w->a.y) {
        g_disc(px(w->a.x),px(w->a.y),width,color);
        g_disc(px(w->b.x),px(w->b.y),width,color);
    }
}

static void draw(const game_t *g)
{
    const maze_t *m=(const maze_t *)g->state.data;
    int wave=(PULSE_MS-m->pulse)/5;
    g_disc(MID,MID,157,0x060d25);
    static const int rim[]={0,33,64,93,118,139,154,164,167,164,154,139,118,93,64,33};
    for (int i=0;i<32;i++) {
        int x=MID+((i+8)%32<16?1:-1)*rim[(i+8)%16];
        int y=MID+(i<16?1:-1)*rim[i%16];
        if (y<332 || abs(x-MID)>48) g_disc(x,y,i%4?1:2,i%4?0x254177:0x4685c8);
    }
    for (int i=0;i<WALLS;++i) {
        const wall_t *w=m->ring+i;
        int hot=m->pulse && wave>w->radius-17 && wave<w->radius+17;
        arc(w,5,hot ? 0x184c7f : 0x031125);
        arc(w,3,hot ? 0x49a5fa : 0x17467b);
        arc(w,2,hot ? G_WHITE : w->color);
    }
    // Mark only the next opening, so the route is readable behind a thumb.
    if (!m->pulse) for (int i=1;i<WALLS;++i) {
        const wall_t *w=&m->ring[i];
        if (square(m->p)<w->radius*w->radius) continue;
        vec_t ends[]={w->a,w->b};
        for (int j=0;j<2;j++) {
            g_disc(px(ends[j].x),px(ends[j].y),4,0x255aaa);
            g_disc(px(ends[j].x),px(ends[j].y),2,G_GOLD);
        }
        break;
    }
    g_disc(MID,MID,19,0x081d45);
    g_disc(MID,MID,16,0x467dd7);
    g_disc(MID,MID,12,0x071032);
    g_disc(MID,MID,5,G_GOLD);
    if (m->tick_ms>0) {
        int x=px(m->contact.x), y=px(m->contact.y), d=(78-m->tick_ms)/6;
        g_disc(x,y,2+m->tick_ms/18,G_AQUA);
        for (int k=-1;k<=1;k+=2) {
            g_rect(x+d*k,y-1,2,3,G_WHITE);
            g_rect(x-1,y+d*k,3,2,G_WHITE);
        }
    }
    int x=px(m->p.x),y=px(m->p.y);
    g_disc(x+2,y+3,11,0x020311);
    g_disc(x,y,MARBLE,0x5278ca);
    g_disc(x-1,y-1,9,0xbdefff);
    g_disc(x-1,y+1,7,0x4eaaf5);
    g_disc(x-1,y+2,5,0x2142b1);
    int band=m->roll-8;
    int reach=8-abs(band)/2;
    g_line(x-reach,y+band,x+reach,y+band/2,2,0x72edff);
    g_disc(x-3,y-4,4,G_WHITE);
    g_rect(x+4,y+4,3,2,G_WHITE);
    if (m->pulse && wave>13 && wave<=163) {
        wall_t ripple={wave,{0,0},{0,0},0};
        arc(&ripple,1,0x98efff);
    }
}

static void icon(int x,int y)
{
    g_disc(x,y,20,0x619cff);
    g_disc(x,y,18,G_NAVY);
    g_disc(x,y,14,0x78ccff);
    g_disc(x,y,12,G_NAVY);
    g_disc(x,y,8,0x96eaff);
    g_disc(x,y,6,G_NAVY);
    g_rect(x-5,y-15,10,5,G_NAVY);
    g_rect(x+4,y-3,6,7,G_NAVY);
    g_disc(x-11,y+10,5,0x2565ab);
    g_disc(x-11,y+10,4,G_WHITE);
}

const game_def_t fidget_maze={
    "Ring Maze","Лабиринт",
#ifdef CONFIG_DAYLIGHT_EMODOT
    "Tilt or hold to guide the ball\nthrough the gaps to the center.",
    "Наклоняй или веди пальцем\nшарик сквозь щели к центру.",
#else
    "Hold ahead of the marble.\nGuide it through each opening\nto reach the center.",
    "Веди пальцем перед шариком.\nПройди через все проёмы\nк центру.",
#endif
    0x74d8ff,icon,begin,event,draw
};
