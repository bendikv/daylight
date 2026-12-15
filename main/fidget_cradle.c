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
    unsigned stamp;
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
        c->stamp=g->ms;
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
            a->angle=asinf((float)dx/LENGTH);
        }
        if (e==G_UP) {
            if (!c->moved && !c->caught && g->ms-c->stamp<300)
                a->speed=5.6f*REACH/LENGTH;
            else if (span(a->angle)<3) *a=(swing_t){0};
            c->held=-1;
        }
    }
    g->dirty=true;
}

static void pearl(int x,int y,bool held,bool hit)
{
    int h=R/3;
    if (held || hit) {
        g_disc(x,y,R+2,held ? 0x4bcfff : 0xff8eb6);
        g_disc(x,y,R,G_WHITE);
    } else g_disc(x,y,R,0x742d63);
    g_disc(x,y,R-1,0xe385ac);
    g_disc(x,y-2,R-3,0xffb6c9);
    g_disc(x-1,y-h/2,R-h,hit ? G_WHITE : 0xffdae1);
    g_rect(x-h-2,y-h-2,h+1,3,G_WHITE);
    g_rect(x-h-2,y-h+1,3,2,G_WHITE);
    g_rect(x+2,y+R-4,h,2,0xffdaef);
}

static void draw(const game_t *g)
{
    const cradle_t *c=(const cradle_t *)g->state.data;
    int half=3*STEP;
    g_box(CX-half,TOP-7,2*half,10,0x26365a);
    g_rect(CX-half+3,TOP-5,2*half-6,2,0x939cbb);
    g_rect(CX-half+6,TOP-5,half-8,2,0xd1ddf9);
    for (int i=-2;i<=2;i++) {
        int sx=CX+i*STEP, side=i>0, dir=side ? 1 : -1;
        const swing_t *a=&c->arm[side];
        bool active=abs(i)>2-a->count;
        int dx=active ? span(a->angle) : 0;
        int x=sx+dir*dx, y=BASE-rise(dx);
        bool held=active && c->held==side;
        int pulse=FLASH-c->flash-(2+(c->source ? -i : i))*21;
        bool hit=pulse>=0 && pulse<58;
        int wire=held ? G_AQUA : hit ? 0xffc7dc : 0x8192bf;
        if (dx) g_line(sx,TOP,x,y,1,wire);
        else g_rect(sx,TOP,1,LENGTH,wire);
        g_disc(sx,TOP,4,0x384475);
        g_disc(sx,TOP,2,held ? G_AQUA : 0xdfeaff);
        if (active && !held && fabsf(a->speed)>1.f && abs(i)==2) {
            for (int k=1;k<=4;k++) {
                int past=dx-(int)(k*a->speed*LENGTH*.022f);
                if (past>0 && past<=REACH)
                    g_disc(sx+dir*past,BASE-rise(past),5-k,k<3 ? 0x803763 : 0x442444);
            }
        }
        pearl(x,y,held,hit);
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
