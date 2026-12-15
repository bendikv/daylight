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
    bool down, moved, brake;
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
    // Count from the previous click so a resting finger on the index
    // can't repeatedly fire the ratchet.
    s->travel+=delta;
    if (fabsf(s->travel)>=pitch) {
        s->travel+=delta<0 ? pitch : -pitch;
        s->flash=FLASH;
        g_chime(58);
    }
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
    } else if (fabsf(delta)>(s->moved ? .018f : .065f)) {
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

static void rotor(const spinner_t *s,int size)
{
    // Cast in one piece, with a steel edge under the lit front face.
    static const int edge[]={0x17239e,0x609aff,0xe0ebff,0xfcffff};
    static const int accent[]={G_MINT,0x6998ff,0xa397ff};
    int x[3],y[3];
    for (int i=0;i<3;i++) {
        float angle=s->angle+i*pitch;
        x[i]=(int)lroundf(sinf(angle)*ORBIT);
        y[i]=-(int)lroundf(cosf(angle)*ORBIT);
    }
    // Paint angular echoes only while the bearings are moving.
    for (int k=size;k>0;k--) {
        float t=s->angle-s->speed*.018f*k;
        int c=k==1 ? 0x414af4 : k==2 ? 0x37218b : 0x1b0e50;
        for (int i=0;i<3;i++,t+=pitch)
            g_disc(CX+(int)(sinf(t)*ORBIT),CX-(int)(cosf(t)*ORBIT),41,c);
    }
    for (int k=0;k<4;k++) {
        int d=k<2 ? k*3 : k+3;
        g_disc(CX,CX,55-d,edge[k]);
        for (int i=0;i<3;i++) {
            spoke(x[i],y[i],29-d,edge[k]);
            g_disc(CX+x[i],CX+y[i],44-d,edge[k]);
        }
    }
    for (int i=0;i<3;i++) {
        int px=CX+x[i], py=CX+y[i];
        g_disc(px,py,29,0xa9c6f3);
        g_disc(px,py,27,0x213573);
        g_disc(px,py,25,accent[i]);
        g_disc(px,py,22,0x162658);
        g_disc(px,py+2,20,0x05081b);
        g_disc(px-13,py-20,3,G_WHITE);
    }
}

static void draw(const game_t *g)
{
    const spinner_t *s=(const spinner_t *)g->state.data;
    fidget_rim();
    float speed=fabsf(s->speed);
    rotor(s,speed>14 ? 3 : speed>8 ? 2 : speed>2 ? 1 : 0);
    int c=s->down ? G_AQUA : s->flash ? G_MINT : 0x638afd;
    g_disc(CX,CX,39,0x8198d8);
    g_disc(CX,CX,37,0x172567);
    g_disc(CX,CX,33,c);
    g_disc(CX,CX,30,0x223168);
    g_disc(CX,CX-2,27,s->brake && s->down ? 0x477de9 : 0x131d42);
    // Alignment marks on the rotating inner race.
    for (int i=0;i<3;i++) {
        float a=s->angle+i*pitch;
        g_disc(CX+(int)lroundf(sinf(a)*32),CX-(int)lroundf(cosf(a)*32),3,G_WHITE);
    }
    g_disc(CX,CX,13,c);
    g_rect(CX-14,CX+2,29,3,0x121b46);
    g_rect(CX-12,CX+8,25,2,0x121b46);
    g_disc(CX,30,7,0x122a6b);
    g_disc(CX,30,s->flash ? 6 : 4,s->flash ? G_WHITE : G_MINT);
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
