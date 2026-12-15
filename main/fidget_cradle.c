// Equal balls on parallel strings. The outer one or two on each side
// travel as a group until they meet the stationary row at the bottom.
#include "arcade_game.h"
#include <math.h>
#include <stdlib.h>

#ifdef CONFIG_DAYLIGHT_EMODOT
enum { CX=180, TOP=68, LENGTH=143, R=18, REACH=84 };
#else
enum { CX=160, TOP=35, LENGTH=119, R=12, REACH=54 };
#endif
enum { BASE=TOP+LENGTH, STEP=2*R, FLASH=150 };
typedef struct {
    float angle, speed;
    int count; // zero at rest
} swing_t;
typedef struct {
    swing_t arm[2];
    int held, down, offset;
    unsigned stamp, sample;
    float flick;
    bool moved, caught;
    int flash, source;
} cradle_t;
_Static_assert(sizeof(cradle_t)<=sizeof(((game_t *)0)->state),"cradle state");

static void start(game_t *g)
{
    cradle_t *c=(cradle_t *)g->state.data;
    *c=(cradle_t){.held=-1};
    g->dirty=true;
}

// At most 36 degrees of travel. The cubic is within a pixel over the arc.
static int span(float a)
{
    return (int)(LENGTH*a*(1.f-a*a/6.f)+.5f);
}

static int rise(int dx)
{
    return LENGTH-(int)(sqrtf((float)(LENGTH*LENGTH-dx*dx))+.5f);
}

static void advance(cradle_t *c,int side,float dt)
{
    swing_t *a=&c->arm[side], *b=&c->arm[1-side];
    float t=a->angle;
    // Semi-implicit steps. sqrt(g/L) = 6.4 rad/s gives a half-second
    // between impacts. Lose a little energy to air and to each click.
    a->speed-=(40.96f*t*(1.f-t*t/6.f)+.10f*a->speed)*dt;
    a->angle+=a->speed*dt;
    if (a->angle>0 || a->speed>=0) return;
    // If the far end is already moving or pinned under a finger, the
    // incoming balls rebound. Otherwise momentum passes through the row.
    swing_t outgoing={-a->angle*.91f,-a->speed*.91f,a->count};
    *a=(swing_t){0};
    if (outgoing.speed<.20f) return;
    if (b->count || c->held==1-side) *a=outgoing;
    else *b=outgoing;
    if (c->flash<=FLASH-70) {
        c->flash=FLASH;
        c->source=side;
        g_chime(50);
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    cradle_t *c=(cradle_t *)g->state.data;
    if (e==G_TICK) {
        if (c->flash>0) {
            c->flash=c->flash>dt ? c->flash-dt : 0;
            g->dirty=true;
        }
        while (dt>0) {
            bool left=c->arm[0].count && c->held!=0;
            bool right=c->arm[1].count && c->held!=1;
            if (!left && !right) break;
            int ms=dt>8 ? 8 : dt;
            // A new outgoing arm only starts moving on the next step.
            if (left) advance(c,0,ms*.001f);
            if (right) advance(c,1,ms*.001f);
            dt-=ms;
            g->dirty=true;
        }
        return;
    }
    if (e==G_DOWN) {
        if (y<TOP || y>BASE+3*R) return;
        c->held=x<CX ? 0 : 1;
        swing_t *a=&c->arm[c->held];
        c->caught=a->count!=0;
        if (!a->count) a->count=abs(x-CX)>=3*R ? 1 : 2;
        a->speed=0;
        c->offset=span(a->angle);
        c->down=x;
        c->sample=c->stamp=g->ms;
        c->flick=0;
        c->moved=false;
        g->dirty=true;
        return;
    }
    if (c->held<0) return;
    swing_t *a=&c->arm[c->held];
    if (e==G_CANCEL) {
        *a=(swing_t){0};
        c->held=-1;
    } else {
        int pull=(x-c->down)*(c->held ? 1 : -1);
        if (abs(pull)>5) c->moved=true;
        if (c->moved) {
            int dx=c->offset+pull;
            dx=dx<0 ? 0 : dx>REACH ? REACH : dx;
            float angle=asinf((float)dx/LENGTH);
            unsigned elapsed=g->ms-c->sample;
            if (elapsed>=12 && fabsf(angle-a->angle)>.012f) {
                // Measure only actual motion. Pausing before release removes
                // the throw, while a flick preserves its direction.
                c->flick=(angle-a->angle)*1000.f/elapsed;
                c->sample=g->ms;
            }
            a->angle=angle;
        }
        if (e==G_UP) {
            if (!c->moved && !c->caught && g->ms-c->stamp<300)
                a->speed=5.6f*REACH/LENGTH;
            else if (span(a->angle)<3) *a=(swing_t){0};
            else if (g->ms-c->sample<82 && fabsf(c->flick)>.42f) {
                // Limit release energy by the headroom left at the screen edge.
                int dx=span(a->angle);
                float speed=sqrtf(74.f*(rise(REACH)-rise(dx))/LENGTH);
                a->speed=fminf(speed,fmaxf(-speed,c->flick));
            }
            c->held=-1;
        }
    }
    g->dirty=true;
}

static void pearl(int x,int y,bool held,bool hit)
{
    int h=R/3;
    if (held || hit) g_disc(x,y,R+2,held ? G_AQUA : 0xff6b99);
    g_disc(x,y,R,hit ? G_WHITE : 0x552659);
    g_disc(x,y,R-1,hit ? 0xffebbc : 0xff82af);
    g_disc(x,y+1,R-3,hit ? 0xff8091 : 0xc93474);
    g_disc(x-1,y-2,R-4,hit ? 0xffbcaa : 0xff6894);
    g_disc(x-1,y-h,R-h-1,hit ? 0xfff6d0 : 0xffbdd3);
    // Window reflection at the top left, pink bounce light underneath.
    g_box(x-h-3,y-h-3,h+2,h-1,G_WHITE);
    g_rect(x+1,y-h-3,2,h-2,G_WHITE);
    g_rect(x+h+1,y+2,3,3,0xffbbda);
    g_rect(x-h/2,y+R-4,h,2,0xff95bd);
}

static void draw(const game_t *g)
{
    const cradle_t *c=(const cradle_t *)g->state.data;
    int half=3*STEP, floor=BASE+3*R;
    // A polished rail and a dark glass plinth. The moving shadows under
    // the balls show height even when a finger covers the lifted pair.
    int w=half+R;
    g_box(CX-w,floor-6,2*w,17,0x1a2b58);
    g_box(CX-w+1,floor-8,2*w-2,13,0x3657a4);
    g_box(CX-w+4,floor-7,2*w-8,10,0x193975);
    g_rect(CX-w+6,floor+4,w-9,1,G_AQUA);
    g_rect(CX+3,floor+4,w-9,1,0x9d7aff);
    g_box(CX-half,TOP-11,2*half,16,0x1b2858);
    g_box(CX-half+1,TOP-11,2*half-2,11,0x4e64a5);
    g_rect(CX-half+4,TOP-10,2*half-8,3,0x93c3ff);
    g_rect(CX-half+8,TOP-10,half-8,2,G_WHITE);
    for (int dir=-1;dir<=1;dir+=2)
        g_rect(CX+dir*(half-9)-2,TOP-4,4,4,G_GOLD);
    for (int i=-2;i<=2;i++) {
        int sx=CX+i*STEP, side=i>0, dir=side ? 1 : -1;
        const swing_t *a=&c->arm[side];
        bool active=abs(i)>2-a->count;
        int dx=active ? span(a->angle) : 0;
        int x=sx+dir*dx, y=BASE-rise(dx);
        bool held=active && c->held==side;
        int pulse=FLASH-c->flash-(2+(c->source ? -i : i))*21;
        bool hit=pulse>=0 && pulse<58;
        int wire=held ? G_AQUA : hit ? 0xffc7dc : 0x859ed8;
        int shadow=CX+(x-CX)*2/3;
        g_rect(shadow-R+1,floor-4,2*R-2,4,0x0c183f);
        g_rect(shadow-R/2,floor-4,R,2,dx>R ? 0x36386e : hit ? 0xff97bb : 0x8c487e);
        // Tensioned pairs attach at either side of each bearing.
        g_line(sx-R/2,TOP,x,y,1,0x4c5793);
        g_line(sx+R/2,TOP,x,y,1,wire);
        g_rect(sx-R/2-1,TOP-3,R+3,3,0x202953);
        g_rect(sx-R/2-1,TOP-2,3,4,wire);
        g_rect(sx+R/2-1,TOP-2,3,4,wire);
        if (held && abs(i)==2) for (int k=6;k<dx-R;k+=8)
            g_disc(sx+dir*k,BASE-rise(k),1,0x62ddfc);
        if (active && !held && fabsf(a->speed)>1.f && abs(i)==2) {
            for (int k=1;k<=4;k++) {
                int past=dx-(int)(k*a->speed*LENGTH*.022f);
                if (past>0 && past<=REACH)
                    g_disc(sx+dir*past,BASE-rise(past),5-k,k<3 ? 0x803763 : 0x442444);
            }
        }
        pearl(x,y,held,hit);
        if (hit) {
            int ly=y-R-4-pulse/6;
            g_rect(x-1,ly-4,3,6,G_GOLD);
            g_rect(x-R/2,ly,3,3,0xff8eb6);
            g_rect(x+R/2-2,ly,3,3,0xff8eb6);
        }
    }
}

static void icon(int cx,int cy)
{
    g_rect(cx-20,cy-15,40,3,0xb5bfe3);
    for (int i=-2;i<=2;i++) {
        int x=cx+i*7, dx=i==-2 ? -6 : 0, y=cy+(dx ? 6 : 10);
        g_line(x,cy-12,x+dx,y,1,0x8091b6);
        g_disc(x+dx,y,3,0xffadc9);
        g_rect(x+dx-1,y-2,2,2,G_WHITE);
    }
}

const game_def_t fidget_cradle={
    "Cradle","Маятник",
    "Pull a ball and let go.\nPull the second for two.\nHold to catch a ball.",
    "Потяни и отпусти один\nили два шара. Лови их\nпальцем на лету.",
    0xffadc9,icon,start,event,draw
};
