#include "home_launcher.h"
#include "lang.h"
#include "crashlog.h"
#include "settings.h"
#include "worker.h"
#include "kit.h"
#include "cat.h"
#include "arcade.h"
#include "app_icons.h"
#include "file_tools_ui.h"
#include "files_app.h"
#include "guest_app.h"
#include "guest_identity.h"
#include "library.h"
#include "organizer_data.h"
#include "pixel_font.h"
#include "touch_input.h"
#include "wifi_service.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "sd_card.h"
#endif

enum { MAX_PAGES=12, TILES=4, W_CLOCK=128, W_ALARM, W_FOCUS, W_MEMOS, W_POWER, W_WIFI,
       W_CARD, W_TASKS, W_PACKING, W_SOUND, W_END, GUEST_BASE=160, GUEST_LIMIT=8 };
typedef struct { const char *name; uint8_t app; } widget_t;
static const widget_t widgets[] = {
    {N_("Local clock"),11}, {N_("Next alarm"),12}, {N_("Focus session"),13}, {N_("Voice memos"),51},
    {N_("Battery"),5}, {N_("Wi-Fi link"),71}, {N_("SD card"),22}, {N_("Open tasks"),31},
    {N_("Packing"),32}, {N_("Speaker volume"),2}
};
typedef struct { char id[64], title[49]; uint8_t digest[32]; } guest_ref_t;
typedef struct {
    uint8_t version, pages, classic, tiles[MAX_PAGES][TILES];
    guest_ref_t refs[GUEST_LIMIT];
} layout_t;
static const layout_t initial = {.version=2,.pages=3,.classic=1,.tiles={
    {W_CLOCK,W_FOCUS,W_ALARM,W_MEMOS},
    {W_TASKS,W_PACKING,W_ALARM,W_MEMOS},
    {W_POWER,W_WIFI,W_CARD,W_SOUND}
}};
typedef enum { VIEW, EDIT, ITEM, PICK_WIDGET, PICK_CATEGORY, PICK_APP, DESTINATION, PIN_DESTINATION, PIN_REPLACE, PAGES, STYLE } screen_t;
typedef struct { unsigned count, marked; bool read; char next[ORG_LABEL]; } tally_t;
/* A slide is one Home page drawn inside the track. During a swipe the page
   being left and the page being revealed are both alive and move together. */
enum { PAGE_TOP=42, PAGE_H=172, NAV_Y=214, SLIDE_W=320, TILE_BASE=512, SHELF_BASE=1024,
       DRAG_START=10, COMMIT_PX=64, FLICK_MIN=12, FLICK_SPEED=30, HOLD_MS=600 };
/* The scenic Home has no layout of its own: its first page is the landscape
   the shell draws, and after it come shelves of eight apps, every app in this
   order and then the SD apps pinned in the layout of tiles. Its pages fill
   the screen and do not go round from the last to the first. */
static const uint8_t shelf_order[] = {13,51,31,12,21,41,71,2, 11,14,15,30,24,33,32,52, 42,53,58,59,22,23,27,3, 72,73,76,80,5,6,74,54};
enum { SHELF=8, SHELF_MOST=sizeof(shelf_order)+GUEST_LIMIT, SHELF_TOP=34, SHELF_ROW=78, SHELF_COL=74, SHELF_LEFT=14, SHELF_TILE=44, FINDER_Y=196, DOTS_Y=233 };
typedef struct { lv_obj_t *obj, *values[TILES], *details[TILES]; uint8_t page; bool classic; } slide_t;
typedef struct { tally_t task, packing; } tallies_t;
static struct {
    layout_t saved, draft;
    guest_ref_t pending;
    bool browsing_sd;
    bool initialized, checking, tracking, org_requested, org_finished;
    uint8_t style;      /* HOME_SCENIC or HOME_CARDS, as stored */
    bool cards_only;    /* the checks are written for the cards */
    uint8_t shelf[SHELF_MOST], shelf_count;
    uint8_t page, origin, target, group, near; /* near: the last page of tiles shown */
    int selected;
    screen_t mode;
    lv_obj_t *screen, *track, *pressed, *dots[MAX_PAGES+2+FIDGET_PAGES];
    lv_obj_t *top_time, *top_date; /* the shelves' line: it stays while they slide beneath it */
    slide_t cur, peek;
    int offset, grab, side;
    bool armed, dragging, animating;
    bool pet, stroked, sky;
    struct { int x; uint32_t tick; } trail[4];
    void (*classic)(lv_obj_t *);
    bool (*held)(lv_point_t); /* the first page's own use of a held finger */
    lv_indev_t *pointer;
    uint32_t child_count;
    lv_point_t start;
    uint32_t held_from;
    char message[128];
    const view_t *view;
    void (*launch)(uint8_t);
    void (*repaint)(void);
    tallies_t tallies;
} home;

static bool is_widget(unsigned id) { return id>=W_CLOCK && id<W_END; }
static bool is_guest(unsigned id) { return id>=GUEST_BASE && id<GUEST_BASE+GUEST_LIMIT; }
static bool valid(const layout_t *layout)
{
    if(layout->version!=2 || !layout->pages || layout->pages>MAX_PAGES || layout->classic>1) return false;
    for(unsigned p=0;p<layout->pages;p++) {
        for(unsigned i=0;i<TILES;i++) {
            uint8_t id=layout->tiles[p][i];
            if(is_guest(id)) {
                const guest_ref_t *ref=&layout->refs[id-GUEST_BASE];
                if(!guest_id_valid(ref->id) || !guest_title_valid(ref->title))return false;
            } else if(id && !is_widget(id) && !library_available(id))return false;
        }
    }
    return true;
}
typedef struct { uint8_t version,pages,classic,tiles[8][6]; } legacy_layout_t;
static bool migrate(const legacy_layout_t *old,layout_t *out)
{
    if(old->version!=1 || old->pages<1 || old->pages>8 || old->classic>1)return false;
    memset(out,0,sizeof(*out));out->version=2;out->pages=old->pages;out->classic=old->classic;
    unsigned overflow=0;
    for(unsigned p=0;p<old->pages;p++) {
        memcpy(out->tiles[p],old->tiles[p],TILES);
        for(unsigned i=TILES;i<6;i++) {
            uint8_t id=old->tiles[p][i];if(!id)continue;
            out->tiles[old->pages+overflow/TILES][overflow%TILES]=id;++overflow;
        }
    }
    out->pages+=(overflow+TILES-1)/TILES;
    return valid(out);
}
static bool layout_io(const char *key,layout_t *layout,bool write)
{
    if(write)return settings_write("dl_home",key,layout,sizeof(*layout));
    return settings_read("dl_home",key,layout,sizeof(*layout)) && valid(layout);
}
static void initialize(void)
{
    if(home.initialized)return;
    home.saved=initial;
    /* A start after three failed ones shows the first layout; the saved one stays in the store. */
    if(crashlog_safe_start()){home.draft=initial;home.style=HOME_CARDS;home.initialized=true;return;}
    home.style=settings_int("dl_home","style_v1",HOME_SCENIC)==HOME_CARDS?HOME_CARDS:HOME_SCENIC;
    if(layout_io("pages_v2",&home.draft,false))home.saved=home.draft;
    else {
        // v1 consists of the header and tile array only.
        legacy_layout_t old;
        if(settings_read("dl_home","pages_v1",&old,sizeof(old)) && migrate(&old,&home.draft))home.saved=home.draft;
    }
    home.initialized=true;
}
static bool used(unsigned id,int omit_page,int omit_slot)
{
    for(int p=0;p<home.draft.pages;p++)for(int i=0;i<TILES;i++)
        if((p!=omit_page || i!=omit_slot) && home.draft.tiles[p][i]==id)return true;
    return false;
}
static bool save(void)
{
    for(unsigned i=0;i<GUEST_LIMIT;i++)if(!used(GUEST_BASE+i,-1,-1))memset(&home.draft.refs[i],0,sizeof(guest_ref_t));
    if(!valid(&home.draft))return false;
#ifdef ESP_PLATFORM
    if(!home.checking && !layout_io("pages_v2",&home.draft,true))return false;
#endif
    home.saved=home.draft;
    return true;
}
static const layout_t *current(void) { return home.mode==VIEW?&home.saved:&home.draft; }
static const char *title(unsigned id) { return is_guest(id)?current()->refs[id-GUEST_BASE].title:is_widget(id)?tr(widgets[id-W_CLOCK].name):library_name(id); }
static unsigned app_for(unsigned id) { return is_guest(id)?23:is_widget(id)?widgets[id-W_CLOCK].app:id; }
static void tile_icon(lv_obj_t *o,unsigned id,int x,int y,int scale)
{
    if(is_guest(id))app_icon_guest(o,current()->refs[id-GUEST_BASE].id,x,y,scale);
    else app_icon_create(o,app_for(id),x,y,scale);
}
// Games and Anti-stress are virtual slides. Saved Cards never change indices.
// The qualification-only layout is fixed across both boards.
static unsigned extra_slides(void)
{
    return home.cards_only ? 0 : 1+FIDGET_PAGES;
}
static bool play_page(unsigned page) { return page && page<=extra_slides(); }
static unsigned card_page(unsigned page) { return page>extra_slides() ? page-extra_slides() : 0; }
static bool scenic(void) { return home.style==HOME_SCENIC && !home.cards_only; }
bool home_launcher_classic(void) { initialize(); return home.mode==VIEW && home.page==0 && home.saved.classic && !scenic(); }
bool home_launcher_scenic(void) { initialize(); return scenic() && home.mode==VIEW && !home.browsing_sd; }
int home_launcher_style(void) { initialize(); return home.style; }
unsigned home_launcher_page(void) { return home.page; }
bool home_launcher_set_style(int style)
{
    initialize();
    if(style!=HOME_SCENIC && style!=HOME_CARDS)return false;
    if(style==home.style)return true;
    if(!settings_set_int("dl_home","style_v1",style))return false;
    home.style=(uint8_t)style;home.page=0;
    return true;
}
void home_launcher_on_hold(bool (*held)(lv_point_t point)) { home.held=held; }
void home_launcher_cards_only(bool on) { initialize(); if(on!=home.cards_only){home.cards_only=on;if(home.mode==VIEW)home.page=0;} }
static const char *const days[]={N_("SUN"),N_("MON"),N_("TUE"),N_("WED"),N_("THU"),N_("FRI"),N_("SAT")};

/* "WED 9 DEC": the day comes from a count of days, so there is no calendar to ask. */
void home_launcher_date(const view_t *view,char *out,size_t capacity)
{
    static const char *const months[]={N_("JAN"),N_("FEB"),N_("MAR"),N_("APR"),N_("MAY"),N_("JUN"),N_("JUL"),N_("AUG"),N_("SEP"),N_("OCT"),N_("NOV"),N_("DEC")};
    out[0]=0;
    if(!view || !view->clock_valid || view->day<0)return;
    /* Days to a date in the calendar that starts its years in March. */
    int32_t z=view->day+719468,era=z/146097;
    unsigned doe=(unsigned)(z-era*146097),yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    unsigned doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153,day=doy-(153*mp+2)/5+1,month=mp<10?mp+3:mp-9;
    snprintf(out,capacity,"%s %u %s",tr(days[(view->day+4)%7]),day,tr(months[month-1]));
}
static void changed_text(lv_obj_t *label,const char *s)
{
    if(label && strcmp(lv_label_get_text(label),s))lv_label_set_text(label,s);
}

static void read_tallies(void *arg)
{
    tallies_t *result=arg;
    const char *root;
    org_db_t *db=malloc(sizeof(*db));
    if(!db)return;
    if(files_access_begin(0,0,&root)) {
        for(unsigned id=31;id<=32;id++) {
            tally_t *t=id==31?&result->task:&result->packing;
            t->read=org_load(root,id,db);
            if(!t->read)continue;
            t->count=db->count;
            for(unsigned i=0;i<db->count;i++) {
                if(db->rows[i].flags)++t->marked;
                else if(!t->next[0])snprintf(t->next,sizeof(t->next),"%s",db->rows[i].name);
            }
        }
        files_access_end(0);
    }
    free(db);
}
static void tallies_ready(void *arg)
{
    home.org_finished=true;home.tallies=*(tallies_t *)arg;
    if(home.screen && home.view)home_launcher_update(home.view);
}
static void request_tallies(void)
{
    if(home.org_requested || home.checking)return;
    home.org_requested=true;
    tallies_t *result=calloc(1,sizeof(*result));
    if(!result || !worker_submit(&home.tallies,result,read_tallies,tallies_ready)) {
        free(result);home.org_finished=true;
    }
}
static void card_reading(char *value,size_t n,char *detail,size_t d)
{
#ifdef ESP_PLATFORM
    sd_info_t sd; sd_card_status(&sd);
    if(sd.state==SD_MOUNTED) {
        snprintf(value,n,tr("%llu GB"),(unsigned long long)((sd.capacity_bytes+500000000)/1000000000));
        snprintf(detail,d,"%s",tr(sd.detail));
    } else {
        snprintf(value,n,"%s",sd.state==SD_ABSENT?tr("No card"):sd.state==SD_EJECTED?tr("Ejected"):tr("Unavailable"));
        snprintf(detail,d,"%s",tr(sd.detail));
    }
#else
    uint32_t serial=0; files_app_card_generation(&serial);
    snprintf(value,n,"%s",serial?tr("Mounted"):tr("No card"));snprintf(detail,d,tr("Simulator card"));
#endif
}
static void widget_read(unsigned id,const view_t *v,char *value,size_t n,char *detail,size_t d)
{
    value[0]=detail[0]=0;
    switch(id) {
    case W_CLOCK:
        if(v->clock_valid)snprintf(value,n,"%02d:%02d",v->hour,v->minute);
        else snprintf(value,n,tr("Set time"));
        snprintf(detail,d,tr("Local time")); break;
    case W_ALARM:
        if(v->alarm_enabled) {
            snprintf(value,n,"%02d:%02d",v->alarm_hour,v->alarm_minute);
            if(v->alarm_ringing) snprintf(detail,d,"%s",tr("Ringing"));
            else if(v->clock_valid) {
                int64_t now = (int64_t)v->day * 86400 + v->hour * 3600 + v->minute * 60 + v->second;
                int64_t at = model_next_alarm(now, v->alarm_hour, v->alarm_minute, v->alarm_repeat);
                if(at >= 0) {
                    int64_t day = at / 86400;
                    snprintf(detail,d,"%s",day == v->day ? tr("Today") : day == v->day + 1 ?
                             tr("Tomorrow") : tr(days[(day + 4) % 7]));
                }
            }
        } else {snprintf(value,n,tr("Off"));snprintf(detail,d,tr("Set a daily alarm"));} break;
    case W_FOCUS:
        if(v->focus_state==FOCUS_RUNNING || v->focus_state==FOCUS_PAUSED) {
            snprintf(value,n,"%02d:%02d",v->focus_seconds/60,v->focus_seconds%60);
            snprintf(detail,d,"%s",v->focus_state==FOCUS_PAUSED?tr("Paused"):tr("In focus"));
        } else {snprintf(value,n,tr("%d min"),v->focus_preset);snprintf(detail,d,"%s",v->focus_state==FOCUS_DONE?tr("Session complete"):tr("Ready to focus"));} break;
    case W_MEMOS: snprintf(value,n,tr_n((unsigned long)v->memo_count,"%d memo","%d memos"),v->memo_count);
        snprintf(detail,d,"%s",v->memo_state==MEMO_RECORDING?tr("Recording"):v->memo_state==MEMO_PLAYING?tr("Playing"):tr("Voice Notes")); break;
    case W_POWER:
        if(v->power.present==BATTERY_PRESENT && v->power.battery_pct>=0 && v->power.battery_pct<=100)kit_battery_text(value,n,v->power.battery_pct);
        else snprintf(value,n,"%s",v->power.present==BATTERY_ABSENT?tr("No battery"):tr("Unknown"));
#ifdef CONFIG_DAYLIGHT_EMODOT
        snprintf(detail,d,"%s",v->power.usb_host ? tr("USB power") : tr("Battery estimate"));break;
#else
        snprintf(detail,d,"%s / %s",tr(power_source_name(v->power.source)),tr(charge_state_name(v->power.charge)));break;
#endif
    case W_WIFI: {
        wf_view_t w;wf_read(&w);snprintf(value,n,"%s",tr(wf_state_name(w.state)));
        snprintf(detail,d,"%s",w.state==WF_READY?w.connected.ssid:w.state==WF_AP?w.ap_name:tr("Wi-Fi Manager"));wf_wipe(&w,sizeof(w));break; }
    case W_CARD: card_reading(value,n,detail,d);break;
    case W_TASKS: case W_PACKING: {
        tally_t *t=id==W_TASKS?&home.tallies.task:&home.tallies.packing;
        if(!t->read){snprintf(value,n,"%s",home.org_finished?tr("Open to retry"):home.org_requested?tr("Loading..."):tr("Open to view"));break;}
        if(id==W_TASKS)snprintf(value,n,tr("%u open"),t->count-t->marked);
        else snprintf(value,n,tr("%u/%u packed"),t->marked,t->count);
        snprintf(detail,d,"%s",t->next[0]?t->next:t->count?tr("All done"):id==W_TASKS?tr("No tasks yet"):tr("No items yet"));break; }
    case W_SOUND:snprintf(value,n,"%d%%",v->volume);snprintf(detail,d,"%s",v->volume?tr("Speaker volume"):tr("Muted"));break;
    }
}
static void slide_values(slide_t *s,const view_t *view)
{
    if(!s->obj || s->classic)return;
    if(scenic() || play_page(s->page) || card_page(s->page)>=home.saved.pages)return;
    for(unsigned i=0;i<TILES;i++) {
        unsigned id=home.saved.tiles[card_page(s->page)][i];
        if(!is_widget(id) || !s->values[i])continue;
        char value[56],detail[72];widget_read(id,view,value,sizeof(value),detail,sizeof(detail));
        if(strcmp(lv_label_get_text(s->values[i]),value)) {
            lv_point_t width;lv_text_get_size(&width,value,&day_pixel_title,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
            const lv_font_t *font=&day_pixel_title;
            if(width.x>131){font=&day_pixel_body;lv_text_get_size(&width,value,font,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);}
            if(width.x>131)font=&day_pixel_small;
            lv_obj_set_style_text_font(s->values[i],font,0);lv_label_set_text(s->values[i],value);
        }
        changed_text(s->details[i],detail);
    }
}
/* The time and the date over the shelves. They are written on the screen and
   not on a shelf, like the icons beside them, and are there whenever the
   landscape with its own time is not: all of it gone, none of it coming. */
static void top_line(void)
{
    if(!home.top_time)return;
    bool show=home.cur.obj && home.cur.page && !(home.peek.obj && !home.peek.page);
    if(show==lv_obj_has_flag(home.top_time,LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(home.top_time,LV_OBJ_FLAG_HIDDEN,!show);lv_obj_set_flag(home.top_date,LV_OBJ_FLAG_HIDDEN,!show);
    }
}
static void top_values(const view_t *view)
{
    if(!home.top_time)return;
    char text[48];
    if(view->clock_valid)snprintf(text,sizeof(text),"%02d:%02d",view->hour,view->minute);
    else snprintf(text,sizeof(text),"--:--");
    if(strcmp(lv_label_get_text(home.top_time),text)) {
        lv_label_set_text(home.top_time,text);
        lv_point_t size;lv_text_get_size(&size,text,&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
        lv_obj_set_x(home.top_date,12+size.x+8);
    }
    home_launcher_date(view,text,sizeof(text));
    changed_text(home.top_date,text);
}
void home_launcher_update(const view_t *view)
{
    home.view=view;
    if(!home.screen || !view || home.mode!=VIEW)return;
    top_values(view);
    slide_values(&home.cur,view);slide_values(&home.peek,view);
}

enum { PREV=1,NEXT,EDIT_HOME,OPEN_SETTINGS,EDIT_CANCEL,EDIT_SAVE,SHOW_PAGES,ADD_PAGE,REMOVE_PAGE,
       CLASSIC,SHOW_WIDGETS,SHOW_APPS,MOVE,HIDE,BACK,ADD_FIRST,OPEN_STYLE,PICK_SCENIC,PICK_CARDS,OPEN_FINDER,SLOT_BASE=24,
       OPEN_SD_LIBRARY=40,PIN_CONFIRM,
       GROUP_BASE=64, CHOOSE_BASE=256 };
static void command(int code);
static void tap(lv_event_t *e) {command((int)(intptr_t)lv_event_get_user_data(e));}
static lv_obj_t *box(lv_obj_t *p,int x,int y,int w,int h,unsigned bg)
{
    return kit_box(p,x,y,w,h,(int)bg);
}
static lv_obj_t *label(lv_obj_t *p,int x,int y,int w,const char *s,const lv_font_t *font,unsigned ink)
{
    return kit_fitted(p,x,y,w,s,font,(int)ink);
}
static void bind(lv_obj_t *o,int code)
{
    kit_on_tap(o,tap,(void *)(intptr_t)code);
}
static lv_obj_t *button(lv_obj_t *parent,int x,int y,int w,int h,const char *name,int code,unsigned bg)
{
    return kit_button(parent,x,y,w,h,name,(int)bg,KIT_PAPER,tap,(void *)(intptr_t)code);
}
static void button_enabled(lv_obj_t *o,bool enabled)
{
    if(!enabled){lv_obj_add_state(o,LV_STATE_DISABLED);lv_obj_set_style_opa(o,LV_OPA_40,0);}
}
static unsigned shown(void);
static void navigation(lv_obj_t *p,int y,bool editing)
{
    char text[96];unsigned pages=current()->pages;
    if(editing) {
        snprintf(text,sizeof(text),home.mode==PIN_DESTINATION?tr("Pin on page %u / %u"):home.mode==DESTINATION?tr("Move to page %u / %u"):tr("Edit page %u / %u"),home.page+1,pages);
        lv_obj_t *name=label(p,47,y+5,226,text,&day_pixel_body,KIT_PAPER);
        lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_CENTER,0);
        button(p,8,y,38,31,"<",PREV,KIT_PANEL);button(p,274,y,38,31,">",NEXT,KIT_PANEL);
    } else {
        int count = (int)shown();
        int row_y = scenic() ? DOTS_Y : y + (240 - y - 4) / 2;
        int x = (320 - (count - 1) * 12 - 9) / 2;
        for (int i = 0; i < count; ++i) {
            int width = i == home.page ? 9 : 4;
            home.dots[i] = box(p, x + i*12, row_y, width, 4, i == home.page ? KIT_YELLOW : KIT_LINE);
        }
    }
}
/* Two rows of two tiles. Coordinates are relative to the slide, which starts
   below the status line. Each piece keeps a clear gap from its neighbours:
   icon 16px, title beside it, the reading on its own line and a caption. */
static void grid(slide_t *s)
{
    lv_obj_t *p=s->obj;
    const uint8_t *tiles=home.saved.tiles[card_page(s->page)];bool any=false;
    for(unsigned i=0;i<TILES;i++) {
        unsigned id=tiles[i];if(!id)continue;
        any=true;int x=8+(i%2)*155,y=2+(i/2)*85;
        lv_obj_t *o=box(p,x,y,149,79,is_widget(id)?KIT_PANEL:KIT_DEEP);
        bind(o,TILE_BASE+card_page(s->page)*TILES+i);
        if(is_widget(id)) {
            tile_icon(o,id,9,7,1);
            label(o,32,11,108,title(id),&day_pixel_small,KIT_MUTED);
            s->values[i]=label(o,9,30,131,"",&day_pixel_title,KIT_PAPER);
            s->details[i]=label(o,9,62,131,"",&day_pixel_small,KIT_MUTED);
            if(id==W_TASKS || id==W_PACKING)request_tallies();
        } else {
            tile_icon(o,id,9,8,2);
            const char *name=title(id);
            lv_point_t size;lv_text_get_size(&size,name,&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
            label(o,9,52,131,name,size.x<=131?&day_pixel_body:&day_pixel_small,KIT_PAPER);
        }
    }
    if(!any)button(p,52,55,216,49,tr("Add widget or app"),ADD_FIRST,KIT_ROYAL);
}
/* The page after the last page of tiles is not part of the layout. Editing
   Home and Settings live there, so the pages themselves carry no controls. */
static unsigned shown(void) { return 1u + extra_slides() + (scenic() ? (home.shelf_count+SHELF-1u)/SHELF : home.saved.pages); }
/* What the shelves hold: the apps there are, then the pinned SD apps, each once. */
static void fill_shelves(void)
{
    home.shelf_count=0;
    for(unsigned i=0;i<sizeof(shelf_order);i++)if(library_available(shelf_order[i]))home.shelf[home.shelf_count++]=shelf_order[i];
    for(unsigned p=0;p<home.saved.pages;p++)for(unsigned i=0;i<TILES;i++) {
        uint8_t id=home.saved.tiles[p][i];
        if(is_guest(id) && !memchr(home.shelf,id,home.shelf_count) && home.shelf_count<SHELF_MOST)home.shelf[home.shelf_count++]=id;
    }
}
/* A shelf: the time and the date in a line, two rows of four apps with their
   names beneath, and the way into the App Finder. */
static void shelf(slide_t *s)
{
    lv_obj_t *p=s->obj;
    unsigned first=(s->page-1u-extra_slides())*SHELF;
    for(unsigned i=0;i<SHELF && first+i<home.shelf_count;i++) {
        unsigned id=home.shelf[first+i];
        int x=SHELF_LEFT+(int)(i%4)*SHELF_COL,y=SHELF_TOP+(int)(i/4)*SHELF_ROW;
        lv_obj_t *tile=box(p,x-2,y,SHELF_COL-2,SHELF_ROW-3,KIT_CLEAR);
        bind(tile,SHELF_BASE+(int)(first+i));
        lv_obj_t *icon=box(tile,15,0,SHELF_TILE,SHELF_TILE,KIT_PANEL);
        tile_icon(icon,id,6,6,2);
        /* Two lines at most, broken between words; a longer name ends in dots. */
        lv_obj_t *name=kit_label(tile,0,SHELF_TILE+4,title(id),&day_pixel_small,KIT_MUTED);
        lv_obj_set_size(name,SHELF_COL-2,2*lv_font_get_line_height(&day_pixel_small));
        lv_label_set_long_mode(name,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_CENTER,0);
    }
    lv_obj_t *finder=box(p,12,FINDER_Y,296,30,KIT_PANEL);
    bind(finder,OPEN_FINDER);
    app_icon_create(finder,3,9,7,1);
    label(finder,34,6,252,tr("Search apps"),&day_pixel_body,KIT_MUTED);
}
/* A row of the last page: an icon, a name and a line about it. */
static void short_row(lv_obj_t *p,int y,unsigned bg,unsigned app,const char *name,const char *about,int code)
{
    lv_obj_t *o=box(p,8,y,304,53,bg);bind(o,code);
    tile_icon(o,app,14,10,2);
    label(o,60,6,232,name,&day_pixel_title,KIT_PAPER);
    label(o,60,36,232,about,&day_pixel_small,bg==KIT_ROYAL?KIT_PAPER:KIT_MUTED);
}
static void last_page(slide_t *s)
{
    short_row(s->obj,2,KIT_ROYAL,1,tr("Edit Home"),tr("WIDGETS, APPS AND PAGES"),EDIT_HOME);
    short_row(s->obj,59,KIT_PANEL,1,tr("Home style"),tr("SCENIC OR CARDS"),OPEN_STYLE);
    short_row(s->obj,116,KIT_PANEL,2,tr("Settings"),tr("BRIGHTNESS, DIMMING AND POWER"),OPEN_SETTINGS);
}
/* Which Home: the one in use is the bright row. */
static void styles(lv_obj_t *p)
{
    label(p,10,48,300,tr("Home style"),&day_pixel_body,KIT_PAPER);
    short_row(p,72,home.style==HOME_SCENIC?KIT_ROYAL:KIT_PANEL,11,tr("Scenic"),tr("LANDSCAPE, THEN SHELVES OF APPS"),PICK_SCENIC);
    short_row(p,131,home.style==HOME_CARDS?KIT_ROYAL:KIT_PANEL,1,tr("Cards"),tr("CLOCK CARD, WIDGETS AND PAGES"),PICK_CARDS);
    button(p,8,195,304,41,tr("Back"),BACK,KIT_PANEL);
}
static void make_slide(slide_t *s,uint8_t page)
{
    memset(s,0,sizeof(*s));s->page=page;
    if (page>=2 && play_page(page)) {
        int first=page==2 ? 0 : FIDGET_ORIGINAL;
        int cols=first ? 4 : 3;
        int stride=first ? 77 : 103;
        int y=scenic()?30:0, pitch=scenic()?81:75;
        s->obj=box(home.track,0,0,SLIDE_W,scenic()?240:PAGE_H,KIT_INK);
        bool ru=lang()==LANG_RUSSIAN;
        lv_obj_t *heading=label(s->obj,7,y,306,ru?"АНТИСТРЕСС":"ANTI-STRESS",&day_pixel_body,KIT_YELLOW);
        lv_obj_set_style_text_align(heading,LV_TEXT_ALIGN_CENTER,0);
        for(int i=0;i<2;++i) {
            int x=i?235:85;
            if (!i) box(s->obj,14,y+7,56,2,KIT_ROYAL);
            box(s->obj,x-6,y+7,14,2,0x65eaff);
            box(s->obj,x,y+1,2,14,0x65eaff);
            box(s->obj,x-1,y+6,4,4,KIT_PAPER);
        }
        char number[12];
        snprintf(number,sizeof(number),"%d/%d",page-1,FIDGET_PAGES);
        label(s->obj,262,y,50,number,&day_pixel_body,KIT_PAPER);
        int count=first ? FIDGET_COUNT-first : FIDGET_ORIGINAL;
        for(int i=0;i<count;++i) {
            int x=8+i%cols*stride, w=stride-5;
            lv_obj_t *tile=box(s->obj,x,y+21+i/cols*pitch,w,pitch-4,KIT_INK);
            bind(tile,FIDGET_FIRST+first+i);
            fidget_tile(tile,first+i,w,pitch-4);
        }
        if(scenic()) {
#ifdef CONFIG_DAYLIGHT_EMODOT
            const char *tip=ru?"Полоска внизу: выход / свайп":"Bottom bar: tap to exit / swipe to switch";
#else
            const char *tip=ru?"Стрелки меняют игрушку":"Use the side arrows to switch toys";
#endif
            lv_obj_t *hint=label(s->obj,10,214,300,tip,&day_pixel_small,KIT_MUTED);
            lv_obj_set_style_text_align(hint,LV_TEXT_ALIGN_CENTER,0);
        }
        return;
    }
    if (extra_slides() && page==1) {
        int y=scenic()?33:0;
        int pitch=scenic()?84:76;
        s->obj=box(home.track,0,0,SLIDE_W,scenic()?240:PAGE_H,KIT_INK);
        lv_obj_t *heading=label(s->obj,7,y,306,lang()==LANG_RUSSIAN?"ИГРЫ":"GAMES",&day_pixel_body,KIT_YELLOW);
        lv_obj_set_style_text_align(heading,LV_TEXT_ALIGN_CENTER,0);
        for (int i=0;i<2;++i) {
            int x=14+i*196;
            box(s->obj,x,y+4,96,2,KIT_ROYAL);
            box(s->obj,x+8,y+9,80,2,KIT_DEEP);
        }
        box(s->obj,119,y+1,4,12,KIT_MUTED);
        box(s->obj,115,y+5,12,4,KIT_MUTED);
        box(s->obj,194,y+7,5,5,0xff6498);
        box(s->obj,201,y+2,5,5,0x41ffd1);
        for(int i=0;i<ARCADE_COUNT;i++) {
            int h=pitch-5;
            lv_obj_t *tile=box(s->obj,4+i%5*63,y+21+i/5*pitch,60,h,KIT_INK);
            bind(tile,ARCADE_FIRST+i);
            arcade_tile(tile,i,h);
        }
        return;
    }
    if(scenic()) {
        s->classic=page==0;
        s->obj=box(home.track,0,0,SLIDE_W,240,KIT_INK);
        if(!page){if(home.classic)home.classic(s->obj);}
        else shelf(s);
        if(home.view)slide_values(s,home.view);
        return;
    }
    s->classic=page==0 && home.saved.classic;
    s->obj=box(home.track,0,0,SLIDE_W,PAGE_H,KIT_INK);
    if(card_page(page)>=home.saved.pages)last_page(s);
    else if(!s->classic)grid(s);
    else if(home.classic)home.classic(s->obj);
    if(home.view)slide_values(s,home.view);
}
static void drop_slide(slide_t *s)
{
    if(!s->obj)return;
    if(s->classic && home.classic)home.classic(NULL);
    lv_obj_delete(s->obj);memset(s,0,sizeof(*s));
}
static void slide_exec(void *var,int32_t value);
static void place(int offset)
{
    unsigned n=shown();
    if(offset>SLIDE_W)offset=SLIDE_W;
    if(offset<-SLIDE_W)offset=-SLIDE_W;
    home.offset=offset;
    int side=offset<0?1:offset>0?-1:0;
    if(side && scenic() && (side<0?home.cur.page==0:home.cur.page+1u>=n)) {
        /* Nothing lies beyond the first page or the last: the page gives a little and goes back. */
        home.offset=offset=offset/4;
        drop_slide(&home.peek);
    } else if(side) {
        uint8_t want=(uint8_t)((home.cur.page+n+side)%n);
        if(home.peek.obj && home.peek.page!=want)drop_slide(&home.peek);
        if(!home.peek.obj)make_slide(&home.peek,want);
        home.side=side;
    }
    lv_obj_set_x(home.cur.obj,offset);
    if(home.peek.obj)lv_obj_set_x(home.peek.obj,offset+home.side*SLIDE_W);
    top_line();
}
static void rest(void)
{
    if(home.animating)lv_anim_delete(&home,slide_exec);
    home.animating=false;
    if(!home.cur.obj)return;
    place(0);drop_slide(&home.peek);top_line();
}
static void slide_exec(void *var,int32_t value) { (void)var;place(value); }
static void slide_done(lv_anim_t *a) { (void)a;home.animating=false;drop_slide(&home.peek);top_line(); }
static void glide(void)
{
    if(home.animating)lv_anim_delete(&home,slide_exec);
    home.animating=false;
    if(!home.offset || home.checking){rest();return;}
    lv_anim_t a;lv_anim_init(&a);lv_anim_set_var(&a,&home);lv_anim_set_exec_cb(&a,slide_exec);
    lv_anim_set_values(&a,home.offset,0);lv_anim_set_duration(&a,90+(uint32_t)abs(home.offset)*150/SLIDE_W);
    lv_anim_set_path_cb(&a,lv_anim_path_ease_out);lv_anim_set_completed_cb(&a,slide_done);
    home.animating=true;lv_anim_start(&a);
}
/* The revealed page becomes current as soon as the turn is decided. The page
   being left stays on screen as the peek until the glide finishes. */
static void commit(void)
{
    if(!home.peek.obj)return;
    slide_t leaving=home.cur;home.cur=home.peek;home.peek=leaving;
    home.offset+=home.side*SLIDE_W;home.side=-home.side;
    for(unsigned i=0;i<shown();i++)
        if (home.dots[i]) {
            bool selected = i == home.cur.page;
            lv_obj_set_width(home.dots[i], selected ? 9 : 4);
            lv_obj_set_style_bg_color(home.dots[i], lv_color_hex(selected ? KIT_YELLOW : KIT_LINE), 0);
        }
    home.page=home.cur.page;
    if(card_page(home.page)<home.saved.pages && !play_page(home.page))home.near=card_page(home.page);
}
static void turn(int delta)
{
    if(!home.cur.obj)return;
    rest();place(delta>0?-1:1);commit();glide();
}
static void edit_grid(lv_obj_t *p)
{
    bool pin=home.mode==PIN_DESTINATION, move=home.mode==DESTINATION;
    navigation(p,42,true);
    if(home.page==0 && home.draft.classic) {
        label(p,12,83,296,tr("Classic Home"),&day_pixel_body,KIT_PAPER);
        label(p,12,107,296,tr("Clock, focus and voice notes"),&day_pixel_small,KIT_MUTED);
        button(p,12,132,296,41,tr("Customize the tiles"),CLASSIC,KIT_ROYAL);
    } else {
        lv_obj_t *hint=label(p,48,65,224,pin?home.pending.title:move?tr("Tap the destination tile"):tr("Tap to edit / drag to swap"),&day_pixel_small,KIT_MUTED);
        lv_obj_set_style_text_align(hint,LV_TEXT_ALIGN_CENTER,0);
        for(unsigned i=0;i<TILES;i++) {
            unsigned id=home.draft.tiles[home.page][i];
            int x=8+(i%2)*155,y=78+(i/2)*57;
            lv_obj_t *o=box(p,x,y,149,52,id?KIT_PANEL:KIT_DEEP);
            if(id)tile_icon(o,id,8,7,1);
            label(o,8,id?32:20,133,id?title(id):pin?tr("Pin here"):move?tr("Move here"):tr("+ Add tile"),&day_pixel_small,id?KIT_PAPER:KIT_YELLOW);
            bind(o,SLOT_BASE+i);
        }
    }
    if(pin || move)button(p,8,195,304,41,pin?tr("Cancel pin"):tr("Cancel move"),BACK,KIT_PANEL);
    else {
        button(p,8,195,88,41,tr("Cancel"),EDIT_CANCEL,KIT_PANEL);
        button(p,100,195,102,41,tr("Pages"),SHOW_PAGES,KIT_DEEP);
        button(p,206,195,106,41,tr("Save"),EDIT_SAVE,KIT_ROYAL);
    }
}
static void item_menu(lv_obj_t *p)
{
    uint8_t id=home.draft.tiles[home.page][home.selected];
    label(p,10,51,298,id?title(id):tr("Add a tile"),&day_pixel_body,KIT_PAPER);
    button(p,8,82,149,44,tr("Add widget"),SHOW_WIDGETS,KIT_ROYAL);
    button(p,163,82,149,44,tr("Add app"),SHOW_APPS,KIT_DEEP);
    if(id) {
        button(p,8,134,149,44,tr("Move"),MOVE,KIT_PANEL);
        button(p,163,134,149,44,tr("Hide"),HIDE,KIT_PANEL);
    }
    button(p,8,195,304,41,tr("Back"),BACK,KIT_PANEL);
}
static void palette(lv_obj_t *p)
{
    bool list_widgets=home.mode==PICK_WIDGET;
    button(p,8,42,73,32,tr("Back"),BACK,KIT_PANEL);
    label(p,90,49,219,list_widgets?tr("Choose a widget"):tr("Choose an app"),&day_pixel_body,KIT_PAPER);
    lv_obj_t *list=box(p,8,80,304,155,KIT_INK);
    lv_obj_add_flag(list,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_scroll_dir(list,LV_DIR_VER);lv_obj_set_scrollbar_mode(list,LV_SCROLLBAR_MODE_AUTO);
    unsigned row=0;
    if(home.mode==PICK_CATEGORY) {
        lv_obj_t *o=box(list,0,row++*40,298,37,KIT_DEEP);
        app_icon_create(o,23,7,10,1);label(o,34,9,255,tr("Choose from SD card"),&day_pixel_body,KIT_PAPER);
        bind(o,OPEN_SD_LIBRARY);
    }
    for(unsigned id=list_widgets?W_CLOCK:1;id<(list_widgets?W_END:101);id++) {
        if(!list_widgets && !library_available(id))continue;
        if(home.mode==PICK_CATEGORY) {
            unsigned group=(id-1)/10;
            lv_obj_t *o=box(list,0,row++*40,298,37,KIT_PANEL);
            app_icon_create(o,id,7,10,1);label(o,34,9,255,library_group(id),&day_pixel_body,KIT_PAPER);
            bind(o,GROUP_BASE+group);id=(group+1)*10;continue;
        }
        if(home.mode==PICK_APP && (id-1)/10!=home.group)continue;
        lv_obj_t *o=box(list,0,row++*40,298,37,KIT_PANEL);
        app_icon_create(o,app_for(id),7,10,1);label(o,34,9,253,title(id),&day_pixel_body,KIT_PAPER);
        bind(o,CHOOSE_BASE+id);
    }
}
static void pages(lv_obj_t *p)
{
    char heading[48];snprintf(heading,sizeof(heading),tr("Page %u of %u"),home.page+1,home.draft.pages);
    label(p,9,48,300,heading,&day_pixel_body,KIT_PAPER);
    lv_obj_t *add=button(p,8,78,149,43,tr("New page"),ADD_PAGE,KIT_ROYAL);
    button_enabled(add,home.draft.pages<MAX_PAGES);
    bool empty=true;
    for(unsigned i=0;i<TILES;i++)if(home.draft.tiles[home.page][i])empty=false;
    lv_obj_t *remove=button(p,163,78,149,43,tr("Remove page"),REMOVE_PAGE,KIT_PANEL);
    button_enabled(remove,empty && home.page>0 && home.draft.pages>1);
    if(home.page==0)button(p,8,132,304,40,home.draft.classic?tr("Use tile layout"):tr("Use classic Home"),CLASSIC,KIT_DEEP);
    else if(!empty)label(p,10,140,302,tr("Hide or move tiles to remove this page."),&day_pixel_small,KIT_MUTED);
    button(p,8,195,304,41,tr("Back"),BACK,KIT_PANEL);
}
static void repaint(void)
{
    if(home.repaint)home.repaint();
}
static void step(int delta)
{
    if(home.mode==VIEW){turn(delta);return;}
    int n=current()->pages;
    home.page=(uint8_t)(((int)home.page+n+delta)%n);
    repaint();
}
void home_launcher_edit(void)
{
    initialize();if(home.mode!=VIEW)return;
    /* From the last page, the page of tiles seen before it is the one to edit. */
    if(card_page(home.page)>=home.saved.pages || play_page(home.page))
        home.page=home.near<home.saved.pages ? home.near : 0;
    else home.page=card_page(home.page);
    home.draft=home.saved;home.origin=home.page+(home.page?extra_slides():0);home.mode=EDIT;home.selected=-1;home.message[0]=0;repaint();
}
bool home_launcher_editing(void) { return home.mode != VIEW; }
bool home_launcher_back(void)
{
    switch(home.mode) {
    case VIEW:return false;
    case PICK_APP:home.mode=PICK_CATEGORY;break;
    case PICK_CATEGORY:case PICK_WIDGET:home.mode=ITEM;break;
    case PIN_DESTINATION:home.mode=EDIT;break;
    case PIN_REPLACE:home.mode=PIN_DESTINATION;break;
    case DESTINATION:home.page=home.target;home.mode=ITEM;break;
    case PAGES: case ITEM:home.mode=EDIT;break;
    default:home.mode=VIEW;home.page=home.origin;break;
    }
    home.message[0]=0;repaint();return true;
}
static void hex_digest(const guest_ref_t *ref,char out[65])
{
    static const char alphabet[]="0123456789abcdef";
    for(unsigned i=0;i<32;i++) {out[2*i]=alphabet[ref->digest[i]>>4];out[2*i+1]=alphabet[ref->digest[i]&15];}
    out[64]=0;
}
static void place_pin(void)
{
    int spare=-1;
    for(int i=0;i<GUEST_LIMIT;i++) {
        guest_ref_t *ref=&home.draft.refs[i];
        if(!strcmp(ref->id,home.pending.id) && !memcmp(ref->digest,home.pending.digest,32)){spare=i;break;}
        if(spare<0 && !used(GUEST_BASE+i,home.page,home.selected))spare=i;
    }
    home.mode=EDIT;
    if(spare<0)snprintf(home.message,sizeof(home.message),"%s",tr("Eight SD apps pinned. Hide one first."));
    else {
        home.draft.refs[spare]=home.pending;
        home.draft.tiles[home.page][home.selected]=(uint8_t)(GUEST_BASE+spare);
        home.message[0]=0;
    }
}
static void pick_pin_slot(void)
{
    if(home.draft.tiles[home.page][home.selected])home.mode=PIN_REPLACE;
    else place_pin();
}
bool home_launcher_pin_guest(const char *id,const char *name,const char *hash)
{
    if(!home.screen || !guest_id_valid(id) || !guest_title_valid(name) || !guest_hash_valid(hash))return false;
    snprintf(home.pending.id,sizeof(home.pending.id),"%s",id);snprintf(home.pending.title,sizeof(home.pending.title),"%s",name);
    for(unsigned i=0;i<32;i++) {
        unsigned a=hash[i*2],b=hash[i*2+1];
        home.pending.digest[i]=(uint8_t)(((a<='9'?a-'0':a-'a'+10)<<4) | (b<='9'?b-'0':b-'a'+10));
    }
    if(home.mode==ITEM && home.selected>=0){pick_pin_slot();repaint();return true;}
    if(home.mode==VIEW)home_launcher_edit();
    if(home.mode!=EDIT)return false;
    home.mode=PIN_DESTINATION;
    // Offer the closest editable page containing a free slot first.
    for(unsigned n=0;n<home.draft.pages;n++) {
        unsigned page=(home.page+n)%home.draft.pages;
        if(page==0 && home.draft.classic)continue;
        if(memchr(home.draft.tiles[page],0,TILES)){home.page=page;repaint();return true;}
    }
    if(home.draft.pages<MAX_PAGES){home.page=home.draft.pages++;memset(home.draft.tiles[home.page],0,TILES);}
    else if(home.page==0 && home.draft.classic)home.page=1;
    repaint();return true;
}
static void command(int code)
{
    if(code>=ARCADE_FIRST && code<FIDGET_END) {
        if(home.mode==VIEW && home.launch && home.page==(code<FIDGET_FIRST ? 1 : 2+(code>=FIDGET_FIRST+FIDGET_ORIGINAL))) home.launch((uint8_t)code);
        return;
    }
    if(code>=SHELF_BASE) {
        unsigned n=(unsigned)code-SHELF_BASE;
        if(home.mode!=VIEW || !scenic() || n>=home.shelf_count || !home.launch)return;
        unsigned id=home.shelf[n];
        if(is_guest(id)) {
            const guest_ref_t *ref=&home.saved.refs[id-GUEST_BASE];char hash[65];hex_digest(ref,hash);
            guest_select_pinned(ref->id,hash);
        }
        home.launch((uint8_t)app_for(id));
        return;
    }
    if(code>=TILE_BASE) {
        unsigned page=(code-TILE_BASE)/TILES,slot=(code-TILE_BASE)%TILES;
        if(home.mode!=VIEW || page>=home.saved.pages)return;
        unsigned id=home.saved.tiles[page][slot];
        if(id && home.launch) {
            if(is_guest(id)) {
                const guest_ref_t *ref=&home.saved.refs[id-GUEST_BASE];char hash[65];hex_digest(ref,hash);
                guest_select_pinned(ref->id,hash);
            }
            home.launch(id==W_SOUND?0:app_for(id));
        }
        return;
    }
    if(code>=CHOOSE_BASE) {
        unsigned id=code-CHOOSE_BASE;
        if(home.mode!=PICK_WIDGET && home.mode!=PICK_APP)return;
        if(home.mode==PICK_WIDGET ? !is_widget(id) : !library_available(id))return;
        home.draft.tiles[home.page][home.selected]=id;home.mode=EDIT;repaint();return;
    }
    if(code>=GROUP_BASE && code<GROUP_BASE+10 && home.mode==PICK_CATEGORY) {
        home.group=code-GROUP_BASE;home.mode=PICK_APP;repaint();return;
    }
    if(code>=SLOT_BASE && code<SLOT_BASE+TILES) {
        unsigned slot=code-SLOT_BASE;
        if(home.mode==EDIT) {
            home.selected=(int)slot;home.mode=ITEM;repaint();
        } else if(home.mode==PIN_DESTINATION) {
            home.selected=(int)slot;pick_pin_slot();repaint();
        } else if(home.mode==DESTINATION) {
            uint8_t *src=&home.draft.tiles[home.target][home.selected],*dst=&home.draft.tiles[home.page][slot];
            uint8_t swap=*src;*src=*dst;*dst=swap;home.mode=EDIT;repaint();
        }
        return;
    }
    switch(code) {
    case PREV:step(-1);return;
    case NEXT:step(1);return;
    case EDIT_HOME:home_launcher_edit();return;
    case OPEN_SETTINGS:if(home.mode==VIEW && home.launch)home.launch(2);return;
    case OPEN_FINDER:if(home.mode==VIEW && home.launch)home.launch(3);return;
    case OPEN_STYLE:if(home.mode!=VIEW)return;home.origin=home.page;home.mode=STYLE;break;
    case PICK_SCENIC:case PICK_CARDS:
        if(home.mode!=STYLE)return;
        if(!home_launcher_set_style(code==PICK_CARDS?HOME_CARDS:HOME_SCENIC)){snprintf(home.message,sizeof(home.message),"%s",tr("Couldn't save. Retry or Cancel."));break;}
        home.mode=VIEW;home.page=0;break;
    case OPEN_SD_LIBRARY:
        home.browsing_sd=true;if(home.launch)home.launch(23);return;
    case PIN_CONFIRM:place_pin();break;
    case ADD_FIRST:home_launcher_edit();command(SLOT_BASE);return;
    case EDIT_CANCEL:home.page=home.origin;home.mode=VIEW;break;
    case EDIT_SAVE:
        if(!save()){snprintf(home.message,sizeof(home.message),"%s",tr("Couldn't save. Retry or Cancel."));break;}
        if(home.page)home.page+=extra_slides();
        home.mode=VIEW;break;
    case SHOW_PAGES:home.mode=PAGES;break;
    case ADD_PAGE:
        if(home.draft.pages>=MAX_PAGES)return;
        home.page=home.draft.pages++;memset(home.draft.tiles[home.page],0,TILES);home.mode=EDIT;break;
    case REMOVE_PAGE:
        if(home.page==0 || home.draft.pages<=1 || memcmp(home.draft.tiles[home.page],(uint8_t[TILES]){0},TILES)) return;
        memmove(&home.draft.tiles[home.page],&home.draft.tiles[home.page+1],(home.draft.pages-home.page-1)*TILES);
        --home.draft.pages;if(home.page>=home.draft.pages)--home.page;home.mode=EDIT;break;
    case CLASSIC:if(home.page==0){home.draft.classic=!home.draft.classic;if(home.mode!=DESTINATION && home.mode!=PIN_DESTINATION)home.mode=EDIT;}break;
    case SHOW_WIDGETS:home.mode=PICK_WIDGET;break;
    case SHOW_APPS:home.mode=PICK_CATEGORY;break;
    case MOVE:home.target=home.page;home.mode=DESTINATION;break;
    case HIDE:home.draft.tiles[home.page][home.selected]=0;home.mode=EDIT;break;
    case BACK:home_launcher_back();return;
    default:return;
    }
    repaint();
}

/* Home pages follow the finger. A mostly horizontal stroke takes hold of the
   page after DRAG_START pixels, including one that begins on a tile. The
   neighbouring page is revealed on the side being uncovered, so the stroke
   can be reversed at any point. Lifting the finger finishes the turn when the
   page was moved far enough or flicked, and otherwise lets it glide back. */
static bool covered(void)
{
    return !home.screen || home.mode!=VIEW || lv_obj_get_child_count(home.screen)!=home.child_count;
}
static int speed(uint32_t now)
{
    /* Signed pixels per 100 ms over the most recent samples. */
    int newest=home.trail[0].x;
    for(unsigned i=1;i<4;i++) {
        uint32_t age=now-home.trail[i].tick;
        if(!home.trail[i].tick || age<40)continue;
        if(age>160)break;
        return (newest-home.trail[i].x)*100/(int)age;
    }
    return 0;
}
static void follow(lv_point_t point,ui_stroke_t event)
{
    if(!home.armed)return;
    bool pressed=event==STROKE_DOWN;
    if(event==STROKE_CANCEL || covered() || !home.cur.obj) {
        home.armed=home.dragging=false;
        if(home.cur.obj && home.mode==VIEW)rest();
        return;
    }
    int dx=point.x-home.start.x,dy=point.y-home.start.y;
    uint32_t now=lv_tick_get();
    // Claim only the sun or moon where the finger first landed. Let the
    // thumb settle without shifting Home. A longer swipe keeps its origin.
    bool from_sky=home.sky;
    if(from_sky) {
        enum { SKY_SLOP=40, SKY_HOLD_MS=400 };
        if(!pressed || dx*dx+dy*dy>SKY_SLOP*SKY_SLOP) {
            home.sky=false;
        } else {
            if(now-home.held_from>=SKY_HOLD_MS) {
                home.armed=home.sky=false;
                ui_cancel_touch();
                lv_indev_wait_release(home.pointer);
                if(home.pressed && lv_obj_is_valid(home.pressed))lv_obj_remove_state(home.pressed,LV_STATE_PRESSED);
                cat_to_the_sky();
            }
            return;
        }
    }
    // A small sweep starting on the cat stays on the animal. Crossing its
    // width hands the original displacement back to the normal page swipe.
    if(home.pet) {
        int travel=abs(dx)>abs(dy)?abs(dx):abs(dy);
        if(travel>54 || (abs(dx)>40 && abs(dx)>abs(dy) && now-home.held_from<150)) {
            home.pet=false;
        } else {
            // Claim a chin rub just before LVGL suppresses short clicks at 550 ms.
            bool rub=pressed && now-home.held_from>=500;
            if(pressed && !home.stroked && (travel>=DRAG_START || rub)) {
                home.stroked=true;
                ui_cancel_touch();
                lv_indev_wait_release(home.pointer);
                if(home.pressed && lv_obj_is_valid(home.pressed))lv_obj_remove_state(home.pressed,LV_STATE_PRESSED);
            }
            if(home.stroked && (!pressed || rub)) {
                home.pet=home.armed=false;
                cat_pet_gesture(rub);
                return;
            }
            if(pressed)return;
        }
    }
    home.pet=false;
    if(pressed && !home.dragging) {
        if(abs(dx)<DRAG_START || abs(dx)<=abs(dy)) {
            /* A vertical stroke is not a page turn. Leave the tap to LVGL. */
            if(abs(dy)>=2*DRAG_START && abs(dy)>abs(dx) && !home.offset)home.armed=false;
            /* A finger that rests on the page opens it for editing. */
            else if(abs(dx)<DRAG_START && abs(dy)<DRAG_START && !home.offset && lv_tick_elaps(home.held_from)>=HOLD_MS) {
                home.armed=false;
                ui_cancel_touch();
                if(lv_indev_get_state(home.pointer)==LV_INDEV_STATE_PRESSED)lv_indev_wait_release(home.pointer);
                if(home.pressed && lv_obj_is_valid(home.pressed))lv_obj_remove_state(home.pressed,LV_STATE_PRESSED);
                if(!(home.held && !home.page && home.held(home.start))) {
                    if(play_page(home.page))return;
                    if(scenic())command(OPEN_STYLE);
                    else home_launcher_edit();
                }
            }
            return;
        }
        home.dragging=true;
        ui_cancel_touch();
        /* Stop LVGL pressing whatever passes under the finger during the drag. */
        if(lv_indev_get_state(home.pointer)==LV_INDEV_STATE_PRESSED)lv_indev_wait_release(home.pointer);
        if(home.pressed && lv_obj_is_valid(home.pressed))lv_obj_remove_state(home.pressed,LV_STATE_PRESSED);
        memset(home.trail,0,sizeof(home.trail));
        if(home.stroked || from_sky) {
            home.trail[0].x=home.start.x;
            home.trail[0].tick=home.held_from;
        }
    }
    if(pressed) {
        if(home.trail[0].tick!=now || !now)memmove(home.trail+1,home.trail,3*sizeof(home.trail[0]));
        home.trail[0].x=point.x;home.trail[0].tick=now?now:1;
        place(home.grab+dx);
        return;
    }
    bool dragged=home.dragging;
    home.armed=home.dragging=false;
    if(dragged && home.offset && home.peek.obj) {
        /* Judge the stroke itself, so a swipe that catches a page still
           gliding from the previous turn counts like any other. */
        int toward=home.offset<0?-1:1,moved=dx*toward,v=speed(now)*toward;
        bool go=v>=FLICK_SPEED?moved>=FLICK_MIN:v>-FLICK_SPEED && moved>=COMMIT_PX;
        if(go)commit();
    }
    glide();
}
static int edit_slot(lv_point_t point)
{
    int x=point.x-8,y=point.y-78;
    if(x<0 || x>=304 || x%155>=149 || y<0 || y>=109 || y%57>=52)return -1;
    return y/57*2+x/155;
}
static void swipe(lv_event_t *e)
{
    lv_event_code_t event=lv_event_get_code(e);
    if(!home.screen || (home.mode!=VIEW && home.mode!=EDIT) || lv_obj_get_child_count(home.screen)!=home.child_count)return;
    lv_obj_t *target=lv_event_get_param(e);
    if(!target || lv_obj_get_screen(target)!=home.screen)return;
    lv_indev_t *in=lv_event_get_current_target(e);lv_point_t point;lv_indev_get_point(in,&point);
    if(home.mode==VIEW) {
        /* LVGL reports a press again when the finger crosses onto another tile. */
        if(event!=LV_EVENT_PRESSED || home.armed || !home.cur.obj)return;
        if(home.animating){lv_anim_delete(&home,slide_exec);home.animating=false;}
        home.armed=true;home.dragging=false;home.start=point;home.grab=home.offset;home.pressed=target;
        bool first=!home.checking && !home.page && !home.grab;
        home.pet=first && cat_pet_target(point.x,point.y);
        home.sky=first && !home.pet && scenic() && point.y>=26 && cat_sky_target(point.x,point.y);
        home.stroked=false;
        home.held_from=lv_tick_get();
        return;
    }
    if(event==LV_EVENT_PRESSED){home.start=point;home.tracking=true;return;}
    if(event!=LV_EVENT_RELEASED || !home.tracking)return;
    home.tracking=false;
    int dx=point.x-home.start.x,dy=point.y-home.start.y;
    if(home.mode==EDIT){
        if(home.page==0 && home.draft.classic)return;
        int from=edit_slot(home.start),to=edit_slot(point);
        if(from<0 || to<0 || from==to || abs(dx)+abs(dy)<16)return;
        uint8_t *tiles=home.draft.tiles[home.page];if(!tiles[from])return;
        uint8_t id=tiles[from];tiles[from]=tiles[to];tiles[to]=id;
        ui_cancel_touch();lv_indev_stop_processing(in);repaint();return;
    }
}
void home_launcher_open(lv_obj_t *screen,void (*launch)(uint8_t),void (*redraw)(void),const view_t *view,
                        void (*classic)(lv_obj_t *))
{
    initialize();home.screen=screen;home.launch=launch;home.repaint=redraw;home.view=view;home.classic=classic;
    if(home.browsing_sd){home.browsing_sd=false;home.mode=ITEM;}
    fill_shelves();
    if(home.page>=(home.mode==VIEW?shown():current()->pages))home.page=0;
    if(home.mode==VIEW && card_page(home.page)<home.saved.pages && !play_page(home.page))home.near=card_page(home.page);
    switch(home.mode) {
    case VIEW:
        home.track=scenic()?box(screen,0,0,SLIDE_W,240,KIT_INK):box(screen,0,PAGE_TOP,SLIDE_W,PAGE_H,KIT_INK);
        make_slide(&home.cur,home.page);
        if(scenic()) {
            home.top_time=kit_label(screen,12,6,"",&day_pixel_body,KIT_PAPER);
            home.top_date=kit_label(screen,70,11,"",&day_pixel_small,KIT_MUTED);
            lv_obj_add_flag(home.top_time,LV_OBJ_FLAG_HIDDEN);lv_obj_add_flag(home.top_date,LV_OBJ_FLAG_HIDDEN);
            top_line();
        }
        navigation(screen,NAV_Y,false);break;
    case EDIT:case DESTINATION:case PIN_DESTINATION:edit_grid(screen);break;
    case PIN_REPLACE:
        label(screen,10,55,298,tr("Replace this tile?"),&day_pixel_body,KIT_PAPER);
        label(screen,10,96,296,title(home.draft.tiles[home.page][home.selected]),&day_pixel_small,KIT_MUTED);
        label(screen,10,122,296,home.pending.title,&day_pixel_body,KIT_PAPER);
        button(screen,8,193,149,41,tr("Keep"),BACK,KIT_PANEL);button(screen,163,193,149,41,tr("Replace"),PIN_CONFIRM,KIT_ROYAL);break;
    case PAGES:pages(screen);break;
    case STYLE:styles(screen);break;
    case ITEM:item_menu(screen);break;
    case PICK_APP:case PICK_CATEGORY:case PICK_WIDGET:palette(screen);break;
    }
    if(home.message[0]) {
        lv_obj_t *warning=box(screen,8,174,304,19,KIT_PANEL);
        label(warning,4,4,296,home.message,&day_pixel_small,KIT_YELLOW);
    }
    home.child_count=lv_obj_get_child_count(screen);
    if(home.mode==VIEW || home.mode==EDIT){
        for(lv_indev_t *in=lv_indev_get_next(NULL);in;in=lv_indev_get_next(in)) {
            if(lv_indev_get_type(in)!=LV_INDEV_TYPE_POINTER)continue;
            home.pointer=in;lv_indev_add_event_cb(in,swipe,LV_EVENT_PRESSED,&home);
            lv_indev_add_event_cb(in,swipe,LV_EVENT_RELEASED,&home);break;
        }
        if(home.mode==VIEW && home.pointer)ui_touch_watch(follow);
    }
    home_launcher_update(view);
}
/* The caller clears the screen afterwards, which deletes the slides. */
void home_launcher_close(void)
{
    if(home.pointer){lv_indev_remove_event_cb_with_user_data(home.pointer,swipe,&home);ui_touch_watch(NULL);}
    if(home.animating)lv_anim_delete(&home,slide_exec);
    home.pointer=NULL;home.tracking=home.armed=home.dragging=home.animating=false;
    home.pet=home.stroked=false;
    home.screen=home.track=home.pressed=home.top_time=home.top_date=NULL;home.offset=home.grab=home.side=0;
    memset(&home.cur,0,sizeof(home.cur));memset(&home.peek,0,sizeof(home.peek));
    memset(home.dots,0,sizeof(home.dots));
}
void home_launcher_leave(void)
{
    if(!home.browsing_sd && home.mode!=VIEW)home.page=home.origin;
    if(!home.browsing_sd){home.mode=VIEW;home.selected=-1;home.message[0]=0;}
    home.org_finished=false;
    if(home.org_requested){worker_cancel(&home.tallies);home.org_requested=false;}
    memset(&home.tallies,0,sizeof(home.tallies));
}
void home_launcher_first(void) { home_launcher_leave();if(!home.browsing_sd)home.page=0; }

static lv_obj_t *control(lv_obj_t *root,int code)
{
    for(uint32_t i=0;i<lv_obj_get_event_count(root);i++) {
        lv_event_dsc_t *desc=lv_obj_get_event_dsc(root,i);
        if(lv_event_dsc_get_cb(desc)==tap && (intptr_t)lv_event_dsc_get_user_data(desc)==code)return root;
    }
    for(uint32_t i=0;i<lv_obj_get_child_count(root);i++) {
        lv_obj_t *found=control(lv_obj_get_child(root,i),code);
        if(found)return found;
    }
    return NULL;
}
static bool tap_control(int code)
{
    lv_obj_t *o=control(home.screen,code);
    if(!o || lv_obj_has_state(o,LV_STATE_DISABLED))return false;
    lv_obj_send_event(o,LV_EVENT_SHORT_CLICKED,NULL);return true;
}
/* The check reaches the editor as a finger does: on to the last page, then
   Edit Home, which opens the page of tiles it came from. */
static bool check_edit(void)
{
    uint8_t at=home.page<home.saved.pages?home.page:home.near;
    for(unsigned i=0;i<=MAX_PAGES && home.page!=home.saved.pages;i++)turn(1);
    if(home.page!=home.saved.pages || control(home.screen,PREV) || control(home.screen,NEXT))return false;
    home.near=at;
    return tap_control(EDIT_HOME) && home.mode==EDIT && home.page==at;
}
/* The page of tiles before this one, passing over the last page. */
static bool check_previous(void)
{
    if(home.mode!=VIEW)return false;
    turn(-1);if(home.page==home.saved.pages)turn(-1);
    return home.page<home.saved.pages;
}
#ifdef ESP_PLATFORM
/* Exercise persistence under an unused key. The owner's live key is never written. */
static bool storage_check(void)
{
    char key[15];bool available=false;
    for(unsigned i=0;i<16;i++) {
        snprintf(key,sizeof(key),"verify_%u",i);
        if(!settings_has("dl_home",key)){available=true;break;}
    }
    layout_t *readback=malloc(sizeof(*readback));
    /* Written out and read back from the flash, not from the store's memory. */
    bool ok=available && readback && layout_io(key,&home.saved,true) && settings_flush() &&
            layout_io(key,readback,false) && memcmp(readback,&home.saved,sizeof(*readback))==0;
    free(readback);
    if(available && (!settings_erase("dl_home",key) || !settings_flush() || settings_has("dl_home",key)))ok=false;
    return ok;
}
#endif
/* Drags the page across the screen in steps and times each repaint, as a
   finger would see it. The caller holds the display lock with Home showing. */
bool home_launcher_swipe_times(unsigned page,uint32_t *mean_us,uint32_t *worst_us,uint32_t (*now_us)(void))
{
    if(!home.screen || home.mode!=VIEW || !home.cur.obj || lv_obj_get_child_count(home.screen)!=home.child_count)return false;
    if(page>=shown())return false;
    bool checking=home.checking;home.checking=true;
    for(unsigned i=0;i<shown() && home.page!=page;i++)turn(scenic() && page<home.page?-1:1);
    home.checking=checking;
    rest();lv_refr_now(NULL);
    uint32_t sum=0,worst=0,frames=0;
    for(int offset=-24;offset>=-312;offset-=24) {
        uint32_t start=now_us();
        place(offset);lv_refr_now(NULL);
        uint32_t took=now_us()-start;
        /* The first step also builds the neighbouring page. */
        if(offset!=-24){sum+=took;frames++;if(took>worst)worst=took;}
    }
    rest();lv_refr_now(NULL);
    *mean_us=frames?sum/frames:0;*worst_us=worst;
    return true;
}
bool home_launcher_check(char *summary,size_t capacity)
{
    if(!home.screen || home.mode!=VIEW || lv_obj_get_child_count(home.screen)!=home.child_count){
        snprintf(summary,capacity,"Open Home and close its overlays first");return false;
    }
    if(!ui_check_pointer_idle(home.pointer)){snprintf(summary,capacity,"Release the touchscreen before the check");return false;}
    layout_t *restore=malloc(sizeof(*restore));
    if(!restore){snprintf(summary,capacity,"Not enough memory for the test layout");return false;}
    *restore=home.saved;uint8_t previous=home.page;home.checking=true;
    home.saved=initial;home.page=0;repaint();
    lv_obj_update_layout(home.screen);
    /* A turn needs the neighbour visible mid-stroke, a reversed stroke must
       return to the page it started on, and a completed one must land. */
    bool left=ui_check_pointer_stroke(home.pointer,(lv_point_t){216,86},(lv_point_t){42,86}) && home.page==1 && home.mode==VIEW;
    if(home.screen)lv_obj_update_layout(home.screen);
    bool right=left && home.screen && ui_check_pointer_stroke(home.pointer,(lv_point_t){42,65},(lv_point_t){220,67}) &&
               home.page==0 && home_launcher_classic();
    if(home.screen && home.mode==VIEW)rest();
    bool followed=false,reversed=false;
    if(right && home.screen) {
        home.armed=true;home.dragging=false;home.start=(lv_point_t){230,100};home.grab=0;home.pressed=NULL;
        follow((lv_point_t){150,101},STROKE_DOWN);
        followed=home.dragging && home.offset==-80 && home.peek.obj && home.peek.page==1 &&
                 lv_obj_get_style_x(home.peek.obj,LV_PART_MAIN)==SLIDE_W-80 &&
                 lv_obj_get_style_x(home.cur.obj,LV_PART_MAIN)==-80;
        follow((lv_point_t){262,99},STROKE_DOWN);
        reversed=home.offset==32 && home.peek.obj && home.peek.page==home.saved.pages &&
                 lv_obj_get_style_x(home.peek.obj,LV_PART_MAIN)==32-SLIDE_W;
        follow((lv_point_t){236,100},STROKE_DOWN);follow((lv_point_t){236,100},STROKE_UP);
        reversed=reversed && home.page==0 && !home.offset && !home.peek.obj;
        home.armed=true;home.start=(lv_point_t){230,100};home.grab=0;
        follow((lv_point_t){50,100},STROKE_DOWN);
        reversed=reversed && home.dragging && home.offset==-180;
        follow((lv_point_t){50,100},STROKE_CANCEL);
        reversed=reversed && !home.armed && !home.dragging && !home.page && !home.offset && !home.peek.obj;
    }
    right=right && followed && reversed;
    /* A finger that rests on the page for long enough opens it for editing. */
    bool held=false;
    if(right && home.screen && home.mode==VIEW) {
        home.armed=true;home.dragging=false;home.start=(lv_point_t){160,120};home.grab=0;home.pressed=NULL;
        home.held_from=lv_tick_get()-HOLD_MS/2;
        follow((lv_point_t){161,121},STROKE_DOWN);
        held=home.armed && home.mode==VIEW;
        home.held_from=lv_tick_get()-HOLD_MS;
        follow((lv_point_t){161,121},STROKE_DOWN);
        held=held && home.mode==EDIT && home.page==0 && tap_control(EDIT_CANCEL) && home.mode==VIEW;
        if(home.screen)lv_obj_update_layout(home.screen);
    }
    right=right && held;
    /* One stroke to the right of the first page is the last page, with as many
       dots as pages; its Edit Home button opens the first page for editing. */
    bool last=right && home.screen && ui_check_pointer_stroke(home.pointer,(lv_point_t){42,65},(lv_point_t){220,67}) &&
              home.page==home.saved.pages && home.dots[home.saved.pages] && !home.dots[home.saved.pages+1] &&
              control(home.screen,OPEN_SETTINGS);
    if(home.screen && home.mode==VIEW)rest();
    bool ok=last && check_edit() && home.page==0 && tap_control(CLASSIC);
    if(home.screen)lv_obj_update_layout(home.screen);
    bool swapped=ok && home.screen && ui_check_pointer_stroke(home.pointer,(lv_point_t){72,94},(lv_point_t){230,94}) &&
        home.mode==EDIT && home.draft.tiles[0][0]==W_FOCUS && home.draft.tiles[0][1]==W_CLOCK;
    ok=swapped;
    for(unsigned i=0;ok && i<W_END-W_CLOCK;i++) {
        unsigned slot=i%TILES;
        if(i>0 && i%TILES==0)ok=tap_control(NEXT);
        ok=ok && tap_control(SLOT_BASE+slot) && tap_control(SHOW_WIDGETS) && tap_control(CHOOSE_BASE+W_CLOCK+i);
    }
    ok=ok && tap_control(EDIT_SAVE);
    unsigned rendered=0;
    for(unsigned page=0;ok && page<3;page++) {
        lv_obj_update_layout(home.screen);
        for(unsigned i=0;i<(page?TILES:2);i++) {
            lv_obj_t *value=home.cur.values[i];
            if(value && *lv_label_get_text(value) && app_tile_spaced(lv_obj_get_parent(value)))rendered++;
        }
        ok=check_previous();
    }
    ok=ok && rendered==10 && check_edit() && tap_control(SLOT_BASE) && tap_control(SHOW_APPS) &&
        tap_control(GROUP_BASE+4) && tap_control(CHOOSE_BASE+41) && tap_control(SLOT_BASE) && tap_control(MOVE) &&
        tap_control(NEXT) && tap_control(SLOT_BASE+3) && home.draft.tiles[0][3]==41 && tap_control(EDIT_SAVE);
    ok=ok && check_edit() && tap_control(SLOT_BASE+3) && tap_control(HIDE) && tap_control(EDIT_CANCEL) &&
       home.saved.tiles[0][3]==41 && check_edit() && tap_control(SLOT_BASE+3) && tap_control(HIDE) &&
       tap_control(SHOW_PAGES) && tap_control(ADD_PAGE) && home.draft.pages==4 &&
       tap_control(SHOW_PAGES) && tap_control(REMOVE_PAGE) && home.draft.pages==3 && tap_control(EDIT_SAVE);
#ifdef ESP_PLATFORM
    if(ok)ok=storage_check();
#endif
    if(!home.screen && home.launch)home.launch(1);
    home.saved=*restore;free(restore);home.mode=VIEW;home.page=previous;home.checking=false;home.message[0]=0;repaint();
    if(home.screen)lv_obj_update_layout(home.screen);
    snprintf(summary,capacity,"%s / swipe L=%d R=%d follow=%d reverse=%d hold=%d last=%d drag=%d / %u widgets / app move, hide, cancel, pages and layout",
             ok?"passed":"failed",left,right,followed,reversed,held,last,swapped,rendered);
    return ok;
}
