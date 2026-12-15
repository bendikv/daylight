// Mechanical split-flap board. Only moving leaves and visible changes
// refresh the screen. A timer belongs to this visit to the toy.
#include "arcade_game.h"
#include <string.h>
#ifndef FLIP_FONT_PLOT
#include "pixel_font.h"
#define FLIP_FONT_PLOT pixel_font_plot
#endif

#ifdef CONFIG_DAYLIGHT_EMODOT
enum { CX=180, TOP=100, DX=40, DY=46, PX=4, BY=232, BH=48, BW=116, HINT=294 };
#else
enum { CX=160, TOP=40, DX=32, DY=42, PX=4, BY=158, BH=46, BW=108, HINT=215 };
#endif
enum { COLS=7, HALF=DY/2-1, TURN=210, STAGGER=36, END=TURN+6*STAGGER, TIME_Y=TOP+2*DY };
static const unsigned seconds[]={1800,5,30,60,300,600,900,1200,1500};
static const char *const title[][2]={
    {"MEETING","ВСТРЕЧА"}, {" BREAK ","ПЕРЕРЫВ"}, {"  NAP  ","  СОН  "}, {" FOCUS "," ФОКУС "}
};
typedef enum { READY, RUNNING, PAUSED, DONE } mode_toy_t;
typedef enum { NONE, TOPIC, PREV, TIME, LEFT, RIGHT } key_toy_t;
typedef struct { uint8_t ink[7],width; } print_t;
typedef struct {
    print_t old[3][COLS],face[3][COLS];
    mode_toy_t mode;
    key_toy_t key;
    unsigned left,stamp;
    int preset,topic,age,first,span;
} flip_t;
_Static_assert(sizeof(flip_t)<=sizeof(((game_t *)0)->state),"flip board state");

bool fidget_flip_running(const game_t *g)
{
    return ((const flip_t *)g->state.data)->mode==RUNNING;
}

// Cache the individual Daylight glyphs at unit scale, ready to project onto
// either half of a card. Both halves share the centre row of the type.
static void dot(int x,int y,int w,int h,void *data)
{
    (void)w; (void)h;
    print_t *p=data;
    if ((unsigned)y<7 && (unsigned)x<8) p->ink[y]|=1u<<x;
}

static void row(print_t *out,const char *s)
{
    // Seven cells of fixed text, using only ASCII and Cyrillic capitals.
    for (int i=0;i<COLS;++i) {
        char glyph[3]={*s++,0,0};
        if ((unsigned char)glyph[0]>=128) glyph[1]=*s++;
        out[i]=(print_t){0};
        out[i].width=FLIP_FONT_PLOT(glyph,1,1,dot,&out[i])-1;
    }
}

static void compose(flip_t *f)
{
    bool ru=g_ru();
    memcpy(f->old,f->face,sizeof(f->old));
    row(f->face[0],title[f->topic][ru]);
    if (f->mode==DONE) {
        row(f->face[1],ru?" ПРЯМО ":"STARTS ");
        row(f->face[2],ru?"СЕЙЧАС!":"  NOW  ");
    } else {
        row(f->face[1],f->mode==PAUSED ? (ru?" ПАУЗА ":"PAUSED ") : (ru?" ЧЕРЕЗ ":"  I N  "));
        int t=(f->left+999)/1000;
        char line[]=" 00:00 ";
        line[1]+=(t/600); line[2]+=t/60%10;
        line[4]+=t%60/10; line[5]+=t%10;
        if (f->mode==READY) { line[0]='<'; line[6]='>'; }
        row(f->face[2],line);
    }
    // A single digit moves immediately. Multi-letter changes travel left to right.
    f->age=f->span=0;
    f->first=COLS;
    for (int j=0;j<COLS;++j) for (int i=0;i<3;++i) {
        if (!memcmp(&f->face[i][j],&f->old[i][j],sizeof(print_t))) continue;
        if (f->first==COLS) f->first=j;
        f->span=TURN+(j-f->first)*STAGGER;
    }
}

static void start(game_t *g)
{
    flip_t *f=(flip_t *)g->state.data;
    *f=(flip_t){.left=seconds[0]*1000};
    compose(f);
    f->age=END;
    g->dirty=true;
}

static key_toy_t hit(const flip_t *f,int x,int y)
{
    if (y>=BY-5 && y<BY+BH+5 && x>=CX-BW-5 && x<CX+BW+5)
        return x<CX ? LEFT : RIGHT;
    if (x<CX-DX*7/2 || x>=CX+DX*7/2) return NONE;
    if (y>=TIME_Y-DY/2 && y<=TIME_Y+DY/2+4 && f->mode!=DONE)
        return f->mode==READY && x<CX-DX*2 ? PREV : TIME;
    if (y>=TOP-DY/2 && y<TOP+DY/2 && f->mode==READY) return TOPIC;
    return NONE;
}

static void finish(flip_t *f)
{
    f->mode=DONE;
    f->key=NONE;
    f->left=0;
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    flip_t *f=(flip_t *)g->state.data;
    if (e==G_TICK) {
        if (f->age<f->span) {
            int prev=f->age;
            f->age+=dt;
            if (f->age>=f->span && f->mode==DONE) g_chime(21);
            else if (f->age<f->span-TURN && prev/(2*STAGGER)!=f->age/(2*STAGGER)) g_chime(20);
            g->dirty=true;
        }
        if (f->mode!=RUNNING) return;
        // Use the active clock, not the animation's capped frame step.
        unsigned elapsed=g->ms-f->stamp, previous=f->left;
        f->stamp=g->ms;
        if (elapsed>=previous) finish(f);
        else {
            f->left-=elapsed;
            if ((f->left-1)/1000==(previous-1)/1000) return;
        }
        g_chime(20);
        compose(f);
        g->dirty=true;
        return;
    }

    g->dirty=true;
    if (e==G_DOWN) { f->key=hit(f,x,y); return; }
    key_toy_t key=f->key;
    if (e==G_CANCEL || hit(f,x,y)!=key) { f->key=NONE; return; }
    if (!key || e!=G_UP) return;
    f->key=NONE;
    if (key==TOPIC) f->topic=(f->topic+1)%(sizeof(title)/sizeof(*title));
    else if (key==LEFT) {
        f->mode=f->mode==READY ? RUNNING : READY;
        f->left=seconds[f->preset]*1000;
    } else if (key==RIGHT) {
        if (f->mode==DONE) {
            f->mode=RUNNING;
            f->left=seconds[f->preset]*1000;
        } else finish(f);
    } else if (f->mode==READY) {
        enum { N=sizeof(seconds)/sizeof(*seconds) };
        f->preset=(f->preset+(key==PREV ? N-1 : 1))%N;
        f->left=seconds[f->preset]*1000;
    } else f->mode=f->mode==RUNNING ? PAUSED : RUNNING;
    f->stamp=g->ms;
    g_chime(20);
    compose(f);
}

static void leaf(int x,int y,const print_t *p,bool top,int height,int paper,int ink)
{
    if (!height) return;
    int left=x-DX/2+1, w=DX-2, edge=top ? y-height : y+height-1;
    int cap=height>=4 ? 2 : 0;
    g_rect(left,top ? edge+cap : y,w,height-cap,paper);
    if (cap) {
        g_rect(left+2,top ? edge : edge-1,w-4,2,paper);
        g_rect(left+3,edge,w-6,1,top ? 0x6385ae : 0x16315d);
        if (height>=HALF-1) {
            g_rect(left+1,top ? edge+2 : edge-2,w-2,1,top ? 0x355d9c : 0x1a3a69);
            g_rect(left,top ? y-2 : y+1,w,1,top ? 0x152547 : 0x4b73b1);
        }
    }
    // Foreshorten the printing along with the turning leaf. Split across
    // the hinge so the old lower half stays visible until the leaf lands.
    int origin=x-(p->width*PX+1)/2;
    for (int i=top ? 0 : 3;i<(top ? 4 : 7);++i) {
        int a=(i*2-7)*PX, b=a+2*PX;
        if (i==3) { if (top) b=0; else a=0; }
        int y0=y+a*height/(2*HALF), y1=y+b*height/(2*HALF);
        if (y1>y0) for (int v=p->ink[i],u=origin;v;v>>=1,u+=PX)
            if (v&1) g_rect(u,y0,PX+1,y1-y0,ink);
    }
}

static void cell(const flip_t *f,int i,int j)
{
    int x=CX+(j-3)*DX, y=TOP+i*DY;
    int age=f->age-STAGGER*(j-f->first);
    const print_t *now=&f->face[i][j], *old=&f->old[i][j];
    bool turning=age>=0 && age<TURN && memcmp(now,old,sizeof(*old));
    bool down=(i==0 && f->key==TOPIC) || (i==2 && (f->key==TIME || f->key==PREV));
    int face=down ? 0x1859e6 : i==2 ? 0x254fa3 : 0x273e6b;
    int back=down ? 0x317bfa : i==2 ? 0x3368bf : 0x335185;
    int ink=i==2 && f->mode==DONE ? G_GOLD : i==2 && (j==0 || j==6) ? G_AQUA : G_WHITE;
    leaf(x,y,age<0 ? old : now,true,HALF,face,ink);
    leaf(x,y,age<TURN ? old : now,false,HALF,back,ink);
    if (turning) {
        bool top=age<TURN/2;
        int a=top ? age : TURN-age;
        // The sprung flap gathers speed up to the hinge, then settles
        // against the stop. A moving edge casts a narrow shadow.
        int h=HALF-HALF*a*a/((TURN/2)*(TURN/2));
        int shadow=(HALF-h)/3;
        if (shadow>0) g_rect(x-DX/2+2,y+(top?-h:h),DX-4,shadow,0x10255a);
        leaf(x,y,top ? old : now,top,h,top ? 0x477bd5 : 0x132d66,top ? G_WHITE : 0xb6ceff);
    }
    g_rect(x-DX/2+1,y,DX-2,1,0x0e1e3e);
    for (int side=-1;side<=1;side+=2) {
        int bolt=x+side*(DX/2-2)-1;
        g_rect(bolt,y-3,3,7,0x0b1838);
        g_rect(bolt,y-2,3,3,0x89aedb);
    }
}

static void button(const flip_t *f,key_toy_t key,const char *label)
{
    bool left=key==LEFT, down=key==f->key;
    int x=left ? CX-BW-5 : CX+5, y=BY+(down ? 3 : 0);
    int color=down ? G_GOLD : left ? 0xe3f5ff : G_BLUE;
    if (!down) g_box(x,y,BW,BH,left ? 0x6097cd : 0x102794);
    g_box(x,y,BW,BH-4,color);
    g_rect(x+4,y,BW-8,2,left ? G_WHITE : G_SKY);
    g_text(x+BW/2,y+(BH-18)/2,2,down || left ? 0x061634 : G_WHITE,label);
}

static void draw(const game_t *g)
{
    const flip_t *f=(const flip_t *)g->state.data;
    bool ru=g_ru();
    for (int i=0;i<3;++i) for (int j=0;j<7;++j) cell(f,i,j);
    if (f->mode==RUNNING || f->mode==PAUSED) {
        int w=6*DX,y=TIME_Y+HALF+5;
        int filled=(int)((unsigned)w*f->left/(seconds[f->preset]*1000u));
        g_rect(CX-w/2,y,w,3,0x263663);
        if (filled) g_rect(CX-w/2,y,filled,3,f->mode==RUNNING?G_AQUA:G_GOLD);
    }
    button(f,LEFT,f->mode==READY ? (ru?"Старт":"Start") : (ru?"Сброс":"Reset"));
    button(f,RIGHT,f->mode==DONE ? (ru?"Снова":"Replay") : (ru?"Финиш":"Skip"));
    if (f->mode==DONE) {
        for (int i=-2;i<=2;++i) {
            int u=f->age-(i+2)*STAGGER;
            if (u<0) continue;
            int x=CX+24*i, r=(i&1) ? 3 : 5;
            if (u<TURN) r+=u<TURN/2 ? u/20 : (TURN-u)/20;
            g_rect(x-1,HINT+7-r,3,2*r+1,G_GOLD);
            g_rect(x-r,HINT+6,2*r+1,3,G_GOLD);
        }
    } else {
        const char *hint=f->mode==READY ? (ru?"Жми на тему и время":"Tap title or time") :
                         f->mode==PAUSED ? (ru?"Пуск — жми на цифры":"Tap time to resume") :
                                           (ru?"Пауза — жми на цифры":"Tap time to pause");
        g_text(CX,HINT,2,0x99baff,hint);
    }
}

static void icon(int x,int y)
{
    for (int i=-1;i<=1;i+=2) {
        int u=x+i*12;
        g_box(u-11,y-15,22,30,G_BLUE);
        g_rect(u-8,y-15,16,2,G_AQUA);
        g_text(u,y-10,3,G_WHITE,i<0?"3":"0");
        g_rect(u-11,y,22,1,G_INK);
        g_rect(u-11,y-2,2,4,G_SKY);
        g_rect(u+9,y-2,2,4,G_SKY);
    }
}

const game_def_t fidget_flip={
    "Flip Timer","Таймер",
    "Tap title or time to edit.\nTap time to pause or resume.\nKeep this toy open to count.",
    "Нажми на тему или время.\nДля паузы нажми на цифры.\nОставь таймер открытым.",
    0x76caff,icon,start,event,draw
};
