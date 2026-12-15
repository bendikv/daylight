/* A glass ball, in screen pixels and seconds. The rim follows contact and
   keeps a short, independent afterglow for each of the last three impacts. */
#include "arcade_game.h"
#include <math.h>
#include <string.h>

enum { MID=180, RIM=159, BALL=39, LIMIT=RIM-BALL, DASHES=24, MAX_SPEED=1820,
       HIT_MS=360, HITS=3 };
typedef struct { float x,y; } vec_t;
typedef struct { vec_t normal; int ms, power; } hit_t;
typedef struct {
    vec_t p,v, finger, offset, impulse, trail[2];
    int trails;
    bool touching, held, struck, moved;
    uint32_t stamp;
    hit_t hit[HITS];
} orb_t;
_Static_assert(sizeof(orb_t) <= sizeof(((game_t *)0)->state), "Ball storage");

static vec_t sum(vec_t a,vec_t b) { return (vec_t){a.x+b.x,a.y+b.y}; }
static vec_t delta(vec_t a,vec_t b) { return (vec_t){a.x-b.x,a.y-b.y}; }
static vec_t scale(vec_t v,float k) { return (vec_t){v.x*k,v.y*k}; }
static float dot(vec_t a,vec_t b) { return a.x*b.x+a.y*b.y; }
static float sq(vec_t v) { return dot(v,v); }
static vec_t limited(vec_t v,float r)
{
    float d=sq(v);
    return d > r*r ? scale(v,r/sqrtf(d)) : v;
}
static int px(float a) { return (int)(MID+0.5f+a); }

static void begin(game_t *g)
{
    orb_t *b=(orb_t *)g->state.data;
    memset(b,0,sizeof(*b));
    b->v=(vec_t){187,324};
    g->dirty=true;
}

static void impact(orb_t *b, vec_t n, float speed)
{
    if (speed<84 || b->hit[0].ms>HIT_MS-68) return;
    memmove(b->hit+1,b->hit,(HITS-1)*sizeof(hit_t));
    int power=speed>1200 ? 4 : speed>790 ? 3 : speed>470 ? 2 : speed>260 ? 1 : 0;
    b->hit[0]=(hit_t){n,HIT_MS,power};
    g_chime(30+power);
}

static void integrate(orb_t *b,vec_t force,int ms)
{
    /* At full fling the ball moves at most 7.3 px per integration step.
       Mirror the overshoot for a bounce. Settle into rolling contact for
       gentle pushes, so a sustained tilt cannot produce repeated ticks. */
    while (ms>0) {
        int slice=ms>4 ? 4 : ms;
        ms-=slice;
        float t=slice*.001f;
        vec_t v=limited(scale(sum(b->v,scale(force,t)),1.f-.36f*t),MAX_SPEED);
        vec_t p=sum(b->p,scale(v,t));
        float d=sq(p);
        if (d>LIMIT*LIMIT) {
            float r=sqrtf(d);
            vec_t n=scale(p,1.f/r);
            float outward=dot(v,n);
            float bounce=outward>62 ? .87f : 0;
            p=scale(n,LIMIT-(r-LIMIT)*bounce);
            if (outward>0) {
                impact(b,n,outward);
                v=delta(v,scale(n,(1.f+bounce)*outward));
                if (!bounce) {
                    v=scale(v,1.f-2.5f*t);
                    if (sq(v)<4.f && fabsf(n.x*force.y-n.y*force.x)<20.f) v=(vec_t){0};
                }
            }
        }
        b->p=p;
        b->v=v;
    }
    if (sq(force)==0 && sq(b->v)<6*6) b->v=(vec_t){0};
}

static void move(orb_t *b,vec_t at,uint32_t now)
{
    vec_t step=delta(at,b->finger);
    float d=sq(step);
    // A stationary tap on the glass can drift several pixels on lift.
    if (d<9.f || (!b->held && !b->moved && d<7*7)) return;
    unsigned ms=now-b->stamp;
    /* A paused finger may send no motion samples until the final flick.
       Don't divide a fresh throw by the entire time it was held. */
    unsigned sample=ms<16 ? 16 : (ms>55 && d>14*14) ? 55 : ms;
    vec_t v=limited(scale(step,1160.f/sample),MAX_SPEED);
    if (ms<90 && dot(b->impulse,v)>0) v=sum(scale(v,.72f),scale(b->impulse,.28f));
    b->impulse=v;
    if (b->held) {
        b->p=limited(sum(at,b->offset),LIMIT);
    } else if (!b->struck) {
        /* Swept contact also catches a stroke that passes right through
           the ball between two samples without either end touching it. */
        float u=dot(delta(b->p,b->finger),step)/d;
        vec_t near=sum(b->finger,scale(step,u<0 ? 0 : u>1 ? 1 : u));
        if (sq(delta(near,b->p))<=48*48) {
            b->v=v;
            b->struck=true;
        }
    }
    b->moved=true;
    b->stamp=now;
    b->finger=at;
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    orb_t *b=(orb_t *)g->state.data;
    if (e==G_TICK) {
        for (int i=0;i<HITS;++i) if (b->hit[i].ms>0) {
            b->hit[i].ms-=dt;
            g->dirty=true;
        }
        if (b->held) return;
        if (sq(b->v)>530*530) {
            b->trail[1]=b->trail[0];
            b->trail[0]=b->p;
            if (b->trails<2) b->trails++;
        } else if (b->trails) {
            b->trails=0; g->dirty=true;
        }
        vec_t force={0};
        if (b->touching && !b->struck) {
            force=limited(scale(delta(b->finger,b->p),15.f),1900.f);
        } else if (g->tilt) {
            vec_t gravity={g->tilt_x,g->tilt_y};
            if (sq(gravity)>30*30) force=scale(limited(gravity,1000.f),2.45f);
        }
        vec_t old=b->p;
        integrate(b,force,dt);
        if (px(old.x)!=px(b->p.x) || px(old.y)!=px(b->p.y)) g->dirty=true;
        return;
    }
    vec_t at={x-MID,y-MID};
    if (e==G_DOWN) {
        b->touching=true;
        b->struck=b->moved=false;
        b->impulse=(vec_t){0};
        b->offset=delta(b->p,at);
        b->held=sq(b->offset)<=52*52;
        if (b->held) { b->v=(vec_t){0}; b->trails=0; }
        b->finger=at;
        b->stamp=g->ms;
    } else if (e==G_CANCEL) {
        b->touching=b->held=false;
    } else if (b->touching) {
        move(b,at,g->ms);
        if (e==G_UP) {
            if (b->held) b->v=(g->ms-b->stamp<95 ? b->impulse : (vec_t){0});
            else if (!b->moved && g->ms-b->stamp<220)
                b->v=limited(scale(delta(at,b->p),8.f),1080.f);
            b->touching=b->held=false;
        }
    }
    g->dirty=true;
}

/* A compressed impact ellipse keeps its area and stays tangent to the
   struck segment. Each scanline has one span, even on oblique impacts. */
static void glow(const orb_t *b)
{
    static const unsigned colors[]={0x03112b,0x052756,0x105590,0x5ecfff,0xe2fcff,0xf9ffff};
    static const int sizes[]={47,44,42,40,39,37};
    const hit_t *h=b->hit;
    int age=HIT_MS-h->ms;
    float squeeze=age<90 && !b->held ? (.065f+.03f*h->power)*(90-age)/90 : 0;
    int cx=px(b->p.x),cy=px(b->p.y);
    if (squeeze>0) {
        float a=1.f-squeeze, c=1.f/a;
        float yy=a*a*h->normal.y*h->normal.y + c*c*h->normal.x*h->normal.x;
        float slope=(a*a-c*c)*h->normal.x*h->normal.y/yy;
        float height=sqrtf(yy);
        cx=px(b->p.x+squeeze*BALL*h->normal.x);
        cy=px(b->p.y+squeeze*BALL*h->normal.y);
        for (int i=0;i<6;++i) {
            float r=height*sizes[i];
            for (int y=-(int)r;y<=(int)r;++y) {
                int x=(int)(cx+.5f+slope*y);
                int w=(int)(sqrtf(fmaxf(0,r*r-y*y))/yy+.5f);
                g_rect(x-w,cy+y,w*2+1,1,colors[i]);
            }
        }
    } else {
        for (int i=0;i<6;++i) g_disc(cx,cy,sizes[i],colors[i]);
    }
}

static void draw(const game_t *g)
{
    const orb_t *b=(const orb_t *)g->state.data;
    static const int blues[]={0x2b456b,0x345a85,0x3a68a6,0x457ac2,0x5394e7,0x65b8ff,0x86dfff,0xbbffff};
    /* Each 15 degree dash is a pair of chords centred on a unit normal. */
    vec_t n={1,0};
    for (int i=0;i<DASHES;++i) {
        float close=dot(b->p,n);
        int value=close>91 ? (int)((close-91)*.18f) : 0;
        for (int j=0;j<HITS;++j) {
            const hit_t *h=b->hit+j;
            if (h->ms<=0) continue;
            float u=dot(h->normal,n);
            int light=(int)((u-.84f)*50*h->ms/HIT_MS);
            if (light>value) value=light;
        }
        if (value>7) value=7;
        for (int d=-1;d<=1;d+=2) {
            int x=px(n.x*158-d*17*n.y), y=px(n.y*158+d*17*n.x);
            g_line(x,y,px(n.x*RIM),px(n.y*RIM),value>3 ? 4 : value ? 3 : 2,blues[value]);
        }
        g_disc(px(n.x*157.64f-n.y*20.75f),px(n.y*157.64f+n.x*20.75f),1,blues[value<7 ? value+1 : 7]);
        n=(vec_t){n.x*.96592583f-n.y*.25881905f,n.x*.25881905f+n.y*.96592583f};
    }
    for (int j=0;j<HITS;++j) {
        const hit_t *h=b->hit+j;
        int age=HIT_MS-h->ms;
        if (age>=215) continue;
        float k=age/215.f;
        float length=(13.f+1.7f*h->power)*(1.f-k);
        vec_t base=scale(h->normal,RIM-2);
        for (int i=-3;i<=3;++i) {
            static const float axial[]={1,.92388f,.707107f,.38268f};
            static const float side[]={0,.38268f,.707107f,.92388f};
            int ray=i<0 ? -i : i;
            vec_t v=sum(scale(h->normal,-axial[ray]),
                        scale((vec_t){-h->normal.y,h->normal.x},side[ray]*(i<0 ? -1 : 1)));
            vec_t a=sum(base,scale(v,3+33*k));
            vec_t z=sum(a,scale(v,length));
            g_line(px(a.x),px(a.y),px(z.x),px(z.y),k<.48f ? 4 : 3,blues[7-(int)(k*6)]);
        }
    }
    // Retain the two actual positions so a ricochet leaves a bent trail.
    for (int j=b->trails-1;j>=0;--j) {
        vec_t t=b->trail[j];
        g_disc(px(t.x),px(t.y),BALL-3-j*5,j ? 0x0f1844 : 0x30398e);
        g_disc(px(t.x),px(t.y),BALL-6-j*5,j ? 0x222362 : 0x7663df);
    }
    glow(b);
}

static void icon(int x,int y)
{
    g_disc(x,y,20,0x4884c6);
    g_disc(x,y,18,G_NAVY);
    for (int i=-1;i<=1;++i) g_line(x+12,y-11,x+6+i*5,y-12+(i+1)*4,2,0x8adfff);
    g_disc(x-4,y+4,11,0x1654aa);
    g_disc(x-4,y+4,9,0x62daff);
    g_disc(x-4,y+4,8,G_WHITE);
}

const game_def_t fidget_ball={
    "Glow Ball", "Шарик",
#ifdef CONFIG_DAYLIGHT_EMODOT
    "Flick or tap to throw.\nTilt to roll the ball.",
    "Смахни или коснись для броска.\nНаклони, чтобы катить.",
#else
    "Tap to aim or flick to throw.\nHold the ball to catch it.",
    "Коснись цели или брось свайпом.\nУдерживай шарик, чтобы поймать.",
#endif
    0x72dcff,icon,begin,event,draw
};
