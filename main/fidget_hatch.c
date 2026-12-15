// One daily egg. Keep the collection and its last hatch in a single NVS value.
#include "arcade_game.h"
#include "settings.h"
#include "hatch.h"
#include <stdlib.h>

#ifdef CONFIG_DAYLIGHT_EMODOT
enum { CX=180, CY=176, SCALE=8, TOP=58, BAR=284, ROW=134, DY=82 };
#else
enum { CX=160, CY=118, SCALE=6, TOP=24, BAR=214, ROW=84, DY=72 };
#endif
enum { COUNT=6, TAPS=6, ALL=(1<<COUNT)-1, BIRTH=850, PET=580, ROCK=220 };
typedef enum { NONE, BOOK, EGG, ANIMAL, RETURN, CARD } hatch_key_t;
typedef struct {
    unsigned found;
    int32_t day;
    int taps, pet, anim, last_x, last_y, path, card;
    hatch_key_t key;
    bool album, save_error;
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

// Share the same pixels with Home without borrowing the arcade framebuffer.
void hatch_portrait(int k,int s,bool blink,bool locked,hatch_paint_t paint,void *ctx)
{
    if ((unsigned)k>=COUNT) return;
    const int *p=palette[k];
    for (int j=0;j<16;j++) for (int i=0;i<10;i++) {
        char ch=critters[k][j][i];
        if (ch==' ') continue;
        int c=ch=='o'?p[0]:ch=='#'?p[1]:ch=='='?p[2]:ch=='*'?p[3]:
              ch=='+'?0xff7099:ch=='I'?G_WHITE:0x281731;
        if (blink && i>=5 && i<=6 && j<8 && (ch=='I'||ch=='.'))
            c=j==(k==3?4:6) ? (k==3||k==5?p[2]:p[0]) : 0x281731;
        if (locked) c=0x314371;
        paint(ctx,(i-10)*s,(j-8)*s,s,c);
        paint(ctx,(9-i)*s,(j-8)*s,s,c);
    }
}

static void game_pixel(void *ctx,int x,int y,int s,int rgb)
{
    const int *origin=ctx;
    g_rect(origin[0]+x,origin[1]+y,s,s,rgb);
}

static void friend_at(int x,int y,int k,int s,bool locked,bool blink)
{
    int origin[]={x,y};
    hatch_portrait(k,s,blink,locked,game_pixel,origin);
}

// Bits 0..5 contain the album, 6..8 the last species, 9..30 its local day.
// A cached read lets Home ask about friends before Hatch is ever opened.
static struct {
    bool loaded;
    unsigned found;
    int pet, greeting;
    int32_t day;
} clutch={.pet=-1,.greeting=-1,.day=-1};
static int32_t today=-1;

void hatch_set_day(int32_t local_day)
{
    today=local_day>=0 && local_day<=(INT32_MAX>>9) ? local_day : -1;
}

unsigned hatch_friends(void)
{
    if (!clutch.loaded) {
        int32_t old=settings_int("dl_arcade","hatch_v1",0);
        clutch.found=old>=0 && old<=ALL ? (unsigned)old : 0;
        int32_t data=settings_int("dl_arcade","hatch_v2",-1);
        if (data>=0) {
            int k=(data>>6)&7;
            if (k<COUNT && (data&(1<<k))) {
                clutch.found|=data&ALL;
                clutch.pet=k;
                clutch.day=data>>9;
            }
        }
        clutch.loaded=true;
    }
    return clutch.found;
}

int hatch_take_new_friend(void)
{
    int k=clutch.greeting;
    clutch.greeting=-1;
    return k;
}

// Rewinding the clock never grants a second egg. Only a later local day
// makes a new egg available, including while the toy is already open.
static int current_pet(void) { return today>clutch.day ? -1 : clutch.pet; }

static void start(game_t *g)
{
    unsigned found=hatch_friends();
    int k=current_pet();
    *(hatch_t *)g->state.data=(hatch_t){.found=found,.pet=k,.day=today,.taps=k<0?0:TAPS};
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
    if (h->pet!=current_pet() && abs(y-BAR)<23 && abs(x-CX)<87) return RETURN;
    if (abs(y-CY)>10*SCALE || abs(x-CX)>10*SCALE) return NONE;
    if (h->pet>=0) return ANIMAL;
    return today>clutch.day ? EGG : NONE;
}

static void stroke(game_t *g,hatch_t *h)
{
    if (h->key==ANIMAL) {
        if (h->anim<=PET-200) g_chime(60+h->pet);
        h->anim=PET;
    } else if (++h->taps<TAPS) {
        g_chime(20);
        h->anim=ROCK;
    } else {
        // Pick from the remaining species. Repeating the save after a
        // storage error must use the same egg, even after leaving Hatch.
        static int32_t attempted_day=-1;
        static int k;
        if (attempted_day!=today) {
            k=g_rand(g,COUNT);
            if (h->found!=ALL) {
                while (h->found&(1u<<k)) k=(k+1)%COUNT;
            } else if (k==clutch.pet) k=(k+1)%COUNT;
            attempted_day=today;
        }
        unsigned found=h->found|(1u<<k);
        int32_t next=(today<<9)|(k<<6)|(int)found;
        h->key=NONE;
        if (!settings_set_int("dl_arcade","hatch_v2",next) || !settings_flush()) {
            h->taps=TAPS-1;
            h->anim=0;
            h->save_error=true;
            return;
        }
        clutch.day=today;
        clutch.found=h->found=found;
        clutch.greeting=clutch.pet=h->pet=k;
        h->save_error=false;
        h->anim=BIRTH;
        g_chime(60+k);
    }
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    hatch_t *h=(hatch_t *)g->state.data;
    if (h->day!=today) {
        bool album=h->album;
        start(g); // Also cancels a stroke begun before midnight.
        h->album=album;
    }
    if (e==G_TICK) {
        if (h->album) return;
        if (h->anim) {
            h->anim=h->anim>dt ? h->anim-dt : 0;
            g->dirty=true;
        }
        if (h->pet>=0 && (g->ms%2800<120)!=((g->ms-dt)%2800<120)) g->dirty=true;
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
        if (at==RETURN) { h->pet=current_pet(); h->anim=0; }
        if (at==CARD && h->card==card_at(x,y) && (h->found&(1u<<h->card))) {
            h->pet=h->card; h->album=false; h->anim=PET;
            g_chime(60+h->pet);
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
    bool ru=g_ru(), born=h->pet>=0;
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
            if (i==current_pet()) g_rect(x-11,y+27,22,3,G_GOLD);
        }
        return;
    }
    // A little starry stage. Use only spans so the backdrop costs one
    // pass through the visible pixels, even during the hatch animation.
    const int radius=SCALE*12;
    for (int d=0,w=radius;d<=radius;d++) {
        while (w*w+d*d>radius*radius) --w;
        int blue=26+42*w/radius;
        for (int dir=-1;dir<=1;dir+=2) {
            int y=CY+dir*d;
            if (y<=TOP+20 || y>=BAR-20) continue;
            g_rect(CX-w,y,2*w+1,1,0x090e00+blue);
            g_rect(CX-w*3/4,y,w*3/2,1,0x121800+blue+16);
        }
    }
    for (int sign=-1;sign<=1;sign+=2) {
        for (int j=0;j<4;j++) {
            int x=CX+sign*(9+(j*5+sign+1)%8)*SCALE;
            int y=CY+(4*j-6)*SCALE+sign*SCALE;
            int r=1+(h->anim/60+j*3)%5;
            g_rect(x-r,y,2*r+1,2,j%2?G_SKY:G_GOLD);
            g_rect(x,y-r,2,2*r+1,j%2?G_SKY:G_GOLD);
        }
    }
    g_text(CX-22,TOP-7,2,G_WHITE,ru?"ДРУЗЬЯ":"FRIENDS");
    char count[]="0/6"; count[0]+=n;
    g_text(CX+52,TOP-7,2,G_GOLD,count);
    g_box(CX-7*SCALE,CY+8*SCALE,14*SCALE,9,0x152043);
    if (!born) {
        int jump=h->anim*SCALE/ROCK;
        egg(CX+(h->anim/45%2 ? jump : -jump),CY-jump,SCALE,h->taps);
        if (today>=0 && !h->save_error) {
            for(int i=0;i<TAPS;i++) g_box(CX-58+i*20,BAR-18,16,7,i<h->taps ? G_GOLD : G_TILE);
            g_text(CX,BAR,2,G_WHITE,ru?"СТУЧИ ИЛИ ТРИ":"TAP OR RUB");
            return;
        }
    } else {
        int t=h->anim;
        // Three diminishing arcs and a shrinking contact shadow.
        int jump=(t%300)*(300-t%300)*(1+t/300)*SCALE/33500;
        g_box(CX-6*SCALE+jump,CY+8*SCALE,12*SCALE-2*jump,6,0x4265c9);
        friend_at(CX,CY-jump,h->pet,SCALE,false,g->ms%2800<120 || t>420);
        if (t) for(int side=-1;side<=1;side+=2) {
            int x=CX+side*11*SCALE;
            heart(x,CY-8*SCALE+t*SCALE/120,t>180 ? 3 : 2);
            for(int j=0;j<5;j++) {
                int u=(BIRTH-t+j*127)%BIRTH;
                g_rect(x+side*(j%3)*SCALE,CY-9*SCALE+u*18*SCALE/BIRTH,4,7,j&1 ? G_GOLD : G_MINT);
            }
        }
    }
    if (h->pet!=current_pet()) {
        const char *back=today<0 ? (ru?"НАЗАД":"BACK") :
            current_pet()<0 ? (ru?"К ЯЙЦУ":"BACK TO EGG") : (ru?"К МАЛЫШУ":"BACK TO PET");
        g_box(CX-80,BAR-20,160,40,h->key==RETURN?G_TILE:G_BLUE);
        g_text(CX,BAR-7,2,G_WHITE,back);
    } else if (today<0 || today<clutch.day) {
        g_text(CX,BAR-17,2,G_GOLD,ru?"ПРОВЕРЬ ДАТУ":"CHECK THE DATE");
        g_text(CX,BAR+3,2,G_WHITE,ru?"ЧАСЫ > СИНХР.":"CLOCK > SYNC");
    } else if (h->save_error) {
        g_text(CX,BAR-17,2,G_PINK,ru?"НЕ СОХРАНЕНО":"SAVE FAILED");
        g_text(CX,BAR+3,2,G_WHITE,ru?"КОСНИСЬ ЯЙЦА":"TAP EGG TO RETRY");
    } else {
        g_text(CX,BAR-17,2,G_MINT,ru?"ПОГЛАДЬ МЕНЯ":"PET ME");
        g_text(CX,BAR+3,2,G_WHITE,ru?"ЯЙЦО В 00:00":"NEW EGG AT 00:00");
    }
}

static void icon(int cx,int cy) { egg(cx,cy,2,2); heart(cx+14,cy-13,2); }
const game_def_t fidget_hatch={
    "Hatch","Яйцо",
    "Tap or rub the egg.\nOne egg each day.\nTap Friends to see all.",
    "Потри яйцо или постучи.\nОдно яйцо в день.\nВсе в разделе Друзья.",
    0xffb592,icon,start,event,draw
};
