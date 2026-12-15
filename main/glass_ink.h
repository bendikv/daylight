// Private sketch layer for Glass. One byte per 2x2 pixel cell, including
// the glow. A second plane lets a child undo even a full clear in one tap.
#pragma once
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { IW=168, IH=104, IX=12, IY=66, BOTTOM_INK=IY+2*IH,
       INK_IDLE=0, INK_BACK, INK_GUIDE, INK_CLEAR, INK_PAINT,
       INK_CYAN, INK_ROSE, INK_GOLD, INK_ERASE, INK_UNDO };
typedef struct {
    uint8_t pixels[2][IH][IW];
    int plane, tool, hold, guide, glow, x, y;
    bool undo, redo, contact, marked;
} ink_t;

static ink_t *ink_open(void)
{
#ifdef ESP_PLATFORM
    ink_t *p=heap_caps_calloc(1,sizeof(ink_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
    ink_t *p=calloc(1,sizeof(ink_t));
#endif
    if (p) p->tool=INK_CYAN;
    return p;
}

// The first shade is the outside halo and the fourth is the hot centre.
static const int inks[3][4]={
    {0x102452,0x1453c3,0x19e8ff,0xd8ffff},
    {0x320f46,0x8f1f87,0xff4bb9,0xffdfef},
    {0x3a1b24,0xab4a21,0xffb72b,0xffffa6}
};

static void snapshot(ink_t *s);

static void stamp(ink_t *s,int x,int y)
{
    bool erase=s->tool==INK_ERASE;
    int r=erase ? 8 : 5;
    for (int j=-r;j<=r;j++) {
        if ((unsigned)(y+j)>=IH) continue;
        for (int i=-r;i<=r;i++) {
            int d=i*i+j*j;
            if (d>r*r || (unsigned)(x+i)>=IW) continue;
            uint8_t *v=&s->pixels[s->plane][y+j][x+i];
            int strength=d<=1 ? 4 : d<=4 ? 3 : d<=10 ? 2 : 1;
            // A halo must never paint over a brighter line.
            if (!erase && *v && (*v-1)%4+1>strength) continue;
            int next=erase?0:4*(s->tool-INK_CYAN)+strength;
            if (*v==next) continue;
            if (!s->marked) { snapshot(s); s->marked=true; }
            *v=next;
        }
    }
}

static void ink_line(ink_t *s,int x,int y)
{
    int x0=(s->x-IX)/2,y0=(s->y-IY)/2;
    int dx=(x-IX)/2-x0,dy=(y-IY)/2-y0;
    int n=abs(dx)>abs(dy)?abs(dx):abs(dy);
    if (!n) stamp(s,x0,y0);
    for (int i=1;i<=n;i++) stamp(s,x0+dx*i/n,y0+dy*i/n);
    s->x=x; s->y=y; s->glow=245;
}

static int ink_hit(int x,int y)
{
    if (y<IY) {
        if (x<75 || x>=285 || y<14) return INK_IDLE;
        return x<145 ? INK_BACK : x<215 ? INK_GUIDE : INK_CLEAR;
    }
    if (y>=BOTTOM_INK) {
        if (x<60 || x>=300 || y>=328) return INK_IDLE;
        return INK_CYAN+(x-60)/48;
    }
    return INK_PAINT;
}

static void snapshot(ink_t *s)
{
    memcpy(s->pixels[1-s->plane],s->pixels[s->plane],sizeof(s->pixels[0]));
    s->undo=true;
    s->redo=false;
}

static bool ink_event(ink_t *s,game_t *g,g_event_t e,int x,int y,int dt)
{
    if (e==G_TICK) {
        if (s->glow) {
            s->glow=dt>=s->glow ? 0 : s->glow-dt;
            g->dirty=true;
        }
        return true;
    }
    g->dirty=true;
    if (e==G_CANCEL) { s->hold=INK_IDLE; s->contact=false; return true; }
    int at=ink_hit(x,y);
    if (e==G_DOWN) {
        s->hold=at;
        if (at==INK_PAINT) {
            s->marked=false;
            g_chime(59);
        }
    }
    if (s->hold==INK_PAINT) {
        if (at==INK_PAINT) {
            if (!s->contact) { s->x=x; s->y=y; }
            ink_line(s,x,y);
        }
        s->contact=at==INK_PAINT && e!=G_UP;
    } else if (s->hold!=at) s->hold=INK_IDLE;
    else if (e==G_UP && at) {
        g_chime(59);
        if (at==INK_BACK) { s->hold=INK_IDLE; return false; }
        if (at==INK_GUIDE) s->guide=(s->guide+1)%3;
        if (at==INK_CLEAR) {
            // Ignore a second Clear, preserving the last non-empty layer.
            const uint8_t *p=(const uint8_t *)s->pixels[s->plane];
            size_t n=sizeof(s->pixels[0]);
            while (n && !p[n-1]) --n;
            if (n) { snapshot(s); memset(s->pixels[s->plane],0,sizeof(s->pixels[0])); }
            s->glow=0;
        }
        if (at>=INK_CYAN && at<=INK_ERASE) s->tool=at;
        if (at==INK_UNDO && s->undo) {
            s->plane^=1; s->redo=!s->redo; s->glow=0;
        }
    }
    if (e==G_UP) s->hold=INK_IDLE;
    return true;
}

static void ink_trace(int guide)
{
    // Lift the pen at a zero. A gold square marks where to start each stroke.
    static const uint8_t cat[][2]={
        {99,159},{99,91},{142,121},{181,115},{215,121},{253,91},{253,161},
        {255,194},{242,220},{214,235},{178,242},{144,235},{111,220},{97,194},{99,159},{0,0},
        {131,165},{140,155},{149,165},{0,0},{204,165},{213,155},{222,165},{0,0},
        {157,195},{165,201},{177,193},{189,201},{197,195},{0,0},
        {74,174},{114,181},{0,0},{73,200},{114,192},{0,0}
    };
    static const uint8_t fish[][2]={
        {66,170},{93,138},{126,121},{166,122},{201,143},{224,163},{254,127},
        {248,170},{254,211},{224,178},{201,199},{166,217},{126,218},{93,201},{66,170},{0,0},
        {105,159},{107,160},{0,0},{133,127},{145,157},{145,184},{133,211},{0,0},
        {166,155},{188,171},{166,185},{0,0}
    };
    const uint8_t (*path)[2]=guide==1?cat:fish;
    int n=guide==1?(int)(sizeof(cat)/2):(int)(sizeof(fish)/2);
    for (int i=0;i<n;i++) {
        int x=path[i][0]+(guide==2?20:0),y=path[i][1];
        if (!y) continue;
        if (!i || !path[i-1][1]) { g_disc(x,y,3,G_GOLD); continue; }
        int dx=path[i][0]-path[i-1][0],dy=y-path[i-1][1],steps=(abs(dx)+abs(dy))/7+1;
        for (int j=0;j<steps;j++) g_rect(x-dx*j/steps-1,y-dy*j/steps-1,3,3,0x698bc2);
    }
    if (guide==1) {
        for (int i=0;i<6;i++) {
            g_rect(239+i*8,180-i,3,3,0x698bc2);
            g_rect(239+i*8,191+i*2,3,3,0x698bc2);
        }
        g_disc(239,181,3,G_GOLD);
        g_disc(239,192,3,G_GOLD);
    }
}

static void draw_ink(const ink_t *s)
{
    g_rect(IX,IY,2*IW,2*IH,0x050b20);
    for (int y=IY+8;y<BOTTOM_INK;y+=16)
        for (int x=IX+8;x<IX+2*IW;x+=16) g_rect(x,y,2,2,0x142240);
    if (s->guide) ink_trace(s->guide);
    for (int y=0;y<IH;y++) {
        const uint8_t *row=s->pixels[s->plane][y];
        int x=0;
        while (x<IW) {
            int a=x,id=row[x++];
            if (!id) continue;
            while (x<IW && row[x]==id) ++x;
            g_rect(IX+a*2,IY+y*2,(x-a)*2,2,inks[(id-1)/4][(id-1)%4]);
        }
    }
    if (s->glow) {
        int d=8+(245-s->glow)/9;
        for (int k=-1;k<=1;k+=2) {
            int x=s->x+k*d,y=s->y-k*d/2;
            if (y>IY+7 && y<BOTTOM_INK-7) star(x,y,1+s->glow/80,G_WHITE);
        }
    }
    for (int i=0;i<3;i++) {
        int x=110+70*i;
        g_box(x-32,25,64,36,s->hold==INK_BACK+i?G_BLUE:(i==1 && s->guide)?0x2249c8:G_TILE);
    }
    g_text(110,36,2,G_WHITE,g_ru()?"Стекло":"Glass");
    g_text(180,34,2,G_AQUA,g_ru()?"Урок":"Trace");
    for (int i=0;i<3;i++) g_rect(166+10*i,53,7,3,s->guide==i?G_GOLD:G_SKY);
    g_rect(241,38,18,16,G_PINK);
    g_rect(238,33,24,3,G_PINK);
    g_rect(246,29,8,4,G_PINK);
    for (int x=245;x<258;x+=5) g_rect(x,40,2,11,G_NAVY);
    for (int i=0;i<5;i++) {
        int x=84+48*i;
        bool active=s->tool==INK_CYAN+i;
        g_disc(x,298,21,s->hold==INK_CYAN+i?G_BLUE:active?G_WHITE:G_TILE);
        g_disc(x,298,17,G_NAVY);
        if (i<3) {
            g_disc(x,298,14,inks[i][1]);
            g_disc(x,296,11,inks[i][2]);
            g_disc(x-3,292,4,G_WHITE);
        }
    }
    g_line(222,305,236,291,11,G_WHITE);
    g_line(231,296,236,291,11,G_PINK);
    int r=s->redo?-1:1,c=s->undo?G_WHITE:0x51628c;
    g_line(276-10*r,295,276+9*r,295,3,c);
    g_line(276+9*r,295,276+9*r,305,3,c);
    g_line(276+9*r,305,276,305,3,c);
    for (int k=-1;k<=1;k+=2) g_line(276-10*r,295,276-3*r,295+k*7,3,c);
}
