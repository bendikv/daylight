// A little runner at the north pole. The surface and both obstacles share a
// clock, so the pebbles rotate exactly as fast as the approaching piles.
#include "arcade_game.h"
#include <math.h>

enum { CX=180, CY=193, RADIUS=90, GROUND=CY-RADIUS,
       PASS_MS=1440, LAP_MS=2*PASS_MS, JUMP_MS=510, HEIGHT=39,
       CONTACT_MS=143, STARS=30, FLECKS=24 };
typedef struct { int16_t x,y; } point_t;
typedef struct {
    point_t stars[STARS], pebbles[FLECKS];
    int orbit, to_peak, jump, stumble, landing;
    bool running, down, passed;
} planet_t;
_Static_assert(sizeof(planet_t)<=sizeof(((game_t *)0)->state),"planet state");

static void start(game_t *g)
{
    planet_t *p=(planet_t *)g->state.data;
    if (!g->rng) g->rng=0x38900441u;
    for (int i=0; i<STARS; ++i) {
        int x,y;
        do {
            x=g_rand(g,335)-167;
            y=g_rand(g,335)-167;
        } while (x*x+y*y>167*167 || x*x+(y+25)*(y+25)<109*109 ||
                 (y>128 && x>=-24 && x<=24));
        p->stars[i]=(point_t){CX+x,CX+y};
    }
    for (int i=0; i<FLECKS; ++i) {
        float a=(float)(i*10+g_rand(g,6))*6.2831853f/(10*FLECKS);
        int r=RADIUS-6-g_rand(g,5);
        p->pebbles[i]=(point_t){(int)(r*cosf(a)),(int)(r*sinf(a))};
    }
    p->jump=JUMP_MS;
    g->dirty=true;
}

static int lift(const planet_t *p)
{
    return (4*HEIGHT*p->jump*(JUMP_MS-p->jump))/(JUMP_MS*JUMP_MS);
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    planet_t *p=(planet_t *)g->state.data;
    if (e==G_CANCEL || e==G_UP) { p->down=false; return; }
    if (e==G_DOWN && !p->down) {
        if ((unsigned)x>=360 || (unsigned)y>=360) return;
#ifdef CONFIG_DAYLIGHT_EMODOT
        if ((x-CX)*(x-CX)+(y-CX)*(y-CX)>180*180) return;
#endif
        p->down=true;
        if (p->stumble>0 || p->jump<JUMP_MS) return;
        if (!p->running) {
            p->running=true;
            p->passed=false;
            p->to_peak=PASS_MS;
            g->score=0;
        }
        p->jump=0;
        g->dirty=true;
        g_chime(43);
        return;
    }
    if (e!=G_TICK || dt<=0) return;
    g->dirty=p->running || p->stumble>0 || (g->ms/120!=(g->ms-dt)/120);
    if (!p->running) {
        if (p->stumble>0) {
            p->stumble-=dt;
            if (p->stumble<0) p->stumble=0;
        }
        return;
    }
    if (p->landing>0) p->landing=p->landing>dt ? p->landing-dt : 0;
    // Check the complete crossing even on a long display frame.
    while (dt>0) {
        int step=dt>8 ? 8 : dt;
        dt-=step;
        p->jump+=step;
        if (p->jump>=JUMP_MS) {
            if (p->jump-step<JUMP_MS) p->landing=180;
            p->jump=JUMP_MS;
        }
        p->orbit=(p->orbit+step)%LAP_MS;
        p->to_peak-=step;
        // Compare the paws against the three narrowing tiers as they pass.
        // Use the inner edges of the art so a grazing tail never costs a run.
        int distance=p->to_peak<0 ? -p->to_peak : p->to_peak;
        int clearance=distance<=85 ? 21 : distance<=115 ? 13 : 5;
        if (distance<=CONTACT_MS && lift(p)<clearance) {
            // No game-over sheet. The last count stays until the next tap.
            p->running=false;
            p->stumble=280;
            p->jump=JUMP_MS;
            g_chime(45);
            break;
        }
        if (p->to_peak < -CONTACT_MS) {
            p->to_peak+=PASS_MS;
            p->passed=true;
            g->score=(g->score+1)%100;
            g_chime(44);
        }
    }
}

static void pet(const planet_t *p,unsigned ms)
{
    int kick=p->stumble*(280-p->stumble)/1500;
    int up=lift(p)+kick;
    cat_pose_t pose;
    if (p->stumble) pose=CAT_FLAT;
    else if (!p->running) {
        pose=ms%2880<120 ? CAT_SIT_BLINK : (cat_pose_t)(CAT_SIT_A+ms/240%4);
    } else if (p->jump<JUMP_MS) pose=CAT_LEAP;
    else pose=(ms/105)%2 ? CAT_WALK_A : CAT_WALK_B;
    // The stretched-out jump drawing ends two rows above the walking paws.
    int feet=pose==CAT_LEAP ? 6 : 8;
    int shadow=20-up/3;
    g_rect(CX-shadow,GROUND+2,2*shadow,3,0x397bde);
    g_cat(CX-kick/3,GROUND-up-feet*3,3,pose,false);
    if (p->stumble) g_prop(CX+21,GROUND-49-kick,3,CAT_BANG);
}

static void globe(int x,int y,int r,int edge)
{
    g_disc(x,y,r+1,0x134179);
    g_disc(x,y,r,0xd2fcff);
    int inner=r-edge, half=0;
    for (int j=-inner; j<=inner; ++j) {
        int span=inner*inner-j*j;
        while ((half+1)*(half+1)<=span) ++half;
        while (half*half>span) --half;
        int t=(j+inner)*256/(2*inner);
        int color=((65-51*t/256)<<16)|((181-86*t/256)<<8)|(254-25*t/256);
        g_rect(x-half,y+j,2*half+1,1,color);
        // Crescent shadow and cool reflected light along the limb.
        if (r>=RADIUS && half>5) {
            int shade=half*(t+36)/512;
            g_rect(x+half-shade,y+j,shade,1,t>132?0x1846be:0x2566d9);
            g_rect(x-half,y+j,half/11,1,t>144?0x318aff:0x79e1ff);
        }
    }
}

// Each pile has a curled tip, three chocolate swirls and a warm highlight.
// Sample in local coordinates so the base sits flush against the rotating
// surface, without holes or a precomputed sprite for every angle.
static void pile(float vx,float vy)
{
    const cat_prop_art_t *art=&cat_props[CAT_PILE];
    int nx=(int)lroundf(vx*256), ny=(int)lroundf(vy*256);
    int cx=CX+(int)lroundf(vx*(RADIUS+11)), cy=CY+(int)lroundf(vy*(RADIUS+11));
    for (int y=-18;y<=18;++y) {
        int u=13*256+18*ny+y*nx, v=12*256+18*nx-y*ny;
        int last=0,begin=0;
        for (int x=-18;x<=19;++x,u-=ny,v-=nx) {
            int color=0;
            if ((unsigned)u<27*256 && (unsigned)v<24*256) {
                unsigned cell=v/(3*256)*art->w+u/(3*256);
                color=cat_pile_ink[(art->cells[cell/2]>>((cell%2)*4))&15];
            }
            if (last!=color) {
                if (last) g_rect(cx+begin,cy+y,x-begin,1,last);
                last=color;
                begin=x;
            }
        }
    }
}

// Blue backlight for dark coats. Draw just the two ends of each ring
// instead of filling and overwriting the inner pixels on every frame.
static void glow(void)
{
    int half[14];
    for (int i=0;i<14;++i) half[i]=81-i*4;
    for (int dy=0;dy<=81;++dy) {
        int inner=0;
        for (int i=13;i>=0;--i) {
            int r=81-i*4;
            if (dy>r) continue;
            while (half[i]*half[i]+dy*dy>r*r) --half[i];
            int c=((i+1)*4<<8)|((i+1)*10);
            for (int sign=-1;sign<=1;sign+=2) {
                int y=GROUND-26+dy*sign;
                if (y<0 || (sign>0 && (!dy || dy>54))) continue;
                if (!inner) g_rect(CX-half[i],y,2*half[i]+1,1,c);
                else {
                    g_rect(CX-half[i],y,half[i]+1-inner,1,c);
                    g_rect(CX+inner,y,half[i]+1-inner,1,c);
                }
            }
            inner=half[i]+1;
        }
    }
}

static void draw(const game_t *g)
{
    const planet_t *p=(const planet_t *)g->state.data;
    glow();
    for (int i=0; i<STARS; ++i) {
        point_t s=p->stars[i];
        int t=(int)((g->ms/120+7*i)%28);
        if (t>14) t=28-t;
        int light=113+t*10;
        if (!(i%5) && t>7) {
            int d=t>11 ? 5 : 3;
            g_rect(s.x-d,s.y,d*2+2,2,0x588cff);
            g_rect(s.x,s.y-d,2,d*2+2,0x588cff);
        }
        g_rect(s.x,s.y,2+i%2,2+i%2,(light<<16)|((light+2)<<8)|255);
    }
    globe(CX,CY,RADIUS,2);
    float angle=p->orbit*(6.2831853f/LAP_MS);
    float c=cosf(angle), s=sinf(angle);
    // Craters turn with the ground. Their light stays fixed in the sky.
    static const int8_t lunar[][3]={
        {-38,-39,14},{-19,-42,5},{24,-24,8},{46,11,13},{8,44,15},
        {26,49,5},{-33,25,9},{-58,5,5},{0,-61,4},{-7,3,4}
    };
    for (int i=0;i<10;i++) {
        int u=lunar[i][0],v=lunar[i][1],r=lunar[i][2];
        int x=CX+(int)(u*c+v*s),y=CY+(int)(v*c-u*s);
        g_disc(x,y+2,r,0x6eceff);
        g_disc(x,y,r,0x175ada);
        g_disc(x+1,y+1,r-2,0x237ff4);
    }
    for (int i=0; i<FLECKS; ++i) {
        point_t a=p->pebbles[i];
        g_disc(CX+(int)(a.x*c+a.y*s),CY+(int)(a.y*c-a.x*s),1,0xaff4ff);
    }
    if (p->running) {
        float a=p->to_peak*(6.2831853f/LAP_MS);
        float vx=sinf(a), vy=-cosf(a);
        pile(vx,vy);
        if (p->passed || p->to_peak<PASS_MS/4) pile(-vx,-vy);
    }
    if (p->running && p->landing>0) {
        int t=180-p->landing;
        for (int i=0;i<5;++i) {
            int dx=14+t*(i+2)/28;
            int dy=t*(180-t)/(510+100*i);
            g_rect(CX-dx,GROUND-dy-i,5-t/46,3,i%2?G_AQUA:G_WHITE);
        }
    }
    pet(p,g->ms);
    char count[3]={(char)('0'+g->score/10%10),(char)('0'+g->score%10),0};
    g_text(CX,310,3,p->passed && p->to_peak>PASS_MS-420 ? G_GOLD : 0xeaffff,count);
}

static void icon(int x,int y)
{
    g_disc(x,y-9,13,0x123896);
    globe(x,y+6,12,1);
    g_cat(x,y-13,1,CAT_LEAP,false);
    g_rect(x-17,y-10,3,3,0x76c6ff);
    g_rect(x+15,y-4,2,2,0xdeffff);
    g_rect(x+11,y-16,2,2,0x76c6ff);
}

const game_def_t fidget_planet={
    "Cat Orbit","Кот на орбите",
    "Tap to jump over the poop.\nTap again after a stumble.",
    "Коснись, чтобы прыгнуть\nчерез какашку. Упал?\nКоснись ещё раз.",
    0x53baff,icon,start,event,draw
};
