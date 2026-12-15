// Pocket Pool. Drag back on the coral ball, or simply tap where to shoot.
// Positions are relative to the centre of a 360px round table on both boards.
#include "fidget_rim.h"
#include <math.h>

enum { N=11, R=11, CENTRE=180, RAIL=149, SINK=21 };
typedef struct { float x,y,vx,vy; int sunk, hole; } marble_t;
typedef struct {
    marble_t b[N];
    float dx,dy,power;
    int impact, clear, press_x,press_y;
    int spark, sx, sy;
    bool aim,pull,on_cue,dragged,played;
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

static void strike(pool_t *p,float x,float y)
{
    if (p->impact) return;
    p->sx=CENTRE+(int)x;
    p->sy=CENTRE+(int)y;
    p->spark=120;
    p->impact=42;
    g_chime(54);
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
            if (along>64) strike(p,a->x+x*R,a->y+y*R);
            float impulse=.982f*along;
            a->vx-=impulse*x; a->vy-=impulse*y;
            b->vx+=impulse*x; b->vy+=impulse*y;
        }
        float radius=sq(a->x,a->y);
        if (radius<120*120) continue;
        for (int k=0;k<6;k++) {
            if (sq(a->x-pocket[k][0],a->y-pocket[k][1])>SINK*SINK) continue;
            if (!i) p->aim=false;
            a->sunk=1; a->hole=k; a->vx=a->vy=0;
            p->impact=42;
            g_chime(55);
            break;
        }
        if (a->sunk || radius<RAIL*RAIL) continue;
        float r=sqrtf(radius), nx=a->x/r,ny=a->y/r;
        float speed=a->vx*nx+a->vy*ny;
        a->x=nx*RAIL; a->y=ny*RAIL;
        if (speed>0) {
            if (speed>120) strike(p,nx*160,ny*160);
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
        if (p->spark>0) { p->spark-=dt; g->dirty=true; }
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
        p->aim=true; p->dragged=false;
        cue->vx=cue->vy=0;
    }
    if (!p->aim) return;
    // A finger rarely lands at the cue's exact centre. Only a real pull
    // reverses the shot, and its direction follows the gesture itself.
    bool pull=p->pull && sq(x-p->press_x,y-p->press_y)>6*6;
    if (pull) {
        p->dragged=true;
        dx=x-p->press_x; dy=y-p->press_y;
    } else if (p->on_cue || p->dragged) dx=dy=0;
    float d=sqrtf(sq(dx,dy));
    float norm=d<1?0:(pull ? -1.f : 1.f)/d;
    p->dx=dx*norm; p->dy=dy*norm;
    // Leave room for a short putt even on a small circular touchscreen.
    p->power=pull?fminf((d-6)/55.f,1.f):.88f;
    if (e==G_UP) {
        p->aim=false;
        if (d>6) {
            p->played=true;
            float speed=42+948*p->power;
            cue->vx=speed*p->dx; cue->vy=speed*p->dy;
            strike(p,cue->x-R*p->dx,cue->y-R*p->dy);
        }
    }
    g->dirty=true;
}

static void pearl(int x,int y,int r,bool cue)
{
    if (r<2) return;
    g_disc(x,y,r,cue?0xa32454:0x6879bd);
    g_disc(x,y-1,r-1,cue?0xf34455:0xb2ceff);
    if (r>3) g_disc(x-1,y-2,r-3,cue?0xff7656:0xe2efff);
    g_disc(x-r/4,y-r/3,r/2,cue?0xffa073:G_WHITE);
    g_rect(x-r/2,y-r/2,3,3,G_WHITE);
    if (r>=6) g_rect(x+2,y+r-4,3,2,cue?0xffbac5:G_WHITE);
}

static void table(void)
{
    // One pass over the felt, from the cushion to the pool of light.
    static const int radius[]={161,156,151,143,123,94};
    static const int ink[]={0x132956,0x051c41,0x093354,0x0b4565,0x0d4e6e,0x105675};
    int extent[6]={161,156,151,143,123,94};
    for (int y=0;y<=161;y++) {
        int prev=0;
        for (int i=0;i<6 && y<=radius[i];++i) {
            int d=extent[i];
            while (d*d+y*y>radius[i]*radius[i]+radius[i]) --d;
            extent[i]=d;
            for (int sign=y?-1:1;sign<=1;sign+=2) {
                int row=180+sign*y;
                if (i) {
                    g_rect(180-prev,row,prev-d,1,ink[i-1]);
                    g_rect(181+d,row,prev-d,1,ink[i-1]);
                }
                if (i==5 || y>radius[i+1]) g_rect(180-d,row,2*d+1,1,ink[i]);
            }
            prev=d;
        }
    }
    fidget_rail(163,0x4e3264,0xf0b970);
    for (int k=0;k<6;k++) {
        int x=180+pocket[k][0],y=180+pocket[k][1];
        g_disc(x,y,19,0x061631);
        g_disc(x,y,17,0xf2bf79);
        g_disc(x,y,15,0x27446a);
        g_disc(x,y+1,13,0x02051a);
        g_rect(x-4,y+13,9,1,G_AQUA);
    }
    for (int s=-1;s<=1;s+=2) {
        int y=180+81*s;
        g_rect(68,y,225,1,0x277589);
        g_disc(66,y,3,0x8bdbc4); g_disc(294,y,3,0x8bdbc4);
        g_disc(180,180+157*s,3,G_GOLD);
    }
    g_disc(180,180,14,0x1b6b82);
    g_rect(166,182,29,3,0x105675);
    g_rect(167,188,27,2,0x105675);
}

// First contact of the cue's swept circle, using the same radius as roll().
static float contact(const pool_t *p,int *target)
{
    const marble_t *cue=p->b;
    float projection=cue->x*p->dx+cue->y*p->dy;
    float distance=sqrtf(fmaxf(0,projection*projection+RAIL*RAIL-sq(cue->x,cue->y)))-projection;
    *target=0;
    for (int j=1;j<N;j++) {
        const marble_t *b=&p->b[j];
        if (b->sunk) continue;
        float dx=b->x-cue->x, dy=b->y-cue->y;
        float along=dx*p->dx+dy*p->dy, across=dx*p->dy-dy*p->dx;
        if (along<=0 || fabsf(across)>=2*R) continue;
        float d=along-sqrtf(4*R*R-across*across);
        if (d<distance) { distance=d; *target=j; }
    }
    return distance;
}

static void guide(const pool_t *p)
{
    if (!p->dx && !p->dy) return;
    int target;
    float d=contact(p,&target);
    int x=180+(int)p->b[0].x,y=180+(int)p->b[0].y;
    for (int i=16;i<d;i+=8) {
        int ax=x+(int)(p->dx*i),ay=y+(int)(p->dy*i);
        g_disc(ax,ay,2,i<150*p->power?G_GOLD:0x83bfce);
    }
    if (target) {
        int ax=x+(int)(d*p->dx),ay=y+(int)(d*p->dy);
        int bx=180+(int)p->b[target].x,by=180+(int)p->b[target].y;
        g_disc(ax,ay,R,0xffed8c);
        g_disc(ax,ay,R-2,0x134565);
        g_line(bx,by,bx+(bx-ax),by+(by-ay),2,G_MINT);
    }
    int r=13+(int)(42*p->power);
    g_line(x,y,x-(int)(r*p->dx),y-(int)(r*p->dy),5,0x992e4e);
    g_line(x,y-1,x-(int)(r*p->dx),y-1-(int)(r*p->dy),3,G_GOLD);
}

static void draw(const game_t *g)
{
    const pool_t *p=(const pool_t *)g->state.data;
    table();
    if (!p->played && !p->aim) {
        for (int y=212;y<=246;y+=9) g_disc(180,y,1,0x8ceaff);
        g_line(173,207,180,200,2,G_GOLD);
        g_line(187,207,180,200,2,G_GOLD);
    }
    // Shadows belong on the cloth, never on top of another ball.
    for (int i=0;i<N;i++) {
        const marble_t *b=&p->b[i];
        if (!b->sunk) g_disc(182+(int)b->x,184+(int)b->y,R,0x031935);
    }
    if (p->aim) guide(p);
    for (int i=0;i<N;i++) {
        const marble_t *b=&p->b[i];
        int x=180+(int)b->x, y=180+(int)b->y;
        if (b->sunk) {
            if (b->sunk>=310) continue;
            int hx=180+pocket[b->hole][0],hy=180+pocket[b->hole][1];
            int a=b->sunk<132 ? b->sunk : 132;
            x+=(hx-x)*a/132; y+=(hy-y)*a/132;
            int d=12+b->sunk/24;
            for (int s=-1;s<=1;s+=2) {
                g_disc(hx+s*d,hy,2,G_GOLD);
                g_disc(hx,hy+s*d,2,G_MINT);
            }
        }
        pearl(x,y,R-b->sunk/21,!i);
    }
    if (p->spark>0) {
        int d=4+(120-p->spark)/12;
        for (int s=-1;s<=1;s+=2) {
            g_rect(p->sx+s*d-1,p->sy-1,3,3,G_GOLD);
            g_rect(p->sx-1,p->sy+s*d-1,3,3,G_WHITE);
        }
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
