// A hinged pocket spark. The spring catches a short flick, while a slow
// stroke carries the lid around its pivot. The flame follows the fingertip.
#include "arcade_game.h"
#include <math.h>
#include <stdlib.h>

#ifdef CONFIG_DAYLIGHT_EMODOT
enum { CX=180, CY=248, W=100, CAP=56, BODY=72, TALL=148, WIDE=29, HINT=109 };
#else
// Leave the open lid clear of the left rail.
enum { CX=170, CY=171, W=78, CAP=44, BODY=64, TALL=103, WIDE=23, HINT=53 };
#endif
enum { HINGE=CX-W/2, WICK=CX+W/5, JET=CY-CAP+12, WHEEL=CX-W/5,
       SWING=180, CATCH=24, FLASH=350, BLOOM=215, SMOKE=475 };
typedef struct {
    int angle, fire, smoke, wind, target, x, y, roll, tip;
    bool open, held, moved, lid;
} spark_t;
_Static_assert(sizeof(spark_t)<=sizeof(((game_t *)0)->state),"spark state");

static int range(int v,int lo,int hi) { return v<lo ? lo : v>hi ? hi : v; }
static void start(game_t *g) { g->dirty=true; }

static void flip(spark_t *s)
{
    if (s->fire) s->smoke=SMOKE;
    s->fire=s->wind=s->target=s->roll=s->tip=0;
    s->open=!s->open;
    g_chime(51);
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    spark_t *s=(spark_t *)g->state.data;
    if (e==G_TICK) {
        if (!s->held && s->angle!=(s->open ? SWING : 0)) {
            s->angle=range(s->angle+(s->open ? dt : -dt),0,SWING);
            g->dirty=true;
        }
        if (s->fire) {
            if (s->fire<CATCH && s->fire+dt>=CATCH) g_chime(53);
            s->fire=range(s->fire+dt,1,FLASH+1);
            // The upper tongue trails the shorter, hotter inner flame.
            int delta=s->target-s->wind, lag=s->wind-s->tip;
            s->wind+=abs(delta)<4 ? delta : delta*dt/(dt+52);
            s->tip+=abs(lag)<5 ? lag : lag*dt/(dt+83);
            g->dirty=true;
        }
        if (s->smoke) {
            s->smoke=range(s->smoke-dt,0,SMOKE);
            g->dirty=true;
        }
        return;
    }
    if (e==G_DOWN) {
        s->angle=s->open ? SWING : 0;
        s->x=x; s->y=y;
        s->held=true; s->moved=false;
        s->lid=s->open && x<HINGE+5 && y>=CY-W-14 && y<CY+22;
    }
    if (!s->held) return;
    g->dirty=true;
    if (e==G_CANCEL) {
        s->held=false; s->target=s->roll=0;
        return;
    }
    int dx=x-s->x, dy=y-s->y;
    if (abs(dx)>12 || abs(dy)>12) s->moved=true;
    bool tap=!s->moved;
    if (!s->open) {
        int pull=-dy>-dx ? -dy : -dx;
        s->angle=range((pull-5)*2,0,SWING);
        if (e==G_UP && (tap || pull>=13)) flip(s);
    } else if (s->lid) {
        if (e==G_UP && (tap || dx>=13 || dy>=13)) flip(s);
    } else if (!s->fire) {
        s->roll=range(dy,0,64);
        if (e==G_UP) {
            s->roll=0;
            if (tap || dy>=13) {
                s->fire=1; s->smoke=0;
                g_chime(52);
            }
        }
    } else {
        s->target=range(x-WICK,-W*2/3,W*2/3);
        if (e==G_UP && tap && y>=JET-10) flip(s);
    }
    if (e==G_UP) { s->held=false; s->target=0; }
}

// Smooth, periodic waves at three speeds travel from the wick to the tip.
static int wave(unsigned phase)
{
    int x=(int)(phase&255u)-128;
    return x*(128-abs(x))/64;
}

static void flame(const spark_t *s,unsigned t)
{
    int height=TALL+wave(t/3)/8+wave(t)/12;
    int rise=range(s->fire-CATCH,0,BLOOM);
    height=height*rise*(2*BLOOM-rise)/(BLOOM*BLOOM);
    if (!height) return;
    int sway=wave(t/4)/3+s->wind;
    // A warm pool of light follows the fire, fading in with ignition.
    int radius=height*4/7;
    int mx=WICK+s->wind/3,my=JET-height/2;
    int edge=radius;
    for (int d=0;d<radius;d++) {
        while (edge*edge+d*d>radius*radius) --edge;
        int band=10*edge/(radius+1);
        for (int sign=-1;sign<=1;sign+=2) {
            int y=my+sign*d;
            g_rect(mx-edge,y,2*edge+1,1,(band<<16)|0x000208);
            g_rect(mx-edge*3/4,y,edge*3/2,1,(band*3<<16)|0x000609);
            g_rect(mx-edge/2,y,edge,1,(band*6<<16)|0x000b0b);
        }
    }
    for (int y=0;y<height;y+=2) {
        int u=256*y/height;
        int w=WIDE*(256-u)/220;
        if (u<48) w=w*(48+u)/96;
        int drift=wave(t-u)/7+wave(2*t-u)/15;
        int x=WICK+(sway+drift+(s->tip-s->wind)*u/256)*u/256;
        int r=1+w*(192+wave(t-2*u)/4)/192;
        int row=JET-2-y;
        g_rect(x-r-2,row,2*r+4,2,0x911c28);
        g_rect(x-r,row,2*r,2,u>160 ? 0xff9930 : 0xff5419);
        int hot=r*(202-u)/225;
        if (hot>0) g_rect(x-hot,row,hot*2,2,0xffb321);
        int white=r*(129-u)/175;
        if (white>0) g_rect(x-white,row,white*2,2,u<48 ? 0xfffdda : 0xffeb67);
        int blue=(30-u)*7/30;
        if (blue>0) g_rect(x-blue,row,2*blue,2,0x7edbff);
    }
    // A few embers lift clear of the outer tongues, then cool to red.
    for (int i=0;i<4;i++) {
        int age=(int)((t/3+61*i)&255);
        int x=WICK+(age*sway)/256+(i%2 ? 1 : -1)*(WIDE+wave(t/3+68*i)/8);
        int y=JET-height*age/255;
        if (age>56) g_rect(x,y,3,age<165 ? 5 : 3,age<165 ? G_GOLD : 0xff5426);
    }
}

static void particles(const spark_t *s)
{
    // A wheel's brief shower of sparks, and the last curl after closing.
    if (s->fire && s->fire<FLASH) {
        int t=s->fire;
        for (int i=0;i<13;++i) {
            int age=t+i%3*15;
            int vx=63-(i*53)%112, vy=31+(i*31)%74;
            int x=WHEEL+vx*age/240, y=JET+6-vy*age/190+age*age/1320;
            int c=age<96 ? G_WHITE : age<207 ? G_GOLD : 0xff7331;
            if (age<FLASH) g_line(x,y,x-vx/13,y+vy/12,age>174 ? 2 : 3,c);
        }
    }
    if (s->smoke) {
        int t=SMOKE-s->smoke;
        for (int i=0;i<24;++i) {
            int h=t/4-2*i;
            if (h>=0) {
                int x=WICK+wave(h*4-t/2)/5+wave(t/3)/7;
                int w=1+(24-i)*s->smoke/(SMOKE*4);
                g_rect(x-w,JET-h,2*w,2,s->smoke<120 ? 0x25335a : 0x6679aa);
            }
        }
    }
}

// Inverse-map a small enamel rectangle about its bottom left. Emit runs
// instead of filling a temporary rotated bitmap in PSRAM.
static void lid(int angle)
{
    float theta=2.24f*angle*(2*SWING-angle)/(SWING*SWING);
    int cs=(int)(cosf(theta)*256), sn=(int)(sinf(theta)*256);
    int left=HINGE-(sn*CAP+(cs<0 ? -cs*W : 0))/256-2;
    int right=HINGE+(cs>0 ? cs*W/256 : 0)+2;
    int top=CY-(sn*W+(cs>0 ? cs*CAP : 0))/256-2;
    int bottom=CY+(cs<0 ? -cs*CAP/256 : 0)+1;
    for (int y=top;y<=bottom;++y) {
        int u=(left-HINGE)*cs-(y-CY)*sn;
        int v=(HINGE-left)*sn+(CY-y)*cs;
        int run=left, prev=0;
        for (int x=left;x<=right;++x,u+=cs,v-=sn) {
            int ink=0;
            if ((unsigned)u<W*256 && (unsigned)v<CAP*256) {
                int i=u/256, j=v/256, k=CAP-j;
                int edge=i<W/2 ? i : W-i-1;
                int stripe=i+j/2;
                if (k+edge<=5) ink=0;
                else if (k<=3 || k+edge<=9 || edge<3 || j<4) ink=G_WHITE;
                else if (edge<7 || k<7 || j<7) ink=i<W/2 ? G_SKY : 0x536895;
                else if (edge<10 || k<10 || j<10) ink=0x142968;
                else if (stripe<28 || (stripe>=39 && stripe<43)) ink=0x558cff;
                else if (stripe>=W-5) ink=0x132e9c;
                else ink=0x204ce7;
            }
            if (prev!=ink) {
                if (prev) g_rect(run,y,x-run,1,prev);
                run=x; prev=ink;
            }
        }
    }
}

static void metal(const spark_t *s)
{
    int w=W/3;
    int gold=s->fire ? 0xffce73 : G_SKY;
    g_rect(HINGE+6,CY-9,W-12,10,0x677394);
    g_box(WICK-w/2-2,JET,w+4,CY-JET-3,G_WHITE);
    g_rect(WICK-w/2,JET+3,w,CY-JET-7,gold);
    g_rect(WICK-w/2+3,JET+4,6,CY-JET-8,G_WHITE);
    g_rect(WICK+w/2-4,JET+4,4,CY-JET-8,0x536895);
    for (int i=-1;i<=1;++i)
        for (int j=0;j<2;++j)
            g_disc(WICK+i*8,JET+9+j*9,3,G_INK);
    int cy=CY-W/5-1, radius=W/6;
    g_disc(WHEEL,cy,radius+2,0x7791b5);
    int phase=range(s->fire,0,120)+s->roll;
    for (int i=0;i<14;++i) {
        unsigned a=(unsigned)(i*256/14+phase);
        int x=wave(a+64)*radius/64, y=wave(a)*radius/64;
        g_rect(WHEEL+x-2,cy+y-2,5,5,gold);
    }
    g_disc(WHEEL,cy,radius-2,G_WHITE);
    g_disc(WHEEL,cy,radius-4,0x273652);
    g_disc(WHEEL,cy,5,gold);
    g_rect(WHEEL-2,cy-2,4,4,G_INK);
}

static void casing(bool lit)
{
    g_box(HINGE,CY+2,W,BODY,G_WHITE);
    g_box(HINGE+3,CY+5,W-6,BODY-6,0x738cbb);
    g_rect(HINGE+4,CY+5,5,BODY-8,0xceeeff);
    g_rect(HINGE+W-8,CY+5,4,BODY-8,0x445479);
    g_box(HINGE+8,CY+6,W-16,BODY-12,0x102561);
    g_box(HINGE+11,CY+9,W-22,BODY-18,0x1438bd);
    g_rect(HINGE+12,CY+12,W-24,BODY/2-5,0x2455f4);
    if (lit) g_rect(WICK-W/5,CY+2,W/3,4,0xffad49);
    // A small enamel paw stamped into the case.
    int y=CY+BODY/2, c=lit ? 0xffcf48 : G_WHITE;
    for (int i=-1;i<=1;i+=2) {
        g_disc(CX+i*5,y-9,4,c);
        g_disc(CX+i*13,y-2,4,c);
        g_disc(CX+i*6,y+9,6,c);
    }
    g_disc(CX,y+5,7,c);
    g_disc(HINGE,CY,6,G_INK);
    g_disc(HINGE,CY,5,G_WHITE);
    g_disc(HINGE,CY,3,0x506b9d);
}

static void draw(const game_t *g)
{
    const spark_t *s=(const spark_t *)g->state.data;
    if (!s->fire && !s->smoke && (s->angle==0 || s->angle==SWING)) {
        const char *hint=s->open ? (g_ru() ? "Вниз для искры" : "Swipe down to spark")
                                : (g_ru() ? "Вверх, чтобы открыть" : "Flick up to open");
        g_text(CX,HINT,2,0xcce8ff,hint);
        int x=s->open ? WHEEL : CX;
        int y=HINT+45, d=s->open ? 1 : -1;
        g_line(x,y-10,x,y+10,3,G_GOLD);
        g_line(x,y+d*11,x-8,y+d*3,3,G_GOLD);
        g_line(x,y+d*11,x+8,y+d*3,3,G_GOLD);
    }
    if (s->fire) flame(s,g->ms);
    if (s->angle) metal(s);
    particles(s);
    lid(s->angle);
    casing(s->fire!=0);
}

static void icon(int x,int y)
{
    g_box(x-11,y+5,22,15,G_WHITE);
    g_rect(x-9,y+7,18,11,G_BLUE);
    g_rect(x-4,y,11,6,G_SKY);
    g_rect(x-9,y,4,4,G_WHITE);
    g_line(x-11,y+3,x-19,y-6,6,G_SKY);
    g_disc(x+2,y-7,7,0xff6025);
    g_rect(x-1,y-16,8,10,0xff6025);
    g_rect(x+4,y-20,3,4,0xff6025);
    g_disc(x+2,y-5,4,0xffdf4e);
    g_rect(x+1,y-10,4,6,0xffdf4e);
    g_rect(x,y-5,4,5,G_WHITE);
}

const game_def_t fidget_spark={
    "Spark","Искра",
    "Flick up, then swipe down.\nTap instead for each step.\nTap the case to close.",
    "Вверх, затем вниз.\nИли открывай касаниями.\nНажми на корпус, чтобы закрыть.",
    0xffaa37,icon,start,event,draw
};
