/* Two games starring the Home cat. All movement is in playfield pixels.
   No device, file, audio or LVGL calls in gameplay. */
#include "arcade_game.h"
#include <stdlib.h>
#include <string.h>

static int bound(int n, int lo, int hi) { return n < lo ? lo : n > hi ? hi : n; }
static int approach(int a, int b, int step) { return a + bound(b-a, -step, step); }

static int wave(unsigned t, int amplitude)
{
    return abs((int)(t % (unsigned)(4*amplitude)) - 2*amplitude) - amplitude;
}

static void glitter(int x, int y, int size, int c)
{
    g_rect(x-size, y-1, 2*size+1, 2, c);
    g_rect(x-1, y-size, 2, 2*size+1, c);
}

static void shower(int x, int y, int age, int c)
{
    static const int8_t d[8][2] = {{-5,2},{-2,4},{3,4},{5,1},{5,-3},{2,-5},{-3,-4},{-5,-1}};
    if (age < 0 || age >= 360) return;
    for (int i=0; i<8; i++) {
        int r = 1 + age/48, s = 4 - age/100;
        g_rect(x+d[i][0]*r, y+d[i][1]*r+age*age/6800, s, s, i%2 ? c : G_WHITE);
    }
}

static void prompt(const char *en, const char *ru, int y)
{
    g_box(44,y+2,232,30,G_NAVY);
    g_box(44,y,232,29,G_WHITE);
    g_box(46,y+2,228,25,G_BLUE);
    g_rect(51,y+22,218,5,0x1133c4);
    for (int x=40;x<=280;x+=240) {
        g_disc(x,y+14,8,G_NAVY);
        glitter(x,y+14,6,G_GOLD);
        g_rect(x-2,y+12,5,5,G_WHITE);
    }
    const char *text=g_ru()?ru:en;
    g_text(160,y+9,2,G_NAVY,text);
    g_text(160,y+7,2,G_WHITE,text);
}

/* Palette steps are interpolated once per stripe, never per pixel. */
static int tint(int a,int b,int k)
{
    int r=((a>>16)*(16-k)+(b>>16)*k)/16;
    int g=(((a>>8)&255)*(16-k)+((b>>8)&255)*k)/16;
    int bl=((a&255)*(16-k)+(b&255)*k)/16;
    return (r<<16)|(g<<8)|bl;
}

/* --- Fish Flight. Each gap has one fish. A risky line through the centre
   collects it, but even the smallest opening has ample room to dodge. */
enum { SKY_X = 66, SKY_LEGS = 5, SKY_GATES = 5, SKY_DISTANCE = 168 };
typedef struct {
    int x, y, gap;  /* x in thousandths, y centre, gap half height */
    bool hit, fish, passed;
} island_t;

typedef struct {
    island_t gate[3];
    int altitude, target, distance, crossed, chain, flash, sparkle;
    int made, previous, ghost;
    unsigned flown_ms;
    bool started;
} sky_t;
_Static_assert(sizeof(sky_t) <= sizeof(((game_t *)0)->state.data), "sky state");

static void island(game_t *g, island_t *a, int x)
{
    sky_t *s = (sky_t *)g->state.data;
    int stage = s->made / SKY_GATES;
    int gap = 55 - 4*stage;
    int middle = gap + 11 + g_rand(g,183-2*gap);
    if (s->made == 0) middle = 85;
    else if (abs(middle-s->previous) < 26)
        middle = bound(s->previous + (s->previous < 102 ? 39 : -39), gap+10, 194-gap);
    s->previous = middle;
    ++s->made;
    *a = (island_t){.x=x, .y=middle, .gap=gap};
}

static void sky_start(game_t *g)
{
    sky_t *s = (sky_t *)g->state.data;
    g->level=1;
    g->lives=g->versus ? 0 : 3;
    s->started=g->versus;
    if (g->versus) g->out[0]=102;
    s->target=s->ghost=102;
    s->altitude=102000;
    for (int i=0; i<3; i++) island(g, &s->gate[i], (236+i*SKY_DISTANCE)*1000);
}

static void sky_step(game_t *g, sky_t *s, int dt)
{
    const int travel = dt*(91+19*g->level);
    s->altitude=approach(s->altitude, 1000*s->target, 292*dt);
    s->distance+=travel;
    int cy=s->altitude/1000;
    if (s->flash>0) s->flash-=dt;
    if (s->sparkle>0) s->sparkle-=dt;
    for (int i=0; i<3; i++) {
        island_t *a=&s->gate[i];
        if (!a->gap) continue;
        a->x-=travel;
        int dx=a->x/1000-SKY_X, dy=abs(cy-a->y);
        if (!a->hit && abs(dx)<=30 && dy>a->gap-9) {
            a->hit=true;
            s->chain=0;
            s->flash=390;
            if (!g->versus && --g->lives==0) g->finish=1;
        }
        if (!a->hit && !a->fish && abs(dx)<=17 && dy<=15) {
            a->fish=true;
            if (s->chain<5) ++s->chain;
            g->score+=5*s->chain;
            s->sparkle=360;
        }
        if (!a->passed && dx < -30) {
            a->passed=true;
            if (!a->fish) s->chain=0;
            if (!a->hit) g->score+=10*g->level;
            if (++s->crossed==SKY_GATES*SKY_LEGS) {
                if (!g->versus) {
                    g->score+=100*g->lives;
                    g->finish=2;
                }
            } else g->level=1+s->crossed/SKY_GATES;
        }
        if (a->x < -24000) {
            if (s->made < SKY_GATES*SKY_LEGS) island(g,a,a->x+3*SKY_DISTANCE*1000);
            else a->gap=0;
        }
    }
    g->dirty=true;
}

static void sky_event(game_t *g, g_event_t e, int x, int y, int dt)
{
    sky_t *s = (sky_t *)g->state.data;
    (void)x;
    if (e==G_DOWN || e==G_MOVE) {
        s->started=true;
        s->target=bound(y,16,188);
        g->dirty=true;
    }
    if (e!=G_TICK || g->finish) return;
    if (!s->started) { g->dirty = g->ms%100 < (unsigned)dt; return; }
    if (!g->versus) { sky_step(g,s,dt); return; }
    // A common simulation clock keeps the gates aligned across frame rates.
    // Only the rival's altitude travels over the air.
    while (s->flown_ms+20<=g->ms && s->flown_ms<30000) {
        sky_step(g,s,20);
        s->flown_ms+=20;
    }
    g->out[0]=s->altitude/1000;
    if (g->peer[0]>=16 && g->peer[0]<=188)
        s->ghost=approach(s->ghost,(int)g->peer[0],1+dt*2/5);
}

static void fish(int x,int y,unsigned ms)
{
    int wag=wave(ms/90,2);
    g_box(x-13,y-8,22,17,G_NAVY);
    g_box(x+6,y-3,8,7,G_NAVY);
    g_box(x+10,y+wag-7,6,14,G_NAVY);
    g_box(x-11,y-6,18,13,0xff8236);
    g_box(x-11,y-6,18,10,G_GOLD);
    g_rect(x-6,y-5,7,2,G_WHITE);
    g_rect(x-7,y-2,4,4,G_INK);
    g_rect(x,y,3,4,G_WHITE);
    g_rect(x+6,y-1,8,3,0xff9930);
    g_rect(x+12,y+wag-4,2,9,G_GOLD);
    glitter(x-15,y-11,3+wag,G_WHITE);
    g_rect(x-21,y-4,3,3,G_AQUA);
}

static void sky_icon(int x,int y)
{
    g_box(x-21,y+8,27,4,G_PINK);
    g_box(x-16,y+12,32,4,G_AQUA);
    g_cat(x,y-2,2,CAT_LEAP,false);
    glitter(x+17,y-14,4,G_GOLD);
}

static void pillars(int x,int y,int bottom,int c)
{
    int h = bottom ? 204-y : y;
    int top = bottom ? y : 0;
    int lip = bottom ? y : y-14;
    g_rect(x-16,top,32,h,G_NAVY);
    g_rect(x-14,top,28,h,0x31206a);
    // Offset masonry joints, then crown the ends with glazed tiles.
    for (int i=top;i<top+h-11;i+=13) {
        int seam=i%2?6:-5;
        g_rect(x-14,i,24,11,0x6941bc);
        g_rect(x-14,i,24,2,0x9460fc);
        g_rect(x-14,i,4,11,0xa880ff);
        g_rect(x+seam,i,2,11,0x382464);
        g_rect(x+10,i+2,4,8,0x49309d);
    }
    g_box(x-22,lip,44,15,G_INK);
    g_box(x-20,lip+2,40,11,c);
    g_rect(x-16,lip+2,32,2,G_WHITE);
    g_rect(x-18,lip+9,36,4,0x027894);
    for (int i=-14;i<=14;i+=7)
        g_rect(x+i,lip+6,4,4,0x03bda0);
    g_box(x-6,lip+1,12,13,G_NAVY);
    glitter(x,lip+7,4,G_GOLD);
    g_rect(x-2,lip+5,4,4,G_WHITE);
    int root=bottom ? y+15 : y-17, direction=bottom ? 1 : -1;
    for (int i=0; i<5; i++) {
        int yy=root+i*7*direction;
        g_rect(x+12,yy,4,8,0x0b978f);
        g_rect(x+(i%2?5:14),yy,9,5,0x0be8a2);
        g_rect(x+(i%2?5:18),yy,5,2,0xa1ffd3);
    }
    glitter(x-12,root+13*direction,6,0xff4e86);
    g_rect(x-14,root+13*direction-2,4,4,G_GOLD);
}

static void cloud(int x,int y,int shade,int light)
{
    static const int8_t shape[][3]={{-34,-6,25},{-21,-13,23},{-7,-21,27},{15,-10,20}};
    g_rect(x-43,y,86,4,shade);
    for (int i=0;i<4;i++) {
        int a=x+shape[i][0], b=y+shape[i][1], w=shape[i][2];
        g_box(a,b,w,y-b+4,shade);
        g_rect(a+4,b,w-8,3,light);
        g_rect(a+2,b+2,5,3,light);
    }
    g_rect(x-32,y+7,18,2,shade);
    g_rect(x+6,y+7,28,2,shade);
}

static void sky_draw(const game_t *g)
{
    static const int sky[SKY_LEGS][4] = {
        {0x2723ad,0x1689fb,0xaafffb,0x3654b3},
        {0x5321ac,0xe264bc,0xffba83,0x5a3297},
        {0x12094b,0x3634d1,0x69adff,0x162672},
        {0x0d1842,0x164e91,0x33d8ad,0x183470},
        {0x2d185b,0xd44180,0xffc36b,0x422472}
    };
    const sky_t *s=(const sky_t *)g->state.data;
    const int *p=sky[g->level-1];
    int scroll=s->distance/1000;
    bool night=g->level==3 || g->level==4;
    for (int i=0;i<32;i++) {
        int a=p[i/16], b=p[i/16+1];
        g_rect(0,i*5,320,i==31?49:5,tint(a,b,i%16));
    }
    int sun=159, sy=50;
    g_disc(sun,sy,33,tint(p[1],G_WHITE,3));
    g_disc(sun,sy,28,tint(p[1],G_WHITE,7));
    g_disc(sun,sy,24,night?G_WHITE:0xffec72);
    if (night) g_disc(sun-8,sy-9,20,tint(p[1],G_WHITE,7));
    else {
        g_rect(sun-23,sy+5,46,6,0xffbf4b);
        g_rect(sun-20,sy+13,40,5,0xff854c);
        g_rect(sun-13,sy+20,26,3,G_PINK);
        glitter(sun-12,sy-12,6,G_WHITE);
    }
    for (int i=0;i<25;i++) {
        int x=(i*133+5000-scroll/7)%400, y=8+i*39%95;
        if (i%4==0) glitter(x,y,3+wave(g->ms/180+i,1),G_WHITE);
        else g_rect(x,y,2,2,G_SKY);
    }
    int light=night?G_SKY:0xe1fcff, shade=tint(p[1],light,8);
    for (int i=0;i<4;i++)
        cloud((i*126+4094-scroll/5)%504-51,58+(i*37)%72,shade,light);
    // Snow-capped ridge with a lit face and a broken shadow line.
    for (int i=0;i<7;i++) {
        int x=(i*74+2617-scroll/3)%518-85, y=115+i*19%34;
        for (int n=0;n<16;n++) {
            int edge=3+n*5, split=n*2-n%3*3;
            g_rect(x-edge,y+5*n,2*edge,5,n<4?light:shade);
            g_rect(x+split,y+5*n,edge-split,5,n<3?shade:p[3]);
        }
    }
    for (int i=0;i<8;i++)
        cloud((i*60+3920-scroll/2)%480-80,179+i*31%23,shade,light);
    for (int i=0; i<3; i++) {
        const island_t *a=&s->gate[i];
        int x=a->x/1000;
        if (!a->gap || x>340) continue;
        int c = a->hit ? G_PINK : G_MINT;
        pillars(x,a->y-a->gap,0,c);
        pillars(x,a->y+a->gap,1,c);
        if (!a->fish && !a->hit) fish(x,a->y+wave(g->ms/92+i,2),g->ms);
    }
    int y=s->altitude/1000;
    for (int i=0; i<5; i++) {
        int yy=y+5+wave(g->ms/63+i,3);
        g_rect(i*10,yy-3,10,3,0xf4a1fd);
        g_rect(i*10,yy+12,10,3,0x5841f9);
        g_rect(i*10,yy,10,4,G_PINK);
        g_rect(i*10,yy+4,10,4,G_GOLD);
        g_rect(i*10,yy+8,10,4,G_AQUA);
    }
    glitter(12+wave(g->ms/46,9),y+1,4,G_WHITE);
    glitter(28+wave(g->ms/55,7),y+22,3,G_WHITE);
    if (g->versus && g->peer[0]>=16 && g->peer[0]<=188) {
        g_box(7,s->ghost+5,29,8,G_NAVY);
        g_box(9,s->ghost+5,25,6,G_PINK);
        g_rect(12,s->ghost+6,14,2,G_WHITE);
        g_opponent_cat(21,s->ghost-2,1,CAT_LEAP,false);
    }
    g_box(SKY_X-24,y+6,46,13,0x3042ad);
    g_box(SKY_X-22,y+6,42,10,G_AQUA);
    g_rect(SKY_X-19,y+8,37,4,G_WHITE);
    g_cat(SKY_X,y-3,2,s->flash>0?CAT_FLAT:CAT_LEAP,false);
    if (s->flash<=0) {
        int flap=wave(g->ms/62,2);
        g_rect(SKY_X+1,y-8,5,9,0xf42d74);
        g_rect(SKY_X-5,y-9,8,4,G_PINK);
        g_rect(SKY_X-13,y-10+flap,9,4,0xf42d74);
    }
    if (s->flash>0) g_prop(SKY_X+24,y-4,3,CAT_BANG);
    if (s->sparkle>0) {
        shower(SKY_X,y,360-s->sparkle,G_GOLD);
        g_text(SKY_X+30,bound(y-24,1,170),2,G_INK,"x");
        g_num(SKY_X+42,bound(y-24,1,170),2,G_GOLD,s->chain);
    }
    for (int i=0; i<SKY_GATES; i++)
        g_box(4+i*13,4,11,6,i<s->crossed%SKY_GATES ? G_GOLD : G_NAVY);
    if (!s->started) prompt("DRAG UP / DOWN","ВЕДИ ВВЕРХ И ВНИЗ",161);
}

const game_def_t game_glide = {
    "Fish Flight", "Небокот",
    "Drag up or down to fly.\nPass through 25 gates.\nChain fish for up to x5!",
    "Веди вверх или вниз.\nПролети через 25 ворот.\nРыбки подряд дают до x5!",
    G_AQUA, sky_icon, sky_start, sky_event, sky_draw
};


/* --- Yarn Bloom. Integer millipixels let slow deflections survive even at
   the highest update rate. The largest step (8 ms) is under two pixels. */
enum { BEDS=5, FLOWERS=28, BALL_R=6, RAIL_Y=162 };
static const char gardens[BEDS][FLOWERS+1] = {
    "..p.p.."
    ".pomop."
    "..pop.."
    "...g...",
    "p..g..p"
    "mpg.gpm"
    ".pp.pp."
    "..o.o..",
    ".po.op."
    "o.ovo.o"
    "mpvgvpm"
    "..v.v..",
    "ggpppgg"
    "vpovopv"
    "m.p.p.m"
    ".o.g.o.",
    ".v...v."
    ".pvgvp."
    "omvpvmo"
    "ovogovo"
};
/* p and o are ordinary blossoms, v has a shell, g bursts, m drops a leaf. */
typedef struct {
    char tile[FLOWERS];
    int paddle, x,y, dx,dy;
    int leaves_x[2], leaves_y[2], wide;
    int flowers, volley, arm, flash_x, flash_y, sparkle, wide_flash;
    unsigned received;
    int thorn_x, thorn_y, shrink, cast;
    bool serve, first;
} yarn_t;
_Static_assert(sizeof(yarn_t) <= sizeof(((game_t *)0)->state.data), "yarn state");

static int garden_x(int i) { return 31 + i%7*43; }
static int garden_y(int i) { return 16 + i/7*23; }
static int reach(const yarn_t *b) { return b->shrink>0 ? 25 : b->wide>0 ? 64 : 40; }

static void bud(int x, int y, int color)
{
    for (int i=-1; i<=1; i+=2) {
        g_box(x+i*4-4,y-4,8,8,color);
        g_box(x-4,y+i*4-4,8,8,color);
    }
    g_rect(x-3,y-3,6,6,G_GOLD);
    g_rect(x-3,y-3,4,2,G_WHITE);
}

static void yarn_icon(int x,int y)
{
    g_line(x-17,y+9,x+10,y-16,2,G_WHITE);
    g_box(x-19,y+10,38,7,G_MINT);
    g_prop(x-9,y,3,CAT_YARN_B);
    bud(x+10,y-10,G_PINK);
}

static void serve(game_t *g)
{
    yarn_t *b=(yarn_t *)g->state.data;
    b->thorn_y=b->shrink=b->cast=0;
    if (g->versus) b->paddle=bound(b->paddle,40,280);
    b->serve=true;
    b->x=b->paddle*1000;
    b->y=(RAIL_Y-BALL_R)*1000;
    b->volley=b->wide=b->wide_flash=b->arm=b->sparkle=0;
    b->leaves_y[0]=b->leaves_y[1]=0;
}

static void garden(game_t *g)
{
    yarn_t *b=(yarn_t *)g->state.data;
    memcpy(b->tile,gardens[g->level-1],sizeof(b->tile));
    b->flowers=0;
    b->paddle=160;
    for (int i=0; i<FLOWERS; ++i) b->flowers+=b->tile[i]!='.';
    serve(g);
    b->first=true;
}

static void yarn_start(game_t *g)
{
    g->level=1;
    g->lives=g->versus ? 0 : 3;
    garden(g);
}

static void clear_flower(game_t *g, yarn_t *b, int n)
{
    b->tile[n]='.';
    --b->flowers;
    if (g->versus && (++g->out[0]%2)==0) b->cast=500;
}

static void pop_flower(game_t *g, int n)
{
    yarn_t *b=(yarn_t *)g->state.data;
    char kind=b->tile[n];
    b->flash_x=garden_x(n);
    b->flash_y=garden_y(n);
    b->sparkle=320;
    if (kind=='v') {
        b->tile[n]='p';
        g->score+=3;
        return;
    }
    clear_flower(g,b,n);
    if (b->volley<5) ++b->volley;
    g->score+=10*b->volley;
    if (kind=='m') {
        int slot=b->leaves_y[0]?1:0;
        b->leaves_x[slot]=garden_x(n);
        b->leaves_y[slot]=garden_y(n)*1000;
    }
    /* Breaking a sunburst frees its eight neighbouring flowers at once. */
    if (kind=='g') {
        for (int k=0; k<FLOWERS; k++) {
            if (b->tile[k]=='.' || abs(n%7-k%7)>1 || abs(n/7-k/7)>1) continue;
            clear_flower(g,b,k);
            g->score+=10;
        }
    }
}

static void deflect(game_t *g, int contact)
{
    yarn_t *b=(yarn_t *)g->state.data;
    int speed=123+g->level*16;
    int tilt=contact*speed/(reach(b)+BALL_R);
    int sign=b->dx<0 ? -1 : 1;
    if (tilt < -5) sign=-1;
    if (tilt > 5) sign=1;
    b->dx=sign*bound(abs(tilt),32,speed*4/5);
    b->dy= -(speed-abs(b->dx)*abs(b->dx)/(speed*2));
    /* One last flower is hard to line up on a small touch surface.
       A clean catch sends the ball back towards it. */
    if (b->flowers==1) for (int i=0; i<FLOWERS; ++i) {
        if (b->tile[i]=='.') continue;
        int vx=garden_x(i)-b->x/1000, vy=garden_y(i)-b->y/1000;
        int length=abs(vx)+abs(vy);
        b->dx=speed*vx/length;
        b->dy=speed*vy/length;
        break;
    }
    b->arm=150;
    b->volley=0;
}

static void yarn_step(game_t *g, int dt)
{
    yarn_t *b=(yarn_t *)g->state.data;
    int old_y=b->y;
    b->x+=dt*b->dx;
    b->y+=dt*b->dy;
    if (b->x < BALL_R*1000 || b->x > (320-BALL_R)*1000) {
        b->x=bound(b->x,BALL_R*1000,(320-BALL_R)*1000);
        b->dx=-b->dx;
    }
    if (b->y < BALL_R*1000) {
        b->y=BALL_R*1000;
        b->dy=-b->dy;
    }
    int x=b->x/1000;
    if (b->dy>0 && b->y >= (RAIL_Y-BALL_R)*1000 && b->y<=(RAIL_Y+BALL_R)*1000 &&
        abs(x-b->paddle)<=reach(b)+BALL_R) {
        b->y=(RAIL_Y-BALL_R)*1000;
        deflect(g,x-b->paddle);
        return;
    }
    if (b->y > 210000) {
        if (!g->versus && --g->lives==0) g->finish=1;
        else {
            serve(g);
            b->first=false;
        }
        return;
    }
    for (int i=0; i<FLOWERS; ++i) {
        if (b->tile[i]=='.') continue;
        int cx=garden_x(i)*1000, cy=garden_y(i)*1000;
        const int half_x=(19+BALL_R)*1000, half_y=(9+BALL_R)*1000;
        if (abs(b->x-cx)>=half_x || abs(b->y-cy)>=half_y) continue;
        if (abs(old_y-cy)>=half_y) {
            b->y=cy+(b->dy>0 ? -half_y : half_y);
            b->dy=-b->dy;
        } else {
            b->x=cx+(b->dx>0 ? -half_x : half_x);
            b->dx=-b->dx;
        }
        pop_flower(g,i);
        if (b->flowers==0) {
            g->score+=50*g->level;
            if (g->level==BEDS) {
                g->finish=2;
                g->score+=g->lives*100;
            } else {
                ++g->level;
                if (!g->versus && g->lives<4) ++g->lives;
                garden(g);
            }
        }
        return;
    }
}

// Read the cumulative flower count, so repeated or missed packets cannot
// duplicate or erase a thorn. Each targets the paddle's position at launch.
static void thorns(game_t *g, yarn_t *b, int dt)
{
    if (b->cast>0) b->cast-=dt;
    if (b->shrink>0 && (b->shrink-=dt)<=0) b->paddle=bound(b->paddle,40,280);
    if (!b->thorn_y && g->peer[0]<=BEDS*FLOWERS && g->peer[0]/2>b->received) {
        ++b->received;
        b->thorn_x=b->paddle;
        b->thorn_y=10000;
    }
    if (!b->thorn_y) return;
    int y=(b->thorn_y+=dt*130)/1000;
    if (y>=RAIL_Y-8 && y<=RAIL_Y+12 && abs(b->thorn_x-b->paddle)<=reach(b)+7) {
        b->thorn_y=b->wide=b->wide_flash=0;
        b->shrink=2400;
        g_chime(0);
    } else if (y>210) b->thorn_y=0;
}

static void yarn_event(game_t *g,g_event_t e,int x,int y,int dt)
{
    yarn_t *b=(yarn_t *)g->state.data;
    (void)y;
    if (g->finish) return;
    if (e==G_DOWN || e==G_MOVE) {
        b->paddle=bound(x,reach(b),320-reach(b));
        if (b->serve) b->x=b->paddle*1000;
        if (b->serve && e==G_DOWN) {
            b->serve=false;
            b->dx=b->paddle>160 ? -49 : 49;
            b->dy=-112-g->level*15;
        }
        g->dirty=true;
        return;
    }
    if (e!=G_TICK) return;
    if (b->serve) { g->dirty=g->ms%120<(unsigned)dt; return; }
    if (g->versus) thorns(g,b,dt);
    if (b->arm>0) b->arm-=dt;
    if (b->sparkle>0) b->sparkle-=dt;
    if (b->wide_flash>0) b->wide_flash-=dt;
    if (b->wide>0) b->wide-=dt;
    for (int i=0; i<2; i++) {
        if (!b->leaves_y[i]) continue;
        int y=(b->leaves_y[i]+=dt*87)/1000;
        if (y>=RAIL_Y-10 && y<=RAIL_Y+12 && abs(b->leaves_x[i]-b->paddle)<reach(b)+10) {
            b->leaves_y[i]=0;
            b->shrink=0;
            b->wide=9000;
            b->wide_flash=750;
            b->paddle=bound(b->paddle,64,256);
            g->score+=35;
        } else if (y>214) b->leaves_y[i]=0;
    }
    while (dt>0 && !b->serve && !g->finish) {
        int step=dt<8 ? dt : 8;
        yarn_step(g,step);
        dt-=step;
    }
    g->dirty=true;
}

/* Lanterns reflected in a stream, with the five gardens lit in turn. */
static void night_garden(const game_t *g)
{
    static const int sky[BEDS]={0x69369e,0x206797,0xa33a72,0x176c84,0xad414d};
    int hue=sky[g->level-1];
    int water=tint(hue,G_NAVY,7);
    for (int i=0;i<16;i++)g_rect(0,i*10,320,10,tint(0x0c103b,hue,i));
    for (int i=0;i<35;i++) {
        int x=i*103%320,y=i*71%132;
        if (i%6==1) glitter(x,y,2+wave(g->ms/290+i,1),0x8594e7);
        else g_rect(x,y,2,2,0x5b65c0);
    }
    // Lower-contrast glow keeps the path of the yarn readable.
    g_disc(248,116,26,tint(hue,0xff829c,3));
    g_disc(248,116,21,tint(hue,0xff829c,6));
    g_disc(248,116,17,0xf9869e);
    g_rect(220,119,32,2,hue);
    g_rect(235,124,32,2,hue);
    for (int i=0;i<11;i++) {
        int x=i*34-8,y=115+i*23%32;
        for (int n=0;n<8;n++)
            g_rect(x-6*n,y+n*5,6+12*n,5,0x352c75);
    }
    for (int i=0;i<9;i++) {
        int x=i*42-5,y=131+i*17%14;
        g_box(x-17,y,44,46,0x1e205b);
        g_rect(x,y-6,6,12,0x1e205b);
        for(int j=0;j<4;j++)g_rect(x-9+8*j,y+6,3,5,j==i%4?0xeb769c:0x53408b);
    }
    g_rect(0,157,320,47,water);
    for (int i=0;i<32;i++) {
        int x=(i*47+g->ms/124)%342-22;
        g_rect(x,158+(i*7)%42,7+i%15,2,i%2?hue:0x503ea1);
    }
    for (int i=0;i<8;i++)g_rect(226+i*2+wave(g->ms/110+i*3,4),157+i*4,44-i*4,2,0xde65aa);
    for (int i=0;i<2;i++) {
        int edge=i?319:0;
        // Curved eaves of the little river houses.
        for(int n=0;n<3;n++) {
            int x=edge+(i?-1:1)*(n*32+4),y=111+n*14;
            g_rect(x-16,y,32,157-y,0x11163d);
            g_rect(x-4,y-20,8,18,0x201857);
            for (int k=0;k<5;k++){
                int half=6+k*4;
                g_rect(x-half,y+k*3-14,2*half,4,0x282263);
                g_rect(x-half,y+k*3-14,2*half,1,0x6251ac);
            }
            g_rect(x-25,y-2,50,4,0x11163d);
            g_rect(x-25,y-5,5,4,0x11163d);
            g_rect(x+20,y-5,5,4,0x11163d);
            for(int k=0;k<4;k++) {
                int glow=k==n?0xf48784:0x5a428f;
                g_rect(x-11+k*6,y+5,4,8,glow);
                g_rect(x-11+k*6,y+8,4,1,0x291749);
            }
        }
        int x=i?296:23, y=94+wave(g->ms/250+i,2);
        g_rect(x-1,0,2,y,0x443166);
        g_rect(x-6,y-4,12,27,0x291845);
        g_box(x-9,y,18,19,0xbc3968);
        g_rect(x-7,y+3,14,13,0xf16668);
        g_rect(x-4,y+3,8,13,0xffac6f);
        g_rect(x-8,y+8,16,2,0xd74968);
        g_rect(x-2,y+22,4,8,0xd24679);
    }
    g_rect(0,198,320,6,0x0f1740);
    for(int i=0;i<20;i++) {
        int x=i*17-4,y=182+i*23%18;
        g_box(x-8,y,33,30,0x09213e);
        g_rect(x-5,y+2,16,4,0x176473);
        g_rect(x-4,y,10,3,0x28a297);
        if(i%3==1) glitter(x+3,y-4,4,0xce458d);
    }
}

static void yarn_draw(const game_t *g)
{
    const yarn_t *b=(const yarn_t *)g->state.data;
    int p=b->paddle, w=reach(b), x=b->x/1000, y=b->y/1000;
    night_garden(g);
    for (int i=0; i<FLOWERS; ++i) {
        int xx=garden_x(i), yy=garden_y(i);
        char tile=b->tile[i];
        if (tile=='.') continue;
        int color=tile=='m'?G_MINT:tile=='g'?G_GOLD:tile=='v'?0xae78fa:tile=='p'?G_PINK:G_AQUA;
        int dark=tint(G_NAVY,color,6);
        g_box(xx-21,yy-11,42,23,G_INK);
        g_box(xx-20,yy-10,40,21,color);
        g_box(xx-19,yy-8,38,18,dark);
        g_box(xx-17,yy-8,34,15,tint(dark,G_INK,7));
        g_rect(xx-14,yy-10,9,2,G_WHITE);
        g_rect(xx-20,yy-6,2,4,G_WHITE);
        g_rect(xx+8,yy+8,7,2,color);
        for(int j=-1;j<=1;j+=2) {
            g_rect(xx+j*13-2,yy-1,4,4,color);
            g_rect(xx+j*13-1,yy,2,2,G_WHITE);
        }
        if (tile=='g') {
            glitter(xx,yy,7,G_GOLD);
            g_box(xx-5,yy-5,10,10,G_GOLD);
            g_rect(xx-3,yy-3,6,6,G_WHITE);
        } else if (tile=='m') {
            g_box(xx-8,yy-5,15,10,G_MINT);
            g_line(xx-8,yy+5,xx+4,yy-2,2,0x0a7677);
        } else {
            bud(xx,yy,color);
            g_rect(xx-6,yy-3,2,3,G_WHITE);
            g_rect(xx-2,yy-7,4,2,G_WHITE);
            g_rect(xx+4,yy+2,4,2,dark);
            if (tile=='v') {
                g_rect(xx-13,yy-6,3,13,color);
                g_rect(xx+10,yy-6,3,13,color);
            }
        }
    }
    if (b->sparkle>0) shower(b->flash_x,b->flash_y,320-b->sparkle,G_PINK);
    for (int i=0; i<2; i++) if (b->leaves_y[i]) {
        int lx=b->leaves_x[i], ly=b->leaves_y[i]/1000;
        g_box(lx-10,ly-7,20,14,G_MINT);
        g_line(lx-8,ly+6,lx+4,ly-3,3,0x0a7677);
    }
    if (b->cast>0) {
        int ty=100+b->cast/12;
        g_line(285,ty+7,292,ty,3,G_PINK);
        g_line(292,ty,299,ty+7,3,G_PINK);
        g_rect(290,ty+4,5,12,G_WHITE);
    }
    if (b->thorn_y) {
        int tx=b->thorn_x, ty=b->thorn_y/1000;
        for (int i=0; i<3; ++i) {
            g_rect(tx-3,ty-i*6-8,6,3,i==0 ? G_WHITE : G_PINK);
            g_box(tx-12+3*i,ty-8+6*i,24-6*i,9,G_INK);
            g_box(tx-9+3*i,ty-6+6*i,18-6*i,5,G_PINK);
        }
        g_rect(tx-5,ty-5,9,2,G_WHITE);
        if (ty<RAIL_Y-30 && (g->ms/130)%2)
            glitter(tx,RAIL_Y-12,6,G_PINK);
    }
    if (!b->serve) for (int k=5; k>=1; k--)
        g_disc(x-b->dx*k/24,y-b->dy*k/24,7-k,tint(0xff965a,0xbb347b,k*3));
    g_disc(x,y,9,G_NAVY);
    g_disc(x,y,8,G_WHITE);
    g_prop(x,y,3,(cat_prop_t)(CAT_YARN_A+(g->ms/80)%4));
    g_box(p-w-1,RAIL_Y-1,2*w+2,14,G_NAVY);
    g_box(p-w,RAIL_Y,2*w,11,b->shrink>0?G_PINK:b->wide>0?G_MINT:G_BLUE);
    g_rect(p-w+4,RAIL_Y+1,2*w-8,5,G_AQUA);
    g_rect(p-w+5,RAIL_Y+1,2*w-10,3,G_WHITE);
    for(int i=-1;i<=1;i+=2){
        int tip=p+i*(w-5);
        g_rect(tip-3,RAIL_Y+2,6,7,G_PINK);
        g_rect(tip-2,RAIL_Y+2,4,4,G_WHITE);
    }
    if (b->shrink>0) g_rect(p-w+3,RAIL_Y+7,1+b->shrink*(2*w-7)/2400,2,G_NAVY);
    if (b->wide>0) g_rect(p-w+3,RAIL_Y+7,1+b->wide*(2*w-7)/9000,2,G_NAVY);
    cat_pose_t pose=(cat_pose_t)(CAT_BACK_HANG+(g->ms/180)%3);
    g_cat(p,184,2,b->arm>0?CAT_BACK_JUMP:pose,x<p);
    if (b->arm>0) {
        glitter(p-w+12,RAIL_Y-6,6,G_GOLD);
        glitter(p+w-12,RAIL_Y-4,4,G_WHITE);
    }
    if (b->wide_flash>0) g_text(p,133,2,G_MINT,g_ru() ? "ШИРЕ!" : "WIDE!");
    if (b->serve) prompt(b->first?"TAP TO SERVE":"TAP TO RETRY",b->first?"КАСАНИЕ - ПОДАЧА":"ЕЩЁ ПОДАЧА",108);
}

const game_def_t game_paws = {
    "Yarn Bloom","Клубок",
    "Slide to bounce the yarn.\nClear all five gardens.\nLeaves widen your paddle.",
    "Веди лапы за клубком.\nСбей цветы в пяти садах.\nЛистья расширяют планку.",
    G_MINT, yarn_icon, yarn_start, yarn_event, yarn_draw
};
