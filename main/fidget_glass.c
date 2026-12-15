// Fracture a fresh pane by touch. Each site owns the area nearer to it
// than to any other site. Those same edges belong to the flying fragments.
#include "arcade_game.h"
#include "fidget_rim.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void star(int x,int y,int r,int ink);
#include "glass_ink.h"

enum { MID=180, R=150, SIDES=36, CELLS=18, HITS=6, STRIDE=54,
       GLOW=220, BREAK=110, FLIGHT=610, RESET=BREAK+FLIGHT };
typedef struct { int16_t x,y; } pt_t;
typedef struct { float x,y; } vec_t;
typedef struct {
    pt_t center, velocity;
    int spin, tint, first, count, reveal;
} shard_t;
typedef struct {
    shard_t shards[CELLS];
    // A clipped Voronoi partition has at most 6*n + boundary edges
    // across all polygons. Spare room for vertices on the circular rim.
    pt_t corners[CELLS*8+SIDES];
    // Use the toy's reserved storage rather than the display task stack.
    vec_t rim[SIDES],work[2][SIDES+CELLS];
    pt_t last;
    int hits, age;
    bool down, painting, header;
    ink_t *ink;
} glass_t;
_Static_assert(sizeof(glass_t)<=sizeof(((game_t *)0)->state),"glass state");

// Clip a convex polygon to the half plane containing the site's center.
// Float is used only when making a pane. Snap to pixels after clipping.
static int bisect(vec_t *to,const vec_t *from,int n,pt_t center,pt_t other)
{
    int dx=other.x-center.x,dy=other.y-center.y;
    float mid=0.5f*((other.x+center.x)*dx+(other.y+center.y)*dy);
    vec_t a=from[n-1];
    float da=a.x*dx+a.y*dy-mid;
    int m=0;
    for (int i=0;i<n;++i) {
        vec_t b=from[i];
        float db=b.x*dx+b.y*dy-mid;
        if ((da<0)!=(db<0)) {
            float k=da/(da-db);
            to[m++]=(vec_t){a.x+(b.x-a.x)*k,a.y+(b.y-a.y)*k};
        }
        if (db<0) to[m++]=b;
        a=b;
        da=db;
    }
    return m;
}

static bool pane(game_t *g,glass_t *s)
{
    // Nested, independently turned rings give the pieces varied outlines
    // without the tiny slivers left by unconstrained random points.
    float offset=0;
    for (int i=0;i<CELLS;++i) {
        if (i==0 || i==1 || i==7) offset=g_rand(g,628)*.01f;
        int ring=i<7 ? 6 : 11;
        float angle=offset+6.2831853f*i/ring+(g_rand(g,23)-11)*.01f;
        float u=cosf(angle), v=sinf(angle);
        int d=i==0 ? 8 : i<7 ? 51+g_rand(g,30) : 109+g_rand(g,28);
        int speed=230+g_rand(g,76);
        shard_t *p=s->shards+i;
        *p=(shard_t){.center={MID+lroundf(u*d),MID+lroundf(v*d)},
                     .velocity={lroundf(u*speed),lroundf(v*speed)},
                     .spin=(g_rand(g,241)+65)*(i%2 ? 1 : -1),
                     .tint=g_rand(g,5)};
    }
    for (int i=0;i<SIDES;++i) {
        float a=6.2831853f*i/SIDES;
        s->rim[i]=(vec_t){MID+R*cosf(a),MID+R*sinf(a)};
    }
    int used=0;
    for (int i=0;i<CELLS;++i) {
        shard_t *p=s->shards+i;
        const vec_t *src=s->rim;
        int n=SIDES,buf=0;
        for (int j=0;j<CELLS && n;j++) if (i!=j) {
            n=bisect(s->work[buf],src,n,p->center,s->shards[j].center);
            src=s->work[buf];
            buf=1-buf;
        }
        if (n<3 || used+n>(int)(sizeof(s->corners)/sizeof(*s->corners))) return false;
        p->first=used;
        p->count=n;
        for (int j=0;j<n;j++)
            s->corners[used++]=(pt_t){lroundf(src[j].x),lroundf(src[j].y)};
    }
    return true;
}

static int length2(int x,int y) { return x*x+y*y; }

static void strike(game_t *g,glass_t *s,int x,int y)
{
    if (!s->hits && !pane(g,s)) { s->down=false; return; }
    s->last=(pt_t){x,y};
    s->age=0;
    ++s->hits;
    for (int j=0;j<CELLS/HITS;++j) {
        shard_t *best=NULL;
        int dist=0;
        for (int i=0;i<CELLS;++i) {
            shard_t *p=s->shards+i;
            int d=length2(x-p->center.x,y-p->center.y);
            if (!p->reveal && (!best || d<dist)) { best=p; dist=d; }
        }
        if (best) best->reveal=s->hits;
    }
    if (s->hits==HITS) s->down=false;
    g_chime(s->hits==HITS ? 57 : 56);
    g->dirty=true;
}

static void start(game_t *g)
{
    memset(g->state.data,0,sizeof(glass_t));
    g->dirty=true;
}

void fidget_glass_close(game_t *g)
{
    glass_t *s=(glass_t *)g->state.data;
    free(s->ink);
    s->ink=NULL;
    s->painting=false;
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    glass_t *s=(glass_t *)g->state.data;
    if (s->painting) {
        s->painting=ink_event(s->ink,g,e,x,y,dt);
        return;
    }
    if (e==G_TICK) {
        if (s->hits && (s->hits==HITS || s->age<GLOW)) {
            s->age+=dt;
            if (s->hits==HITS && s->age>=RESET) {
                ink_t *saved=s->ink;
                start(g);
                s->ink=saved;
            }
            g->dirty=true;
        }
        return;
    }
    if (e==G_CANCEL || s->hits==HITS) {
        if (s->header) g->dirty=true;
        s->down=s->header=false;
        return;
    }
    bool button=abs(x-MID)<62 && y>=10 && y<65;
    if (e==G_DOWN && button) {
        s->header=true;
        g->dirty=true;
        return;
    }
    if (s->header) {
        if (button && e==G_UP) {
            if (!s->ink) s->ink=ink_open();
            s->painting=s->ink!=NULL;
            if (s->painting) g_chime(59);
        }
        if (!button || e==G_UP) s->header=false;
        g->dirty=true;
        return;
    }
    if (e==G_DOWN) {
        s->down=length2(x-MID,y-MID)<=168*168;
        if (s->down) strike(g,s,x,y);
        return;
    }
    // Keep fast swipes continuous even when only the endpoints arrive.
    while (s->down) {
        int dx=x-s->last.x, dy=y-s->last.y, d=length2(dx,dy);
        if (d<STRIDE*STRIDE) break;
        float k=STRIDE/sqrtf((float)d);
        int px=s->last.x+lroundf(dx*k), py=s->last.y+lroundf(dy*k);
        if (length2(px-MID,py-MID)>168*168) break;
        strike(g,s,px,py);
    }
    if (e==G_UP) s->down=false;
}

static void star(int x,int y,int r,int ink)
{
    g_rect(x-r,y-1,2*r+1,3,ink);
    g_rect(x-1,y-r,3,2*r+1,ink);
    g_rect(x-1,y-1,3,3,G_WHITE);
}

// Follow the two polygon chains from the highest corner to the lowest.
// The long diagonal streak is a reflection in the freshly exposed face.
static void face(const pt_t *v,int n,int ink,int glint)
{
    int top=0, bottom=0;
    for (int j=1;j<n;++j) {
        if (v[j].y<v[top].y) top=j;
        if (v[j].y>v[bottom].y) bottom=j;
    }
    int a[2]={top,top}, x[2]={0,0}, step[2]={0,0};
    for (int y=v[top].y;y<v[bottom].y && y<360;++y) {
        for (int i=0;i<2;++i) {
            while (v[a[i]].y<=y) {
                pt_t p=v[a[i]];
                a[i]=(a[i]+(i ? 1 : n-1))%n;
                pt_t q=v[a[i]];
                int h=q.y-p.y;
                if (h>0) {
                    x[i]=p.x*256+128;
                    step[i]=(q.x-p.x)*256/h;
                }
            }
        }
        int left=x[0]/256, right=x[1]/256;
        if (left>right) { int t=left; left=right; right=t; }
        g_rect(left,y,right-left+1,1,ink);
        int u=v[top].x+(v[bottom].y-y)/2-13;
        if (u-5>=left && u-5<right) g_rect(u-5,y,2,1,glint);
        int end=u+7;
        if (u<left) u=left;
        if (end>right) end=right;
        if (end>u) g_rect(u,y,end-u,1,glint);
        x[0]+=step[0];x[1]+=step[1];
    }
}

static const int deep[]={0x0c1944,0x1c1439,0x161c53,0x071735,0x171345};
static const int tint[]={0x1f469e,0x622d97,0x493bca,0x174992,0x44229d};
static const int bright[]={0x8cdcff,0xeca3ff,0xb4acff,0x6cf2ff,0xbd88ff};

static void flying(const glass_t *s,const shard_t *p,int t)
{
    int d=t*(2*t+FLIGHT)/(3*FLIGHT);
    int x=p->center.x+p->velocity.x*d/FLIGHT;
    int y=p->center.y+p->velocity.y*d/FLIGHT + t*t/9600;
    if (x<-90 || x>450 || y<-90 || y>450) return;
    float a=p->spin*t*.000025f;
    float scale=1.f-.53f*t/FLIGHT;
    int cs=(int)(256*scale*cosf(a)), sn=(int)(256*scale*sinf(a));
    pt_t points[SIDES+CELLS];
    for (int i=0;i<p->count;i++) {
        pt_t v=s->corners[p->first+i];
        int dx=v.x-p->center.x, dy=v.y-p->center.y;
        points[i]=(pt_t){x+(dx*cs+dy*sn)/256,y+(dy*cs-dx*sn)/256};
    }
    int c=p->tint;
    face(points,p->count,tint[c],bright[c]);
    for (int i=0;i<p->count;i++) {
        pt_t b=points[i], z=points[(i+1)%p->count];
        g_line(b.x,b.y,z.x,z.y,2,b.x>z.x ? bright[c] : G_WHITE);
    }
}

static void glitter(const glass_t *s,int t)
{
    for (int i=0;i<CELLS;i++) {
        const shard_t *p=s->shards+i;
        int u=(t*(i%5+2)+i*17)/8;
        int x=p->center.x+p->velocity.y*u/460;
        int y=p->center.y-p->velocity.x*u/460+t*t/3600;
        int r=2+((t/40+i)%5);
        if (t<480) star(x,y,r,bright[p->tint]);
        else g_rect(x-1,y-1,2,2,tint[p->tint]);
    }
}

static void draw(const game_t *g)
{
    const glass_t *s=(const glass_t *)g->state.data;
    if (s->painting) { draw_ink(s->ink); return; }
    if (s->hits==HITS && s->age>=BREAK) {
        int t=s->age-BREAK;
        for (int i=0;i<CELLS;i++) flying(s,s->shards+i,t);
        glitter(s,t);
        return;
    }
    // Edge-lit, dark glass. Leave the centre clear for new cracks.
    for (int y=-146,x=0;y<=146;y++) {
        while ((x+1)*(x+1)+y*y<=146*146) x++;
        while (x*x+y*y>146*146) x--;
        int c=(y+146)/18;
        int r=6+c/2, b=39+c, green=23-c/2;
        g_rect(180-x,180+y,2*x+1,1,(r<<16)|(green<<8)|b);
        if (x>8) {
            g_rect(180-x,180+y,4,1,0x23508e);
            g_rect(177+x,180+y,4,1,0x532884);
        }
    }
    // Twin window reflections, clipped just inside the unbroken rim.
    if (!s->hits) {
        const int shade[]={0x081125,0x0e1d39,0x152d50,0x1d4063,0x2b5274};
        int edge=R-4;
        for (int dy=0;dy<=R-4;dy++) {
            while (edge*edge+dy*dy>(R-4)*(R-4)) --edge;
            for (int y=dy ? -dy : 0;;y=dy) {
                int x=MID-65-y/2;
                int level=y<-70 ? 4 : y<-36 ? 3 : y<0 ? 2 : y<36 ? 1 : 0;
                for (int i=0;i<2;i++) {
                    int a=x+i*30,b=a+(i ? 7 : 21);
                    if (a<MID-edge) a=MID-edge;
                    if (b>MID+edge) b=MID+edge;
                    if (b>a) g_rect(a,MID+y,b-a,1,shade[level]);
                }
                if (y==dy) break;
            }
        }
    }
    for (int pass=0;pass<2;pass++) for (int i=0;i<CELLS;i++) {
        const shard_t *p=s->shards+i;
        if (!p->reveal) continue;
        bool hot=p->reveal==s->hits && s->age<120;
        const pt_t *corners=s->corners+p->first;
        int c=p->tint;
        if (!pass) face(corners,p->count,hot ? tint[c] : deep[c],hot ? bright[c] : tint[c]);
        else for (int j=0;j<p->count;j++) {
            pt_t a=corners[j],b=corners[(j+1)%p->count];
            g_line(a.x,a.y,b.x,b.y,3,tint[c]);
            g_line(a.x,a.y,b.x,b.y,1,hot || j%3==1 ? G_WHITE : bright[c]);
        }
    }
    fidget_rim();
    star(90,60,5,0xbdeaff);
    star(305,263,4,0xceb7ff);
    if (s->hits!=HITS) {
        g_box(124,21,112,40,s->header?0x497bff:0x2442be);
        g_box(126,23,108,34,s->header?G_BLUE:0x14255e);
        g_line(138,46,150,34,6,G_GOLD);
        g_rect(133,47,5,5,G_WHITE);
        g_text(192,33,2,G_WHITE,g_ru()?"Рисуй":"Draw");
    }
    if (s->hits && s->age<GLOW) {
        int d=2+s->age/5;
        for (int j=0;j<11;j++) {
            pt_t v=s->shards[j+7].velocity;
            int x=s->last.x+v.x*d/240,y=s->last.y+v.y*d/240;
            star(x,y,5-s->age/55,bright[j%5]);
        }
    }
}

static void icon(int x,int y)
{
    g_disc(x,y,20,0x9070ef);
    g_disc(x,y,18,0x161941);
    g_line(x-17,y-6,x-4,y-3,2,G_WHITE);
    g_line(x-4,y-3,x+6,y-17,2,G_WHITE);
    g_line(x-4,y-3,x+3,y+8,2,0xa694ff);
    g_line(x+3,y+8,x+17,y+5,2,0x91ebff);
    g_line(x+3,y+8,x-2,y+17,2,0xa694ff);
    star(x-5,y-3,5,0xabeeff);
}

const game_def_t fidget_glass={
    "Glass","Стекло",
    "Tap or drag to crack the glass.\nDraw opens a neon canvas.\nTap Trace for a guide.",
    "Коснись стекла для трещин.\nРисуй открывает холст.\nНажми Урок для обводки.",
    0xbca5ff,icon,start,event,draw
};
