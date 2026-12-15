#include "arcade.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "arcade_draw.h"
#include "fidget_motion.h"
#include "fidget_sound.h"
#include "cat.h"
#include "cat_look.h"
#include "pixel_font.h"
#include "versus.h"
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
static const game_def_t *const fidgets[] = {
    &fidget_strings, &fidget_planet, &fidget_zip, &fidget_ball, &fidget_wrap, &fidget_maze,
    &fidget_spin, &fidget_cradle, &fidget_pool, &fidget_glass, &fidget_spark, &fidget_flip,
    &fidget_hatch, &fidget_wink
};
_Static_assert(FIDGET_END<=256, "Launcher identifiers must fit a byte");
_Static_assert(sizeof(fidgets)/sizeof(*fidgets)==FIDGET_COUNT, "Anti-stress tile count");
enum { GAMES = sizeof(titles)/sizeof(*titles), ROUND_GAMES = 4, HUD = 36, FPS_MS = 36 };
_Static_assert((int)GAMES == (int)ARCADE_COUNT, "Games must fit the Home shelf");
#define L(en,ru) (g_ru() ? (ru) : (en))

static struct {
    arcade_page_t page;
    void (*leave)(void);
    int slot, down_x, down_y;
    bool down, dragging, hud, moving, record, error, save_failed;
    unsigned best[GAMES];
    game_t *runs[GAMES], *toy;
    lv_obj_t *image;
    lv_image_dsc_t buffer;
    uint16_t *frame;
    lv_timer_t *timer;
    uint32_t last, result_ms;
} a;

// Solo runs stay allocated behind a temporary match, including when paused.
static struct {
    vs_link_t link;
    game_t *game;
    uint32_t paint, completed, paused;
    bool live, busy, started;
} duel;

static void *reserve(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(1,bytes);
#endif
}

static bool fidget(void) { return a.slot>=GAMES; }
static const game_def_t *def(void) { return fidget() ? fidgets[a.slot-GAMES] : titles[a.slot]; }
static game_t *run(void) { return fidget() ? a.toy : duel.game ? duel.game : a.runs[a.slot]; }
static const char *name(const game_def_t *d) { return g_ru() ? d->ru_title : d->title; }

static bool full(void) { return fidget() || a.slot < ROUND_GAMES; }
const uint16_t *arcade_round_frame(void)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    return a.page==ARCADE_PLAY && full() ? a.frame : NULL;
#else
    return NULL; // The landscape display always uses the normal LVGL image.
#endif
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

static void audio_service(void)
{
#ifdef ESP_PLATFORM
    if (fidget_pending()) memos_short_sound(fidget_pcm,0);
#endif
}

void g_chime(int tone)
{
    if (fidget() || def()==&game_bubbles) {
        if (cat_volume()!=CAT_QUIET_OFF) {
            if (def()==&game_bubbles) tone=40+tone%3;
            if (def()==&fidget_wink) tone=10+tone%5;
            fidget_note(tone,cat_volume()==CAT_QUIET);
            audio_service();
        }
        return;
    }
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

static void attach_tile(lv_obj_t *tile, tile_art_t *art, int w, int height)
{
    art->dsc=(lv_image_dsc_t){
        .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=w,.h=height,.stride=w*2},
        .data_size=w*height*2,.data=(const uint8_t *)art->pixels};
    // The icon owns the allocation. Keep it independent of kit's reusable
    // images, whose event callbacks are reset when a page is rebuilt.
    lv_obj_t *icon=lv_image_create(tile);
    lv_image_set_src(icon,&art->dsc);
    lv_obj_remove_flag(icon,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(icon,free_icon,LV_EVENT_DELETE,art);
}

void fidget_tile(lv_obj_t *tile, int slot, int w, int height)
{
    const game_def_t *d=fidgets[slot];
    const int hue=d->accent;
    tile_art_t *art=reserve(sizeof(*art)+w*height*2);
    if (!art) {
        kit_fitted(tile,2,height/2,w-4,name(d),&day_pixel_small,G_WHITE);
        return;
    }
    arcade_target(art->pixels,w,height);
    g_rect(0,0,w,height,G_INK);
    g_box(0,0,w,height,blend(G_NAVY,hue,4));
    g_box(2,2,w-4,height-4,0x030713);
    g_rect(w/2-10,0,20,2,hue);
    d->icon(w/2,(height-18)/2);
    const char *label=name(d);
    if (d==&fidget_wrap && !g_ru()) label="Bubbles";
    if (d==&fidget_planet && g_ru()) label="Орбита";
    if (d==&fidget_flip && !g_ru()) label="Timer";
    // Compact titles keep full, square pixels on the four-column shelf.
    if (d==&fidget_spin && g_ru()) label="Юла";
    if (d==&fidget_cradle && g_ru()) label="Шары";
    if (d==&fidget_pool && g_ru()) label="Пул";
    arcade_fit(w/2,height-20,w-6,2,G_WHITE,label);
    attach_tile(tile,art,w,height);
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
    attach_tile(tile,art,60,height);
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
    int room=vs_supported(a.slot) ? 70 : 98;
    if (n*gap>room) gap=room/n;
    top += (room-gap*n)/2;
    for (int i=0;i<n;++i) arcade_fit(160,top+i*gap,306,2,G_WHITE,lines[i]);
}

#ifndef CONFIG_DAYLIGHT_EMODOT
static void back_arrow(int x,int y,int color)
{
    g_line(x-8,y,x,y-8,4,color);
    g_line(x-8,y,x,y+8,4,color);
    g_rect(x-7,y-2,17,4,color);
}
#endif

static void guide(void)
{
    bool paused = a.page == ARCADE_PAUSE;
    cover(a.slot,5,3,310,60);
#ifdef CONFIG_DAYLIGHT_EMODOT
    def()->icon(39,33);
#else
    button(10,10,58,47,G_TILE,"");
    bool back_down=a.down && !a.dragging && a.down_x>=10 && a.down_x<68 && a.down_y>=10 && a.down_y<57;
    back_arrow(39,back_down ? 34 : 31,back_down ? G_INK : G_WHITE);
#endif
    g_box(74,10,223,45,blend(themes[a.slot].sky,G_INK,11));
    arcade_fit(185,15,217,3,G_WHITE,name(def()));
    char line[64];
    if (paused) snprintf(line,sizeof(line),"%s  /  %u",L("PAUSED","ПАУЗА"),run()->score);
    else snprintf(line,sizeof(line),"%s  %u",L("BEST","РЕКОРД"),a.best[a.slot]);
    g_text(185,41,1,def()->accent,line);
    rules(64);
    if (a.error) g_text(160,163,1,G_PINK,L("Low memory. Close another app.","Мало памяти. Закройте приложение."));
    else if (vs_supported(a.slot)) {
        button(5,134,310,40,0x4832b0,L("Versus   2P","Дуэль   2P"));
        spark(56,151,G_MINT);
        spark(264,151,G_PINK);
    }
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

_Static_assert(sizeof(cat_look_t)==8,"Versus shares only the eight style bytes");

void g_opponent_cat(int x,int y,int scale,cat_pose_t pose,bool mirror)
{
    cat_look_t style;
    memcpy(&style,duel.link.other.look,sizeof(style));
    if (cat_look_valid(&style)) g_cat_look(x,y,scale,pose,mirror,&style);
    else g_cat(x,y,scale,pose,mirror);
}

static const char *challenge(void)
{
    switch(a.slot) {
        case 0:return L("Pop more in 30 seconds","Больше хлопков за 30 с");
        case 2:return L("Flick across. First to 5","Бросай соседу. До 5 очков");
        case 4:return L("Repeat more in 45 sec","Повтори больше за 45 с");
        case 5:return L("Most points in 30 sec","Больше очков за 30 с");
        case 6:return L("Send thorns every 2 hits","Каждые 2 удара - шипы");
        case 7:return L("Light the grid first","Зажги всю сеть первым");
        case 8:return L("Win with fewer pushes","Меньше толчков - победа");
        default:return L("Merge all stars first","Собери звёзды первым");
    }
}

static void opponent_label(const vs_link_t *v, bool remote)
{
    char clean[VS_NAME_BYTES+sizeof("…")];
    size_t n=pixel_font_clean((const uint8_t *)v->peer_name,VS_NAME_BYTES,clean,sizeof(clean));
    const char *text=!remote ? "..." : n ? clean : L("CAT","КОТ");

    // Keep the original scale for short names. Only trim at a glyph boundary
    // if even the one-pixel horizontal scale in arcade_fit is too wide.
    enum { WIDE=136, ROOM=WIDE-8 };
    int width=arcade_width(text);
    bool wide=width*2>102;
    while(n && width>ROOM) {
        --n;
        while(n && ((unsigned char)clean[n]&0xc0)==0x80) --n;
        memcpy(clean+n,"…",sizeof("…"));
        width=arcade_width(clean);
    }
    g_box(wide ? 177 : 196,89,wide ? WIDE : 110,18,G_INK);
    arcade_fit(wide ? 245 : 251,91,wide ? ROOM : 102,2,G_PINK,text);
}

static void duel_panel(void)
{
    vs_link_t *v=&duel.link;
    bool done=a.page==ARCADE_OVER, lost=a.page==ARCADE_LOST;
    bool playing=duel.started && !lost;
    bool counting=v->me.phase==VS_COUNT;
    bool mine=v->me.flags&VS_HOLD;
    bool remote=v->agreed && !lost;
    int result=done ? vs_result(v) : 0;
    unsigned time=lv_tick_get();
    cover(a.slot,5,4,310,103);
    g_box(62,7,196,23,G_INK);
    arcade_fit(160,11,188,2,G_WHITE,name(def()));
    int bob=(time/425)%2 ? 2 : 0;
    g_box(22,80,92,7,G_MINT);
    g_box(206,80,92,7,remote ? G_PINK : G_TILE);
    g_cat(70,57-bob,3,result<0 ? CAT_TUMMY_A :
          v->me.phase>=VS_READY ? CAT_SIT_HAPPY : CAT_SIT_A,false);
    if (remote) g_opponent_cat(250,55+bob,3,result>0 ? CAT_TUMMY_A :
          v->other.phase>=VS_READY ? CAT_SIT_HAPPY : CAT_SIT_A,true);
    else {
        g_box(230,37,42,40,G_NAVY);
        g_text(251,47,3,G_SKY,"?");
    }
    g_box(126,38,68,36,G_NAVY);
    if (counting && !lost) g_num(160,45,3,G_GOLD,(v->me.ms+999)/1000);
    else g_text(160,45,3,G_GOLD,"VS");
    g_box(14,89,110,18,G_INK);
    if (playing) {
        g_box(196,89,110,18,G_INK);
        g_num(69,91,2,G_MINT,(int)v->me.score);
        g_num(251,91,2,G_PINK,(int)v->other.score);
    } else {
        g_text(69,91,2,G_MINT,L("YOU","ТЫ"));
        opponent_label(v,remote);
    }
    const char *title,*hint,*action=NULL;
    char detail[96];
    if (lost) {
        title=duel.busy ? L("Radio busy","Связь занята") : L("No partner","Нет связи");
        hint=duel.busy ? L("Close Bluetooth or hotspot","Закрой Bluetooth или точку") :
            L("Try with Wi-Fi off","Отключи Wi-Fi и повтори");
        action=L("Retry","Повторить");
    } else if (done) {
        title=result>0 ? L("You win!","Победа!") : result<0 ? L("Rival wins","Победа соперника") : L("Draw!","Ничья!");
        if (a.slot==8) {
            snprintf(detail,sizeof(detail),"%s  %u  /  %u",L("Pushes","Толчки"),(unsigned)v->me.data[0],(unsigned)v->other.data[0]);
            hint=detail;
        } else if (a.slot>=7 && (v->me.finish==2 || v->other.finish==2)) {
            unsigned t=result<0?v->other.ms:v->me.ms;
            snprintf(detail,sizeof(detail),"%s %u.%02u s",L("Solved in","Решено за"),t/1000,t/10%100);
            hint=detail;
        } else hint=challenge();
        action=L("Rematch","Ещё раз");
    } else if (playing) {
        if(v->me.phase==VS_FINISH) {
            title=L("Round complete","Раунд окончен");
            hint=L("Waiting for rival","Ждём соперника");
        } else {
            title=mine ? L("Paused","Пауза") : v->other.flags&VS_HOLD ?
                L("Rival paused","Соперник на паузе") : L("Reconnecting","Ищем связь");
            hint=challenge();
        }
        if(mine) action=L("Resume","Продолжить");
    } else if (!remote) {
        title=L("Looking for a cat","Ищем кота");
        hint=L("Open Versus here on both","Открой дуэль на обоих");
    } else {
        title=a.slot==2 ? (vs_left(v) ? L("Place me on the LEFT","Поставь меня СЛЕВА") :
                                      L("Place me on the RIGHT","Поставь меня СПРАВА")) :
              counting ? L("Get ready!","На старт!") : L("Cat found!","Кот найден!");
        hint=challenge();
        if(v->me.phase==VS_PAIRED) action=L("Ready!","Готов!");
    }
    arcade_fit(160,116,304,2,done ? G_GOLD : G_WHITE,title);
    arcade_fit(160,144,308,2,G_SKY,hint);
    button(5,179,110,54,G_TILE,L("Leave","Выйти"));
    if(action) button(121,179,194,54,G_BLUE,action);
    else {
        g_box(121,179,194,51,G_NAVY);
        arcade_fit(218,197,186,2,G_MINT,counting ? L("Starting...","Старт...") :
                   remote ? L("Waiting...","Ждём...") : L("Searching...","Поиск..."));
        g_rect(127+(int)(time/100%10)*18,222,18,3,G_AQUA);
    }
}

static unsigned remaining(const game_t *g)
{
    unsigned end=vs_limit(a.slot);
    return g->ms>=end ? 0 : (end-g->ms+999)/1000;
}


static void hud(void)
{
    game_t *g = run();
    int tint=blend(G_INK,themes[a.slot].sky,7);
    g_rect(0,0,320,HUD,tint);
    g_rect(0,HUD-2,320,2,themes[a.slot].ridge);
    if (g->versus) {
        g_box(4,4,88,27,G_INK);
        g_box(168,4,88,27,G_INK);
        g_num(48,11,2,G_MINT,g->score);
        g_num(212,11,2,G_PINK,g->peer_score);
        g_num(130,11,2,G_GOLD,(int)remaining(g));
        g_rect(93,29,(int)(74*remaining(g)/(vs_limit(a.slot)/1000)),2,G_GOLD);
    } else {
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
    }
    g_box(266,1,52,33,0x0c219b);
    g_box(266,1,52,30,G_BLUE);
    g_rect(271,1,42,2,G_SKY);
    g_rect(284,10,5,15,G_WHITE);
    g_rect(295,10,5,15,G_WHITE);
}

#ifndef CONFIG_DAYLIGHT_EMODOT
// The CoreS3 uses the width outside a square playfield for controls. The
// landscape toys draw at panel coordinates, including their background.
static bool scaled_arena(void)
{
    return !fidget() || def()==&fidget_ball || def()==&fidget_planet || def()==&fidget_maze ||
           def()==&fidget_spin || def()==&fidget_pool || def()==&fidget_glass || def()==&fidget_wink;
}

typedef enum { SIDE_NONE, SIDE_BACK, SIDE_PAUSE, SIDE_NEXT, SIDE_PREV } side_t;
static side_t side_at(int x,int y)
{
    if (x>=ARC_RAIL && x<320-ARC_RAIL) return SIDE_NONE;
    if (y<54) {
        if (x>=320-ARC_RAIL) return SIDE_PAUSE;
        if (!duel.game) return SIDE_BACK;
    }
    if (y>=180 && fidget()) return x<ARC_RAIL ? SIDE_PREV : SIDE_NEXT;
    return SIDE_NONE;
}

static void side_button(int cx,int cy,side_t action)
{
    bool down=a.down && a.hud && !a.dragging && side_at(a.down_x,a.down_y)==action;
    int ink=down ? G_INK : G_WHITE;
    int tint=down ? G_GOLD : action==SIDE_PAUSE ? G_BLUE : G_TILE;
    int y=cy+(down ? 2 : 0);
    g_box(cx-18,y-22,36,44,tint);
    g_rect(cx-12,y-22,24,2,down ? G_WHITE : G_SKY);
    if (action==SIDE_PAUSE) {
        if (fidget()) g_text(cx,y-10,3,ink,"?");
        else {
            g_rect(cx-7,y-9,5,18,ink);
            g_rect(cx+2,y-9,5,18,ink);
        }
    } else if (action==SIDE_BACK) back_arrow(cx,y,ink);
    else {
        int dir=action==SIDE_NEXT ? 1 : -1;
        int x=cx+dir*4;
        g_line(x,y,x-dir*8,y-8,4,ink);
        g_line(x,y,x-dir*8,y+8,4,ink);
    }
}

static void side_number(int x,int y,int color,unsigned value)
{
    char line[16];
    snprintf(line,sizeof(line),"%u",value);
    arcade_fit(x,y,36,2,color,line);
}

static void landscape(void)
{
    game_t *g=run();
    if (fidget()) memset(a.frame,0,320*240*sizeof(uint16_t));
    if (scaled_arena()) arcade_target(a.frame,ARC_ARENA,ARC_ARENA);
    else arcade_target(a.frame,320,240);
    def()->draw(g);
    g->dirty=false;
    arcade_target(a.frame,320,240);
    g_rect(0,0,ARC_RAIL,240,G_INK);
    g_rect(320-ARC_RAIL,0,ARC_RAIL,240,G_INK);
    if (!g->versus) side_button(20,26,SIDE_BACK);
    side_button(300,26,SIDE_PAUSE);
    if (fidget()) {
        side_button(20,210,SIDE_PREV);
        side_button(300,210,SIDE_NEXT);
        for (int i=0;i<FIDGET_COUNT;i++) {
            bool active=i==a.slot-GAMES;
            int y=119+(2*i+1-FIDGET_COUNT)*4+(i<FIDGET_ORIGINAL ? -3 : 3);
            g_rect(active?12:18,y,active?16:4,4,active?G_GOLD:G_TILE);
        }
    } else if (!g->freeplay) {
        if (g->versus) {
            g_text(20,100,2,G_MINT,L("YOU","ТЫ"));
            g_text(300,100,2,G_PINK,"2P");
            side_number(20,125,G_MINT,g->score);
            side_number(300,125,G_PINK,g->peer_score);
            if (a.slot==0) {
                side_number(20,17,G_GOLD,remaining(g));
                g_rect(5,37,remaining(g),3,G_GOLD);
            }
        } else {
            spark(20,106,G_GOLD);
            side_number(20,125,G_WHITE,g->score);
            g_text(300,100,2,G_SKY,L("LV","УР"));
            side_number(300,125,G_WHITE,g->level);
            if (g->lives>0) {
                heart(300,180);
                side_number(300,199,G_PINK,g->lives);
            }
        }
    }
}
#endif

static void draw(bool all)
{
    if (!a.image) return;
    a.moving=false;
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (arcade_round_frame()) {
        arcade_target(a.frame,360,360);
        if (fidget()) memset(a.frame,0,360*360*sizeof(*a.frame));
        def()->draw(run());
        run()->dirty=false;
        // The same location pauses all four toys. Leave the outer
        // edge clear for popping, flinging and pulling the spring.
        if (fidget()) {
            g_box(157,344,46,5,a.down && a.hud ? G_WHITE : 0x75c9ee);
        } else {
            g_box(161,8,38,31,0x2954bd);
            g_box(163,10,34,27,G_NAVY);
            g_rect(173,16,4,14,G_SKY); g_rect(183,16,4,14,G_SKY);
        }
        if (!run()->freeplay) {
            g_box(94,25,66,20,G_NAVY);
            char points[16];
            snprintf(points,sizeof(points),"%u",run()->score);
            arcade_fit(127,28,62,2,run()->versus ? G_MINT : G_GOLD,points);
            g_box(200,25,66,20,G_NAVY);
            char status[24];
            if (run()->versus) {
                g_num(233,28,2,G_PINK,(int)run()->peer_score);
                if (a.slot==0) {
                    g_box(158,42,44,19,G_NAVY);
                    g_num(180,45,2,G_GOLD,remaining(run()));
                }
            } else if (run()->lives > 0) {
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
#else
    if (a.page==ARCADE_PLAY && full()) {
        landscape();
        // Most animation frames only need the playfield. Scores, press states
        // and mode changes also refresh the two side columns.
        lv_area_t area={all ? 0 : ARC_RAIL,0,all ? 319 : 319-ARC_RAIL,239};
        lv_obj_invalidate_area(a.image,&area);
        return;
    }
#endif
    arcade_target(a.frame,320,240);
    if (a.page == ARCADE_PLAY) {
        if (all) hud();
        arcade_target(a.frame+320*HUD,320,240-HUD);
        g_rect(0,0,320,240-HUD,G_INK);
        def()->draw(run());
        run()->dirty = false;
    } else {
        g_rect(0,0,320,240,G_INK);
        if (fidget()) {
            def()->icon(160,26);
            arcade_fit(160,54,288,3,def()->accent,name(def()));
            rules(82);
            button(10,181,110,52,G_TILE,L("Back","Назад"));
            button(128,181,182,52,G_BLUE,L("Resume","Дальше"));
        } else if (duel.game) duel_panel();
        else if (a.page == ARCADE_RESULT) result();
        else guide();
    }
    lv_area_t area = {0,all ? 0 : HUD,319,239};
    lv_obj_invalidate_area(a.image,&area);
}

static void stop_fidget(void)
{
    fidget_motion_close();
    fidget_silence();
}

static void change(arcade_page_t page)
{
    if (fidget()) {
        if (page!=ARCADE_PLAY) stop_fidget();
        else if (def()==&fidget_ball || def()==&fidget_maze) fidget_motion_open();
    }
    if (def()==&game_bubbles && page!=ARCADE_PLAY) fidget_silence();
    a.page=page;
    a.down=a.hud=a.dragging=false;
    a.error=false;
    if (page == ARCADE_PLAY || duel.live) {
        a.last=lv_tick_get();
        lv_timer_reset(a.timer);
        lv_timer_resume(a.timer);
    } else lv_timer_pause(a.timer);
    draw(true);
}

static void save_best(void)
{
    game_t *g = run();
    if (fidget() || !g || g->versus || g->freeplay || g->score <= a.best[a.slot]) return;
    a.best[a.slot]=g->score;
    a.save_failed = !settings_write("dl_arcade","records_v1",a.best,sizeof(a.best));
}

static void release_radio(void)
{
    if (duel.live) vs_transport_end(&duel.link);
    duel.live=false;
}

static void close_match(void)
{
    release_radio();
    free(duel.game);
    memset(&duel,0,sizeof(duel));
}

static void open_match(void)
{
    if (!vs_supported(a.slot)) return;
    close_match();
    duel.game=reserve(sizeof(game_t));
    if (!duel.game) { change(ARCADE_GUIDE); a.error=true; draw(true); return; }
    duel.game->versus=true;
#ifdef ESP_PLATFORM
    uint32_t nonce=esp_random();
#else
    uint32_t nonce=0x7f8159a2u+lv_tick_get();
#endif
    vs_init(&duel.link,a.slot,nonce,lv_tick_get());
    if(cat_enabled())vs_set_name(&duel.link,cat_name());
    cat_look_t look=cat_look_current();
    memcpy(duel.link.me.look,&look,sizeof(look));
    duel.live=vs_transport_begin();
    duel.busy=!duel.live;
    duel.link.lost=!duel.live;
    change(duel.live ? ARCADE_PAIR : ARCADE_LOST);
}

static void publish_move(void)
{
    game_t *g=duel.game;
    vs_frame_t *m=&duel.link.me;
    memcpy(m->data,g->out,sizeof(g->out));
    m->score=g->score;
    m->ms=g->ms;
    if(g->finish) {
        m->finish=g->finish;
        m->phase=VS_FINISH;
        m->flags&=~VS_HOLD;
    }
}

static void play_match(uint32_t now)
{
    vs_link_t *v=&duel.link;
    vs_frame_t *p=&v->other;
    game_t *g=duel.game;
    if (!duel.started) {
        g->rng=vs_seed(v);
        g->left=vs_left(v);
        g->level=1;
        def()->start(g);
        duel.started=true;
        publish_move();
        change(vs_hold(v,now) ? ARCADE_PAUSE : ARCADE_PLAY);
        return;
    }
    if (vs_hold(v,now)) {
        if (a.page==ARCADE_PLAY) {
            arcade_cancel();
            change(ARCADE_PAUSE);
        }
        return;
    }
    if (a.page==ARCADE_PAUSE) {
        change(ARCADE_PLAY);
        return;
    }
    unsigned dt=now-a.last;
    a.last=now;
    if (dt>250) dt=250;
    unsigned before=g->score, clock=remaining(g);
    bool redraw=p->score!=g->peer_score || memcmp(g->peer,p->data,sizeof(g->peer));
    g->peer_score=p->score;
    g->peer_ms=p->ms;
    g->peer_finish=p->finish;
    memcpy(g->peer,p->data,sizeof(g->peer));
    unsigned limit=vs_limit(a.slot);
    // Timer jitter must not change a race's duration or a ball's velocity.
    while(dt && !g->finish) {
        unsigned step=dt>50 ? 50 : dt;
        if(limit && g->ms+step>limit) step=limit-g->ms;
        g->ms+=step;
        def()->event(g,G_TICK,0,0,(int)step);
        if(limit && g->ms>=limit && !g->finish) g->finish=1;
        if((a.slot==7 || a.slot==9) && p->finish==2 && g->ms>p->ms+75 && !g->finish)
            g->finish=1;
        dt-=step;
    }
    if(!full() && g->score>before) g_chime(g->level%8);
    publish_move();
    bool hud_changed=redraw || g->score!=before || clock!=remaining(g);
    if(!g->finish && (hud_changed || g->dirty || a.moving)) draw(hud_changed);
}

static void match_tick(void)
{
    uint32_t now=lv_tick_get();
    vs_link_t *v=&duel.link;
    if(!vs_transport_poll(v,now)) v->lost=duel.busy=true;
    vs_step(v,now);
    if (a.page==ARCADE_OVER) {
        // Continue sending the final snapshot while the other cat confirms it.
        if (v->lost || ((v->other.flags&VS_ACK) && now-duel.completed>1100)) {
            release_radio();
            lv_timer_pause(a.timer);
        }
        return;
    }
    if(a.page==ARCADE_PAUSE) {
        if(!duel.paused) duel.paused=now;
        if(now-duel.paused>=120000) v->lost=true;
    } else duel.paused=0;
    if(v->lost) {
        release_radio();
        change(ARCADE_LOST);
        return;
    }
    if(v->me.phase==VS_PLAY) play_match(now);
    if(v->me.phase==VS_FINISH) {
        if(v->other.phase==VS_FINISH && (v->other.flags&VS_ACK)) {
            duel.completed=now;
            change(ARCADE_OVER);
            return;
        }
        if(a.page==ARCADE_PLAY) change(ARCADE_PAIR);
    }
    if(a.page==ARCADE_PLAY || a.page==ARCADE_PAIR) lv_display_trigger_activity(NULL);
    if(a.page!=ARCADE_PLAY && now-duel.paint>=(a.page==ARCADE_PAUSE?500u:160u)) {
        duel.paint=now;
        draw(true);
    }
}

static void match_button(int x,int y)
{
    if (y<173) { draw(true); return; }
    if(a.page==ARCADE_OVER && lv_tick_elaps(duel.completed)<800) return;
    if(x<118) {
        close_match();
        change(run() ? ARCADE_PAUSE : ARCADE_GUIDE);
    } else if(a.page==ARCADE_LOST || a.page==ARCADE_OVER) open_match();
    else {
        vs_link_t *v=&duel.link;
        if(v->agreed && v->me.phase==VS_PAIRED) v->me.phase=VS_READY;
        if(a.page==ARCADE_PAUSE) v->me.flags&=~VS_HOLD;
        draw(true);
    }
}


static void send(g_event_t e,int x,int y,int dt)
{
    game_t *g = run();
    if (g->finish) return;
    unsigned score=g->score;
    int lives=g->lives, level=g->level;
    def()->event(g,e,x,y,dt);
    if (!full() && g->score > score) g_chime((int)(g->level%8));
    if (g->versus) publish_move();
    else if (g->finish && !fidget()) {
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
    // A busy speaker can defer the first pop. Retry in solo and versus.
    if (a.page==ARCADE_PLAY && def()==&game_bubbles) audio_service();
    if (duel.live) { match_tick(); return; }
    if (a.page != ARCADE_PLAY) return;
    uint32_t now = lv_tick_get(), elapsed = now-a.last;
    a.last = now;
    // Physics is step limited. The split-flap countdown measures real active
    // time even if a slow frame takes longer than the simulation step.
    uint32_t active=elapsed;
    if (elapsed > 50) elapsed = 50;
    bool flip=fidget() && def()==&fidget_flip;
    if (fidget()) {
        // Auto-dim pauses the arcade. Keep only a live countdown awake.
        if (flip ? fidget_flip_running(run()) : fidget_motion_sample(run()))
            lv_display_trigger_activity(NULL);
        audio_service();
    }
    run()->ms += flip ? active : elapsed;
    send(G_TICK,0,0,(int)elapsed);
}

static void start(bool freeplay)
{
    if (!fidget() && !run()) a.runs[a.slot]=reserve(sizeof(game_t));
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
    if (!a.down) return;
    bool control=a.page!=ARCADE_PLAY || a.hud;
    if (!control) def()->event(run(),G_CANCEL,0,0,0);
    a.down=false;
    // An interrupted guide or side button won't receive a release redraw.
    if (control) draw(true);
}

void arcade_pause(void)
{
    // An alarm, lock or control sheet can arrive during the countdown or
    // while the other player is paused. Never resume underneath that sheet.
    if (duel.live && duel.link.me.phase>=VS_READY && duel.link.me.phase<=VS_PLAY)
        duel.link.me.flags|=VS_HOLD;
    if (a.page != ARCADE_PLAY) return;
    arcade_cancel();
    save_best();
    change(ARCADE_PAUSE);
}

static void leave_result(void)
{
    if (fidget() || !run() || !run()->finish) return;
    free(a.runs[a.slot]);
    a.runs[a.slot]=NULL;
}

bool arcade_back(void)
{
    if (fidget()) return false;
    if(duel.game && a.page!=ARCADE_PLAY) {
        close_match();
        change(run() ? ARCADE_PAUSE : ARCADE_GUIDE);
        return true;
    }
    if (a.page != ARCADE_PLAY) return false;
    arcade_pause();
    return true;
}

static void choose(int x,int y)
{
    if (fidget()) {
        if (y<176) draw(true);
        else if (x<124) a.leave();
        else change(ARCADE_PLAY);
        return;
    }
    if (duel.game) { match_button(x,y); return; }
#ifndef CONFIG_DAYLIGHT_EMODOT
    if (a.page!=ARCADE_RESULT && x<74 && y<64) { a.leave(); return; }
#endif
    if (vs_supported(a.slot) && (a.page==ARCADE_GUIDE || a.page==ARCADE_PAUSE)
        && y>=134 && y<174) { open_match(); return; }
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

// Pause retains the ink layer. Only a real departure releases it.
static void leave_fidget(void)
{
    stop_fidget();
    if (def()==&fidget_glass) fidget_glass_close(run());
}

static void switch_fidget(int step)
{
    leave_fidget();
    a.slot=GAMES+(a.slot-GAMES+FIDGET_COUNT+step)%FIDGET_COUNT;
    start(true);
}

#ifndef CONFIG_DAYLIGHT_EMODOT
static void side_release(bool cancel,int x,int y)
{
    side_t action=side_at(a.down_x,a.down_y);
    if (!cancel && !a.dragging && side_at(x,y)==action) {
        switch (action) {
            case SIDE_BACK:
                if (!fidget()) arcade_pause();
                a.leave();
                return;
            case SIDE_PAUSE: arcade_pause(); return;
            case SIDE_PREV: switch_fidget(-1); return;
            case SIDE_NEXT: switch_fidget(1); return;
            case SIDE_NONE: break;
        }
    }
    draw(true);
}
#endif

static void input(lv_event_t *event)
{
    lv_event_code_t code=lv_event_get_code(event);
    if (code==LV_EVENT_DELETE) {
        if (a.page == ARCADE_PLAY && a.down && !a.hud)
            def()->event(run(),G_CANCEL,0,0,0);
        if (duel.game) close_match();
        if (run()) save_best();
        leave_result();
        lv_timer_delete(a.timer);
        lv_image_cache_drop(&a.buffer);
        if (fidget()) leave_fidget();
        else if (def()==&game_bubbles) fidget_silence();
        free(a.frame);
        a.toy=NULL;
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
    bool arena=a.page==ARCADE_PLAY && full();
    int top=arena ? 0 : HUD;
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (arena) { x=(x*359+159)/319; y=(y*359+119)/239; }
    bool control=arena ? (fidget() ? y>=332 && abs(x-180)<=48 : y<44 && abs(x-180)<=30) : y<HUD;
#else
    // Decide ownership on press, never when crossing a control during a
    // throw. A captured drag can keep going over either side of the arena.
    bool control=arena ? x<ARC_RAIL || x>=320-ARC_RAIL : y<HUD;
    bool over_side=code==LV_EVENT_PRESSED ? control : a.hud;
    if (arena && !over_side && scaled_arena()) {
        x=x<ARC_RAIL ? 0 : x>=320-ARC_RAIL ? ARC_ARENA-1 : ((x-ARC_RAIL)*3+1)/2;
        y=(y*3+1)/2;
    }
#endif
    if (code == LV_EVENT_PRESSED) {
        if (a.page == ARCADE_RESULT && lv_tick_elaps(a.result_ms)<350) return;
        a.down_x=x; a.down_y=y; a.down=true; a.dragging=false;
        a.hud=control;
        if (a.page!=ARCADE_PLAY || (arena && a.hud)) draw(true);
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
#ifdef CONFIG_DAYLIGHT_EMODOT
        else if (fidget()) {
            if (!cancel && !a.dragging) a.leave();
            else if (!cancel && abs(dx)>=34 && abs(dx)>abs(dy)) switch_fidget(dx<0 ? 1 : -1);
            else draw(true);
        } else if (!cancel && !a.dragging && (arena || a.down_x>=260)) arcade_pause();
#else
        else if (arena) side_release(cancel,x,y);
        else if (!cancel && !a.dragging && a.down_x>=260) arcade_pause();
#endif
    } else if (!cancel && !a.dragging) choose(a.down_x,a.down_y);
    else draw(true);
}

void arcade_open(lv_obj_t *parent, int slot, void (*leave)(void))
{
    if (slot<0 || slot>=GAMES+FIDGET_COUNT) return;
    a.slot=slot;
    a.leave=leave;
    // One temporary state after the native framebuffer, shared across all
    // toys. It never enters the persistent run/record arrays of the ten games.
    size_t bytes=320*240*sizeof(uint16_t);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (full()) bytes=ARC_ARENA*ARC_ARENA*sizeof(uint16_t);
#endif
    a.frame=reserve(bytes+(fidget()?sizeof(game_t):0));
    a.timer=lv_timer_create(tick,fidget()?30:FPS_MS,NULL);
    if (!a.frame || !a.timer) {
        free(a.frame);
        if (a.timer) lv_timer_delete(a.timer);
        a.frame=NULL; a.timer=NULL;
        kit_label(parent,20,95,L("Low memory. Go back.","Мало памяти. Назад."),KIT_BODY,G_WHITE);
        return;
    }
    if (fidget()) a.toy=(game_t *)((uint8_t *)a.frame+bytes);
    if (!fidget() && !a.save_failed) settings_read("dl_arcade","records_v1",a.best,sizeof(a.best));
    a.buffer=(lv_image_dsc_t){
        .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=320,.h=240,.stride=640},
        .data_size=320*240*2, .data=(const uint8_t *)a.frame};
    a.image=lv_image_create(parent);
    lv_image_set_src(a.image,&a.buffer);
    lv_obj_add_flag(a.image,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(a.image,LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(a.image,input,LV_EVENT_ALL,NULL);
    if (fidget()) start(true);
    else change(run() ? ARCADE_PAUSE : ARCADE_GUIDE);
}

#ifdef ESP_PLATFORM
#include "touch_input.h"

// The unlocked service console can exercise the actual LVGL input path of
// a match. Coordinates are accepted only inside its own playfield.
bool arcade_check(const char *cmd, char *reply, size_t size)
{
    bool open=!strncmp(cmd,"open ",5);
    if (fidget() || !a.image || !a.timer || (!open && !duel.game)) return false;
    lv_indev_t *pointer=lv_indev_get_next(NULL);
    while(pointer && lv_indev_get_type(pointer)!=LV_INDEV_TYPE_POINTER)
        pointer=lv_indev_get_next(pointer);
    bool status=!strcmp(cmd,"status");
    if(!status && (!pointer || !ui_check_pointer_idle(pointer))) return false;
    lv_point_t from={0,0},to={0,0};
    if (!strcmp(cmd,"leave")) {
        if(a.page==ARCADE_PLAY) arcade_pause();
        arcade_back();
        snprintf(reply,size,"left");
        return true;
    }
    if (open) {
        if(duel.game || !vs_supported(a.slot)) return false;
        from=to=(lv_point_t){160,152};
    } else if(!strcmp(cmd,"ready") || !strcmp(cmd,"resume")) {
        if(a.page!=ARCADE_PAUSE && a.page!=ARCADE_PAIR) return false;
        from=to=(lv_point_t){216,203};
    } else if(!strcmp(cmd,"pause")) {
        if(a.page!=ARCADE_PLAY)return false;
#ifdef CONFIG_DAYLIGHT_EMODOT
        from=to=full()?(lv_point_t){160,15}:(lv_point_t){291,19};
#else
        from=to=(lv_point_t){290,19};
#endif
    } else if(!status) {
        unsigned x,y,u,w;
        if(a.page!=ARCADE_PLAY || sscanf(cmd,"stroke %u %u %u %u",&x,&y,&u,&w)!=4 ||
           x>=320 || y>=240 || u>=320 || w>=240)return false;
#ifdef CONFIG_DAYLIGHT_EMODOT
        if (y<(full()?30:HUD)) return false;
#else
        if (full() ? (x<ARC_RAIL || x>=320-ARC_RAIL) : y<HUD) return false;
#endif
        from=(lv_point_t){x,y}; to=(lv_point_t){u,w};
    }
    if(!status) {
        lv_obj_update_layout(lv_screen_active());
        if(!ui_check_pointer_stroke(pointer,from,to) || !duel.game)return false;
    }
    vs_link_t *v=&duel.link;
    vs_frame_t *m=&v->me,*p=&v->other;
    snprintf(reply,size,"slot=%d phase=%d left=%d agreed=%d seed=%u ms=%u peer_ms=%u "
             "score=%u peer_score=%u flags=%u peer_flags=%u out=%u in=%u seq=%u peer_seq=%u result=%d lost=%d",
             a.slot,m->phase,vs_left(v),v->agreed,(unsigned)vs_seed(v),(unsigned)m->ms,(unsigned)p->ms,
             (unsigned)m->score,(unsigned)p->score,m->flags,p->flags,(unsigned)m->data[0],
             (unsigned)p->data[0],(unsigned)m->seq,(unsigned)p->seq,
             a.page==ARCADE_OVER ? vs_result(v) : 0,v->lost);
    return true;
}
#endif

#ifndef ESP_PLATFORM
arcade_page_t arcade_inspect(int *selection,unsigned *clock,unsigned *score)
{
    if (selection) *selection=a.slot;
    if (clock) *clock=run() ? run()->ms : 0;
    if (score) *score=run() ? run()->score : 0;
    return a.page;
}
#endif
