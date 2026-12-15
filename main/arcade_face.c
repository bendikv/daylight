/* Star Wink. One finger can tease either eye or sweep a whole constellation.
   All geometry, including the touch positions, is in 360 px face coordinates. */
#include "arcade_game.h"
#include <stdlib.h>

enum { EYE_Y=151, EYE_LEFT=126, EYE_RIGHT=234, STAGES=5, PER_STAGE=4 };
enum { RELEASED, EYE, MOUTH, CHEEK };
typedef struct {
    int contact, eye, x,y, down_x,down_y, origin_x,origin_y;
    int eye_x,eye_y, hold, idle, blink, purr, tongue, winks;
    int spring, release_x,release_y;
    bool popped, dragged, wink;
    int target, star_x,star_y, star_age, caught, combo;
    int flash_x, flash_y, shine, timeout, remaining, unlocked;
    bool racing;
} face_t;
_Static_assert(sizeof(face_t) <= sizeof(((game_t *)0)->state.data), "face state");

static int limit(int x, int a, int b) { return x<a?a:x>b?b:x; }
static int decay(int x, int dt) { return x<dt ? 0 : x-dt; }
static int square(int n) { return n*n; }
static int dist2(int x,int y,int a,int b) { return square(x-a)+square(y-b); }
static int home_x(int side) { return side ? EYE_RIGHT : EYE_LEFT; }

/* One cycle in 1024 units. Piecewise interpolation avoids jitter while
   keeping the same phase in the pupils, springs and little orbiting stars. */
static int swing(unsigned t,int amplitude)
{
    static const int8_t knots[17]={0,25,49,71,90,106,117,125,127,125,117,106,90,71,49,25,0};
    unsigned k=(t>>5)&15;
    int f=t&31, value=(knots[k]*(32-f)+knots[k+1]*f)*amplitude/(127*32);
    return t&512 ? -value : value;
}

static int budget(int stage) { return 15500 - stage*1500; }

static void move_star(game_t *g)
{
    face_t *s=(face_t *)g->state.data;
    /* Away from pause, the score, the mouth and the round cutout.
       No two successive targets are closer than a hand's width. */
    static const int16_t path[8][2]={
        {58,137},{298,217},{166,84},{84,249},
        {297,125},{210,89},{61,205},{269,246}
    };
    int speed=24-3*g->level, radius=(g->level-1)*4;
    unsigned phase=(unsigned)s->star_age*100/(unsigned)speed;
    s->star_x=path[s->target][0]+swing(phase/6,radius);
    s->star_y=path[s->target][1]+swing(phase/4+256,radius);
}

static void next_star(game_t *g)
{
    face_t *s=(face_t *)g->state.data;
    int x=s->star_x, y=s->star_y;
    s->star_age=0;
    int base=s->target;
    int first=g_rand(g,8);
    /* Try every anchor in a shuffled cyclic order. */
    for (int k=0; k<8; k++) {
        s->target=(first+k)%8;
        move_star(g);
        if (s->target!=base && dist2(x,y,s->star_x,s->star_y)>=115*115) break;
    }
}

static void face_start(game_t *g)
{
    face_t *s=(face_t *)g->state.data;
    g->level=1;
    g->lives=g->freeplay ? 0 : 3;
    s->eye_x=EYE_LEFT;
    s->eye_y=EYE_Y;
    s->x=180;
    s->y=EYE_Y;
    s->idle=2000;
    s->shine=0;
    s->remaining=budget(1);
    if (!g->freeplay) move_star(g);
}

static void collect(game_t *g)
{
    face_t *s=(face_t *)g->state.data;
    if (g->freeplay || s->contact!=EYE || !s->dragged || s->shine>300 ||
        dist2(s->star_x,s->star_y,s->eye_x,s->eye_y)>37*37) return;
    s->shine=530;
    s->flash_x=s->star_x;
    s->flash_y=s->star_y;
    s->combo=limit(s->combo+1,1,5);
    s->timeout=0;
    s->purr=500;
    g->score+=10*g->level+5*s->combo;
    g_chime(2+s->combo);
    if (++s->caught%PER_STAGE==0) {
        g->score+=s->remaining/100;
        s->unlocked=930;
        if (g->level==STAGES) {
            g->score+=100*g->lives;
            g->finish=2;
            return;
        }
        ++g->level;
        s->remaining=budget(g->level);
    }
    next_star(g);
}

static void pop(face_t *s)
{
    if (!s->popped) {
        s->popped=true;
        s->blink=0;
        g_chime(6);
    }
}

/* Constrain the centre of a moving eye to the visible disc. Along the
   outside edge the eye squashes slightly against the glass. */
static void follow(face_t *s)
{
    int x=s->x-s->down_x, y=s->y-s->down_y;
    if (x*x+y*y>12*12) s->dragged=true;
    if (s->dragged) {
        /* Start with the grab offset. Ease onto the fingertip over 42 px,
           so an off-centre grab can still reach a star on the far rim. */
        int n=limit(42-abs(x)-abs(y),0,42);
        int dx=limit(s->x+(s->origin_x-s->down_x)*n/42,28,332)-180;
        int dy=limit(s->y+(s->origin_y-s->down_y)*n/42,65,302)-180;
        while (dx*dx+dy*dy>148*148) {
            dx=dx*31/32;
            dy=dy*31/32;
        }
        s->eye_x=180+dx;
        s->eye_y=180+dy;
    } else if (s->hold>=520 || s->winks>=3) {
        int offset=limit((s->hold-480)*2/3,0,79);
        if (s->winks>=3) offset=79;
        s->eye_x=home_x(s->eye)+(s->eye ? offset : -offset);
        s->eye_y=EYE_Y-offset/4;
        pop(s);
    }
    if (dist2(s->eye_x,s->eye_y,home_x(s->eye),EYE_Y)>32*32) pop(s);
}

/* The first few frames carry momentum towards an extended rest point.
   After the dizzy beat the elastic retracts with a short damped overshoot. */
static void bounce(face_t *s,int dt)
{
    if (!s->spring) return;
    s->spring=decay(s->spring,dt);
    int t=1540-s->spring;
    int rest=home_x(s->eye), sign=s->eye?1:-1;
    int dx=sign*(79+swing(t*3,7)),dy=-14+swing(t*2,12);
    if (t<260) {
        int w=(260-t)*(260-t);
        dx+=(s->release_x-rest-dx)*w/(260*260);
        dy+=(s->release_y-EYE_Y-dy)*w/(260*260);
    } else if (t>1030) {
        int w=s->spring*s->spring;
        dx=sign*77*swing((t-1030)*2+256,100)*w/(100*510*510);
        dy=dy*w/(510*510);
    }
    s->eye_x=rest+dx;
    s->eye_y=EYE_Y+dy;
    if (!s->spring) {
        s->popped=false;
        s->blink=125;
    }
}

static void face_down(face_t *s,int x,int y)
{
    int eye=x>=180, end=home_x(eye);
    bool regrab=s->spring && dist2(x,y,s->eye_x,s->eye_y)<56*56;
    s->down_x=s->x=x;
    s->down_y=s->y=y;
    s->hold=0;
    s->dragged=false;
    if (regrab || (abs(x-end)<53 && abs(y-EYE_Y)<74)) {
        if (regrab) eye=s->eye;
        s->winks=(s->idle<500 && s->eye==eye && s->wink)?s->winks+1:1;
        s->wink=false;
        s->eye=eye;
        s->contact=EYE;
        s->spring=0;
        s->popped=regrab;
        if (!regrab) {
            s->eye_x=home_x(eye);
            s->eye_y=EYE_Y;
            s->blink=110;
        }
        s->origin_x=s->eye_x;
        s->origin_y=s->eye_y;
        follow(s);
    } else if (dist2(x,y,180,258)<=51*51) {
        s->contact=MOUTH;
        s->tongue=940;
        g_chime(4);
    } else {
        s->contact=CHEEK;
        if (y>176) s->purr=850;
    }
    s->idle=0;
}

static void face_event(game_t *g,g_event_t event,int x,int y,int dt)
{
    face_t *s=(face_t *)g->state.data;
    if (g->finish) return;
    g->dirty=true;
    if (event==G_DOWN) {
        face_down(s,x,y);
        if (s->contact==EYE && !g->freeplay) s->racing=true;
        return;
    }
    if (event==G_CANCEL) {
        s->contact=RELEASED;
        s->spring=s->winks=s->combo=0;
        s->popped=s->dragged=s->wink=false;
        s->eye_x=home_x(s->eye);
        s->eye_y=EYE_Y;
        return;
    }
    if (event==G_UP || event==G_MOVE) {
        if (s->contact==RELEASED) return;
        s->x=x;
        s->y=y;
        if (s->contact==EYE) {
            follow(s);
            collect(g);
        } else if (s->contact==MOUTH) s->tongue=810;
        else if (abs(x-s->down_x)+abs(y-s->down_y)>40) s->purr=740;
        if (event==G_UP) {
            if (s->contact==EYE) {
                if (s->popped) {
                    s->spring=1540;
                    s->release_x=s->eye_x;
                    s->release_y=s->eye_y;
                    g_chime(1);
                } else {
                    s->wink=true;
                    s->blink=220;
                    s->eye_x=home_x(s->eye);
                    s->eye_y=EYE_Y;
                    g_chime(3+s->eye);
                }
            }
            s->combo=0;
            s->contact=RELEASED;
        }
        return;
    }
    if (event!=G_TICK) return;
    /* Eye tracking and bounces run at full rate. A resting face needs
       only occasional frames for a glance, and one for each blink edge. */
    if (g->freeplay && s->contact==RELEASED && s->idle>1800 &&
        !s->spring && !s->blink && g->ms%120u>=(unsigned)dt)
        g->dirty=false;
    s->blink=decay(s->blink,dt);
    s->purr=decay(s->purr,dt);
    s->tongue=decay(s->tongue,dt);
    s->shine=decay(s->shine,dt);
    s->unlocked=decay(s->unlocked,dt);
    s->timeout=decay(s->timeout,dt);
    bounce(s,dt);
    if (s->contact!=RELEASED) {
        s->hold=limit(s->hold+dt,0,30000);
        if (s->contact==EYE) follow(s);
    } else {
        s->idle=limit(s->idle+dt,0,30000);
        if (s->idle>=630) {
            s->winks=0;
            s->wink=false;
        }
        if (s->idle>1600 && g->ms%3880u<(unsigned)dt) {
            s->blink=105;
            g->dirty=true;
        }
    }
    if (!g->freeplay && s->racing) {
        s->star_age+=dt;
        move_star(g);
        s->remaining=decay(s->remaining,dt);
        if (!s->remaining) {
            s->timeout=780;
            s->combo=0;
            s->remaining=budget(g->level);
            g_chime(0);
            if (--g->lives==0) g->finish=1;
        } else collect(g);
    }
}


/* Taper the silhouette more towards the forehead. The offset per scanline
   gives the eye a gentle lean without rotating a bitmap or allocating one. */
static void oval(int x,int y,int w,int h,int tilt,int color)
{
    int xx=w;
    for (int yy=0; yy<=h; yy+=2) {
        while (xx>0 && square(xx)*square(h)+square(yy)*square(w)>square(h)*square(w)) --xx;
        int offset=tilt*yy/h;
        if (yy) g_rect(x-xx-offset,y-yy,xx*2+1,2,color);
        g_rect(x-xx+offset,y+yy,xx*2+1,2,color);
    }
}

static void lids(int x,int y,int half,int bend,int thickness,int color)
{
    for (int dx=-half; dx<=half; dx+=2) {
        int dy=bend*(half*half-dx*dx)/(half*half);
        g_rect(x+dx-1,y+dy,3,thickness,color);
    }
}

static void star(int x,int y,int n,int color)
{
    /* Five points on a deliberately chunky grid. */
    static const uint16_t mask[11]={
        0x020,0x020,0x070,0x7ff,0x3fe,0x1fc,
        0x0f8,0x0f8,0x0d8,0x18c,0x104
    };
    for (int i=0; i<11; ++i)
        for (int j=0; j<11; ++j)
            if (mask[i]&(1<<j)) g_rect(x+(j-5)*n-n/2,y+(i-5)*n-n/2,n,n,color);
    g_rect(x-n,y-2*n,n*2,n*2,G_WHITE);
}

static void coil(const face_t *s,unsigned t)
{
    int ax=home_x(s->eye), ay=EYE_Y, dx=s->eye_x-ax, dy=s->eye_y-ay;
    oval(ax,ay,33,55,0,0x353383);
    oval(ax,ay,30,52,0,0x8981ff);
    oval(ax,ay-3,29,49,0,0x483ab6);
    oval(ax,ay-6,24,43,0,0x242475);
    oval(ax,ay-4,19,33,0,0x171239);
    int len=abs(dx)+abs(dy);
    if (len<16) return;
    int turns=limit(6+len/22,8,17);
    int x=ax,y=ay;
    for (int k=1; k<=turns; k++) {
        int amp=k==turns?0:(k%2?1:-1)*(9+swing(k*47+t*3,3));
        int bx=ax+dx*k/turns+dy*amp/len, by=ay+dy*k/turns-dx*amp/len;
        g_line(x,y+2,bx,by+2,7,0x263b94);
        g_line(x,y,bx,by,5,k%2 ? 0x829fff : 0x5d7ce5);
        g_line(x,y-1,bx,by-1,3,k%2 ? G_WHITE : 0xb3deff);
        x=bx;
        y=by;
    }
}

static void draw_eye(const game_t *g,int side)
{
    const face_t *s=(const face_t *)g->state.data;
    bool attached=side==s->eye && (s->contact==EYE || s->popped);
    bool pink=s->popped && attached;
    int cx=attached?s->eye_x:home_x(side), cy=attached?s->eye_y:EYE_Y;
    int sign=side?1:-1;
    int look_x=180, look_y=EYE_Y;
    if (s->popped) {
        look_x=s->eye_x;
        look_y=s->eye_y;
    } else if (s->contact!=RELEASED || s->idle<720) {
        look_x=s->x;
        look_y=s->y;
    } else {
        look_x+=swing(g->ms/5,72);
        look_y+=swing(g->ms/7,38);
    }
    int dist=abs(look_x-cx)+abs(look_y-cy)+54;
    int dx=limit((look_x-cx)*17/dist,-12,12), dy=limit((look_y-cy)*30/dist,-21,21);
    if (pink) {
        dx=-sign*9;
        dy=swing(g->ms,7);
    }
    int tilt=attached?limit((home_x(side)-cx)/8,-9,9):dx/3;
    if (!pink && s->purr>0 && s->contact!=EYE) {
        lids(cx,cy+7,25,-15,7,G_WHITE);
        for (int k=-1; k<=1; k++) g_line(cx+sign*5+k*10,cy+33,cx+sign*5+k*10-4,cy+42,4,G_PINK);
        return;
    }
    if (!pink && s->blink>0 && (s->blink<110 || side==s->eye)) {
        lids(cx,cy-5,26,10,6,G_WHITE);
        return;
    }
    int squash=attached && !pink ? limit(14-s->hold/36,0,14) : 0;
    int h=(pink ? 49 : 56)-squash;
    int w=(pink ? 30 : 33)+squash/2;
    /* A narrow blue or rose rim keeps the ink-black pupil and catchlight
       crisp on the round RGB565 panel. */
    oval(cx,cy,w+3,h+3,tilt,pink?0x501535:0x182454);
    oval(cx,cy,w+1,h+1,tilt,pink?0xc53266:0x7088db);
    oval(cx,cy,w,h,tilt,pink?0xff5185:0xcde1ff);
    oval(cx,cy-4,w-1,h-5,tilt,pink?0xff86ac:G_WHITE);
    if (pink) oval(cx+5*sign,cy-h+11,7,4,0,0xffddf0);
    int pupil=pink?18:s->popped?20:18;
    int ph=h*53/100;
    dy=limit(dy,-h+ph+6,h-ph-6);
    int px=cx+dx+tilt*dy/h, py=cy+dy;
    oval(px,py,pupil,ph,tilt/3,0x090b22);
    oval(px,py+ph/3,pupil-2,ph*2/3-2,tilt/3,pink?0x862267:0x294ad6);
    oval(px,py-3,pupil-2,ph-5,tilt/3,0x020412);
    oval(px+6,py-ph+10,6,9,1,G_WHITE);
    g_rect(px-9,py+ph-13,5,5,pink?G_GOLD:G_AQUA);
    g_rect(px+3,py+ph-6,4,3,pink?G_PINK:G_SKY);
    if (s->popped && !attached) {
        int up=cy-h-15+swing(g->ms,4);
        lids(cx+sign*4,up,16,-6,4,G_SKY);
    }
    if (s->contact==EYE && !s->popped && !attached && s->hold>195) {
        /* Side-eye under a slightly lowered lid. */
        int cut=limit((s->hold-195)/10,0,29);
        g_rect(cx-w-6,cy-h-4,2*w+12,cut+4,0);
        g_rect(cx-w+7,cy-h+cut-2,2*w-14,4,G_SKY);
    }
}

static void expression(const game_t *g)
{
    const face_t *s=(const face_t *)g->state.data;
    // Low, rosy cheeks follow the expression. Leave the rest of the glass
    // black so glints and the spring read clearly even when the face moves.
    for (int sign=-1;sign<=1;sign+=2) {
        int x=180+sign*85, y=216+swing(g->ms/4,2);
        bool warm=s->purr || s->tongue;
        oval(x,y,warm ? 25 : 18, warm ? 11 : 8,0,warm ? 0xa53466 : 0x501634);
        for (int k=-1;k<=1;k++) g_line(x+k*9-2,y+3,x+k*9+2,y-3,3,warm ? 0xff96bc : G_PINK);
    }
    if (s->tongue>0) {
        int dx=limit((s->x-180)/5,-18,18), size=limit(12+(s->y-238)/5,12,27);
        oval(180,254,31,14,0,G_WHITE);
        oval(180+dx,261,size,21,dx/2,0xff5b89);
        g_rect(178+dx,247,4,18,0xb73167);
    } else if (s->purr>0 || s->shine>0) {
        /* A cheek stroke turns a smile into a little cat nose and whiskers. */
        lids(163,251,17,12,5,G_WHITE);
        lids(197,251,17,12,5,G_WHITE);
        g_box(171,245,18,8,G_PINK);
        g_rect(176,253,8,4,G_PINK);
        for (int k=-1; k<=1; k+=2) {
            g_line(180+k*56,241,180+k*91,234,3,G_SKY);
            g_line(180+k*58,250,180+k*95,250,3,G_SKY);
            g_line(180+k*56,259,180+k*91,266,3,G_SKY);
        }
        if (g->freeplay) {
            g_prop(82,96+swing(g->ms,7),4,CAT_HEART);
            g_prop(273,107-swing(g->ms,7),3,CAT_HEART);
        }
    } else if (s->popped || s->timeout>0 || s->winks>=2) {
        lids(180,259,23,-9,7,G_WHITE);
    } else if (s->contact==CHEEK) {
        int height=limit(10+abs(s->y-EYE_Y)/7,10,25);
        oval(180,254,13,height,0,G_WHITE);
        oval(180,255,7,height-6,0,0);
    } else {
        int size=11+swing(g->ms/2,3);
        oval(180,257,32,size,0,G_WHITE);
        g_rect(147,240,66,15,0);
    }
}

static void challenge_art(const game_t *g)
{
    const face_t *s=(const face_t *)g->state.data;
    int w=156*s->remaining/budget(g->level);
    g_box(102,312,156,9,G_TILE);
    if (w>0) g_box(102,312,w,9,w<48?G_PINK:G_MINT);
    for (int i=0; i<PER_STAGE; ++i)
        g_box(145+i*20,328,11,7,i<s->caught%PER_STAGE?G_GOLD:G_TILE);
    if (!s->racing) g_text(180,286,2,G_GOLD,g_ru()?"ГЛАЗ НА ЗВЕЗДУ":"EYE TO STAR");
    else if (s->timeout) g_text(180,286,2,G_PINK,g_ru()?"ВРЕМЯ ВЫШЛО":"TIME UP");
    else if (s->unlocked) g_text(180,286,2,G_MINT,g_ru()?"НОВЫЙ УРОВЕНЬ":"LEVEL UP!");
    else if (s->combo>1) {
        g_text(166,286,2,G_MINT,g_ru()?"СЕРИЯ":"CHAIN");
        g_num(209,286,2,G_GOLD,s->combo);
    }
    if (s->shine>0) {
        for (int i=0; i<8; i++) {
            int radius=22+(530-s->shine)/11;
            int x=s->flash_x+swing(128*i,radius), y=s->flash_y+swing(128*i+256,radius);
            g_rect(x-3,y-3,6,6,i&1?G_MINT:G_GOLD);
        }
    }
    int x=s->star_x,y=s->star_y;
    g_disc(x,y,25+swing(g->ms,2),0x1d2675);
    g_disc(x,y,22,G_BLUE);
    g_disc(x,y,19,0x141559);
    star(x,y+3,3,0xff772a);
    star(x,y,3,G_GOLD);
    for (int i=0;i<3;i++) {
        int t=g->ms/2+341*i;
        g_rect(x+swing(t,24)-2,y+swing(t+256,24)-2,4,4,G_WHITE);
    }
}

static void face_draw(const game_t *g)
{
    const face_t *s=(const face_t *)g->state.data;
    g_rect(0,0,360,360,0);
    expression(g);
    if (s->popped) coil(s,g->ms);
    draw_eye(g,!s->eye);
    draw_eye(g,s->eye);
    if (g->freeplay && (s->purr || s->tongue)) {
        for (int i=0;i<6;i++) {
            unsigned phase=(g->ms+143*i)%840;
            int x=180+(i&1?1:-1)*(88+(i%3)*15)+swing(phase,8);
            int y=271-(int)phase/5;
            star(x,y,phase<180 || phase>660?1:2,i&1?G_PINK:G_GOLD);
        }
    }
    if (s->popped && g->freeplay) {
        for (int i=0; i<3; ++i) {
            unsigned t=g->ms/2+341*i;
            int x=180+swing(t,61),y=72+swing(t+256,13);
            for(int k=1;k<=3;k++)
                g_rect(179+swing(t-40*k,61),71+swing(t-40*k+256,13),5-k,5-k,k==1 ? G_GOLD : 0xe96d46);
            star(x,y+2,2,0xe86524);
            star(x,y,2,G_GOLD);
        }
    }
    if (!g->freeplay) challenge_art(g);
}

static void face_icon(int x,int y)
{
    for (int side=-1; side<=1; side+=2) {
        int xx=x+side*12;
        oval(xx,y-4,8,12,side,side<0?G_PINK:G_WHITE);
        oval(xx-side*2,y-4,4,7,0,0);
        g_rect(xx-side*2,y-10,3,4,G_WHITE);
    }
    lids(x,y+11,7,4,3,G_WHITE);
    star(x,y-14,1,G_GOLD);
}

// One-touch free play. Keep it separate from Star Wink's saved solo run.
const game_def_t fidget_wink={
    "Wink","Глазки",
    "Tap either eye to wink.\nPull it out and let go.\nRub a cheek or tap the mouth.",
    "Коснись глаза или потяни\nи отпусти его. Потри щёку\nили нажми на рот.",
    G_PINK,face_icon,face_start,face_event,face_draw
};

const game_def_t game_face={
    "Star Wink", "Подмигни",
    "Poke eyes. Rub cheeks.\nPull an eye to 4 stars.\nHold to chain catches!",
    "Потри щёки. Потяни глаз.\nВеди его по 4 звёздам.\nНе отпускай для серии!",
    G_PINK, face_icon, face_start, face_event, face_draw
};
