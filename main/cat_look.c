#include "cat_look.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "arcade_draw.h"
#include "lang.h"
#include "lock.h"
#include "toast.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

_Static_assert(sizeof(cat_look_t) == 8, "Stable appearance record");
#define COUNT(a) ((int)(sizeof(a)/sizeof((a)[0])))
#define SAY(en,ru) (g_ru() ? (ru) : (en))

typedef struct { const char *en, *ru; } name_t;
static const char *title(const name_t *item) { return g_ru() ? item->ru : item->en; }
static const name_t coats[] = {
    {"White","Белый"}, {"Ginger","Рыжий"}, {"Blue","Голубой"},
    {"Coal","Уголь"}, {"Silver","Серебро"}, {"Cocoa","Какао"},
    {"Peach","Персик"}, {"Rose","Роза"}, {"Violet","Сирень"},
    {"Mint","Мята"}, {"Ice","Лёд"}, {"Royal","Синий"}
};
static const int swatch[][2] = {
    {G_WHITE,0xcbdaff}, {G_GOLD,G_SKY}, {G_SKY,0x162e94},
    {0x3e435c,0x292d4b}, {0xa5b3c9,0x657596}, {0xb6684a,0x6f363a},
    {0xffbb73,0xe86a39}, {0xff92ba,0xdd416b}, {0xc899ff,0x7755d2},
    {0x6bf7b5,0x219d86}, {0x66e8ff,0x2688ed}, {0x3759ef,0x192499}
};
static const name_t patterns[] = {
    {"Solid","Один тон"}, {"Tabby","Полосы"}, {"Tuxedo","Фрак"},
    {"Patches","Пятна"}, {"Mask","Маска"}, {"Socks","Носки"},
    {"Calico","Ситец"}, {"Tiger","Тигр"}, {"Heart","Сердце"}
};
static const name_t eye_names[] = {
    {"Ink","Тушь"}, {"Lagoon","Лагуна"}, {"Jade","Нефрит"},
    {"Honey","Мёд"}, {"Berry","Ягода"}, {"Sky","Небо"},
    {"Dusk","Закат"}, {"Gem","Камни"}, {"Moon","Луна"}
};
static const int iris[][2] = {
    {G_INK,G_INK},{0x078ce8,0x078ce8},{0x00976c,0x00976c},
    {0xf68200,0xf68200},{0xca1471,0xca1471},{0x2047f2,0x2047f2},
    {0x8b3ae2,0x8b3ae2},{0x1b80f8,0xf59013},{0x15a785,0xa245e5}
};
static const name_t noses[] = {
    {"Pink","Розовый"}, {"Coral","Коралл"}, {"Plum","Слива"}, {"Black","Чёрный"},
    {"Lemon","Лимон"}, {"Aqua","Волна"}, {"Cream","Крем"}, {"Cherry","Вишня"}
};
static const int blush[] = {0xff8fa8,0xff534f,0xab327e,G_INK,G_GOLD,G_AQUA,0xffe6c0,0xef185e};
static const name_t cheeks[] = {
    {"None","Нет"}, {"Blush","Румянец"}, {"Freckles","Веснушки"},
    {"Whiskers","Усы"}, {"Stars","Искры"}, {"Stripes","Штрихи"}
};
static const name_t collars[] = {
    {"None","Нет"}, {"Bell","Звонок"}, {"Bow tie","Бабочка"},
    {"Scarf","Шарф"}, {"Bandana","Косынка"}, {"Pearls","Бусы"}
};
static const name_t hats[] = {
    {"None","Нет"}, {"Crown","Корона"}, {"Flower","Цветок"},
    {"Bow","Бант"}, {"Sprout","Росток"}, {"Beret","Берет"},
    {"Cap","Кепка"}, {"Heart","Сердце"}, {"Halo","Нимб"}
};
static const name_t sets[] = {
    {"Snow","Снег"}, {"Sunny","Солнце"}, {"Midnight","Полночь"},
    {"Sakura","Сакура"}, {"Forest","Лес"}, {"Pilot","Пилот"},
    {"Mochi","Моти"}, {"Comet","Комета"}, {"Scout","Скаут"}
};
static const cat_look_t presets[] = {
    {0,0,5,0,0,0,0,0}, {6,1,5,2,8,1,0,11}, {3,2,0,7,16,2,1,1},
    {0,3,7,4,8,5,2,7}, {9,5,0,6,26,4,4,9}, {2,4,11,3,1,3,6,1},
    {0,6,6,0,8,2,3,7}, {11,8,0,3,36,1,8,1}, {4,7,3,8,0,4,5,10}
};
_Static_assert(COUNT(presets)==COUNT(sets) && COUNT(coats)==COUNT(swatch) &&
               COUNT(eye_names)==COUNT(iris) && COUNT(noses)==COUNT(blush), "Studio choices");

bool cat_look_valid(const cat_look_t *p)
{
    return p && p->fur<COUNT(swatch) && p->pattern<COUNT(patterns) &&
           p->ink<COUNT(swatch) && p->eyes<COUNT(iris) && p->ears<8*COUNT(cheeks) &&
           p->bib<COUNT(collars) && p->item<COUNT(hats) && p->trim<COUNT(swatch);
}
const char *cat_look_label(void)
{
    cat_look_t p=cat_look_current();
    if (p.fur<3) return tr(coats[p.fur].en);
    return title(coats+p.fur);
}
int cat_look_fur(const cat_look_t *p) { return swatch[p->fur][0]; }

/* Keep the existing hand-drawn animation. Ear positions follow the pose and
   anchor every detail, even as a head lowers into a bowl or turns away. */
enum { OUTLINE=1, FUR=2, SHADE=3, NOSE=7, EAR=9, PATCH=10, LEFT_EYE, RIGHT_EYE,
       TRIM, RIM, WHITE, GOLD, ROSE };
static void dot(cat_sprite_t *s,int x,int y,int index)
{
    if ((unsigned)x<CAT_ART_W && (unsigned)y<CAT_ART_H) s->cells[y][x]=index;
}

/* A tiny bitmap is read from top to bottom, with a transparent perimeter. */
static void stamp(cat_sprite_t *s,int cx,int top,const char *art)
{
    int n=(int)strcspn(art,"/"), x=0, y=top;
    for (;*art;++art) {
        if (*art=='/') { x=0; ++y; continue; }
        int color=*art=='@'?TRIM:*art=='-'?RIM:*art=='+'?WHITE:*art=='*'?GOLD:*art=='p'?ROSE:*art=='#'?OUTLINE:0;
        if (color) dot(s,cx+x-n/2,y,color);
        ++x;
    }
}
static void accessories(cat_sprite_t *s,const cat_look_t *p,int mid,int ear,int half,bool rear)
{
    int x=mid-half;
    switch (p->item) {
        case 1: stamp(s,mid,ear-2,"@..@..@/@@*@*@@/-@@+@@-/.-----."); break;
        case 2: stamp(s,x,ear-1,"..@../.@@@./@@*@@/.@-@./..-.."); break;
        case 3: stamp(s,x+1,ear-1,"@@...@@/@+@@@+@/-@@*@@-/@@...@@"); break;
        case 4: stamp(s,mid,ear-2,"@@...@@/.@@.@@./..-@-../...-..."); break;
        case 5: stamp(s,mid,ear-2,"....@../.@@@@@./@+@@@@@/.-----." ); break;
        case 6: stamp(s,mid,ear-1,"..@@@@@../.@+@@@@@./-@@@@@@@@"); break;
        case 7: stamp(s,x+1,ear-1,".@.@./@+@@@/@@@@@/.@@@./..-."); break;
        case 8: stamp(s,mid,ear-2,".+++++./@.....@/.@@@@@."); break;
    }
    if (p->item) {
        // A dark rim keeps royal blue visible against Daylight's blue sky.
        for (int y=0;y<=ear+3 && y<CAT_ART_H;++y) for(int x=0;x<CAT_ART_W;++x) {
            if(s->cells[y][x]<TRIM) continue;
            if(x && !s->cells[y][x-1]) s->cells[y][x-1]=OUTLINE;
            if(x+1<CAT_ART_W && !s->cells[y][x+1]) s->cells[y][x+1]=OUTLINE;
            if(y && !s->cells[y-1][x]) s->cells[y-1][x]=OUTLINE;
            if(y+1<CAT_ART_H && !s->cells[y+1][x]) s->cells[y+1][x]=OUTLINE;
        }
    }
    int y=ear+(rear?5:7);
    if (!p->bib || y>=15) return;
    // Follow only the visible neck. A hidden chest should not paint through a paw.
    for (int i=mid-half;i<=mid+half;++i) {
        uint8_t c=s->cells[y][i];
        if (c==FUR || c==SHADE || c==PATCH || c==GOLD)
            dot(s,i,y,p->bib==5 && (i-mid)%2 ? WHITE : TRIM);
    }
    if (rear || y>12) return;
    switch (p->bib) {
        case 1: stamp(s,mid,y,".*./*+*/.-."); break;
        case 2: stamp(s,mid,y-1,"@@...@@/-@+*@+-/@@...@@"); break;
        case 3: stamp(s,mid-1,y,"@@@@@/@-@@@/@-.../--..."); break;
        case 4: stamp(s,mid,y,"@@@@@@@/.@@@@@./..-@-../...-..."); break;
        case 5: stamp(s,mid,y,".@./.+."); break;
    }
}
static int marking(int kind,int x,int y,int h)
{
    int d=abs(x);
    bool body=y>=7;
    switch (kind) {
        case 1: return ((!body && y<=3 && (d==0 || (d==2 && y<3))) ||
                       (body && (d>h?d%3==1:d>=h-1 && !(y%3)))) ? PATCH : FUR;
        case 2: return ((y>=4 && d<=y-4 && d<=2) || y>=11 || (d>h+3 && y>=9)) ? PATCH : FUR;
        case 3: return ((x<0 && y<4 && x+y<=1) || (x>=2 && x<=4 && y>=7 && y<11) ||
                       (body && x>h+3) || (x<-2 && y>10)) ? PATCH : FUR;
        case 4: return ((y<5 && d>0 && y>=2) || (y>=7 && d>h)) ? PATCH : FUR;
        case 5: return (y>=10 || (d>h+2 && y>=7)) ? PATCH : FUR;
        case 6: return ((x<=-1 && y<=3) || (x>1 && y>=7 && y<11)) ? PATCH :
                       ((x>1 && y<=3) || (x<=-2 && y>=8 && y<=11) || (d>h && body)) ? SHADE : FUR;
        case 7: return (y<=2 && !(x%2)) || (body && (d%3==1 || (d>=h-1 && y%3==1))) ? PATCH : FUR;
        case 8: return (y==7 && (d==1 || d==2)) || (y==8 && d<=2) || (y==9 && d<=1) ||
                       (y==10 && !d) || (y<3 && d>h-2) ? PATCH : FUR;
        default: return FUR;
    }
}

void cat_look_sprite(cat_sprite_t *s,cat_pose_t pose,const cat_look_t *p)
{
    int left=3, right=11, ear=2, seen=0;
    for(int y=0;y<CAT_ART_H;y++) for(int x=0;x<CAT_ART_W;x++){
        int i=y*CAT_ART_W+x;
        int c=(cat_poses[pose][i/2]>>((i%2)*4))&15;
        if (c==EAR && seen<2) {
            if (!seen) { left=x; ear=y; } else right=x;
            ++seen;
        }
        s->cells[y][x]=c;
    }
    // The flattened pose has two adjacent pink pixels in each folded ear.
    if(pose==CAT_FLAT) { left=3; right=11; ear=2; }
    int mid=(left+right)/2, half=(right-left)/2;
    int *color=s->palette;
    color[0]=0; color[OUTLINE]=G_INK; color[FUR]=cat_look_fur(p);
    color[SHADE]=p->pattern==6?0x414358:swatch[p->fur][1];
    color[4]=G_GOLD; color[5]=G_SKY; color[6]=0x162e94;
    color[EAR]=color[NOSE]=blush[p->ears&7]; color[8]=0xff397a;
    color[PATCH]=swatch[p->ink][p->ink==p->fur];
    color[LEFT_EYE]=iris[p->eyes][0]; color[RIGHT_EYE]=iris[p->eyes][1];
    // Tone-on-tone selections retain a visible pattern and collar.
    color[TRIM]=swatch[p->trim][p->trim==p->fur]; color[RIM]=swatch[p->trim][1];
    color[WHITE]=G_WHITE; color[GOLD]=G_GOLD; color[ROSE]=G_PINK;
    if (p->pattern) {
        for(int y=0;y<CAT_ART_H;y++) for(int x=0;x<CAT_ART_W;x++)
            if(s->cells[y][x]==FUR) s->cells[y][x]=marking(p->pattern,x-mid,y-ear,half);
    }
    bool rear=pose>=CAT_BACK_JUMP;
    if (!rear) {
        int y=ear+5;
        bool side=pose==CAT_STAND || pose==CAT_WALK_A || pose==CAT_WALK_B ||
            pose==CAT_PAT_A || pose==CAT_PAT_B || pose==CAT_CLAWS_A || pose==CAT_CLAWS_B;
        bool open=side || pose<=CAT_SIT_D || pose==CAT_SIT_WIDE || pose==CAT_SIT_MEOW ||
            pose==CAT_BOW || pose==CAT_BOW_B || pose==CAT_LEAP || pose==CAT_FLAT;
        for (int sign=-1; sign<=1; sign+=2) {
            int eye=mid+sign*(half-1);
            if (side && sign<0) ++eye;
            if (open && p->eyes) {
                int i=sign<0?LEFT_EYE:RIGHT_EYE;
                dot(s,eye,y-2,OUTLINE);
                dot(s,eye,y-1,i);
                if(half>=4) dot(s,eye-sign,y-1,i);
            }
            int x=mid+sign*half;
            switch(p->ears>>3) {
                case 1: dot(s,x,y,ROSE);dot(s,x-sign,y,ROSE);break;
                case 2: dot(s,x,y,OUTLINE);dot(s,x-2*sign,y,OUTLINE);break;
                case 3: for(int j=0;j<3;j++) {dot(s,x+j*sign,y,OUTLINE);dot(s,x+j*sign,y+1+j/2,OUTLINE);}break;
                case 4: dot(s,x,y,GOLD);dot(s,x-sign,y,WHITE);break;
                case 5: dot(s,x,y,ROSE);dot(s,x-sign,y+1,ROSE);break;
            }
        }
    }
    accessories(s,p,mid,ear,half,rear);
}

bool cat_look_selftest(void)
{
    cat_look_t bad=presets[0];
    bad.ears=UINT8_MAX;
    if (cat_look_valid(&bad)) return false;
    for (int i=0;i<COUNT(presets);++i) {
        if (!cat_look_valid(&presets[i])) return false;
        for (int pose=0;pose<CAT_POSES;++pose) {
            cat_sprite_t frame;
            cat_look_sprite(&frame,(cat_pose_t)pose,&presets[i]);
            bool visible=false;
            for (int y=0;y<CAT_ART_H;++y) for(int x=0;x<CAT_ART_W;++x) {
                int index=frame.cells[y][x];
                if(index>=COUNT(frame.palette)) return false;
                visible|=index==FUR;
            }
            if(!visible) return false;
        }
    }
    return true;
}

/* A session has two commit points. Done accepts a picker into the local
   draft. Only Save writes the whole animal to the settings store. */
enum { COLOR, PATTERN, INK, EYES, TINT, CHEEKS, HAT, COLLAR, ACCENT, SET, SHUFFLE, RESET };
static const name_t sections[] = {
    {"Fur","Шерсть"}, {"Face","Лицо"}, {"Gear","Наряд"}, {"Sets","Стили"}
};
static const struct { name_t label; const name_t *choices; int n; } fields[] = {
    {{"Coat","Шерсть"},coats,COUNT(coats)},
    {{"Pattern","Узор"},patterns,COUNT(patterns)},
    {{"Mark tint","Оттенок"},coats,COUNT(coats)},
    {{"Eyes","Глаза"},eye_names,COUNT(eye_names)},
    {{"Nose+ears","Нос и уши"},noses,COUNT(noses)},
    {{"Cheeks","Щёки"},cheeks,COUNT(cheeks)},
    {{"Hat","Шапка"},hats,COUNT(hats)},
    {{"Collar","Ошейник"},collars,COUNT(collars)},
    {{"Color","Цвет"},coats,COUNT(coats)},
    {{"Outfits","Образы"},sets,COUNT(sets)},
    {{"Surprise me","Сюрприз"},NULL,0},
    {{"Reset","Сброс"},NULL,0}
};
static struct {
    lv_obj_t *image;
    lv_timer_t *timer;
    lv_image_dsc_t buffer;
    uint16_t *pixels;
    void (*done)(void);
    cat_look_t draft, before;
    int tab, field, pose, tick;
    bool pressed;
    lv_point_t start;
} studio;

static int selected(int field)
{
    const cat_look_t *p=&studio.draft;
    switch(field) {
        case COLOR: return p->fur;
        case PATTERN: return p->pattern;
        case INK: return p->ink;
        case EYES: return p->eyes;
        case TINT: return p->ears&7;
        case CHEEKS: return p->ears>>3;
        case HAT: return p->item;
        case COLLAR: return p->bib;
        case ACCENT: return p->trim;
        case SET:
            for(int i=0;i<COUNT(presets);++i)
                if (!memcmp(p,presets+i,sizeof(*p))) return i;
    }
    return -1;
}

static void apply(cat_look_t *p,int field,int value)
{
    switch (field) {
        case COLOR: p->fur=value; break;
        case PATTERN: p->pattern=value; break;
        case INK: p->ink=value; if (!p->pattern) p->pattern=1; break;
        case EYES: p->eyes=value; break;
        case TINT: p->ears=(p->ears&~7)|value; break;
        case CHEEKS: p->ears=(p->ears&7)|(value<<3); break;
        case HAT: p->item=value; break;
        case COLLAR: p->bib=value; break;
        case ACCENT: p->trim=value; break;
        case SET: *p=presets[value]; break;
    }
    if ((field==COLOR || field==PATTERN) && p->ink==p->fur) p->ink=p->fur ? 0 : 5;
}

/* Random outfits always use contrasting accents. No global game RNG state. */
static void surprise(void)
{
    uint32_t seed=lv_tick_get()|1;
    cat_look_t p={0};
    for(int i=0;i<SET;++i) {
        seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
        apply(&p,i,seed%(unsigned)fields[i].n);
    }
    if (p.fur==p.ink) p.ink=p.fur ? 0 : 5;
    if (p.trim==p.fur) p.trim=p.fur==7 ? 11 : 7;
    studio.draft=p;
}

static void star(int x,int y,int r,int color)
{
    g_rect(x-r,y,2*r+2,2,color);
    g_rect(x,y-r,2,2*r+2,color);
}
enum { CLEAR_TOP=198 };
static bool gear_page(void) { return studio.field<0 && studio.tab==HAT/3; }
static void preview(void)
{
    int y=studio.field<0 ? 83 : 43;
    int t=studio.tick;
    g_box(4,y,132,235-y,0x2039ce);
    int bands[]={0x3d5bf9,0x556dfc,0x7876ff,0xb595ff,0xffc7ec};
    for(int i=0;i<5;++i) g_rect(4,127+i*12,132,12,bands[i]);
    g_rect(4,187,132,8,0x5548b8);
    g_rect(4,195,132,7,0x373190);
    g_box(16,184,106,10,0x2c2282);
    star(14,111,2,G_GOLD); star(119,99,2,G_WHITE);
    star(90,95,1,G_AQUA); star(111,131,3,G_WHITE);
    static const cat_pose_t sit[]={CAT_SIT_A,CAT_SIT_B,CAT_SIT_C,CAT_SIT_D,CAT_SIT_C,CAT_SIT_B};
    cat_pose_t pose= t%17==13 ? CAT_SIT_BLINK : sit[t%COUNT(sit)];
    if (studio.pose==1) pose=t%2?CAT_WALK_A:CAT_WALK_B;
    if (studio.pose==2) pose=t%6<3?CAT_SLEEP_A:CAT_SLEEP_B;
    if (studio.pose==3) pose=t%2?CAT_BACK_HANG_A:CAT_BACK_HANG_B;
    g_cat_look(70,142,6,pose,false,&studio.draft);
    if (studio.field>=0) {
        int i=selected(studio.field);
        const char *text=i>=0?title(&fields[studio.field].choices[i]):SAY("Custom","Свой");
        arcade_fit(70,59,126,2,G_WHITE,text);
    }
    if (gear_page()) {
        bool wearing=studio.draft.item || studio.draft.bib;
        arcade_fit(108,86,48,1,G_WHITE,SAY("Pose >","Поза >"));
        g_rect(4,CLEAR_TOP-2,132,237-CLEAR_TOP,G_NAVY);
        g_box(4,CLEAR_TOP,132,235-CLEAR_TOP,wearing?G_GOLD:G_TILE);
        arcade_fit(70,209,124,2,wearing?G_INK:G_SKY,
                   wearing?SAY("Clear gear","Снять всё"):SAY("No gear","Без наряда"));
    } else arcade_fit(70,211,124,2,G_WHITE,SAY("Pose  >","Поза  >"));
}

static void swatch_icon(int x,int y,int field,int value,int r)
{
    if (field==EYES) {
        for (int i=0;i<2;++i) {
            int cx=x+(i?1:-1)*(r/2+2);
            g_box(cx-r/2-1,y-r/2-3,r+2,r+6,G_INK);
            g_rect(cx-r/2+1,y-r/2,r-2,r+1,iris[value][i]);
            g_rect(cx-r/2+1,y-r/2,3,3,G_WHITE);
        }
    } else {
        int c=field==TINT?blush[value]:swatch[value][0];
        g_box(x-r,y-r,2*r,2*r,c);
        if (field!=TINT) g_rect(x-r+4,y+r-5,2*r-8,5,swatch[value][1]);
        g_rect(x-r+4,y-r+4,4,3,G_WHITE);
    }
}
static bool is_swatch(int field)
{
    return field==COLOR || field==INK || field==ACCENT || field==EYES || field==TINT;
}
static void none_icon(int x,int y,int bg)
{
    g_disc(x,y,11,G_SKY);
    g_disc(x,y,8,bg);
    g_line(x-7,y+7,x+7,y-7,3,G_SKY);
}
static void field_icon(int x,int y,int field,int value)
{
    if (is_swatch(field)) { swatch_icon(x,y,field,value,12); return; }
    if (field==HAT || field==COLLAR) {
        if (!value) { none_icon(x,y,G_TILE); return; }
        // Isolate the selected accessory, enlarged to a four-pixel cell.
        cat_look_t p=studio.draft;
        if (field==HAT) p.bib=0; else p.item=0;
        cat_sprite_t s;
        cat_look_sprite(&s,CAT_SIT_A,&p);
        memset(s.cells,0,sizeof(s.cells));
        bool side=p.item==2 || p.item==3 || p.item==7;
        if (field==COLLAR) memset(s.cells[12]+6,FUR,9);
        accessories(&s,&p,side?13:10,field==COLLAR?5:6,4,false);
        int top=field==HAT?4:10;
        for (int j=top;j<top+6;++j) for(int i=5;i<15;++i) {
            int color=s.cells[j][i];
            if(color) g_rect(x+(i-10)*4-2,y+(j-top)*4-14,4,4,s.palette[color]);
        }
        return;
    }
    cat_look_t p=studio.draft;
    if(field!=SET) p.item=p.bib=0;
    g_cat_look(x,y,2,CAT_SIT_A,false,&p);
}
static void categories(void)
{
    for(int i=0;i<COUNT(sections);++i) {
        bool chosen=studio.tab==i;
        int x=i*79+4;
        g_box(x,42,75,36,chosen?G_BLUE:G_TILE);
        arcade_fit(x+37,52,71,2,chosen?G_WHITE:G_SKY,title(sections+i));
        if (chosen) g_rect(x+14,75,47,3,G_AQUA);
    }
    for(int i=0;i<3;i++) {
        int field=studio.tab*3+i,y=83+52*i;
        int value=selected(field);
        g_box(141,y,175,48,G_TILE);
        const char *label=title(&fields[field].label);
        if (field<SHUFFLE) {
            const char *text=value<0?SAY("Custom","Свой"):title(&fields[field].choices[value]);
            field_icon(165,y+24,field,value);
            arcade_fit(239,y+6,110,2,G_SKY,label);
            arcade_fit(239,y+26,102,2,G_WHITE,text);
            g_text(302,y+16,2,G_AQUA,">");
        } else {
            arcade_fit(228,y+16,155,2,field==RESET?G_WHITE:G_GOLD,label);
        }
    }
}

/* Color, face and outfit pickers share the same 3-column grid. Keep the
   tap and rendering geometry together so even 12 swatches have 58x48 cells. */
static int row_height(int field) { return 192/((fields[field].n+2)/3); }
static void picker(void)
{
    int field=studio.field, picked=selected(field), h=row_height(field);
    for(int i=0;i<fields[field].n;++i) {
        int x=141+i%3*59,y=43+i/3*h;
        bool chosen=i==picked;
        if(chosen) g_box(x,y,55,h-3,G_GOLD);
        int edge=chosen?3:0;
        g_box(x+edge,y+edge,55-2*edge,h-3-2*edge,chosen?G_BLUE:G_TILE);
        if(!i && (field==HAT || field==COLLAR)) {
            none_icon(x+27,y+h/2-12,chosen?G_BLUE:G_TILE);
            arcade_fit(x+27,y+h/2+4,49,2,G_WHITE,title(fields[field].choices));
        } else if(is_swatch(field)) swatch_icon(x+27,y+h/2-2,field,i,15);
        else {
            cat_look_t p=studio.before;
            apply(&p,field,i);
            g_cat_look(x+27,y+h/2-4,2,CAT_SIT_A,false,&p);
        }
    }
}
static void draw(void)
{
    bool picking=studio.field>=0;
    arcade_target(studio.pixels,320,240);
    g_rect(0,0,320,240,G_NAVY);
    g_box(4,2,79,36,G_TILE);
    g_box(237,2,79,36,picking?G_BLUE:G_MINT);
    arcade_fit(43,12,75,2,G_WHITE,picking?SAY("< Back","Назад"):SAY("Cancel","Отмена"));
    arcade_fit(160,12,149,2,G_WHITE,picking?title(&fields[studio.field].label):SAY("Cat studio","Мой кот"));
    arcade_fit(276,12,75,2,picking?G_WHITE:G_INK,picking?SAY("Done","Готово"):SAY("Save","Сохр."));
    preview();
    if(picking) picker(); else categories();
    lv_obj_invalidate(studio.image);
}

static void animate(lv_timer_t *timer)
{
    (void)timer;
    if (lock_locked() || lv_display_get_inactive_time(NULL)>15000 || !lv_obj_is_visible(studio.image)) return;
    studio.tick=(studio.tick+1)%102;
    arcade_target(studio.pixels,320,240);
    preview();
    lv_area_t area={4,83,135,201};
    lv_obj_invalidate_area(studio.image,&area);
}

bool cat_look_back(void)
{
    if(!studio.image) return false;
    if(studio.field>=0) {
        studio.draft=studio.before;
        studio.field=-1;
        draw();
    } else studio.done();
    return true;
}
static void activate(int x,int y)
{
    if(x<0 || x>=320 || y<0 || y>=240) return;
    if(y<40) {
        if (x<85) { cat_look_back(); return; }
        if (x<235) return;
        if(studio.field<0) {
            if (cat_look_commit(&studio.draft)) studio.done();
            else toast_show(TOAST_WARN,SAY("Could not save","Ошибка записи"));
            return;
        }
        studio.field=-1;
    } else if (studio.field<0 && y<81) {
        studio.tab=x/80;
    } else if (gear_page() && x<139 && y>=CLEAR_TOP) {
        studio.draft.item=studio.draft.bib=0;
    } else if (x<139) {
        studio.pose=(studio.pose+1)%4;
    } else if (studio.field>=0) {
        if (y<43 || x<141) return;
        int col=(x-141)/59;
        int item=3*((y-43)/row_height(studio.field))+col;
        if(col>=3 || item>=fields[studio.field].n) return;
        studio.draft=studio.before;
        apply(&studio.draft,studio.field,item);
    } else {
        int i=(y-81)/52;
        if (i>=3) return;
        int field=studio.tab*3+i;
        if (field==SHUFFLE) surprise();
        else if (field==RESET) studio.draft=presets[0];
        else {
            studio.before=studio.draft;
            studio.field=field;
            studio.pose=0;
        }
    }
    draw();
}
static void input(lv_event_t *e)
{
    lv_event_code_t code=lv_event_get_code(e);
    if(code==LV_EVENT_DELETE) {
        if(studio.timer) lv_timer_delete(studio.timer);
        lv_image_cache_drop(&studio.buffer);
        free(studio.pixels);
        memset(&studio,0,sizeof(studio));
        return;
    }
    if(code==LV_EVENT_PRESS_LOST) { studio.pressed=false; return; }
    if(code!=LV_EVENT_PRESSED && code!=LV_EVENT_PRESSING && code!=LV_EVENT_RELEASED) return;
    lv_indev_t *dev=lv_indev_active();
    if(!dev) return;
    lv_point_t p;
    lv_indev_get_point(dev,&p);
    if(code==LV_EVENT_PRESSED) {
        studio.pressed=true;
        studio.start=p;
    } else if(abs(p.x-studio.start.x)>12 || abs(p.y-studio.start.y)>12) studio.pressed=false;
    else if(code==LV_EVENT_RELEASED && studio.pressed) {
        studio.pressed=false;
        activate(studio.start.x,studio.start.y);
    }
}

void cat_look_editor(lv_obj_t *parent,void (*done)(void))
{
    if(studio.image) return;
#ifdef ESP_PLATFORM
    studio.pixels=heap_caps_calloc(320*240,2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
    studio.pixels=calloc(320*240,2);
#endif
    if(!studio.pixels) { toast_show(TOAST_WARN,SAY("Low memory","Мало памяти")); return; }
    studio.draft=cat_look_current();
    studio.done=done;
    studio.field=-1;
    studio.buffer=(lv_image_dsc_t){
        .header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=320,.h=240,.stride=640},
        .data_size=320*240*2,.data=(const uint8_t*)studio.pixels};
    studio.image=lv_image_create(parent);
    lv_image_set_src(studio.image,&studio.buffer);
    lv_obj_add_flag(studio.image,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(studio.image,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(studio.image,input,LV_EVENT_ALL,NULL);
    studio.timer=lv_timer_create(animate,220,NULL);
    draw();
}
#endif
