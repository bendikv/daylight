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
enum { COUNT=sizeof(cells)/sizeof(*cells), DENT_MS=47,
       SPARK_MS=260, FILL_MS=2650, RISE_MS=280 };
typedef struct {
    uint16_t age[COUNT], pressed;
    point_t last, dent[COUNT];
    bool down;
    int last_pop;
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
        // Keep adjacent pops distinct even during a fast swipe.
        int pop=40+g_rand(g,3);
        if (pop==w->last_pop) pop=40+(pop-39)%3;
        w->last_pop=pop;
        g_chime(pop);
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

static int glaze(unsigned low,unsigned high,int t)
{
    unsigned rb=((low&0xff00ffu)*(16-t)+(high&0xff00ffu)*t)>>4;
    unsigned green=((low&0xff00)*(16-t)+(high&0xff00)*t)>>4;
    return (int)((rb&0xff00ffu)|(green&0xff00));
}

// Shade each air pocket once in horizontal spans. Two transparent bevels
// surround a dark membrane that catches the sky at the lower edge.
static void bubble(int cx,int cy,int r,int id)
{
    if (r<8) return;
    static const int tint[][8]={
        {0x153c88,0x528aff,0x8adfff,0x123771,0x061337,0x0c235a,0x17428c,0x3579cb},
        {0x10377a,0x1aa1dc,0x88ffff,0x0c3b73,0x031636,0x042a57,0x0a4b82,0x198cb8},
        {0x312475,0x7667fc,0xc7acff,0x322975,0x0f1138,0x1e205c,0x39358b,0x6356c4}
    };
    const int *ink=tint[(id+id/4)%3];
    int inner_radius=r-(r<18?3:r/6);
    int rim=r+3, glass=r, skin=r-2, core=inner_radius;
    for (int y=0; y<=r+3; ++y) {
        int yy=y*y;
        while (rim*rim+yy>(r+3)*(r+3)) --rim;
        while (glass>=0 && glass*glass+yy>r*r) --glass;
        while (skin>=0 && skin*skin+yy>(r-2)*(r-2)) --skin;
        while (core>=0 && core*core+yy>inner_radius*inner_radius) --core;
        for (int s=y?-1:1;s<=1;s+=2) {
            int row=cy+y*s;
            if ((unsigned)row>=HEIGHT) continue;
            int edge[]={rim,glass,skin,core,-1};
            int h=y*s+r/4;
            int t=y>r?16:10*h*h/(r*r);
            int sky=h<0 ? glaze(ink[4],ink[5],t*2) : glaze(ink[4],ink[7],t);
            int color=t<8 ? glaze(ink[3],ink[6],2*t) : glaze(ink[6],ink[1],2*t-16);
            int edge_light=y>r?G_WHITE:glaze(ink[2],G_WHITE,16*yy/(r*r));
            int colors[]={ink[0],edge_light,color,sky};
            for (int j=0;j<4;++j) {
                int x=edge[j], inner=edge[j+1];
                if (x==inner) continue;
                if (inner<0) { g_rect(cx-x,row,2*x+1,1,colors[j]); break; }
                g_rect(cx-x,row,x-inner,1,colors[j]);
                g_rect(cx+inner+1,row,x-inner,1,colors[j]);
            }
        }
    }
    // Short curved window highlights, split at the top.
    int radius=r*3/4, y=radius;
    for (int x=0;x<radius;++x) {
        while (x*x+y*y>radius*radius) --y;
        int w=1+(radius-x)/5;
        if (x>r/7 && x<r*2/3) {
            g_rect(cx-x,cy-y-1,1,w+3,ink[1]);
            g_rect(cx-x,cy-y,1,w,G_WHITE);
        }
        if (x<r/2) g_rect(cx+x,cy+y-1,1,w/2+1,ink[2]);
    }
    g_disc(cx+r/9,cy-radius,r/14,G_WHITE);
    g_disc(cx-r*2/3,cy-r/7,r/18,ink[2]);
    g_disc(cx+r*2/3,cy+r/3,r/16,G_WHITE);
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

static void film(int cx,int cy,int id,point_t dent)
{
    // Fixed random phase per pocket. Facets bend at different depths along
    // each ray, without allocating bitmaps or changing texture between frames.
    unsigned seed=0x517cc1b7u*(unsigned)(id+1);
    point_t center={cx+(dent.x-cx)/4,cy+(dent.y-cy)/4};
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
        int r=1+(4-t/64)*R/59;
        if (i&1) {
            g_rect(x-2*r,y-1,4*r+1,3,0x9c97ff);
            g_rect(x-1,y-2*r,3,4*r+1,0x97eaff);
        } else g_disc(x,y,r+1,0x48baff);
        g_disc(x,y,r,0xf5ffff);
    }
}

static void draw(const game_t *g)
{
    const wrap_t *w=(const wrap_t *)g->state.data;
    for (int i=0; i<(int)COUNT; ++i) {
        int x=cells[i].x,y=cells[i].y,age=w->age[i];
        if (age<DENT_MS) {
            bubble(x,y,R-R*age/(8*DENT_MS),i);
            if (age) {
                // Invert the reflections around the point of first contact.
                point_t d=w->dent[i];
                int r=R*(18+19*age/DENT_MS)/100;
                g_disc(d.x,d.y,r,0xceefff);
                g_disc(d.x,d.y-2,r-1,0x3994e4);
                g_disc(d.x,d.y-2,r-3,0x081738);
                g_rect(d.x-4,d.y-1,9,2,G_WHITE);
                g_rect(d.x-1,d.y-4,2,9,G_WHITE);
            }
        } else {
            // A quick pressure rise and a small elastic overshoot.
            int r=0;
            if (age>=FILL_MS) {
                int t=(age-FILL_MS)*128/RISE_MS-128;
                r=R+R*t*t*(5*t+3*128)/(2*128*128*128);
            }
            if (r<R) film(x,y,i,w->dent[i]);
            if (r) bubble(x,y,r,i);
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
        int hue=i==0?0x79baff:i==1?0x80feff:0xb398ff;
        g_disc(cx,cy,10,i==2?0x332979:0x153b84);
        ring(cx,cy,10,2,hue);
        g_rect(cx-5,cy-6,5,3,G_WHITE);
        g_rect(cx-6,cy-4,2,2,G_WHITE);
        g_rect(cx+1,cy+5,4,2,hue);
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
