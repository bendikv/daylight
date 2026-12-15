// Three weighted arms, a central brake and a click as each weight passes north.
#include "arcade_game.h"
#include "fidget_rim.h"
#include <math.h>
#include <stdlib.h>

enum { CX=180, ORBIT=98, BRAKE=36, FLASH=85 };
static const float turn=6.283185307f, pitch=2.094395102f, limit=18.f;

typedef struct {
    float angle, speed, travel, finger;
    unsigned stamp;
    int flash;
    bool down, moved, brake, armed;
} spinner_t;
_Static_assert(sizeof(spinner_t)<=sizeof(((game_t *)0)->state),"spinner state");

static void start(game_t *g)
{
    *(spinner_t *)g->state.data=(spinner_t){0};
    g->dirty=true;
}

static void rotate(spinner_t *s,float delta)
{
    s->angle+=delta;
    if (s->angle>=turn) s->angle-=turn;
    if (s->angle<0) s->angle+=turn;
    // Follow the actual marker even when reversing. A little hysteresis
    // keeps a resting finger from ratcheting back and forth at north.
    float previous=s->travel;
    s->travel+=delta;
    bool crossed=fabsf(s->travel)>=pitch;
    if (crossed) s->travel+=delta<0 ? pitch : -pitch;
    if (crossed || (s->armed && previous*s->travel<=0)) {
        s->armed=false;
        s->flash=FLASH;
        g_chime(58);
    }
    if (fabsf(s->travel)>.11f) s->armed=true;
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    spinner_t *s=(spinner_t *)g->state.data;
    if (e==G_TICK) {
        if (s->flash>0) {
            s->flash=dt>s->flash ? 0 : s->flash-dt;
            g->dirty=true;
        }
        if (!s->speed) return;
        if (s->down) {
            if (g->ms-s->stamp>95) {
                s->speed=0;
                g->dirty=true;
            }
            return;
        }
        // Dry bearing friction plus a drag term. The last turn coasts
        // smoothly to rest without ever reversing.
        float v=fabsf(s->speed), t=dt*.001f, next=v-(1.65f+.27f*v)*t;
        if (next<0) next=0;
        if (s->speed<0) next=-next;
        rotate(s,(s->speed+next)*.5f*t);
        s->speed=next;
        g->dirty=true;
        return;
    }
    if (e==G_CANCEL) {
        if (s->down) {
            s->down=false;
            s->speed=0;
            g->dirty=true;
        }
        return;
    }
    int dx=x-CX, dy=y-CX;
    if (e==G_DOWN) {
        s->down=true;
        s->moved=false;
        s->speed=0;
        s->stamp=g->ms;
        s->finger=atan2f((float)dx,(float)-dy);
        s->brake=dx*dx+dy*dy<BRAKE*BRAKE;
        g->dirty=true;
        return;
    }
    if (!s->down) return;
    // Crossing the center catches the bearing instead of suddenly adding
    // half a turn. Reacquire the angle as the finger leaves the hub.
    bool brake=dx*dx+dy*dy<BRAKE*BRAKE;
    float here=atan2f((float)dx,(float)-dy);
    float delta=here-s->finger;
    if (delta>turn*.5f) delta-=turn;
    if (delta<-turn*.5f) delta+=turn;
    unsigned age=g->ms-s->stamp;
    if (brake || s->brake || fabsf(delta)>2.6f) {
        s->speed=0;
        s->brake=brake;
        s->finger=here;
        s->moved=true;
        s->stamp=g->ms;
    } else if (fabsf(delta)>(s->moved ? .012f : .035f)) {
        unsigned sample=age<16 ? 16 : age>70 && fabsf(delta)>.22f ? 70 : age;
        float speed=delta*1000.f/sample;
        if (speed>limit) speed=limit;
        if (speed<-limit) speed=-limit;
        if (age<85 && speed*s->speed>0) speed=.54f*speed+.46f*s->speed;
        s->speed=speed;
        rotate(s,delta);
        s->finger=here;
        s->stamp=g->ms;
        s->moved=true;
    }
    if (e==G_UP) {
        if (!s->moved && age<260) s->speed=12.6f;
        else if (g->ms-s->stamp>95) s->speed=0;
        s->down=false;
    }
    g->dirty=true;
}

// Rasterize across the major axis. Both ends are hidden by the bearings.
static void spoke(int dx,int dy,int width,int color)
{
    bool steep=abs(dy)>abs(dx);
    int a=steep ? dy : dx, b=steep ? dx : dy;
    int len=abs(a), r=(width*ORBIT+len/2)/len;
    for (int i=0;i<len;i++) {
        int p=CX+(a<0 ? -i : i), q=CX+i*b/len;
        if (steep) g_rect(q-r,p,2*r+1,1,color);
        else g_rect(p,q-r,1,2*r+1,color);
    }
}

// Each blade is a third of a turn from the previous one. Compute the
// orientation once per frame and turn the unit vector for each copy.
static void turn_blade(float *x,float *y)
{
    float u=*x, v=*y;
    *x=-.5f*u-.8660254f*v;
    *y= .8660254f*u-.5f*v;
}

static void rotor(const spinner_t *s,int size)
{
    static const int edge[]={0x1a28a7,0x598dff,0xafe3ff,G_WHITE};
    static const int accent[]={G_MINT,0x45c2ff,0xdf87ff};
    int x[3],y[3];
    float u=sinf(s->angle), v=-cosf(s->angle);
    for (int i=0;i<3;i++) {
        x[i]=(int)lroundf(u*ORBIT);
        y[i]=(int)lroundf(v*ORBIT);
        turn_blade(&u,&v);
    }
    // Cast a fan of blue-violet afterimages behind the moving bearings.
    if (size) {
        static const int echo[]={0x5357ff,0x5532cb,0x351475,0x170b40};
        float trail=-s->speed*.015f*size;
        float a=sinf(s->angle+trail), b=-cosf(s->angle+trail);
        float step=s->speed*.015f, c=cosf(step), d=sinf(step);
        for (int k=size;k>0;--k) {
            for (int i=0;i<3;i++) {
                int px=CX+(int)(a*ORBIT), py=CX+(int)(b*ORBIT);
                g_disc(px,py,43-k*2,echo[k-1]);
                g_disc(px,py,24,echo[k]);
                turn_blade(&a,&b);
            }
            float next=a*c-b*d;
            b=a*d+b*c; a=next;
        }
    }
    for (int k=0;k<4;k++) {
        int d=k*2;
        g_disc(CX,CX,55-d,edge[k]);
        for (int i=0;i<3;i++) {
            spoke(x[i],y[i],29-d,edge[k]);
            g_disc(CX+x[i],CX+y[i]-(k==3?2:0),44-d,edge[k]);
        }
    }
    for (int i=0;i<3;i++) {
        int px=CX+x[i], py=CX+y[i];
        g_disc(px,py,32,0xcbdeff);
        g_disc(px,py-1,31,0x7894cf);
        g_disc(px,py,29,0x1a236a);
        g_disc(px,py,26,accent[i]);
        g_disc(px,py-2,23,0x2353a6);
        g_disc(px,py,21,0x091743);
        g_disc(px,py+2,16,0x02081b);
        g_rect(px-15,py-23,9,3,G_WHITE);
        g_rect(px-15,py-23,3,7,G_WHITE);
        g_rect(px+8,py+19,5,2,G_WHITE);
        // A jewel in each arm rotates with the rotor.
        int ax=CX+x[i]*55/ORBIT, ay=CX+y[i]*55/ORBIT;
        g_disc(ax,ay,6,0x9ebded);
        g_disc(ax,ay-1,5,0x233370);
        g_disc(ax,ay-1,3,accent[i]);
    }
}

static void draw(const game_t *g)
{
    const spinner_t *s=(const spinner_t *)g->state.data;
    fidget_rim();
    // Fixed tick marks frame the moving rotor and the three gold detents.
    static const int16_t clock[6][2]={{0,-158},{41,-153},{79,-137},{112,-112},{137,-79},{153,-41}};
    for (int i=0;i<24;i++) {
        int x=clock[i%6][0],y=clock[i%6][1];
        if (i>=12) { x=-x; y=-y; }
        if ((i/6)&1) { int u=x; x=-y; y=u; }
        g_disc(CX+x,CX+y,i%8 ? 2 : 4,i%8 ? 0x334976 : s->flash ? G_WHITE : G_GOLD);
    }
    float speed=fabsf(s->speed);
    rotor(s,speed>14 ? 3 : speed>8 ? 2 : speed>2 ? 1 : 0);
    int c=s->down ? G_AQUA : s->flash ? G_GOLD : 0x699eff;
    g_disc(CX,CX,40,0xaec6f9);
    g_disc(CX,CX,38,0x172567);
    g_disc(CX,CX,35,c);
    g_disc(CX,CX,31,0x192055);
    int y=CX-(s->down && s->brake ? 0 : 3);
    g_disc(CX,y,28,0x487eff);
    g_disc(CX,y+2,26,0x193ab1);
    g_disc(CX,y+4,23,0x132978);
    g_disc(CX,y,14,s->flash ? G_GOLD : G_WHITE);
    g_rect(CX-14,y+2,29,3,0x132978);
    g_rect(CX-12,y+8,25,2,0x132978);
    g_disc(CX,28,9,0x4c345a);
    g_disc(CX,28,7,s->flash ? G_WHITE : G_GOLD);
    if (s->flash) {
        int d=12+(FLASH-s->flash)/6;
        g_rect(CX-d-3,27,5,3,G_GOLD);
        g_rect(CX+d-1,27,5,3,G_GOLD);
        g_rect(CX-1,16,3,3,G_WHITE);
    }
}

static void icon(int cx,int cy)
{
    int x[]={0,12,-12},y[]={-13,7,7};
    for (int i=0;i<3;i++) {
        g_line(cx,cy,cx+x[i],cy+y[i],8,0xe6f2ff);
        g_disc(cx+x[i],cy+y[i],7,G_WHITE);
        g_disc(cx+x[i],cy+y[i],4,i ? G_BLUE : G_MINT);
        g_disc(cx+x[i],cy+y[i],3,G_NAVY);
    }
    g_disc(cx,cy,7,0xe6f2ff);
    g_disc(cx,cy,5,G_BLUE);
    g_disc(cx,cy,2,G_MINT);
}

const game_def_t fidget_spin={
    "Spinner","Спиннер",
    "Tap or flick a blade.\nTurn it either way.\nTouch the hub to stop.",
    "Коснись лопасти или\nраскрути её пальцем.\nЦентр тормозит.",
    0x83eaff,icon,start,event,draw
};
