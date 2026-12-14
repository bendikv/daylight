// A little runner at the north pole. The surface and both obstacles share a
// clock, so the pebbles rotate exactly as fast as the approaching spikes.
#include "arcade_game.h"
#include <math.h>

enum { CX=180, CY=205, RADIUS=90, GROUND=CY-RADIUS,
       PASS_MS=1440, LAP_MS=2*PASS_MS, JUMP_MS=510, HEIGHT=39,
       CONTACT_MS=62, CLEARANCE=10, STARS=30, FLECKS=24 };
typedef struct { int16_t x,y; } point_t;
typedef struct {
    point_t stars[STARS], pebbles[FLECKS];
    int orbit, to_peak, jump, stumble;
    bool running, down, passed;
} planet_t;
_Static_assert(sizeof(planet_t)<=sizeof(((game_t *)0)->state),"planet state");

static void start(game_t *g)
{
    planet_t *p=(planet_t *)g->state.data;
    if (!g->rng) g->rng=0x38900441u;
    for (int i=0; i<STARS; ++i) {
        int x,y;
        do {
            x=g_rand(g,335)-167;
            y=g_rand(g,335)-167;
        } while (x*x+y*y>167*167 || x*x+(y+25)*(y+25)<109*109 ||
                 (y>128 && x>=-24 && x<=24));
        p->stars[i]=(point_t){CX+x,CX+y};
    }
    for (int i=0; i<FLECKS; ++i) {
        float a=(float)(i*10+g_rand(g,6))*6.2831853f/(10*FLECKS);
        int r=RADIUS-6-g_rand(g,5);
        p->pebbles[i]=(point_t){(int)(r*cosf(a)),(int)(r*sinf(a))};
    }
    p->jump=JUMP_MS;
    g->dirty=true;
}

static int lift(const planet_t *p)
{
    return (4*HEIGHT*p->jump*(JUMP_MS-p->jump))/(JUMP_MS*JUMP_MS);
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    planet_t *p=(planet_t *)g->state.data;
    if (e==G_CANCEL || e==G_UP) { p->down=false; return; }
    if (e==G_DOWN && !p->down) {
        if ((unsigned)x>=360 || (unsigned)y>=360) return;
#ifdef CONFIG_DAYLIGHT_EMODOT
        if ((x-CX)*(x-CX)+(y-CX)*(y-CX)>180*180) return;
#endif
        p->down=true;
        if (p->stumble>0 || p->jump<JUMP_MS) return;
        if (!p->running) {
            p->running=true;
            p->passed=false;
            p->to_peak=PASS_MS;
            g->score=0;
        }
        p->jump=0;
        g->dirty=true;
        g_chime(43);
        return;
    }
    if (e!=G_TICK || dt<=0) return;
    g->dirty=p->running || p->stumble>0 || (g->ms/120!=(g->ms-dt)/120);
    if (!p->running) {
        if (p->stumble>0) {
            p->stumble-=dt;
            if (p->stumble<0) p->stumble=0;
        }
        return;
    }
    // Check the complete crossing even on a long display frame.
    while (dt>0) {
        int step=dt>8 ? 8 : dt;
        dt-=step;
        p->jump+=step;
        if (p->jump>JUMP_MS) p->jump=JUMP_MS;
        p->orbit=(p->orbit+step)%LAP_MS;
        p->to_peak-=step;
        if (p->to_peak<=CONTACT_MS && p->to_peak>=-CONTACT_MS && lift(p)<CLEARANCE) {
            // No game-over sheet. The last count stays until the next tap.
            p->running=false;
            p->stumble=280;
            p->jump=JUMP_MS;
            g_chime(45);
            break;
        }
        if (p->to_peak < -CONTACT_MS) {
            p->to_peak+=PASS_MS;
            p->passed=true;
            g->score=(g->score+1)%100;
            g_chime(44);
        }
    }
}

// A two-tone, 15-cell silhouette, with separate feet, eye, and tail poses.
static void dino(int x,int foot,int s,unsigned frame,bool airborne,bool blink)
{
    const int white=0xf7ffff, blue=0x9be9ff;
    int rear=(frame%4==1), front=(frame%4==3);
    int bob=!airborne && (rear||front);
    int y=foot-(12+bob)*s;
    int wag=airborne ? -1 : (int)(frame/2%2);
    x-=7*s;
    g_rect(x,y+(5+wag)*s,s,3*s,white);
    g_rect(x+s,y+7*s,3*s,2*s,white);
    g_rect(x+2*s,y+8*s,7*s,2*s,blue);
    g_rect(x+3*s,y+6*s,7*s,3*s,white);
    g_rect(x+5*s,y+5*s,6*s,3*s,white);
    g_rect(x+7*s,y+s,8*s,3*s,white);
    g_rect(x+8*s,y,6*s,s,white);
    g_rect(x+7*s,y+4*s,3*s,2*s,white);
    g_rect(x+10*s,y+5*s,4*s,s,blue);
    g_rect(x+9*s,y+2*s,blink ? 2*s : s,s,0x052a5b);
    g_rect(x+10*s,y+7*s,2*s,s,blue);
    if (airborne) {
        g_rect(x+3*s,y+10*s,2*s,s,white);
        g_rect(x+8*s,y+10*s,2*s,s,white);
    } else {
        g_rect(x+(4-rear)*s,y+10*s,s,(2+bob-rear)*s,white);
        g_rect(x+(4-rear)*s,foot-(1+rear)*s,2*s,s,white);
        g_rect(x+(7+front)*s,y+10*s,s,(2+bob-front)*s,white);
        g_rect(x+(7+front)*s,foot-(1+front)*s,2*s,s,white);
    }
}

static void globe(int x,int y,int r,int edge)
{
    g_disc(x,y,r+1,0x134179);
    g_disc(x,y,r,0xd2fcff);
    int inner=r-edge, half=0;
    for (int j=-inner; j<=inner; ++j) {
        int span=inner*inner-j*j;
        while ((half+1)*(half+1)<=span) ++half;
        while (half*half>span) --half;
        int t=(j+inner)*256/(2*inner);
        int color=((65-51*t/256)<<16)|((181-86*t/256)<<8)|(254-25*t/256);
        g_rect(x-half,y+j,2*half+1,1,color);
    }
}

static void spike(int cx,int cy,float vx,float vy)
{
    for (int i=0; i<=11; ++i) {
        float r=RADIUS+i-1;
        int x=cx+(int)lroundf(vx*r), y=cy+(int)lroundf(vy*r);
        int dx=(int)lroundf(vy*(11-i)*0.62f), dy=(int)lroundf(vx*(11-i)*0.62f);
        g_line(x-dx,y+dy,x+dx,y-dy,2,0xe4ffff);
    }
}

static void draw(const game_t *g)
{
    const planet_t *p=(const planet_t *)g->state.data;
    for (int i=0; i<STARS; ++i) {
        point_t s=p->stars[i];
        int t=(int)((g->ms/120+7*i)%28);
        if (t>14) t=28-t;
        int light=113+t*10;
        g_rect(s.x,s.y,2+i%2,2+i%2,(light<<16)|((light+2)<<8)|255);
    }
    globe(CX,CY,RADIUS,2);
    float angle=p->orbit*(6.2831853f/LAP_MS);
    float c=cosf(angle), s=sinf(angle);
    for (int i=0; i<FLECKS; ++i) {
        point_t a=p->pebbles[i];
        g_disc(CX+(int)(a.x*c+a.y*s),CY+(int)(a.y*c-a.x*s),1,0xaff4ff);
    }
    if (p->running) {
        float a=p->to_peak*(6.2831853f/LAP_MS);
        float vx=sinf(a), vy=-cosf(a);
        spike(CX,CY,vx,vy);
        if (p->passed || p->to_peak<PASS_MS/4) spike(CX,CY,-vx,-vy);
    }
    int kick=p->stumble*(280-p->stumble)/1500;
    dino(CX-kick/3,GROUND-lift(p)-kick,3,g->ms/(p->running ? 90 : 240),
         p->jump<JUMP_MS || kick>0, p->stumble>0 || g->ms%2880<95);
    char count[3]={(char)('0'+g->score/10%10),(char)('0'+g->score%10),0};
    g_text(CX,311,3,0xeaffff,count);
}

static void icon(int x,int y)
{
    globe(x,y+6,12,1);
    dino(x,y-7,1,1,false,false);
    g_rect(x-17,y-10,3,3,0x76c6ff);
    g_rect(x+15,y-4,2,2,0xdeffff);
    g_rect(x+11,y-16,2,2,0x76c6ff);
}

const game_def_t fidget_planet={
    "Dino Orbit","Дино на орбите",
    "Tap to jump over the spikes.\nTap again after a stumble.",
    "Касайся, чтобы перепрыгнуть шип.\nЗадел шип? Коснись ещё раз.",
    0x53baff,icon,start,event,draw
};
