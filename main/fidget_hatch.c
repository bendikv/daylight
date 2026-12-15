// A pocket clutch of eggs. Only the six discovered friends are remembered.
#include "arcade_game.h"
#include "settings.h"
#include <stdlib.h>

#ifdef CONFIG_DAYLIGHT_EMODOT
enum { CX=180, CY=176, SCALE=8, TOP=58, BAR=284, ROW=134, DY=82 };
#else
enum { CX=160, CY=118, SCALE=6, TOP=24, BAR=214, ROW=84, DY=72 };
#endif
enum { COUNT=6, TAPS=6, ALL=(1<<COUNT)-1, BIRTH=850, PET=580, ROCK=220 };
typedef enum { NONE, BOOK, EGG, ANIMAL, AGAIN, CARD } hatch_key_t;
typedef struct {
    unsigned found;
    int taps, pet, anim, last_x, last_y, path, card;
    hatch_key_t key;
    bool album;
} hatch_t;
_Static_assert(sizeof(hatch_t)<=sizeof(((game_t *)0)->state),"hatch state");

// Half portraits mirrored at the nose. Each keeps its own silhouette at 1x.
// Main coat, shadow, tummy, accent, blush, eye, catchlight.
static const int palette[COUNT][4]={
    {0xffec74,0xe9942a,0xfff4c7,0xff852d}, {0xffdcea,0xbb80ab,0xfffaff,0xff749e},
    {0xff9156,0xb64849,0xfff1dc,0x47203b}, {0x73eb9d,0x22966e,0xd2ffbc,0xf9c650},
    {0xffa2c5,0xd45f9a,0xffe8f7,0xff5070}, {0x4998ff,0x304fb3,0xe6fbff,0xffc244}
};
static const char critters[COUNT][16][11]={
    { // chick
    "        # ","        #o","      #ooo","    #ooooo",
    "   #oooooo","  #ooooooo","  #ooI.ooo","  #oo..oo*",
    "  #o++oo**","   #oooooo","  #ooo====","  #oo#====",
    "   ##=====","    #=====","     #####","     **   "},
    { // bunny
    "    oo    ","   o**o   ","   o**o   ","   o**o   ",
    "   o*ooooo","   ooooooo","  oooI.ooo","  ooo..oo*",
    "  oo++ooo.","   ooooooo","   #oo====","   #oo====",
    "   #oo#===","    #=====","    #oo###","    ###   "},
    { // fox
    "  *       ","  **      ","  ooo     ","  o=oo  oo",
    "  o==ooooo","   ooooooo","  oooI.ooo"," oooo..oo=",
    " =======**","  ========"," *  oo===="," =  #oo===",
    " =o #o#===","  o##=====","   #oo*###","     **   "},
    { // frog
    "          ","          ","   #ooo#  ","  #o===o# ",
    "  #o=I.=oo","  #o=..=oo","  #ooooooo","  o++ooooo",
    "  #oooo.oo","   #oooo..","    #o====","  oo#o====",
    " #ooo=o==="," #oo#=o===","  ##*#=###","    **    "},
    { // axolotl
    "          ","          ","  *       ","  **   ooo",
    "   **ooooo","**  oooooo"," ***oI.ooo","   oo..ooo",
    "  **o++o.o"," ** oooo..","  *  #oooo","    ##o===",
    "   ooo#===","    #o====","     ##ooo","       ###"},
    { // penguin
    "         o","       #oo","     #oooo","    #ooooo",
    "   #o===oo","   #=====o","   #=I.===","   #=..==*",
    "   #++==**","  #o======"," #oo======"," #oo======",
    "  ##======","    #=====","     #####","    ***   "}
};

static void friend_at(int x,int y,int k,int s,bool locked,bool blink)
{
    const int *p=palette[k];
    for (int j=0;j<16;j++) for (int i=0;i<10;i++) {
        char ch=critters[k][j][i];
        if (ch==' ') continue;
        int c=ch=='o'?p[0]:ch=='#'?p[1]:ch=='='?p[2]:ch=='*'?p[3]:
              ch=='+'?0xff7099:ch=='I'?G_WHITE:0x281731;
        if (blink && i>=5 && i<=6 && j<8 && (ch=='I'||ch=='.'))
            c=j==(k==3?4:6) ? (k==3||k==5?p[2]:p[0]) : 0x281731;
        if (locked) c=0x314371;
        g_rect(x+(i-10)*s,y+(j-8)*s,s,s,c);
        g_rect(x+(9-i)*s,y+(j-8)*s,s,s,c);
    }
}

static void start(game_t *g)
{
    int n=settings_int("dl_arcade","hatch_v1",0);
    *(hatch_t *)g->state.data=(hatch_t){.found=n>=0 && n<=ALL ? (unsigned)n : 0};
    g->dirty=true;
}

static int card_at(int x,int y)
{
    for (int i=0;i<COUNT;i++)
        if (abs(x-(CX+(i%3-1)*76))<36 && abs(y-(ROW+i/3*DY))<34) return i;
    return -1;
}

static hatch_key_t hit(const hatch_t *h,int x,int y)
{
    if (abs(y-TOP)<23 && abs(x-CX)<89) return BOOK;
    if (h->album) return card_at(x,y)>=0 ? CARD : NONE;
    if (h->taps==TAPS && abs(y-BAR)<23 && abs(x-CX)<87) return AGAIN;
    if (abs(y-CY)>10*SCALE || abs(x-CX)>10*SCALE) return NONE;
    return h->taps==TAPS ? ANIMAL : EGG;
}

static void stroke(game_t *g,hatch_t *h)
{
    if (h->key==ANIMAL) {
        if (h->anim<=PET-200) g_chime(10+g_rand(g,5));
        h->anim=PET;
    } else if (++h->taps<TAPS) {
        g_chime(20);
        h->anim=ROCK;
    } else {
        // No duplicates before the collection is complete.
        int k=g_rand(g,COUNT);
        if (h->found!=ALL) {
            while (h->found&(1u<<k)) k=(k+1)%COUNT;
            h->found|=1u<<k;
            settings_set_int("dl_arcade","hatch_v1",(int)h->found);
        }
        h->pet=k;
        h->key=NONE;
        h->anim=BIRTH;
        g_chime(36);
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    hatch_t *h=(hatch_t *)g->state.data;
    if (e==G_TICK) {
        if (h->album) return;
        if (h->anim) {
            h->anim=h->anim>dt ? h->anim-dt : 0;
            g->dirty=true;
        }
        if (h->taps==TAPS && (g->ms%2800<120)!=((g->ms-dt)%2800<120)) g->dirty=true;
        return;
    }
    g->dirty=true;
    if (e==G_CANCEL) { h->key=NONE; return; }
    hatch_key_t at=hit(h,x,y);
    if (e==G_DOWN) {
        h->key=at;
        h->last_x=x; h->last_y=y; h->path=0;
        if (at==CARD) h->card=card_at(x,y);
        if (at==EGG || at==ANIMAL) stroke(g,h);
        return;
    }
    if (h->key==EGG || h->key==ANIMAL) {
        int dx=abs(h->last_x-x),dy=abs(h->last_y-y);
        h->last_x=x; h->last_y=y;
        if (at==h->key) {
            h->path+=dx>dy ? dx : dy;
            while (h->key!=NONE && h->path>=8*SCALE) {
                h->path-=8*SCALE;
                stroke(g,h);
            }
        }
    } else if (e==G_UP && at==h->key) {
        if (at==BOOK) h->album=!h->album;
        if (at==AGAIN) h->taps=h->anim=0;
        if (at==CARD && h->card==card_at(x,y) && (h->found&(1u<<h->card))) {
            h->pet=h->card; h->album=false; h->taps=TAPS; h->anim=PET;
            g_chime(10+h->pet%5);
        }
    }
    if (e==G_UP) h->key=NONE;
}

static void egg(int x,int y,int s,int cracks)
{
    static const int width[]={2,4,4,5,6,6,7,7,7,7,7,7,6,6,5,3};
    static const int trace[]={-1,0,1,0,-1,0,1,2,1,0,-1,-2,-1,0,1,1};
    for (int row=0;row<16;row++) {
        int w=width[row], v=y+(row-8)*s;
        g_rect(x-w*s,v,2*w*s,s,0xd199a3);
        if (row<15) g_rect(x-w*s,v,(w*2-(row>10?2:1))*s,s,row>12?0xffdaaa:0xfff3d6);
        if (row<cracks*3) {
            int t=trace[row];
            g_rect(x+t*s,v,s,s,0x572e52);
            if (row && trace[row-1]!=t)
                g_rect(x+(trace[row-1]<t ? t-1 : t+1)*s,v,s,(s+1)/2,0x572e52);
        }
    }
    g_rect(x-4*s,y-4*s,2*s,s,G_WHITE);
    g_rect(x-5*s,y-3*s,s,2*s,G_WHITE);
    g_rect(x+3*s,y-3*s,s,s,0xd89083);
    g_rect(x-4*s,y+2*s,2*s,2*s,0xeb9b87);
    g_rect(x+2*s,y+4*s,s,s,0xeb9b87);
    g_rect(x-2*s,y+5*s,s,s,0xffc29c);
}

static void heart(int x,int y,int s)
{
    for (int i=-1;i<=1;i+=2) g_rect(x+i*s*2-s,y-3*s,2*s,s,G_PINK);
    g_rect(x-4*s,y-2*s,8*s,3*s,G_PINK);
    for (int i=0;i<3;i++) g_rect(x-(3-i)*s,y+(1+i)*s,(6-2*i)*s,s,G_PINK);
    g_rect(x-2*s,y-s,s,s,G_WHITE);
}

static void draw(const game_t *g)
{
    const hatch_t *h=(const hatch_t *)g->state.data;
    bool ru=g_ru(), born=h->taps==TAPS;
    int n=0;
    for(int i=0;i<COUNT;i++) if (h->found&(1u<<i)) n++;
    g_box(CX-84,TOP-19,168,38,h->key==BOOK?G_BLUE:G_TILE);
    if (h->album) {
        g_text(CX,TOP-7,2,G_WHITE,ru?"< НАЗАД":"< BACK");
        for (int i=0;i<COUNT;i++) {
            int x=CX+76*(i%3-1), y=ROW+DY*(i/3);
            bool locked=!(h->found&(1u<<i));
            g_box(x-35,y-33,70,66,h->key==CARD && h->card==i ? G_BLUE : G_NAVY);
            friend_at(x,y,i,3,locked,false);
        }
        return;
    }
    g_text(CX-22,TOP-7,2,G_WHITE,ru?"ДРУЗЬЯ":"FRIENDS");
    char count[]="0/6"; count[0]+=n;
    g_text(CX+52,TOP-7,2,G_GOLD,count);
    g_box(CX-7*SCALE,CY+8*SCALE,14*SCALE,9,0x152043);
    if (!born) {
        int jump=h->anim*SCALE/ROCK;
        egg(CX+(h->anim/45%2 ? jump : -jump),CY-jump,SCALE,h->taps);
        for(int i=0;i<TAPS;i++) g_box(CX-58+i*20,BAR-18,16,7,i<h->taps ? G_GOLD : G_TILE);
        g_text(CX,BAR,2,G_WHITE,ru?"СТУЧИ ИЛИ ТРИ":"TAP OR RUB");
    } else {
        int t=h->anim, jump=t ? (t%300)*(300-t%300)*SCALE/12500 : 0;
        friend_at(CX,CY-jump,h->pet,SCALE,false,g->ms%2800<120 || t>420);
        if (t) for(int side=-1;side<=1;side+=2) {
            int x=CX+side*11*SCALE;
            heart(x,CY-8*SCALE+t*SCALE/120,t>180 ? 3 : 2);
            for(int j=0;j<5;j++) {
                int u=(BIRTH-t+j*127)%BIRTH;
                g_rect(x+side*(j%3)*SCALE,CY-9*SCALE+u*18*SCALE/BIRTH,4,7,j&1 ? G_GOLD : G_MINT);
            }
        }
        g_box(CX-80,BAR-20,160,40,h->key==AGAIN?G_TILE:G_BLUE);
        g_text(CX,BAR-7,2,G_WHITE,ru?"НОВОЕ ЯЙЦО":"NEW EGG");
    }
}

static void icon(int cx,int cy) { egg(cx,cy,2,2); heart(cx+14,cy-13,2); }
const game_def_t fidget_hatch={
    "Hatch","Яйцо",
    "Tap or rub the egg.\nPet your new friend.\nTap Friends to see all.",
    "Потри яйцо или постучи.\nПогладь малыша.\nВсе в разделе Друзья.",
    0xffb592,icon,start,event,draw
};
