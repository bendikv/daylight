/* A finger can carry the orb, bat it as it passes or aim it with a tap.
   Physics units are pixels and seconds on the 360-pixel round display. */
#include "arcade_game.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { CENTER = 180, RIM = 159, ORB = 35, LIMIT = RIM - ORB, TURN = 96,
       WAVES = 6, HITS = 3, SKY_BLACK = 0x020512, TRAIL = 8 };
typedef struct { float x,y; } vec_t;
enum { AWAY, SERVE, INBOUND, OUTBOUND };
enum { PASS=1, MISS=2, GOAL=5, Y_LIMIT=62, SERVE_MS=7000, GRAB_MS=1750 };
typedef struct {
    unsigned serial;
    int phase, lost, rally, patience, notice;
} volley_t;
typedef struct {
    vec_t p, velocity, finger, contact, offset, impulse, normal;
    vec_t history[TRAIL];
    unsigned stamp, pressed, impact;
    int sparks, countdown, target, direction, step_ms, hits, chain, notice;
    bool held, touching, struck, started, scored;
    volley_t volley;
} bounce_t;
_Static_assert(sizeof(bounce_t) <= sizeof(((game_t *)0)->state), "Orb storage");

/* Quarter circle in Q10. One angular step spans 3.75 degrees. */
static const int16_t quarter[] = {
    0,67,134,200,265,329,392,453,512,569,623,675,724,
    770,812,851,887,918,946,970,989,1004,1015,1022,1024
};

static float unit(int k)
{
    k = (k + TURN) % TURN;
    int n = k % 48;
    return quarter[n > 24 ? 48-n : n] * (k >= 48 ? -1.f/1024 : 1.f/1024);
}
static vec_t bearing(int k) { return (vec_t){unit(k+24),unit(k)}; }
static vec_t sub(vec_t a,vec_t b) { return (vec_t){a.x-b.x,a.y-b.y}; }
static vec_t add(vec_t a,vec_t b) { return (vec_t){a.x+b.x,a.y+b.y}; }
static vec_t mul(vec_t a,float s) { return (vec_t){a.x*s,a.y*s}; }
static float dot(vec_t a,vec_t b) { return a.x*b.x+a.y*b.y; }
static float square(vec_t p) { return dot(p,p); }
static vec_t normalized(vec_t v)
{
    float d = square(v);
    return d > 0.001f ? mul(v,1.f/sqrtf(d)) : (vec_t){1,0};
}
static vec_t cap(vec_t v,float limit)
{
    return square(v) > limit*limit ? mul(normalized(v),limit) : v;
}
static int px(float x) { return (int)(CENTER+0.5f+x); }

static int duration(const game_t *g) { return 8000 - 500*g->level; }
static int aperture(const game_t *g) { return 10 - g->level; }

static void pick_target(game_t *g,bounce_t *b)
{
    b->countdown = duration(g);
    b->step_ms = 0;
    /* Select from the lower and side sectors, clear of the system overlay. */
    int k = g_rand(g,51) - 1;
    if (abs(k-b->target) < 16) k = (k + 26) % 51;
    b->target = k;
    b->direction = g_rand(g,2) ? 1 : -1;
}

static void bounce_start(game_t *g)
{
    bounce_t *b = (bounce_t *)g->state.data;
    memset(b,0,sizeof(*b));
    g->level = 1;
    if (g->versus) {
        g->lives = 0;
        b->volley.phase = g->left ? SERVE : AWAY;
        b->volley.patience = SERVE_MS;
        return;
    }
    g->lives = g->freeplay ? 0 : 3;
    if (g->freeplay) {
        b->velocity = mul(bearing(g_rand(g,TURN)),620);
        b->started = true;
    } else pick_target(g,b);
}

static void impact(game_t *g,bounce_t *b,vec_t normal,float speed)
{
    bool target = !g->freeplay && dot(normal,bearing(b->target)) >= unit(24-aperture(g));
    /* Slow skims can produce many contacts at effectively the same point. */
    if (!target && b->sparks > 140) return;
    b->impact = g->ms;
    b->normal = normal;
    b->sparks = 240;
    b->scored = target;
    if (target) {
        if (++b->chain > 5) b->chain = 5;
        g->score += 100*g->level + 5*(b->countdown/100) + 50*(b->chain-1);
        b->notice = 550;
        g_chime(4 + b->hits);
        if (++b->hits == HITS) {
            if (g->level == WAVES) { g->finish = 2; return; }
            g->level++;
            b->hits = 0;
        }
        pick_target(g,b);
    } else {
        b->chain = 0;
        if (speed > 90) g_chime(speed > 780 ? 3 : speed > 410 ? 2 : 1);
    }
}

/* Substeps bound wall penetration to six pixels even on a late display
   frame. Mirror the overshoot as well as velocity to conserve travel time. */
static void integrate(game_t *g,bounce_t *b,int dt)
{
    while (dt > 0 && !g->finish) {
        int step = dt < 5 ? dt : 5;
        dt -= step;
        vec_t p = add(b->p,mul(b->velocity,0.001f*step));
        float d2 = square(p);
        if (d2 > LIMIT*LIMIT) {
            float r = sqrtf(d2);
            vec_t n = mul(p,1.f/r);
            p = mul(n,2*LIMIT-r);
            float outward = dot(n,b->velocity);
            if (outward > 0) {
                vec_t v = sub(b->velocity,mul(n,2*outward));
                float speed = sqrtf(square(v));
                /* A tangential launch from a held ball on the rim should
                   come back into play rather than stick in a buzzing orbit. */
                if (outward < speed*0.28f)
                    v = mul(normalized(sub(v,mul(n,0.28f*speed-outward))),speed);
                b->velocity = mul(v,0.965f);
                impact(g,b,n,speed);
            }
        }
        b->p = p;
        b->velocity = mul(b->velocity,1.f-0.00019f*step);
    }
    if (square(b->velocity) < 18*18) b->velocity = (vec_t){0};
}

static void bounce_tick(game_t *g,bounce_t *b,int dt)
{
    if (b->sparks > 0) { b->sparks -= dt; g->dirty = true; }
    if (b->notice > 0) { b->notice -= dt; g->dirty = true; }
    if (!g->freeplay && b->started) {
        if (g->level > 1) {
            b->step_ms += dt;
            int interval = 150-15*g->level;
            if (b->step_ms >= interval) {
                b->step_ms -= interval;
                if (b->target >= 50) b->direction = -1;
                else if (b->target <= -2) b->direction = 1;
                b->target += b->direction;
            }
        }
        b->countdown -= dt;
        if (b->countdown <= 0) {
            b->chain = 0;
            b->notice = 0;
            if (--g->lives == 0) { g->finish = 1; return; }
            pick_target(g,b);
            g_chime(0);
        }
        g->dirty = true;
    }
    if (!b->held && square(b->velocity) > 0) {
        integrate(g,b,dt);
        g->dirty = true;
    }
    if (square(sub(b->history[TRAIL-1],b->p)) > 0.01f) g->dirty = true;
    memmove(b->history+1,b->history,(TRAIL-1)*sizeof(vec_t));
    b->history[0] = b->p;
}

static void finger_move(game_t *g,bounce_t *b,vec_t finger)
{
    vec_t delta = sub(finger,b->finger);
    float distance = square(delta);
    if (distance < 1) return;
    unsigned elapsed = g->ms-b->stamp;
    if (elapsed < 20) elapsed = 20;
    vec_t now = cap(mul(delta,1420.f/elapsed),1190.f);
    b->impulse = elapsed > 90 || dot(now,b->impulse) <= 0 ? now :
                 add(mul(b->impulse,0.32f),mul(now,0.68f));
    if (b->held) {
        b->p = cap(add(finger,b->offset),LIMIT);
    } else if (!b->struck) {
        /* Swept finger contact catches one fast stroke even with sparse input. */
        float t = dot(sub(b->p,b->finger),delta)/distance;
        vec_t nearest = add(b->finger,mul(delta,t < 0 ? 0 : t > 1 ? 1 : t));
        if (square(sub(nearest,b->p)) <= 45*45) {
            b->velocity = square(b->impulse) < 380*380 ? mul(normalized(delta),380) : b->impulse;
            b->struck = b->started = true;
        }
    }
    b->finger = finger;
    b->stamp = g->ms;
}

/* Only the owner simulates the ball. Each pass or miss hands ownership
   to the opposite screen. That event stays in every outgoing snapshot
   until a later return proves receipt. No shared clocks or per-frame
   position packets are needed. Heights and velocities are biased integers. */
static void handoff(game_t *g,bounce_t *b,bool miss)
{
    volley_t *v=&b->volley;
    v->phase=AWAY;
    b->held=b->touching=false;
    g->out[0]=++v->serial;
    g->out[1]=miss ? MISS : PASS;
    g->out[2]=(unsigned)(b->p.y+Y_LIMIT+0.5f);
    g->out[3]=(unsigned)(b->velocity.y+200.5f);
    g->out[4]=fabsf(b->velocity.x)>550;
    if (miss) {
        v->rally=0;
        v->notice=950;
        if (++v->lost==GOAL) g->finish=1;
        g_chime(0);
    } else {
        if (v->rally<10) ++v->rally;
        g_chime(5);
    }
}

static void receive_volley(game_t *g,bounce_t *b)
{
    volley_t *v=&b->volley;
    if (g->peer[0]!=v->serial+1) return;
    const int side=g->left ? 1 : -1;
    if (g->peer[1]==MISS) {
        v->rally=0;
        v->phase=SERVE;
        v->notice=950;
        b->p=b->velocity=(vec_t){0};
        if (++g->score==GOAL) g->finish=2;
        g_chime(7);
    } else if (g->peer[1]==PASS && g->peer[2]<=2*Y_LIMIT && g->peer[3]<=400 && g->peer[4]<=1) {
        if (v->rally<10) ++v->rally;
        v->phase=INBOUND;
        v->notice=0;
        int speed=150+15*v->rally+30*(int)g->peer[4];
        b->p=(vec_t){side*184,(int)g->peer[2]-Y_LIMIT};
        b->velocity=(vec_t){-side*speed,((int)g->peer[3]-200)*0.65f};
        g_chime(4);
    } else return;
    ++v->serial;
    v->patience=SERVE_MS;
    for (int i=0;i<TRAIL;i++) b->history[i]=b->p;
    g->dirty=true;
}

static void volley_tick(game_t *g,bounce_t *b,int dt)
{
    volley_t *v=&b->volley;
    if (v->notice>0) { v->notice-=dt; g->dirty=true; }
    if (v->phase==AWAY) {
        if (g->ms%160<(unsigned)dt) g->dirty=true;
        receive_volley(g,b);
        return;
    }
    g->dirty=true;
    if (v->phase==SERVE || b->held) {
        v->patience-=dt;
        if (v->patience<=0) { handoff(g,b,true); return; }
    } else {
        b->p=add(b->p,mul(b->velocity,dt/1000.f));
        if (fabsf(b->p.y)>Y_LIMIT) {
            b->p.y=copysignf(2*Y_LIMIT-fabsf(b->p.y),b->p.y);
            b->velocity.y=-b->velocity.y;
        }
        float along=b->p.x*(g->left ? 1 : -1);
        if (v->phase==OUTBOUND && along>=194) handoff(g,b,false);
        else if (v->phase==INBOUND && along<=-176) handoff(g,b,true);
    }
    memmove(b->history+1,b->history,(TRAIL-1)*sizeof(vec_t));
    b->history[0]=b->p;
}

static void volley_touch(game_t *g,bounce_t *b,g_event_t e,vec_t finger)
{
    volley_t *v=&b->volley;
    if (v->phase==AWAY || v->phase==OUTBOUND) return;
    if (e==G_DOWN) {
        b->contact=b->finger=finger;
        b->touching=true;
    }
    if (!b->touching) return;
    if (!b->held && e!=G_CANCEL) {
        /* Hit-test the entire segment between reports so fast flicks can
           scoop up an approaching ball even if neither endpoint touches it. */
        vec_t d=sub(finger,b->finger);
        float t=dot(sub(b->p,b->finger),d)/fmaxf(1,square(d));
        vec_t near=add(b->finger,mul(d,fminf(1,fmaxf(0,t))));
        if (square(sub(b->p,near))<=58*58) {
            b->held=true;
            b->offset=b->p;
            b->pressed=g->ms;
            if (v->patience>GRAB_MS) v->patience=GRAB_MS;
            g_chime(2);
        }
    }
    b->finger=finger;
    if (b->held) {
        vec_t d=sub(finger,b->contact);
        b->p=add(b->offset,d);
        b->p.x=fminf(120,fmaxf(-120,b->p.x));
        b->p.y=fminf(Y_LIMIT,fmaxf(-Y_LIMIT,b->p.y));
        if (e==G_UP || e==G_CANCEL) {
            int side=g->left ? 1 : -1;
            if (e==G_UP && d.x*side>=22) {
                v->phase=OUTBOUND;
                float power=fabsf(d.x)*1000.f/(80+g->ms-b->pressed);
                b->velocity=(vec_t){side*(power>450 ? 660 : 460),fminf(200,fmaxf(-200,d.y*2))};
                v->notice=0;
            } else b->p=b->offset;
        }
    }
    if (e==G_UP || e==G_CANCEL) b->touching=b->held=false;
}

static void bounce_event(game_t *g,g_event_t e,int x,int y,int dt)
{
    bounce_t *b = (bounce_t *)g->state.data;
    if (g->finish) return;
    vec_t finger = {x-CENTER,y-CENTER};
    if (g->versus) {
        if (e==G_TICK) volley_tick(g,b,dt);
        else volley_touch(g,b,e,finger);
        return;
    }
    if (e == G_TICK) { bounce_tick(g,b,dt); return; }
    if (e == G_CANCEL) { b->touching = b->held = false; return; }
    if (e == G_DOWN) {
        b->touching = true;
        b->struck = false;
        b->impulse = (vec_t){0};
        b->pressed = b->stamp = g->ms;
        b->finger = b->contact = finger;
        b->offset = sub(b->p,finger);
        b->held = square(b->offset) <= 47*47;
        if (b->held) b->velocity = (vec_t){0};
        return;
    }
    if (!b->touching) return;
    finger_move(g,b,finger);
    if (e != G_UP) return;
    if (!b->struck) {
        vec_t motion = sub(finger,b->contact);
        bool tap = square(motion) < 11*11;
        if (tap && !b->held) {
            /* A tap on open space sends the ball there, no careful grab needed. */
            b->velocity = mul(normalized(sub(finger,b->p)),760);
        } else if (tap && g->ms-b->pressed < 200) {
            vec_t dir = square(b->offset) > 8*8 ? normalized(b->offset) : bearing(g_rand(g,TURN));
            b->velocity = mul(dir,650);
        } else {
            unsigned age = g->ms-b->stamp;
            float weight = age < 70 ? 1.f : age >= 160 ? 0.f : (160-age)/90.f;
            b->velocity = mul(b->impulse,weight);
        }
        if (square(b->velocity) > 0) b->started = true;
    }
    b->held = b->touching = false;
}

static void rim_segment(int k,int radius,int width,int color)
{
    vec_t a = mul(bearing(k),radius), b = mul(bearing(k+1),radius);
    g_line(px(a.x),px(a.y),px(b.x),px(b.y),width,color);
}

static void flare(int x,int y,int r,int color)
{
    g_rect(x-r,y-1,2*r+1,3,color);
    g_rect(x-1,y-r,3,2*r+1,color);
    g_rect(x-2,y-2,5,5,color);
}

static void arena(const game_t *g,const bounce_t *b)
{
    g_rect(0,0,360,360,SKY_BLACK);
    /* Tiny stars drift only on active frames. A dimmer field in free play
       keeps the silhouette of a fast shot as clear as the reference. */
    unsigned t = g->ms/260;
    for (int i=0; i<58; ++i) {
        unsigned hash=((unsigned)i*2654435761u) ^ ((unsigned)i*39133u);
        vec_t p=mul(bearing((int)((hash>>19)%TURN)),34+hash%114);
        int x=px(p.x+b->p.x*0.03f), y=px(p.y+b->p.y*0.03f);
        int ink=g->freeplay ? 0x0b1c38 : 0x162952;
        if (i%11==0) flare(x,y,3,(t+i)%7<2 ? 0x3560a4 : ink);
        else g_rect(x,y,2,2,i%5 ? ink : 0x254873);
    }
    for (int k=0; k<TURN; k+=4) {
        vec_t n = bearing(k+1);
        int c = 0x214674;
        if (dot(n,b->p) > 85) c = 0x2875d5;
        if (b->sparks > 0 && dot(n,b->normal) > 0.9f)
            c = b->sparks > 115 ? G_AQUA : 0x237ed0;
        for (int j=0; j<3; j++) rim_segment(k+j,RIM,3,c);
        vec_t dash=mul(n,RIM+9);
        g_rect(px(dash.x)-1,px(dash.y)-1,3,3,c);
    }
    if (!g->freeplay && !g->versus) {
        int width = aperture(g);
        /* Paint whole arcs in layers so joins never interrupt the target. */
        const int thickness[]={17,11,7,3};
        const int hue[]={0x45202a,0xce5214,0xffa61d,0xffed66};
        for (int layer=0;layer<4;layer++)
            for (int k=b->target-width; k<b->target+width; ++k)
                rim_segment(k,RIM,thickness[layer],hue[layer]);
        for (int i=-1;i<=1;i++) {
            vec_t p=mul(bearing(b->target+i*width),RIM);
            int x=px(p.x),y=px(p.y);
            g_disc(x,y,i?6:11,0xc75211);
            g_disc(x,y,i?4:9,G_GOLD);
            if (!i) flare(x,y,7,G_WHITE);
            else g_rect(x-1,y-2,3,3,G_WHITE);
        }
    }
}

/* A rotated ellipse rendered as horizontal spans. On impact one axis
   compresses along the wall normal while the tangent bulges out. */
static void ellipse(vec_t p,vec_t n,float radius,float stretch,int color)
{
    float a = radius*stretch, b = radius/stretch;
    float h2 = a*a*n.y*n.y + b*b*n.x*n.x;
    float slope = (a*a-b*b)*n.x*n.y / h2;
    float scale = a*b/h2;
    int height = (int)sqrtf(h2);
    for (int y=-height; y<=height; ++y) {
        float half = y*y < h2 ? scale*sqrtf(h2-y*y) : 0;
        float mid = p.x + y*slope;
        int left = px(mid-half);
        g_rect(left,px(p.y)+y,px(mid+half)-left+1,1,color);
    }
}

static void orb(const bounce_t *b)
{
    float speed = sqrtf(square(b->velocity));
    vec_t axis = normalized(b->velocity);
    float stretch = 1.f + 0.00006f*speed;
    if (b->held) stretch = 0.94f;
    else if (b->sparks > 85) {
        axis = b->normal;
        int age = 240-b->sparks;
        stretch = age < 75 ? 0.81f+0.0036f*age : 1.08f-0.001f*(age-75);
    }
    vec_t tail = b->history[0];
    if (square(sub(tail,b->p)) < 9 && !b->held) tail = b->history[1];
    vec_t d = cap(sub(tail,b->p),40);
    if (square(d) > 12) {
        vec_t trail = add(b->p,mul(d,1.24f));
        g_disc(px(trail.x),px(trail.y),31,0x082b81);
        trail = add(b->p,d);
        g_disc(px(trail.x),px(trail.y),34,0x1045bb);
        g_disc(px(trail.x),px(trail.y),31,0x0a8ae7);
        trail = add(b->p,mul(d,0.72f));
        g_disc(px(trail.x),px(trail.y),33,0x1bbcf9);
        g_disc(px(trail.x),px(trail.y),30,0x53eaff);
        if (square(d)>190) {
            vec_t side = normalized((vec_t){d.y,-d.x});
            for (int i=2;i<7;i++) {
                if (square(sub(b->history[i],b->history[i-1]))<1) break;
                vec_t dust=add(b->history[i],mul(side,(i%2 ? -1:1)*(14+i*3)));
                int ink=i<4?G_AQUA:0x2175dc;
                if (i==3) flare(px(dust.x),px(dust.y),4,ink);
                else g_rect(px(dust.x)-1,px(dust.y)-1,3,3,ink);
            }
        }
    }
    /* Layer offset, shrinking ellipses to give the pearl a bright core
       and coloured terminator without a per-pixel lighting pass. */
    int x=px(b->p.x), y=px(b->p.y);
    if (square(d)<12) {
        g_disc(x,y,48,0x061639);
        g_disc(x,y,43,0x0b316f);
    }
    ellipse(b->p,axis,ORB+4,stretch,0x195ecb);
    ellipse(b->p,axis,ORB+2,stretch,0x51c1fc);
    ellipse(b->p,axis,ORB,stretch,0xb8fcff);
    ellipse(b->p,axis,ORB-2,stretch,0x55c8ff);
    ellipse(add(b->p,(vec_t){-1,-3}),axis,ORB-4,stretch,0xa5ecff);
    ellipse(add(b->p,(vec_t){-2,-6}),axis,ORB-7,stretch,0xeaffff);
    ellipse(add(b->p,(vec_t){-3,-7}),axis,ORB-12,stretch,G_WHITE);
    g_disc(x-16,y-19,6,G_WHITE);
    g_disc(x-23,y-10,3,G_WHITE);
    int sweep=(int)(b->velocity.x/150);
    flare(x+23+sweep,y+10,5,G_WHITE);
    if (b->held) {
        flare(x-32,y-27,5,G_AQUA);
        flare(x+25,y-33,4,G_GOLD);
    }
}

static void sparks(const bounce_t *b)
{
    if (b->sparks <= 0) return;
    vec_t center = mul(b->normal,RIM);
    int age = 240-b->sparks;
    int c = b->scored ? G_GOLD : G_AQUA;
    for (int i=0; i<10; i++) {
        vec_t direction = bearing(i*TURN/10 + (int)(b->impact%8));
        float r = (i%2 ? 3.f : 5.f) + age*0.105f;
        vec_t from = add(center,mul(direction,r));
        vec_t to = add(center,mul(direction,r+b->sparks*(i%2 ? 0.04f : 0.07f)));
        g_line(px(from.x),px(from.y),px(to.x),px(to.y),b->sparks > 130 ? 4 : 2,
               b->sparks > 80 ? c : 0x177dd4);
        if (age < 125) g_disc(px(to.x),px(to.y),2,G_WHITE);
    }
    if (age < 100) g_disc(px(center.x),px(center.y),6-age/20,G_WHITE);
}

/* The blue gate always faces the other cat. The outer edge turns pink
   during defence. Position cues and arrows also work without colour. */
static void volley_draw(const game_t *g,const bounce_t *b)
{
    const volley_t *v=&b->volley;
    int side=g->left ? 1 : -1;
    int base=g->left ? 0 : TURN/2;
    bool defend=v->phase==INBOUND;
    bool away=v->phase==AWAY;
    unsigned pulse=g->ms/125;
    for (int k=-11;k<11;k++) {
        rim_segment(base+k,RIM,16,0x063692);
        rim_segment(base+k,RIM,9,G_BLUE);
        rim_segment(base+k,RIM,4,(k+12+(int)(pulse%6))%6 ? G_AQUA : G_WHITE);
        if (defend) {
            rim_segment(base+k+TURN/2,RIM,10,0x76133d);
            rim_segment(base+k+TURN/2,RIM,4,G_PINK);
        }
    }
    for(int i=-1;i<=1;i+=2) {
        vec_t p=mul(bearing(base+i*11),RIM);
        flare(px(p.x),px(p.y),9,G_AQUA);
    }
    int limit=b->held ? GRAB_MS : SERVE_MS;
    if (b->held || v->phase==SERVE) {
        int w=136*v->patience/limit;
        g_box(109,54,142,12,0x123674);
        g_rect(112,57,w,6,w<39 ? G_PINK : G_MINT);
        g_rect(112,57,w,2,G_WHITE);
    } else if (v->rally) {
        for(int i=0;i<v->rally;i++)
            flare(180+(2*i-v->rally+1)*8,59,4,i+1==v->rally ? G_GOLD : G_SKY);
    }
    if (away) {
        int y=178+(int)(unit((g->ms/13)%TURN)*4);
        g_box(122,219,116,12,0x172961);
        g_box(138,217,84,9,0x3054bf);
        if (v->notice>0) {
            g_cat(180,y,5,CAT_TUMMY_A,side<0);
            g_prop(180,112,3,CAT_BANG);
        } else {
            g_opponent_cat(180,y,5,pulse%10==0 ? CAT_SIT_BLINK :
                           (pulse/2)%2 ? CAT_SIT_A : CAT_SIT_B,side<0);
            for(int k=-1;k<=1;k++)
                flare(180+26*k,106+abs(k)*7,6,(unsigned)(k+1)==pulse%3 ? G_GOLD : G_BLUE);
        }
    } else {
        for(int n=0;n<3;n++) {
            int x=180+side*(78+16*n);
            int c=(unsigned)n==pulse%3 ? G_WHITE : G_AQUA;
            g_line(x,170,x+side*9,180,5,c);
            g_line(x,190,x+side*9,180,5,c);
        }
        orb(b);
    }
    bool ru=g_ru();
    const char *cue=away ? (v->notice>0 ? (ru?"ПРОМАХ":"MISSED") : (ru?"ЖДИ МЯЧ":"THEIR TURN")) :
                    v->phase==OUTBOUND ? (ru?"ПАС!":"SENT!") :
                    v->notice>0 && !b->held ? (ru?"ТВОЁ ОЧКО!":"+1 POINT!") :
                    defend && !b->held ? (ru?"ЛОВИ!":"CATCH!") :
                    g->left ? (ru?"СМАХНИ ВПРАВО":"FLICK RIGHT") : (ru?"СМАХНИ ВЛЕВО":"FLICK LEFT");
    g_text(180,296,2,away && v->notice>0 ? G_PINK : (away ? G_SKY : G_GOLD),cue);
}

static void bounce_draw(const game_t *g)
{
    const bounce_t *b = (const bounce_t *)g->state.data;
    arena(g,b);
    if (g->versus) { volley_draw(g,b); return; }
    if (!g->freeplay) {
        bool urgent = b->countdown < 1700;
        g_box(109,56,142,12,0x13244a);
        int remaining=136*b->countdown/duration(g);
        g_rect(112,59,remaining,6,urgent ? G_PINK : 0x1e98ff);
        g_rect(112,59,remaining,3,urgent ? 0xffc5e2 : G_AQUA);
        for (int i=1; i<8; i++) g_rect(111+17*i,59,2,6,0x13244a);
        for (int i=0; i<HITS; ++i) {
            int x=156+24*i;
            g_disc(x,83,9,i<b->hits ? 0x9b470c : 0x193365);
            g_disc(x,83,7,i<b->hits ? G_GOLD : G_INK);
            flare(x,83,4,i<b->hits ? G_WHITE : 0x305598);
        }
        if (!b->started) {
            g_text(180,250,2,0x934514,g_ru() ? "ЦЕЛЬСЯ В ЗОЛОТО" : "TAP THE GOLD");
            g_text(180,248,2,G_GOLD,g_ru() ? "ЦЕЛЬСЯ В ЗОЛОТО" : "TAP THE GOLD");
            vec_t a=mul(bearing(b->target),122), q=mul(bearing(b->target),137);
            int side=g_ru()?96:80;
            if (px(q.y)>282 || px(q.y)<226 || abs(px(q.x)-180)>side) {
                g_line(px(a.x),px(a.y),px(q.x),px(q.y),3,G_GOLD);
                vec_t n=bearing(b->target);
                for (int i=-1;i<=1;i+=2) {
                    vec_t t=add(mul(n,128),(vec_t){-n.y*i*8,n.x*i*8});
                    g_line(px(t.x),px(t.y),px(q.x),px(q.y),3,G_GOLD);
                }
            }
        } else if (b->notice > 0)
            g_text(180,248,2,G_MINT,b->chain > 1 ? (g_ru() ? "СЕРИЯ!" : "CHAIN!") :
                                                      (g_ru() ? "ТОЧНО!" : "HIT!"));
    }
    orb(b);
    sparks(b);
}

static void bounce_icon(int x,int y)
{
    g_disc(x-7,y+6,12,G_BLUE);
    g_disc(x-4,y+4,12,0x1bbcf9);
    g_disc(x+2,y-2,13,G_AQUA);
    g_disc(x+2,y-2,11,G_WHITE);
    g_line(x+12,y-13,x+16,y-17,2,G_GOLD);
    g_rect(x+16,y-9,6,2,G_GOLD);
    g_rect(x+7,y-20,2,5,G_GOLD);
}

const game_def_t game_bounce = {
    "Bounce", "Отскок",
    "Tap to aim or flick the orb.\nHit gold before time runs out.\n3 hits per wave. 6 waves.",
    "Жми для прицела или брось шар.\nУспей попасть в золотую дугу.\nПо 3 цели в 6 волнах.",
    G_AQUA, bounce_icon, bounce_start, bounce_event, bounce_draw
};
