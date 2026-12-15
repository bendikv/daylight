// Pocket Pool. Drag back on the coral ball, or simply tap where to shoot.
// Positions are relative to the centre of a 360px round table on both boards.
#include "fidget_rim.h"
#include <math.h>

enum { N=11, R=11, CENTRE=180, RAIL=149, SINK=21 };
typedef struct { float x,y,vx,vy; int sunk; } marble_t;
typedef struct {
    marble_t b[N];
    float dx,dy,power;
    int impact, clear, press_x,press_y;
    bool aim,pull,on_cue,played;
} pool_t;
_Static_assert(sizeof(pool_t)<=sizeof(((game_t *)0)->state),"pool state");
static const int pocket[6][2]={{144,0},{72,125},{-72,125},{-144,0},{-72,-125},{72,-125}};

static float sq(float x,float y) { return x*x+y*y; }
static void start(game_t *g)
{
    pool_t *p=(pool_t *)g->state.data;
    *p=(pool_t){0};
    p->b[0].y=85;
    int k=1;
    for (int row=0;row<4;row++)
        for (int j=0;j<=row;j++)
            p->b[k++]=(marble_t){.x=(2*j-row)*11.25f,.y=-23-row*19.5f};
    g->dirty=true;
}

static void respot(pool_t *p)
{
    // Start on the foot spot unless another ball rolled over it.
    for (int i=0;i<N;i++) {
        int x=i ? (i%5-2)*26 : 0, y=i ? 57-(i-1)/5*26 : 85;
        int j=1;
        for (;j<N;++j) if (!p->b[j].sunk && sq(x-p->b[j].x,y-p->b[j].y)<23*23) break;
        if (j==N) { p->b[0]=(marble_t){.x=x,.y=y}; return; }
    }
}

static void sound(pool_t *p,int tone)
{
    if (!p->impact || tone==55) { g_chime(tone); p->impact=42; }
}

static void roll(pool_t *p,int ms)
{
    float dt=ms*.001f;
    for (int i=0;i<N;i++) {
        marble_t *b=&p->b[i];
        if (b->sunk) continue;
        b->x+=b->vx*dt; b->y+=b->vy*dt;
        float speed2=sq(b->vx,b->vy);
        if (speed2<9) b->vx=b->vy=0;
        else {
            float friction=1.f-dt*(.62f+42.f/sqrtf(speed2));
            b->vx*=friction; b->vy*=friction;
        }
    }
    for (int i=0;i<N;i++) {
        marble_t *a=&p->b[i];
        if (a->sunk) continue;
        for (int j=i+1;j<N;j++) {
            marble_t *b=&p->b[j];
            if (b->sunk) continue;
            float x=b->x-a->x,y=b->y-a->y,d2=sq(x,y);
            if (d2>=4*R*R) continue;
            if (d2<.001f) { x=1; y=0; d2=1; }
            float d=sqrtf(d2);
            x/=d; y/=d;
            float overlap=R-d*.5f;
            a->x-=x*overlap; a->y-=y*overlap;
            b->x+=x*overlap; b->y+=y*overlap;
            float along=(a->vx-b->vx)*x+(a->vy-b->vy)*y;
            if (along<=0) continue;
            if (along>64) sound(p,54);
            float impulse=.982f*along;
            a->vx-=impulse*x; a->vy-=impulse*y;
            b->vx+=impulse*x; b->vy+=impulse*y;
        }
        float radius=sq(a->x,a->y);
        if (radius<120*120) continue;
        for (int k=0;k<6;k++) {
            if (sq(a->x-pocket[k][0],a->y-pocket[k][1])>SINK*SINK) continue;
            if (!i) p->aim=false;
            a->sunk=1; a->vx=a->vy=0;
            sound(p,55);
            break;
        }
        if (a->sunk || radius<RAIL*RAIL) continue;
        float r=sqrtf(radius), nx=a->x/r,ny=a->y/r;
        float speed=a->vx*nx+a->vy*ny;
        a->x=nx*RAIL; a->y=ny*RAIL;
        if (speed>0) {
            if (speed>120) sound(p,54);
            a->vx-=1.89f*speed*nx; a->vy-=1.89f*speed*ny;
        }
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    pool_t *p=(pool_t *)g->state.data;
    marble_t *cue=p->b;
    if (e==G_TICK) {
        if (p->impact>0) p->impact=dt>=p->impact?0:p->impact-dt;
        int left=0;
        bool active=false;
        for (int i=0;i<N;i++) {
            marble_t *b=&p->b[i];
            if (b->sunk) {
                if (b->sunk<310) { b->sunk+=dt; g->dirty=true; }
            } else {
                if (i) ++left;
                active|=b->vx!=0 || b->vy!=0;
            }
        }
        if (cue->sunk>=310) { respot(p); g->dirty=true; }
        if (!left && (p->clear+=dt)>=670) { start(g); return; }
        if (!active) return;
        // A shot travels at most five pixels per step, well below a radius.
        for (;dt>0;dt-=5) roll(p,dt<5?dt:5);
        g->dirty=true;
        return;
    }
    if (e==G_CANCEL) { p->aim=false; g->dirty=true; return; }
    if (cue->sunk || p->clear) return;
    float dx=x-CENTRE-cue->x,dy=y-CENTRE-cue->y;
    if (e==G_DOWN) {
        if (sq(cue->vx,cue->vy)>65*65) return;
        p->pull=sq(dx,dy)<36*36;
        p->on_cue=sq(dx,dy)<=R*R;
        p->press_x=x; p->press_y=y;
        p->aim=true;
        cue->vx=cue->vy=0;
    }
    if (!p->aim) return;
    // A finger rarely lands at the cue's exact centre. Only a real pull
    // reverses the shot, and its direction follows the gesture itself.
    bool pull=p->pull && sq(x-p->press_x,y-p->press_y)>6*6;
    if (pull) { dx=x-p->press_x; dy=y-p->press_y; }
    else if (p->on_cue) dx=dy=0;
    float d=sqrtf(sq(dx,dy));
    float norm=d<1?0:(pull ? -1.f : 1.f)/d;
    p->dx=dx*norm; p->dy=dy*norm;
    p->power=pull?fminf(d/61.f,1.f):.88f;
    if (e==G_UP) {
        p->aim=false;
        if (d>6) {
            p->played=true;
            float speed=100+890*p->power;
            cue->vx=speed*p->dx; cue->vy=speed*p->dy;
            sound(p,54);
        }
    }
    g->dirty=true;
}

static void pearl(int x,int y,int r,bool cue)
{
    if (r<2) return;
    g_disc(x,y+2,r,0x020517);
    g_disc(x,y,r,cue?0xe23256:0x9ea9ea);
    g_disc(x,y-1,r-1,cue?0xff674b:0xe6edff);
    g_disc(x-r/4,y-r/3,r/2,cue?0xff9876:G_WHITE);
    g_rect(x-r/2,y-r/2,3,3,G_WHITE);
}

static void draw(const game_t *g)
{
    const pool_t *p=(const pool_t *)g->state.data;
    g_disc(180,180,161,0x09152f);
    fidget_rail(163,0x233869,0x668bca);
    g_rect(108,99,144,1,0x233869);
    g_rect(108,261,144,1,0x233869);
    for (int k=0;k<6;k++) {
        int x=180+pocket[k][0],y=180+pocket[k][1];
        g_disc(x,y,17,0x6188cc);
        g_disc(x,y,15,0x01030a);
        g_rect(x-4,y+12,9,1,G_AQUA);
    }
    if (!p->played && !p->aim) {
        for (int y=202;y<=246;y+=9) g_disc(180,y,1,0x7494be);
        g_line(173,197,180,190,2,G_GOLD);
        g_line(187,197,180,190,2,G_GOLD);
    }
    if (p->aim) {
        int x=180+(int)p->b[0].x,y=180+(int)p->b[0].y;
        for (int i=16;i<=304;i+=9) {
            int ax=x+(int)(p->dx*i),ay=y+(int)(p->dy*i);
            if (sq(ax-180,ay-180)>154*154) break;
            g_disc(ax,ay,1,i<150*p->power?G_GOLD:0x7494be);
        }
        int r=13+(int)(42*p->power);
        g_line(x,y,x-(int)(r*p->dx),y-(int)(r*p->dy),3,G_GOLD);
    }
    for (int i=0;i<N;i++) {
        const marble_t *b=&p->b[i];
        pearl(180+(int)b->x,180+(int)b->y,R-b->sunk/17,!i);
    }
}
static void icon(int x,int y)
{
    g_disc(x,y,20,0x416bda);g_disc(x,y,18,0x0b1939);
    for (int i=0;i<3;i++) pearl(x+(i-1)*9,y-8,4,false);
    pearl(x-5,y,4,false);pearl(x+5,y,4,false);pearl(x,y+10,4,true);
}
const game_def_t fidget_pool={
    "Pool","Бильярд",
    "Tap to aim and shoot.\nOr pull the coral ball\nback and release.",
    "Коснись цели или\nоттяни красный шар\nи отпусти.",
    0xff8062,icon,start,event,draw
};
