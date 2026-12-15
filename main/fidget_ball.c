/* A glass ball, in screen pixels and seconds. The rim follows contact and
   keeps a short, independent afterglow for each of the last three impacts. */
#include "arcade_game.h"
#include <math.h>
#include <string.h>

enum { MID=180, RIM=159, BALL=39, LIMIT=RIM-BALL, DASHES=24, MAX_SPEED=1820,
       HIT_MS=360, HITS=3, TRAILS=6 };
typedef struct { float x,y; } vec_t;
typedef struct { vec_t normal; int ms, power; } hit_t;
typedef struct {
    vec_t p,v, finger, offset, impulse, trail[TRAILS];
    int trails, contact;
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
    // Save the outgoing velocity at impact, spending part of one frame
    // in compression. Even a fast fling visibly reaches the sounding wall.
    b->contact=16+4*power;
    g_chime(30+power);
}

static void integrate(orb_t *b,vec_t force,int ms)
{
    /* At full fling the ball moves at most 7.3 px per integration step.
       Softer contacts lose more energy. Settle into rolling contact for
       gentle pushes, so a sustained tilt cannot produce repeated ticks. */
    while (ms>0) {
        int slice=ms>4 ? 4 : ms;
        ms-=slice;
        if (b->contact) {
            int still=b->contact<slice ? b->contact : slice;
            b->contact-=still;
            slice-=still;
            if (!slice) continue;
        }
        float t=slice*.001f;
        vec_t v=limited(scale(sum(b->v,scale(force,t)),1.f-.36f*t),MAX_SPEED);
        vec_t p=sum(b->p,scale(v,t));
        float d=sq(p);
        if (d>LIMIT*LIMIT) {
            float r=sqrtf(d);
            vec_t n=scale(p,1.f/r);
            float outward=dot(v,n);
            float bounce=outward<84 ? 0.f : outward>=840 ? .9f : .58f+outward*.00038f;
            p=scale(n,LIMIT);
            if (outward>0) {
                impact(b,n,outward);
                v=delta(v,scale(n,(1.f+bounce)*outward));
                if (bounce) v=scale(v,.985f);
                else {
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
        vec_t target=sum(at,b->offset), next=limited(target,LIMIT);
        // A deliberate knock while dragging should sound before release.
        // Staying pressed against the glass or sliding along it stays quiet.
        if (sq(b->p)<(LIMIT-1)*(LIMIT-1) && sq(target)>=LIMIT*LIMIT) {
            vec_t n=scale(next,1.f/LIMIT);
            impact(b,n,dot(v,n));
            b->contact=0;
        }
        b->p=next;
    } else if (!b->struck) {
        /* Swept contact also catches a stroke that passes right through
           the ball between two samples without either end touching it. */
        float u=dot(delta(b->p,b->finger),step)/d;
        vec_t near=sum(b->finger,scale(step,u<0 ? 0 : u>1 ? 1 : u));
        if (sq(delta(near,b->p))<=48*48) {
            b->contact=0;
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
        if (sq(b->v)>240*240) {
            if (b->trails<TRAILS) b->trails++;
            memmove(b->trail+1,b->trail,(b->trails-1)*sizeof(vec_t));
            b->trail[0]=b->p;
        } else if (b->trails) {
            --b->trails;
            g->dirty=true;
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
        if (b->held) { b->v=(vec_t){0}; b->contact=b->trails=0; }
        b->finger=at;
        b->stamp=g->ms;
    } else if (e==G_CANCEL) {
        b->touching=b->held=false;
    } else if (b->touching) {
        move(b,at,g->ms);
        if (e==G_UP) {
            if (b->held) b->v=(g->ms-b->stamp<95 ? b->impulse : (vec_t){0});
            else if (!b->moved && g->ms-b->stamp<220) {
                b->contact=0;
                b->v=limited(scale(delta(at,b->p),8.f),1080.f);
            }
            b->touching=b->held=false;
        }
    }
    g->dirty=true;
}

// Keep area constant while the ball flattens along the contact normal.
// The highlights and surface follow the same distortion as the outline.
typedef struct { vec_t center,n; float a,c,height,slope; } lens_t;
static lens_t shape(const orb_t *b)
{
    const hit_t *h=b->hit;
    int age=HIT_MS-h->ms;
    float press=.1f+.04f*h->power;
    // Flatten, spring past round and damp back into shape.
    if (b->held || age>=150) press=0;
    else if (age>85) press*=.36f*(age-150)/65;
    else if (age>28) press*=1.f-1.36f*(age-28)/57;
    vec_t n=h->normal;
    lens_t s={.center=sum(b->p,scale(n,press*BALL)),.n=n,.a=1.f-press,.c=1.f/(1.f-press),.height=1};
    if (press) {
        float aa=s.a*s.a,cc=s.c*s.c,yy=aa*n.y*n.y+cc*n.x*n.x;
        s.slope=(aa-cc)*n.x*n.y/yy;
        s.height=sqrtf(yy);
    }
    return s;
}

static void layer(const lens_t *s,int dx,int dy,int radius,int ink)
{
    if (s->a==1.f) {
        g_disc(px(s->center.x)+dx,px(s->center.y)+dy,radius,ink);
        return;
    }
    vec_t offset={dx,dy};
    vec_t center=sum(s->center,sum(scale(offset,s->c),scale(s->n,(s->a-s->c)*dot(offset,s->n))));
    float r=s->height*radius, width=1.f/(s->height*s->height);
    for (int y=-(int)r;y<=(int)r;++y) {
        int x=px(center.x+s->slope*y);
        int w=(int)(sqrtf(fmaxf(0,r*r-y*y))*width+.5f);
        g_rect(x-w,px(center.y)+y,w*2+1,1,ink);
    }
}

static void glow(const orb_t *b)
{
    lens_t s=shape(b);
    layer(&s,0,0,46,b->held?0x184b68:0x091f52);
    layer(&s,0,0,43,b->held?0x3bceb5:0x145fb0);
    layer(&s,0,0,41,b->held?G_MINT:0x59e6ff);
    layer(&s,0,0,BALL,0xdfffff);
    // Blue glass, lavender reflected light below, narrow white catchlights.
    layer(&s,0,1,37,0x84deff);
    layer(&s,2,3,34,0xa69cff);
    layer(&s,1,1,33,0x6f85ff);
    layer(&s,-2,-3,31,0x479dfd);
    layer(&s,-4,-6,27,0x48ceff);
    layer(&s,-7,-10,21,0x74eaff);
    layer(&s,-10,-14,15,0xb6ffff);
    layer(&s,-16,-19,8,G_WHITE);
    layer(&s,-6,-26,3,G_WHITE);
    layer(&s,16,22,4,0xfbeaff);
    layer(&s,23,15,2,0xffffff);
}

static void plume(const orb_t *b)
{
    // Trace the actual path through rebounds. Narrow the tail to a point
    // and interpolate the largest gaps left by high-speed throws.
    static const int ink[TRAILS]={0x3596ff,0x3059ff,0x493bd5,0x652dc5,0x431974,0x221449};
    for (int i=b->trails-1;i>=0;--i) {
        vec_t a=b->trail[i], z=i?b->trail[i-1]:b->p, v=delta(z,a);
        int r=30-i*5;
        if (sq(v)>30*30) {
            // Vary the side of the small glints that peel off the trail.
            float side=(i&1?1.f:-1.f)*(r+7)/sqrtf(sq(v));
            int x=px(a.x-side*v.y), y=px(a.y+side*v.x);
            g_disc(x,y,3,ink[i]);
            g_disc(x,y,1,0xe5ceff);
            g_disc(px(a.x+.65f*v.x),px(a.y+.65f*v.y),r+3,ink[i]);
            g_disc(px(a.x+.33f*v.x),px(a.y+.33f*v.y),r+2,ink[i]);
        }
        g_disc(px(a.x),px(a.y),r,ink[i]);
    }
}

static void draw(const game_t *g)
{
    const orb_t *b=(const orb_t *)g->state.data;
    static const int blues[]={0x23386c,0x434599,0x675ad9,0x9374ff,0x558cff,0x39beff,0x65f6ff,0xe3ffff};
    plume(b);
    glow(b);
    // Two ripples run along the rim with each strike.
    vec_t n={1,0};
    for (int i=0;i<DASHES;++i) {
        float close=dot(b->p,n);
        int value=close>91 ? (int)((close-91)*.18f) : 0;
        for (int j=0;j<HITS;++j) {
            const hit_t *h=b->hit+j;
            if (h->ms<=0) continue;
            float t=(HIT_MS-h->ms)*(1.f/HIT_MS);
            float u=dot(h->normal,n);
            float front=1.f-t*t*(.6f+.25f*h->power);
            int light=(int)((9.f-17.f*fabsf(u-front))*(1.f-t));
            if (light>value) value=light;
        }
        if (value>7) value=7;
        for (int d=-1;d<=1;d+=2) {
            int x=px(n.x*158-d*17*n.y), y=px(n.y*158+d*17*n.x);
            g_line(x,y,px(n.x*RIM),px(n.y*RIM),value>3 ? 5 : value ? 3 : 2,blues[value]);
        }
        int x=px(n.x*157.64f-n.y*20.75f),y=px(n.y*157.64f+n.x*20.75f);
        g_disc(x,y,value>4?3:1,blues[value<7 ? value+1 : 7]);
        if (value>1) g_disc(px(n.x*166),px(n.y*166),1+value/3,blues[value-1]);
        n=(vec_t){n.x*.96592583f-n.y*.25881905f,n.x*.25881905f+n.y*.96592583f};
    }
    for (int j=0;j<HITS;++j) {
        const hit_t *h=b->hit+j;
        int age=HIT_MS-h->ms;
        if (age>=248) continue;
        float k=age*(1.f/248), flight=k*(2.f-k);
        vec_t base=scale(h->normal,RIM-2);
        for (int i=-3;i<=3;++i) {
            static const float axial[]={1,.92388f,.707107f,.38268f};
            static const float side[]={0,.38268f,.707107f,.92388f};
            int ray=i<0 ? -i : i;
            vec_t v=sum(scale(h->normal,-axial[ray]),
                        scale((vec_t){-h->normal.y,h->normal.x},side[ray]*(i<0 ? -1 : 1)));
            vec_t a=sum(base,scale(v,3+(30+8*h->power+(ray&1)*20)*flight));
            vec_t z=sum(a,scale(v,(13.f+1.7f*h->power)*(1.f-k)));
            g_line(px(a.x),px(a.y),px(z.x),px(z.y),k<.48f ? 4 : 2,blues[7-(int)(k*6)]);
            if (age<120) g_disc(px(z.x),px(z.y),2,ray&1?G_GOLD:G_WHITE);
        }
    }
}

static void icon(int x,int y)
{
    g_disc(x,y,20,0x4884c6);
    g_disc(x,y,18,G_NAVY);
    for (int i=-1;i<=1;++i) g_line(x+12,y-11,x+6+i*5,y-12+(i+1)*4,2,0x8adfff);
    g_disc(x-4,y+4,11,0x1654aa);
    g_disc(x-4,y+4,9,0x62daff);
    g_disc(x-4,y+4,8,0xa392ff);
    g_disc(x-5,y+2,7,0x57ceff);
    g_disc(x-7,y,3,G_WHITE);
    g_disc(x,y+8,1,G_WHITE);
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
