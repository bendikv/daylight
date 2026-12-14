// A slanted sheet of soft bubbles. Rim cells intentionally continue past
// the glass, but the five challenge targets fit fully inside the touch zone.
#include "arcade_game.h"
#include <string.h>

typedef struct { int x, y; } point_t;
static const point_t centers[] = {
    {136,-9}, {270,9},
    {55,98}, {189,116}, {323,134},
    {-29,205}, {105,223}, {239,241}, {373,259},
    {22,330}, {156,348}, {290,366}
};
static const int targets[] = {2,3,4,6,7};

enum { CELLS=sizeof(centers)/sizeof(*centers), R=61, POP=440, RETURN=1800, RISE=190,
       STAGES=12, WAVES=3, GAP=550, DUEL_WAVE=1500, DUEL_REST=200 };

typedef struct {
    uint16_t age[CELLS]; // zero when inflated
    uint16_t stars, previous, popped;
    int wave, time, limit, gap, combo;
    bool down, missed;
    point_t last;
} bubbles_t;
_Static_assert(sizeof(bubbles_t)<=sizeof(((game_t*)0)->state),"bubble state");

// Select only large interior targets. Grace diminishes within each chapter,
// then grows again when the next chapter adds a star.
static void wave(game_t *g)
{
    bubbles_t *b=(bubbles_t*)g->state.data;
    int count=1+(g->level-1)/(g->versus ? 7 : 4);
    int deck[5];
    memcpy(deck,targets,sizeof(deck));
    b->stars=0;
    for (int i=0;i<count;++i) {
        int n=g_rand(g,5-i);
        b->stars|=1u<<deck[n];
        deck[n]=deck[4-i];
    }
    if (b->previous==b->stars) {
        // Avoid repeating the same target set, even across a retry.
        b->stars=(b->stars&(b->stars-1)) | (1u<<deck[0]);
    }
    b->previous=b->stars;
    b->time=b->limit=2350+360*(count-1)-300*((g->level-1)%4)-85*b->wave;
    if (g->versus) {
        b->time=b->limit=DUEL_WAVE-DUEL_REST;
        b->down=false;
        g->out[0]=0;
        g->out[1]=g->level;
    }
    b->combo=0;
    b->missed=false;
    b->popped=0;
    memset(b->age,0,sizeof(b->age));
}
static void start(game_t *g)
{
    g->level=1;
    if (!g->freeplay) {
        g->lives=g->versus ? 0 : 3;
        wave(g);
    }
}

static void pop(game_t *g,int i)
{
    bubbles_t *b=(bubbles_t*)g->state.data;
    uint16_t bit=1u<<i;
    if ((b->popped&bit) || b->age[i] || b->gap) return;
    if (!g->freeplay && !(b->stars&bit)) return;
    b->popped|=bit;
    b->age[i]=1;
    g->dirty=true;
    g_chime(g->freeplay ? (i+2*b->combo)%8 : 3+b->combo*2);
    ++b->combo;
    if (g->freeplay) return;
    b->stars&=~bit;
    if (g->versus) {
        g->out[0]|=bit;
        ++g->score;
        return;
    }
    g->score+=10+5*(b->combo-1);
    if (!b->stars) {
        g->score+=b->time/100;
        b->gap=GAP;
        b->down=false;
    }
}

// Sample along the entire stroke. Missing a touch report between two
// refreshes should not leave the middle of a fast sweep unpopped.
static void stroke(game_t *g,int x,int y)
{
    bubbles_t *b=(bubbles_t*)g->state.data;
    int dx=x-b->last.x,dy=y-b->last.y;
    int span=(dx<0?-dx:dx)+(dy<0?-dy:dy);
    int n=1+span/14;
    for (int k=1;k<=n && !b->gap;++k) {
        int px=b->last.x+dx*k/n,py=b->last.y+dy*k/n;
#ifdef CONFIG_DAYLIGHT_EMODOT
        if ((px-180)*(px-180)+(py-180)*(py-180)>180*180) continue;
        if (py<45 && px>=(g->freeplay?150:80) && px<=(g->freeplay?210:280)) continue;
#endif
        for (int i=0;i<(int)CELLS;++i) {
            int a=px-centers[i].x,c=py-centers[i].y;
            if (a*a+c*c<=(R+4)*(R+4)) { pop(g,i); break; }
        }
    }
    b->last=(point_t){x,y};
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    bubbles_t *b=(bubbles_t*)g->state.data;
    if (g->finish) return;
    if (e==G_CANCEL) { b->down=false; return; }
    if (e!=G_TICK) {
        if (b->gap || (unsigned)x>=360 || (unsigned)y>=360) {
            b->down=false;
            return;
        }
        if (e==G_DOWN) {
            b->down=true;
            b->combo=0;
            b->popped=0;
            b->last=(point_t){x,y};
        }
        if (b->down) stroke(g,x,y);
        if (e==G_UP) b->down=false;
        return;
    }
    for (int i=0;i<(int)CELLS;++i) if (b->age[i]) {
        int age=b->age[i]+dt;
        if (b->age[i]<POP || age>=RETURN) g->dirty=true;
        b->age[i]=age>=RETURN+RISE ? 0 : age;
    }
    if (g->freeplay) return;
    if (g->versus) {
        // Every player gets exactly the same windows, even after a missed
        // frame. Neither a quick clear nor a miss advances the random stream.
        unsigned window=g->ms/DUEL_WAVE;
        if (window>=20) { g->finish=1; return; }
        while ((unsigned)g->level<=window) {
            ++g->level;
            wave(g);
            g->dirty=true;
        }
        int left=b->limit-(int)(g->ms%DUEL_WAVE);
        if (left<0) left=0;
        if (b->time*24/b->limit!=left*24/b->limit || (b->time && !left))
            g->dirty=true;
        b->missed=!left;
        b->gap=!left;
        b->time=left;
        return;
    }
    if (b->gap) {
        b->gap-=dt;
        if (b->gap>0) return;
        b->gap=0;
        g->dirty=true;
        if (!g->lives) { g->finish=1; return; }
        if (!b->missed && ++b->wave==WAVES) {
            if (g->level==STAGES) { g->finish=2; return; }
            ++g->level;
            b->wave=0;
        }
        wave(g);
        return;
    }
    // Only redraw the countdown when its shape changes.
    int old=24*b->time/b->limit;
    b->time-=dt;
    if (b->time<=0) {
        --g->lives;
        b->missed=true;
        b->down=false;
        b->gap=GAP;
        b->time=0;
        g->dirty=true;
    } else if (old!=24*b->time/b->limit) g->dirty=true;
}

// Rasterize a hollow ring without filling the center again.
static void ring(int x,int y,int r,int width,int color)
{
    int outside=r,inside=r-width;
    for (int j=0;j<=r;++j) {
        while (outside*outside+j*j>r*r) --outside;
        while (inside>=0 && inside*inside+j*j>(r-width)*(r-width)) --inside;
        for (int row=y+j;;row=y-j) {
            if (inside<0) g_rect(x-outside,row,2*outside+1,1,color);
            else {
                g_rect(x-outside,row,outside-inside,1,color);
                g_rect(x+inside+1,row,outside-inside,1,color);
            }
            if (row==y-j) break;
        }
    }
}

static void glint(int x,int y,int r,int side,int color)
{
    int dy=r;
    for (int dx=0;dx<=r*7/10;++dx) {
        while (dx*dx+dy*dy>r*r) --dy;
        int yy=y+side*dy;
        g_rect(x-dx,yy,1,2,color);
        g_rect(x+dx,yy,1,2,color);
    }
}

static void dome(int x,int y,int r)
{
    if (r<4) return;
    // Scanline lenses. The broad lower reflection is brightest at the
    // base and the window at the top arcs back down around the sides.
    int half=r-3, lip=0, base=0;
    for (int dy=0;dy<=r-3;++dy) {
        while (half*half+dy*dy>(r-3)*(r-3)) --half;
        int t=dy*64/r,shade=t*29/64;
        int upper=0x274ff4+shade*0x010100;
        int lower=t<36 ? 0x274ff4-t*0x010103 : 0x032b88+(t-36)*0x010504;
        g_rect(x-half,y-dy,2*half+1,1,upper);
        if (dy) g_rect(x-half,y+dy,2*half+1,1,lower);
        if (r<24) continue;
        if (t>=22) {
            int h=half*7/8;
            int cap=(t-22)*(t-22)/28;
            // Arced cap with a soft, curved lip.
            while (lip<h && lip*lip*40<(t-22)*r*r) ++lip;
            if (h>lip) h=lip;
            g_rect(x-h,y-dy,2*h+1,1,0x416aff+cap*0x020200);
        }
        if (t>36) {
            int h=half*4/5;
            while (base<h && base*base*50<(t-36)*r*r) ++base;
            if (h>base) h=base;
            g_rect(x-h,y+dy,2*h+1,1,0x143baf+(t-36)*0x000502);
        }
    }
    ring(x,y,r,3,0xbbeeff);
    ring(x,y,r+2,2,0x1652c0);
    if (r<24) { glint(x-2,y,r*3/4,-1,G_WHITE); return; }
    ring(x,y,r-3,2,0x4585ff);
    glint(x-3,y,r*4/5,-1,0xc1efff);
    glint(x+4,y,r*7/8,1,0x52bfff);
    int tx=x-r/2,ty=y-r*3/5;
    g_line(tx-r/9,ty+r/10,tx+r/16,ty-r/15,6,0xc1efff);
    g_line(tx-r/9,ty+r/10,tx+r/16,ty-r/15,3,G_WHITE);
    g_disc(tx+r/4,ty-r/7,3,G_WHITE);
    g_disc(x+r/2,y+r*3/5,2,0x99eaff);
}

static void sparkle(int x,int y,int r,int color)
{
    g_rect(x-r,y-1,r*2+1,3,color);
    g_rect(x-1,y-r,3,r*2+1,color);
    if (r>=5) g_rect(x-2,y-2,5,5,G_WHITE);
}

static void burst(int x,int y,int age)
{
    static const point_t ray[]={{6,-15},{15,-5},{13,9},{3,16},{-9,13},{-16,2},{-12,-10},{-3,-16}};
    if (age<340) {
        int r=6+age*52/340;
        ring(x,y,r,2,age<180 ? G_SKY : 0x314996);
        ring(x,y,r+6,1,age<180 ? 0x5470bc : 0x1b3465);
    }
    for (int j=0;j<8;++j) {
        int d=10+age*(74+(j%3)*10)/POP;
        int px=x+ray[j].x*d/16,py=y+ray[j].y*d/16;
        int bright=age<300 ? G_AQUA : 0x4771c8;
        sparkle(px,py,7-age*6/POP,bright);
    }
}

static void target(int x,int y,int ticks,bool failed)
{
    static const point_t orbit[24]={
        {0,-28},{7,-27},{14,-24},{20,-20},{24,-14},{27,-7},
        {28,0},{27,7},{24,14},{20,20},{14,24},{7,27},
        {0,28},{-7,27},{-14,24},{-20,20},{-24,14},{-27,7},
        {-28,0},{-27,-7},{-24,-14},{-20,-20},{-14,-24},{-7,-27}
    };
    if (failed) {
        g_line(x-12,y-12,x+12,y+12,6,G_PINK);
        g_line(x+12,y-12,x-12,y+12,6,G_PINK);
        return;
    }
    int light=ticks>6 ? G_GOLD : 0xff875c;
    for (int i=0;i<ticks;++i)
        g_rect(x+orbit[i].x-2,y+orbit[i].y-2,5,5,light);
    for (int i=-16;i<=16;++i) {
        int d=i<0 ? -i : i;
        int half=d<6 ? 16-2*d : (16-d)/2;
        g_rect(x-half,y+i,half*2+1,1,light);
    }
    sparkle(x,y,6,G_WHITE);
}

static void draw(const game_t *g)
{
    const bubbles_t *b=(const bubbles_t*)g->state.data;
    g_rect(0,0,360,360,0x000107);
    for (int i=0;i<(int)CELLS;++i) {
        int x=centers[i].x,y=centers[i].y,age=b->age[i];
        if (!age) dome(x,y,R);
        else {
            ring(x,y,R,1,0x344575);
            glint(x,y,47,1,0x334980);
            if (age>=RETURN) dome(x,y,(age-RETURN)*R/RISE);
        }
        if (b->stars&(1u<<i)) target(x,y,(24*b->time+b->limit-1)/b->limit,b->missed);
    }
    // A pink glint means the opponent already spotted that star.
    if (g->versus && g->peer[1]==(unsigned)g->level)
        for (int i=0;i<(int)CELLS;++i) if (g->peer[0]&(1u<<i))
            sparkle(centers[i].x+(centers[i].x>180?-30:30),centers[i].y-28,7,G_PINK);
    for (int i=0;i<(int)CELLS;++i)
        if (b->age[i] && b->age[i]<POP)
            burst(centers[i].x,centers[i].y,b->age[i]);
}

static void icon(int x,int y)
{
    dome(x-7,y+3,14);
    dome(x+12,y-9,8);
    sparkle(x+13,y+11,6,G_AQUA);
}

const game_def_t game_bubbles={
    "Bubble Pop", "Пузырьки",
    "Pop stars before rings fade.\nSwipe across stars for a bonus.\nA miss costs one heart.",
    "Лопай звёзды до конца круга.\nСмахни несколько за раз.\nПромах стоит сердечка.",
    G_AQUA,icon,start,event,draw
};
