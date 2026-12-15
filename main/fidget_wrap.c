// Staggered rows of air pockets. Each burst leaves a folded
// translucent film until its pocket fills with air again.
#include "arcade_game.h"

typedef struct { int x,y; } point_t;
#ifdef CONFIG_DAYLIGHT_EMODOT
enum { WIDTH=360, HEIGHT=360, R=59 };
static const point_t cells[]={
    {26,33},{160,33},{294,33},
    {-41,149},{93,149},{227,149},{361,149},
    {26,265},{160,265},{294,265},
    {93,381},{227,381}
};
#else
// All twelve centers are on the glass, outside the two control strips.
enum { WIDTH=320, HEIGHT=240, R=29 };
static const point_t cells[]={
    {75,33},{143,33},{211,33},
    {109,91},{177,91},{245,91},
    {75,149},{143,149},{211,149},
    {109,207},{177,207},{245,207}
};
#endif
enum { COUNT=sizeof(cells)/sizeof(*cells), DENT_MS=72,
       SPARK_MS=245, FILL_MS=2700, RISE_MS=220 };
typedef struct {
    uint16_t age[COUNT], pressed;
    point_t last, dent[COUNT];
    bool down;
} wrap_t;
_Static_assert(sizeof(wrap_t)<=sizeof(((game_t *)0)->state),"wrap state");

static void start(game_t *g) { g->dirty=true; }

static void burst(game_t *g,int x,int y)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    if ((x-180)*(x-180)+(y-180)*(y-180)>180*180) return;
#endif
    wrap_t *w=(wrap_t *)g->state.data;
    for (int n=0; n<(int)COUNT; ++n) {
        int dx=x-cells[n].x,dy=y-cells[n].y;
        int d=dx*dx+dy*dy;
        if (d>(R+12)*(R+12)) w->pressed&=~(1u<<n);
        if (d>(R+4)*(R+4)) continue;
        if (w->age[n] || (w->pressed&(1u<<n))) return;
        w->pressed=1u<<n;
        w->age[n]=1;
        w->dent[n]=(point_t){cells[n].x+dx*2/3,cells[n].y+dy*2/3};
        g->dirty=true;
        g_chime(40+g_rand(g,3));
        return;
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    wrap_t *w=(wrap_t *)g->state.data;
    if (e==G_TICK) {
        for (int n=0; n<(int)COUNT; ++n) {
            int age=w->age[n];
            if (!age) continue;
            int next=age+dt;
            if (age<DENT_MS+SPARK_MS || next>=FILL_MS) g->dirty=true;
            w->age[n]=next>=FILL_MS+RISE_MS ? 0 : next;
        }
        return;
    }
    if (e==G_CANCEL || (unsigned)x>=WIDTH || (unsigned)y>=HEIGHT) {
        w->down=false;
        return;
    }
    if (e==G_DOWN) {
        w->down=true;
        w->pressed=0;
        w->last=(point_t){x,y};
        burst(g,x,y);
    } else if (w->down) {
        // A fast sweep can span several pockets in a single frame.
        int dx=x-w->last.x, dy=y-w->last.y;
        int distance=(dx<0?-dx:dx)+(dy<0?-dy:dy);
        int steps=1+distance/12;
        for (int i=1; i<=steps; ++i)
            burst(g,w->last.x+dx*i/steps,w->last.y+dy*i/steps);
        w->last=(point_t){x,y};
        if (e==G_UP) w->down=false;
    }
}

static void ring(int cx,int cy,int r,int width,int color)
{
    int outer=r, inner=r-width;
    for (int y=0; y<=r; ++y) {
        while (outer*outer+y*y>r*r) --outer;
        while (inner>=0 && inner*inner+y*y>(r-width)*(r-width)) --inner;
        for (int row=cy+y;;row=cy-y) {
            if (inner<0) g_rect(cx-outer,row,2*outer+1,1,color);
            else {
                g_rect(cx-outer,row,outer-inner,1,color);
                g_rect(cx+inner+1,row,outer-inner,1,color);
            }
            if (row==cy-y) break;
        }
    }
}

static void bubble(int cx,int cy,int r)
{
    if (r<6) return;
    // Blue halo, narrow white rim and two curved window reflections.
    ring(cx,cy,r+5,11,0x07132e);
    ring(cx,cy,r+3,8,0x153976);
    ring(cx,cy,r+2,6,0x4c9be5);
    ring(cx,cy,r+1,4,0xabe6ff);
    ring(cx,cy,r,2,0xebffff);
    int h=r-3;
    for (int x=0; x<=r/2; ++x) {
        while (x*x+h*h>(r-3)*(r-3)) --h;
        int w=1+(r/2-x)/7;
        g_rect(cx-x,cy-h,1,w,0x83ceff);
        g_rect(cx+x,cy+h-w+1,1,w,0x83ceff);
        g_rect(cx-x,cy-h-3,1,4,0xffffff);
        g_rect(cx+x,cy+h,1,4,0xffffff);
    }
}

static const point_t rays[]={
    {64,0},{62,17},{55,32},{45,45},{32,55},{17,62},
    {0,64},{-17,62},{-32,55},{-45,45},{-55,32},{-62,17},
    {-64,0},{-62,-17},{-55,-32},{-45,-45},{-32,-55},{-17,-62},
    {0,-64},{17,-62},{32,-55},{45,-45},{55,-32},{62,-17}
};

static const int ice[]={
    0x03102c,0x051938,0x0a2245,0x0e2c57,0x133969,
    0x164477,0x225088,0x285d99,0x336bad,0x427cc1,
    0x5192cf,0x69ade9,0x93cdfd,0xb6eaff
};

// Flat-topped and flat-bottomed triangles are both common in a pleated sheet.
// Incremental edge positions keep the inner loop to integer adds and spans.
static void facet(point_t a,point_t b,point_t c,int color)
{
    point_t t;
    if (a.y>b.y) { t=a; a=b; b=t; }
    if (b.y>c.y) { t=b; b=c; c=t; }
    if (a.y>b.y) { t=a; a=b; b=t; }
    if (c.y==a.y || a.y>=HEIGHT || c.y<0) return;
    int far=a.x*256+128, step=(c.x-a.x)*256/(c.y-a.y);
    for (int i=0; i<2; ++i) {
        point_t p=i ? b : a, q=i ? c : b;
        if (q.y==p.y) continue;
        int near=p.x*256+128, slope=(q.x-p.x)*256/(q.y-p.y);
        for (int y=p.y; y<q.y; ++y,near+=slope,far+=step) {
            int left=(near<far ? near : far)/256;
            int right=(near<far ? far : near)/256;
            g_rect(left,y,right-left+1,1,color);
        }
    }
}

static unsigned noise(unsigned *seed)
{
    *seed=*seed*1664525u+1013904223u;
    return *seed>>24;
}

static void film(int cx,int cy,int id)
{
    // Fixed random phase per pocket. Facets bend at different depths along
    // each ray, without allocating bitmaps or changing texture between frames.
    unsigned seed=0x517cc1b7u*(unsigned)(id+1);
    point_t center={cx+(int)(noise(&seed)%11)-5, cy+(int)(noise(&seed)%11)-5};
    point_t prev[24], edge[24];
    for (int i=0; i<24; ++i) prev[i]=center;
    g_disc(cx,cy,R,0x235793);
    for (int layer=0; layer<4; ++layer) {
        for (int i=0; i<24; ++i) {
            int radius=layer==3 ? R-1 : (10+layer*15+(int)(noise(&seed)%13))*R/59;
            int bend=layer==3 ? 0 : (int)(noise(&seed)%9)-4;
            point_t dir=rays[i];
            edge[i]=(point_t){cx+(dir.x*radius-dir.y*bend)/64,
                              cy+(dir.y*radius+dir.x*bend)/64};
        }
        for (int i=0; i<24; ++i) {
            int j=(i+1)%24;
            int ridge=(i+id)%3;
            int base=(ridge==0 ? 0 : ridge==1 ? 4 : 2)+layer;
            int dark=base+(int)(noise(&seed)%3);
            int light=base+1+(int)(noise(&seed)%5);
            facet(prev[i],edge[i],edge[j],ice[dark]);
            if (layer) facet(prev[i],edge[j],prev[j],ice[light]);
            if (ridge==1) {
                int ref=8+(int)(noise(&seed)%5);
                g_line(prev[i].x,prev[i].y,edge[i].x,edge[i].y,1,ice[ref]);
            }
        }
        for (int i=0; i<24; ++i) prev[i]=edge[i];
    }
    ring(cx,cy,R,2,0x4089cd);
}

static void sparks(int cx,int cy,int id,int elapsed)
{
    int t=elapsed*256/SPARK_MS;
    for (int i=0; i<6; ++i) {
        point_t dir=rays[(4*i+id)%24];
        int span=(16+(95-i%3*10)*t*(512-t)/65536)*R/59;
        int x=cx+dir.x*span/64,y=cy+dir.y*span/64+t*t/4096;
        int r=5-t/52;
        g_disc(x,y,r+1,0x60acff);
        g_disc(x,y,r,0xf5ffff);
    }
}

static void draw(const game_t *g)
{
    const wrap_t *w=(const wrap_t *)g->state.data;
    for (int i=0; i<(int)COUNT; ++i) {
        int x=cells[i].x,y=cells[i].y,age=w->age[i];
        if (age<DENT_MS) {
            bubble(x,y,R-4*age/DENT_MS);
            if (age) {
                point_t d=w->dent[i];
                ring(d.x,d.y,4+age/6,2,0x719cdf);
                g_disc(d.x,d.y,2,0xffffff);
            }
        } else {
            film(x,y,i);
            if (age>=FILL_MS) {
                int t=(age-FILL_MS)*256/RISE_MS;
                int r=R*t*(512-t)/65536;
                g_disc(x,y,r,0);
                bubble(x,y,r);
            }
        }
    }
    for (int i=0; i<(int)COUNT; ++i) {
        int t=w->age[i]-DENT_MS;
        if (t>=0 && t<SPARK_MS) sparks(w->dent[i].x,w->dent[i].y,i,t);
    }
}

static void icon(int x,int y)
{
    for (int i=0; i<3; ++i) {
        int cx=x+(i-1)*11,cy=y+(i==1?9:-9);
        g_disc(cx,cy,10,0x174d9d);
        ring(cx,cy,10,2,0xb9faff);
        g_rect(cx-4,cy-7,4,2,0xffffff);
    }
    g_rect(x+12,y+7,8,2,0x85d5ff);
    g_rect(x+15,y+4,2,8,0xb9faff);
}

const game_def_t fidget_wrap={
    "Bubble Wrap","Пузыри",
    "Tap or sweep across the sheet.\nThe bubbles fill up again.",
    "Лопай по одному или проведи\nпальцем. Пузыри вернутся сами.",
    0x80d7ff,icon,start,event,draw
};
