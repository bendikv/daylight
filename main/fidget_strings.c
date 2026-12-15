// Five pentatonic strings. Hit-testing uses the resting chords so a string
// still ringing under a finger cannot re-trigger itself.
#include "arcade_game.h"
#include <math.h>
#include <stdlib.h>

enum { STRINGS=5, RING_MS=950 };
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "fidget_rim.h"
enum { CX=180, CY=180, GAP=48, END_PAD=8, TOUCH=16, LET_GO=28, EDGE=44, BOW=56 };
static const int half[STRINGS]={99,129,138,129,99};
#else
// Equal spacing between two straight bridges, with the notes below the strings.
enum { CX=160, CY=113, GAP=44, END_PAD=27, TOUCH=18, LET_GO=26, EDGE=28, BOW=40 };
static const int half[STRINGS]={99,99,99,99,99};
#endif
typedef struct {
    int bend, age;
    bool caught;
} wire_t;
typedef struct {
    wire_t wire[STRINGS];
    int x,y;
    bool down;
} harp_t;
_Static_assert(sizeof(harp_t)<=sizeof(((game_t *)0)->state),"string state");

static int chord(int i) { return CX+(i-2)*GAP; }

static void start(game_t *g)
{
    harp_t *harp=(harp_t *)g->state.data;
    *harp=(harp_t){0};
    for (int i=0;i<STRINGS;++i) harp->wire[i].age=RING_MS;
    g->dirty=true;
}

// Clip the swept fingertip against each chord. Even a full-width stroke
// between two touch reports plays all the notes in their actual order.
static bool crosses(int x0,int y0,int x1,int y1,int h)
{
    h+=END_PAD; // The five note labels can be played too.
    if ((x0<-TOUCH && x1<-TOUCH) || (x0>TOUCH && x1>TOUCH)) return false;
    if (x0==x1) return !(y0>h && y1>h) && !(y0<-h && y1<-h);
    int left=x0<-TOUCH ? -TOUCH : x0>TOUCH ? TOUCH : x0;
    int right=x1<-TOUCH ? -TOUCH : x1>TOUCH ? TOUCH : x1;
    int a=y0+(y1-y0)*(left-x0)/(x1-x0);
    int b=y0+(y1-y0)*(right-x0)/(x1-x0);
    return !(a>h && b>h) && !(a<-h && b<-h);
}

static void event(game_t *g,g_event_t e,int x,int y,int dt)
{
    harp_t *harp=(harp_t *)g->state.data;
    if (e==G_TICK) {
        for (int i=0;i<STRINGS;++i) {
            wire_t *w=&harp->wire[i];
            if (w->caught || w->age>=RING_MS) continue;
            w->age+=dt;
            if (w->age>=RING_MS) { w->age=RING_MS; w->bend=0; }
            g->dirty=true;
        }
        return;
    }
    if (e==G_DOWN) {
        harp->down=true;
        harp->x=x; harp->y=y;
    }
    if (!harp->down) return;
    bool reverse=x<harp->x;
    for (int n=0;n<STRINGS;++n) {
        int i=reverse ? STRINGS-1-n : n;
        wire_t *w=&harp->wire[i];
        int offset=x-chord(i);
        if (e==G_CANCEL) {
            if (w->caught) *w=(wire_t){.age=RING_MS};
            continue;
        }
        if (!w->caught && crosses(harp->x-chord(i),harp->y-CY,offset,y-CY,half[i])) {
            w->caught=true;
            w->age=0;
            g_chime(10+i);
        }
        if (!w->caught) continue;
        // A fast sweep carries the string further than a slow release.
        // Leave clearance for the two outer chords at the edge.
        int limit=(i==0 && offset<0) || (i==STRINGS-1 && offset>0) ? EDGE : BOW;
        w->bend=offset<-limit ? -limit : offset>limit ? limit : offset;
        if (e==G_UP || abs(offset)>=LET_GO || abs(y-CY)>half[i]+END_PAD+10) {
            w->caught=false;
            if (abs(w->bend)<10) w->bend=(w->bend<0 ? -13 : 13);
        }
    }
    harp->x=x; harp->y=y;
    if (e==G_UP || e==G_CANCEL) harp->down=false;
    g->dirty=true;
}

static int displacement(const wire_t *w,int i)
{
    if (w->caught || !w->bend) return w->bend;
    float t=w->age*.001f;
    return (int)lroundf(w->bend*expf(-4.7f*t)*cosf((27.0f+1.8f*i)*t));
}

static void draw(const game_t *g)
{
    const harp_t *harp=(const harp_t *)g->state.data;
#ifdef CONFIG_DAYLIGHT_EMODOT
    fidget_rim();
#else
    static const char notes[STRINGS][2]={"C","D","E","G","A"};
    for (int side=-1;side<=1;side+=2) {
        int y=CY+side*half[0];
        g_box(50,y-5,220,10,0x102541);
        g_rect(52,y-1,216,2,0x4b8bc4);
    }
#endif
    for (int i=0;i<STRINGS;++i) {
        const wire_t *w=&harp->wire[i];
        int x=chord(i), h=half[i], bend=displacement(w,i);
        int core=w->caught || w->age<100 ? G_WHITE : 0x9de4ff;
        int glow=w->caught || w->age<100 ? 0x337eb2 : 0x183d61;
#ifndef CONFIG_DAYLIGHT_EMODOT
        g_text(x,222,2,w->caught || w->age<190 ? G_WHITE : 0x69b6eb,notes[i]);
#endif
        // A standing wave with fixed ends. Batch vertical runs of pixels
        // so a resting string only costs two narrow rectangle fills.
        int width=w->caught ? 4 : 3, prev=x, first=-h;
        for (int dy=bend ? 1-h : h+1;dy<=h+1;++dy) {
            int px=x+bend-bend*dy*dy/(h*h);
            if (dy<=h && px==prev) continue;
            g_rect(prev-2,CY+first,5,dy-first,glow);
            g_rect(prev-width/2,CY+first,width,dy-first,core);
            prev=px; first=dy;
        }
        // The finger bends the chord and sends two glints out to its anchors.
        if (!w->caught && w->age<300) {
            int dy=w->age*h/300;
            int xx=x+bend-bend*dy*dy/(h*h);
            for (int s=-1;s<=1;s+=2) {
                g_disc(xx,CY+s*dy,6-w->age/70,0x296abe);
                g_disc(xx,CY+s*dy,4-w->age/90,G_WHITE);
            }
        }
        for (int j=-1;j<=1;j+=2) {
            g_disc(x,CY+j*h,5,glow);
            g_disc(x,CY+j*h,3,0xccf5ff);
            g_rect(x-1,CY+j*h-2,2,2,G_WHITE);
        }
    }
}

static void icon(int cx,int cy)
{
    for (int i=-2;i<=2;++i) {
        int x=cx+8*i, h=17-2*i*i;
        int bow=i==0 ? 5 : 0, c=i ? 0xa5e6ff : G_WHITE;
        g_line(x,cy-h,x+bow,cy,2,c);
        g_line(x+bow,cy,x,cy+h,2,c);
        g_disc(x,cy-h,2,c); g_disc(x,cy+h,2,c);
    }
}

const game_def_t fidget_strings={
    "Strings","Струны","Tap a string or sweep across.\nPull and release to pluck.",
    "Коснись струны или проведи\nпо всем. Потяни и отпусти.",
    0x94ddff,icon,start,event,draw
};
