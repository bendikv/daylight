#include "arcade.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "arcade_draw.h"
#include "cat.h"
#include "settings.h"
#include "kit.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "memos.h"
#include <math.h>
#endif

// Index order doubles as the score record layout. Keep old IDs stable.
static const game_def_t *const titles[] = {
    &game_bubbles, &game_face, &game_bounce, &game_magnet, &game_echo,
    &game_glide, &game_paws, &game_circuit, &game_parcel, &game_fold
};
enum { GAMES = sizeof(titles)/sizeof(*titles), ROUND_GAMES = 4, HUD = 36, FPS_MS = 36 };
_Static_assert((int)GAMES == (int)ARCADE_COUNT, "Games must fit the Home shelf");
#define L(en,ru) (g_ru() ? (ru) : (en))

static struct {
    arcade_page_t page;
    void (*leave)(void);
    int slot, down_x, down_y;
    bool down, dragging, hud, moving, record, error, save_failed;
    unsigned best[GAMES];
    game_t *runs[GAMES];
    lv_obj_t *image;
    lv_image_dsc_t buffer;
    uint16_t *frame;
    lv_timer_t *timer;
    uint32_t last, result_ms;
} a;

static void *reserve(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(1,bytes);
#endif
}

static const game_def_t *def(void) { return titles[a.slot]; }
static game_t *run(void) { return a.runs[a.slot]; }
static const char *name(const game_def_t *d) { return g_ru() ? d->ru_title : d->title; }

static bool full(void) { return a.slot < ROUND_GAMES; }
const uint16_t *arcade_round_frame(void)
{
    return a.page==ARCADE_PLAY && full() ? a.frame : NULL;
}

#ifdef ESP_PLATFORM
// Two short, pitch-bent blocks with a soft attack and a decaying tail.
// The audio worker serialises these with voice notes and the alarm.
static size_t pop_pcm(int16_t *out, size_t capacity, bool first, int request)
{
    static int offset;
    if (first) offset=0;
    float pitch = (float[]){330,392,440,523,587,659,784,880}[request & 7];
    float gain = request & 8 ? 1650 : 4400;
    size_t n=0;
    while (n<capacity && offset<970) {
        float t=(float)offset/970;
        float env=(offset < 42 ? offset/42.0f : 1.0f)*(1-t)*(1-t);
        out[n++]=(int16_t)(gain*env*sinf((6.2831853f/22050)*pitch*offset*(1.4f-0.55f*t)));
        ++offset;
    }
    return n;
}
#endif

void g_chime(int tone)
{
#ifdef ESP_PLATFORM
    static uint32_t last;
    if (cat_volume()==CAT_QUIET_OFF || lv_tick_elaps(last)<95) return;
    if (memos_short_sound(pop_pcm,(tone&7) | (cat_volume()==CAT_QUIET ? 8 : 0))) last=lv_tick_get();
#else
    (void)tone;
#endif
}

static void spark(int x,int y,int c)
{
    g_rect(x-1,y-5,3,11,c); g_rect(x-5,y-1,11,3,c); g_rect(x-3,y-3,7,7,c);
    g_rect(x-1,y-1,3,3,G_WHITE);
}

// Each little cartridge shares its skyline with the game's title screen.
// Paint once on entering Games. Swiping moves the cached RGB565 tiles.
typedef struct { int sky, dusk, edge, ridge; } theme_t;
static const theme_t themes[GAMES] = {
    {0x11249c,0x0074ec,0x58e5ff,0x083384}, // sea
    {0x33115b,0xa32e8a,0xff78ac,0x5b176a}, // rose
    {0x142783,0x3a4fe0,0x73cfff,0x1d2287},
    {0x062354,0x087892,0x24ffc8,0x0c4064},
    {0x5d145a,0xdf477b,0xffafac,0x881761},
    {0x1750b4,0x47bcff,0xffec91,0x2473ce},
    {0x072459,0x009895,0x48ffad,0x0a5159},
    {0x082547,0x0b755b,0xc0ff68,0x09424b},
    {0x612251,0xdf5833,0xffce69,0xa13441},
    {0x311b86,0x8c46da,0xf3aaff,0x50248b}
};
static int blend(int a,int b,int k)
{
    unsigned rb=((a&0xff00ffu)*(16-k)+(b&0xff00ffu)*k)>>4;
    unsigned green=((a&0xff00)*(16-k)+(b&0xff00)*k)>>4;
    return (int)((rb&0xff00ffu)|(green&0xff00));
}

static void cover(int slot,int x,int y,int w,int h)
{
    theme_t p=themes[slot];
    for (int i=0;i<h;i+=2) {
        int inset=i==0 || i==h-2 ? 4 : i==2 || i==h-4 ? 2 : 0;
        g_rect(x+inset,y+i,w-2*inset,2,blend(p.sky,p.dusk,i*16/h));
    }
    for (int i=0;i<w/4;i++) {
        int u=(i*37+slot*3)%(w-8)+4, v=4+(i*17+slot*13)%(h-13);
        int c=i%3 ? blend(p.dusk,p.edge,10) : G_WHITE;
        g_rect(x+u,y+v,2,2,c);
        if (i%7==2) {
            g_rect(x+u-2,y+v,6,2,c);
            g_rect(x+u,y+v-2,2,6,c);
        }
    }
    for(int i=0;i<w-4;i+=4) {
        int u=(i+slot*12)%44, alt=abs(u-22)/4;
        int height=slot==5 || slot==6 ? 2*alt : 2+2*((i/4*7+slot*5)%4);
        g_rect(x+i+2,y+h-height-2,4,height,p.ridge);
    }
    g_rect(x+4,y,w-8,2,blend(p.sky,p.edge,10));
    g_rect(x+6,y,10,2,p.edge);
    g_rect(x+3,y+h-3,w-6,3,p.ridge);
}

static void button(int x,int y,int w,int h,int color,const char *s)
{
    bool pressed = a.down && !a.dragging && a.down_x >= x && a.down_x < x+w && a.down_y >= y && a.down_y < y+h;
    if (pressed) { y+=3; h-=3; color=G_GOLD; }
    g_box(x,y,w,h,blend(G_INK,color,8));
    g_box(x,y,w,h-5,color);
    g_rect(x+4,y,w-8,2,blend(color,G_WHITE,7));
    g_rect(x+6,y,12,2,blend(color,G_WHITE,12));
    arcade_fit(x+w/2,y+(h-18)/2,w-8,2,pressed ? G_INK : G_WHITE,s);
}

typedef struct {
    lv_image_dsc_t dsc;
    uint16_t pixels[];
} tile_art_t;

static void free_icon(lv_event_t *e)
{
    tile_art_t *art = lv_event_get_user_data(e);
    lv_image_cache_drop(&art->dsc);
    free(art);
}

void arcade_tile(lv_obj_t *tile, int slot, int height)
{
    const game_def_t *d=titles[slot];
    int size=60*height*2;
    tile_art_t *art=reserve(sizeof(*art)+size);
    if (!art) {
        kit_fitted(tile,2,height/2,56,name(d),&day_pixel_small,G_WHITE);
        return;
    }
    arcade_target(art->pixels,60,height);
    theme_t p=themes[slot];
    int h=(height-23)&~1;
    g_rect(0,0,60,height,G_INK);
    g_box(0,3,60,height-3,blend(G_INK,p.sky,10));
    cover(slot,0,0,60,h);
    d->icon(30,h/2+1);
    if (a.runs[slot]) {
        g_box(42,1,18,17,G_INK);
        g_rect(46,5,3,9,G_MINT);
        g_rect(52,5,3,9,G_MINT);
    }
    char title[40];
    snprintf(title,sizeof(title),"%s",name(d));
    char *line=strchr(title,' ');
    if (line) {
        *line++=0;
        g_text(30,h+2,1,G_WHITE,title);
        g_text(30,h+12,1,G_WHITE,line);
    } else g_text(30,h+7,1,G_WHITE,title);
    g_rect(10,height-2,40,2,blend(p.sky,p.edge,8));
    art->dsc=(lv_image_dsc_t){
        .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=60,.h=height,.stride=120},
        .data_size=size,.data=(const uint8_t *)art->pixels};
    // The icon owns the allocation. Keep it independent of kit's reusable
    // images, whose event callbacks are reset when a page is rebuilt.
    lv_obj_t *icon=lv_image_create(tile);
    lv_image_set_src(icon,&art->dsc);
    lv_obj_remove_flag(icon,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(icon,free_icon,LV_EVENT_DELETE,art);
}

// Wrap at spaces before falling back to a narrow pixel font.
static void rules(int top)
{
    const char *text = g_ru() ? def()->ru_help : def()->help;
    char copy[384];
    snprintf(copy,sizeof(copy),"%s",text);
    char *lines[6], *p = copy;
    int n = 0;
    while (*p && n < 6) {
        lines[n++] = p;
        char *end = strchr(p,'\n');
        if (end) *end = 0;
        char *split = NULL;
        if (arcade_width(p) > 150 && n < 5) {
            for (char *q=p; *q; ++q) {
                if (*q != ' ') continue;
                *q = 0;
                int w = arcade_width(p);
                *q = ' ';
                if (w > 150) break;
                split = q;
            }
        }
        if (end) *end = '\n';
        if (split) end = split;
        if (!end) break;
        *end = 0; p = end+1;
    }
    int gap = n>4 ? 18 : 21;
    top += (98-gap*n)/2;
    for (int i=0;i<n;++i) arcade_fit(160,top+i*gap,306,2,G_WHITE,lines[i]);
}

static void guide(void)
{
    bool paused = a.page == ARCADE_PAUSE;
    cover(a.slot,5,3,310,60);
    def()->icon(39,33);
    g_box(74,10,223,45,blend(themes[a.slot].sky,G_INK,11));
    arcade_fit(185,15,217,3,G_WHITE,name(def()));
    char line[64];
    if (paused) snprintf(line,sizeof(line),"%s  /  %u",L("PAUSED","ПАУЗА"),run()->score);
    else snprintf(line,sizeof(line),"%s  %u",L("BEST","РЕКОРД"),a.best[a.slot]);
    g_text(185,41,1,def()->accent,line);
    rules(64);
    if (a.error) g_text(160,163,1,G_PINK,L("Low memory. Close another app.","Мало памяти. Закройте приложение."));
    else if (paused) g_text(160,163,1,G_SKY,L("Back keeps this round","Назад сохранит раунд"));
    if (!paused && full()) {
        button(5,179,147,54,G_BLUE,L("Free play","Свободно"));
        button(158,179,157,54,G_TILE,L("Challenge","На очки"));
    } else if (paused) {
        button(5,179,110,54,G_TILE,L("New","Сначала"));
        button(121,179,194,54,G_BLUE,L("Resume","Продолжить"));
    } else {
        button(5,179,110,54,G_TILE,L("Games","Игры"));
        button(121,179,194,54,G_BLUE,L("Play >","Играть >"));
    }
}

static void result(void)
{
    const game_t *g = run();
    bool win = g->finish == 2;
    int color = win || a.record ? G_GOLD : G_SKY;
    theme_t p=themes[a.slot];
    // Echo the cover artwork behind the podium. Keep the score on solid ink.
    cover(a.slot,4,3,312,98);
    for (int i=0;i<2;i++) {
        const int x=i ? 260 : 56, y=i ? 58 : 66;
        for (int k=-1;k<=1;k++) for(int l=-1;l<=1;l++) {
            if (!k && !l) continue;
            int radius=k && l ? 14 : 20;
            g_line(x+k*radius,y+l*radius,x+k*(radius+4),y+l*(radius+4),3,i ? G_GOLD : G_MINT);
            g_rect(x+k*(radius+9)-1,y+l*(radius+9)-1,3,3,G_WHITE);
        }
        spark(x,y,i ? G_PINK : G_GOLD);
    }
    g_box(62,7,196,25,blend(p.sky,G_INK,11));
    arcade_fit(160,12,188,2,G_WHITE,win ? L("All clear!","Победа!") : L("Round over","Раунд окончен"));
    g_cat(160,61,3,win || a.record ? CAT_SIT_HAPPY : CAT_TUMMY_A,false);
    g_box(66,87,188,42,p.ridge);
    g_box(68,89,184,38,G_INK);
    spark(89,108,color); spark(231,108,color);
    g_num(160,94,4,G_WHITE,(int)g->score);
    char text[64];
    snprintf(text,sizeof(text),"%s  %u",L("Best","Рекорд"),a.best[a.slot]);
    g_text(160,136,2,color,a.record ? L("New record!","Новый рекорд!") : text);
    if (a.save_failed) g_text(160,158,1,G_PINK,L("Score kept in RAM only","Рекорд до перезапуска"));
    button(5,179,110,54,G_TILE,L("Games","Игры"));
    button(121,179,194,54,G_BLUE,L("Again >","Ещё раз >"));
}

static void heart(int x,int y)
{
    g_rect(x-5,y,4,3,G_PINK); g_rect(x+1,y,4,3,G_PINK);
    for (int k=0;k<3;k++) g_rect(x-6+2*k,y+3+2*k,12-4*k,2,G_PINK);
    g_rect(x-4,y+1,2,2,0xffc9ee);
}

static void hud(void)
{
    game_t *g = run();
    int tint=blend(G_INK,themes[a.slot].sky,7);
    g_rect(0,0,320,HUD,tint);
    g_rect(0,HUD-2,320,2,themes[a.slot].ridge);
    g_box(4,4,102,27,G_INK);
    g_rect(14,10,2,16,0xaa510e);
    spark(15,17,G_GOLD);
    g_num(67,10,2,G_WHITE,(int)g->score);
    char stage[32];
    snprintf(stage,sizeof(stage),"%s %d",L("LV","УР"),g->level);
    arcade_fit(149,11,68,2,G_SKY,stage);
    for (int i=0; i<g->lives && i<5; ++i) {
        heart(192+i*15,13);
    }
    g_box(266,1,52,33,0x0c219b);
    g_box(266,1,52,30,G_BLUE);
    g_rect(271,1,42,2,G_SKY);
    g_rect(284,10,5,15,G_WHITE);
    g_rect(295,10,5,15,G_WHITE);
}

static void draw(bool all)
{
    if (!a.image) return;
    a.moving=false;
    if (arcade_round_frame()) {
        arcade_target(a.frame,360,360);
        def()->draw(run());
        run()->dirty=false;
        // The same location pauses all four toys. Leave the outer
        // edge clear for popping, flinging and pulling the spring.
        g_box(161,8,38,31,0x2954bd);
        g_box(163,10,34,27,G_NAVY);
        g_rect(173,16,4,14,G_SKY); g_rect(183,16,4,14,G_SKY);
        if (!run()->freeplay) {
            g_box(94,25,66,20,G_NAVY);
            char points[16];
            snprintf(points,sizeof(points),"%u",run()->score);
            arcade_fit(127,28,62,2,G_GOLD,points);
            g_box(200,25,66,20,G_NAVY);
            char status[24];
            if (run()->lives > 0) {
                g_num(215,28,2,G_MINT,run()->level);
                heart(238,29);
                g_num(254,28,2,G_WHITE,run()->lives);
            } else {
                snprintf(status,sizeof(status),"%s %d",L("LV","УР"),run()->level);
                arcade_fit(233,28,63,2,G_MINT,status);
            }
        }
        // A small invalidation wakes the physical flush without re-drawing
        // the 320x240 logical page under the native circular frame.
        lv_area_t marker={150,110,151,111};
        lv_obj_invalidate_area(a.image,&marker);
        return;
    }
    arcade_target(a.frame,320,240);
    if (a.page == ARCADE_PLAY) {
        if (all) hud();
        arcade_target(a.frame+320*HUD,320,240-HUD);
        g_rect(0,0,320,240-HUD,G_INK);
        def()->draw(run());
        run()->dirty = false;
    } else {
        g_rect(0,0,320,240,G_INK);
        if (a.page == ARCADE_RESULT) result();
        else guide();
    }
    lv_area_t area = {0,all ? 0 : HUD,319,239};
    lv_obj_invalidate_area(a.image,&area);
}

static void change(arcade_page_t page)
{
    a.page=page;
    a.down=a.hud=a.dragging=false;
    a.error=false;
    if (page == ARCADE_PLAY) {
        a.last=lv_tick_get();
        lv_timer_reset(a.timer);
        lv_timer_resume(a.timer);
    } else lv_timer_pause(a.timer);
    draw(true);
}

static void save_best(void)
{
    game_t *g = run();
    if (!g || g->freeplay || g->score <= a.best[a.slot]) return;
    a.best[a.slot]=g->score;
    a.save_failed = !settings_write("dl_arcade","records_v1",a.best,sizeof(a.best));
}

static void send(g_event_t e,int x,int y,int dt)
{
    game_t *g = run();
    unsigned score=g->score;
    int lives=g->lives, level=g->level;
    def()->event(g,e,x,y,dt);
    if (!full() && g->score > score) g_chime((int)(g->level%8));
    if (g->finish) {
        a.record = g->score > a.best[a.slot];
        save_best();
        if (g->score) cat_arcade_reward();
        a.result_ms = lv_tick_get();
        change(ARCADE_RESULT);
        return;
    }
    bool changed = g->score != score || g->lives != lives || g->level != level;
    // Sample every point (including fast sweeps across several targets), but
    // paint intermediate positions just once per tick. Keep tap feedback instant.
    if (e == G_MOVE && !changed) { a.moving=true; return; }
    if (changed || a.moving || g->dirty || e != G_TICK) draw(changed);
}

static void tick(lv_timer_t *timer)
{
    (void)timer;
    if (a.page != ARCADE_PLAY) return;
    uint32_t now = lv_tick_get(), elapsed = now-a.last;
    a.last = now;
    if (elapsed > 50) elapsed = 50;
    run()->ms += elapsed;
    send(G_TICK,0,0,(int)elapsed);
}

static void start(bool freeplay)
{
    if (!run()) a.runs[a.slot]=reserve(sizeof(game_t));
    if (!run()) { a.error=true; draw(true); return; }
    game_t *g=run();
    memset(g,0,sizeof(*g));
#ifdef ESP_PLATFORM
    g->rng=esp_random();
#else
    g->rng=0x29a912e7u + lv_tick_get();
#endif
    if (!g->rng) g->rng=1;
    g->freeplay=freeplay;
    g->level=1;
    def()->start(g);
    change(ARCADE_PLAY);
}

void arcade_cancel(void)
{
    if (a.page==ARCADE_PLAY && a.down && !a.hud)
        def()->event(run(),G_CANCEL,0,0,0);
    a.down=false;
}

void arcade_pause(void)
{
    if (a.page != ARCADE_PLAY) return;
    arcade_cancel();
    save_best();
    change(ARCADE_PAUSE);
}

static void leave_result(void)
{
    if (!run() || !run()->finish) return;
    free(a.runs[a.slot]);
    a.runs[a.slot]=NULL;
}

bool arcade_back(void)
{
    if (a.page != ARCADE_PLAY) return false;
    arcade_pause();
    return true;
}

static void choose(int x,int y)
{
    if (y >= 173) {
        if (a.page==ARCADE_GUIDE && full()) start(x<155);
        else if (x < 118) {
            if (a.page == ARCADE_PAUSE) {
                save_best();
                change(ARCADE_GUIDE);
            } else a.leave();
        } else if (a.page == ARCADE_PAUSE) change(ARCADE_PLAY);
        else start(false);
    } else draw(true);
}

static void input(lv_event_t *event)
{
    lv_event_code_t code=lv_event_get_code(event);
    if (code==LV_EVENT_DELETE) {
        if (a.page == ARCADE_PLAY && a.down && !a.hud)
            def()->event(run(),G_CANCEL,0,0,0);
        if (run()) save_best();
        leave_result();
        lv_timer_delete(a.timer);
        lv_image_cache_drop(&a.buffer);
        free(a.frame);
        a.image=NULL; a.frame=NULL; a.timer=NULL;
        a.down=false;
        a.page=ARCADE_OFF;
        return;
    }
    if (code!=LV_EVENT_PRESSED && code!=LV_EVENT_PRESSING &&
        code!=LV_EVENT_RELEASED && code!=LV_EVENT_PRESS_LOST) return;
    lv_indev_t *dev = lv_indev_active();
    if (!dev) return;
    lv_point_t where;
    lv_indev_get_point(dev,&where);
    int x=where.x, y=where.y;
    bool native=arcade_round_frame()!=NULL;
    int top = native ? 0 : HUD;
    if (native) { x=(x*359+159)/319; y=(y*359+119)/239; }
    if (code == LV_EVENT_PRESSED) {
        if (a.page == ARCADE_RESULT && lv_tick_elaps(a.result_ms)<350) return;
        a.down_x=x; a.down_y=y; a.down=true; a.dragging=false; a.hud=native ? y<44 && abs(x-180)<=30 : y<HUD;
        if (a.page!=ARCADE_PLAY) draw(true);
        else if (!a.hud) send(G_DOWN,x,y-top,0);
        return;
    }
    if (!a.down) return;
    int dx=x-a.down_x,dy=y-a.down_y;
    if (abs(dx)>12 || abs(dy)>12) a.dragging=true;
    if (code==LV_EVENT_PRESSING) {
        if (a.page==ARCADE_PLAY && !a.hud && (dx || dy)) {
            send(G_MOVE,x,y<top ? 0 : y-top,0);
            a.down_x=x; a.down_y=y;
        }
        return;
    }
    a.down=false;
    bool cancel=code==LV_EVENT_PRESS_LOST;
    if (a.page==ARCADE_PLAY) {
        if (!a.hud) send(cancel ? G_CANCEL : G_UP,x,y<top ? 0 : y-top,0);
        else if (!cancel && !a.dragging && (native || a.down_x>=260)) arcade_pause();
    } else if (!cancel && !a.dragging) choose(a.down_x,a.down_y);
    else draw(true);
}

void arcade_open(lv_obj_t *parent, int slot, void (*leave)(void))
{
    a.slot=slot;
    a.leave=leave;
    a.frame=reserve((full()?360*360:320*240)*sizeof(uint16_t));
    a.timer=lv_timer_create(tick,FPS_MS,NULL);
    if (!a.frame || !a.timer) {
        free(a.frame);
        if (a.timer) lv_timer_delete(a.timer);
        a.frame=NULL; a.timer=NULL;
        kit_label(parent,20,95,L("Low memory. Go back.","Мало памяти. Назад."),KIT_BODY,G_WHITE);
        return;
    }
    if (!a.save_failed) settings_read("dl_arcade","records_v1",a.best,sizeof(a.best));
    a.buffer=(lv_image_dsc_t){
        .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=320,.h=240,.stride=640},
        .data_size=320*240*2, .data=(const uint8_t *)a.frame};
    a.image=lv_image_create(parent);
    lv_image_set_src(a.image,&a.buffer);
    lv_obj_add_flag(a.image,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(a.image,LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(a.image,input,LV_EVENT_ALL,NULL);
    change(run() ? ARCADE_PAUSE : ARCADE_GUIDE);
}

#ifndef ESP_PLATFORM
arcade_page_t arcade_inspect(int *selection,unsigned *clock,unsigned *score)
{
    if (selection) *selection=a.slot;
    if (clock) *clock=run() ? run()->ms : 0;
    if (score) *score=run() ? run()->score : 0;
    return a.page;
}
#endif
