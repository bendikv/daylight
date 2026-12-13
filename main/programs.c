#include "programs.h"
#include "lang.h"
#include "settings.h"
#include "worker.h"
#include "kit.h"
#include "apps.h"
#include "calculator_page.h"
#include "app_icons.h"
#include <limits.h>
#include "file_tools_ui.h"
#include "library.h"
#include "browser.h"
#include "voice_shortcut_app.h"
#include "guest_app.h"
#include "pixel_font.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "memos.h"
#endif

enum { SAMPLE_COUNT=32, LAP_COUNT=16, TIMERS=3 };
typedef struct {uint32_t t;int heap,psram,battery;power_source_t source;charge_state_t charge;
#ifdef CONFIG_DAYLIGHT_EMODOT
    int battery_mv;
#endif
} sample_t;
typedef struct {char name[20];unsigned seconds;uint64_t end, paused_ms;bool done;} countdown_t;
static struct {
    sample_t samples[SAMPLE_COUNT]; unsigned next, count, low_internal, low_psram, last_frame_ms, slowest_frame_ms;
    uint32_t last_sample; bool sampled;
    uint64_t elapsed,started,laps[LAP_COUNT];unsigned lap_count;
    countdown_t timers[TIMERS];
    char favorites[101];bool favorites_loaded;
    unsigned active, slot;bool pinned, editing, total_laps, external_memory;
    enum { DASHBOARD, MONITOR_LOG, TIMER_SETUP, WATCH_RESET } panel;
    enum { QUERY_FIELD, NAME_FIELD, DURATION_FIELD } field;
    char timer_name[20];
    unsigned timer_seconds;
    char query[40],notice[96];
    unsigned search_serial,sd_count;
    char sd_titles[5][49],sd_ids[5][64];
    lv_obj_t *parent,*input,*live,*finder_list,*reading,*source,*trend;
    int finder_scroll;
    lv_timer_t *clock;
    program_data_t data;
    program_form_t form;
    void (*launch)(uint8_t);
} p;
static uint64_t now_ms(void)
{
#ifdef ESP_PLATFORM
    return (uint64_t)esp_timer_get_time()/1000;
#else
    return lv_tick_get();
#endif
}
static bool blob(const char *key,void *value,size_t size,bool save)
{
    return save?settings_write("dl_programs",key,value,size):settings_read("dl_programs",key,value,size);
}
static void display(void);
static void action(int code);
static void time_text(char *s,size_t size,uint64_t ms,bool tenths)
{
    unsigned long long secs=ms/1000;
    if(tenths) snprintf(s,size,"%02llu:%02llu:%02llu.%u",secs/3600,secs/60%60,secs%60,(unsigned)(ms/100%10));
    else snprintf(s,size,"%02llu:%02llu:%02llu",secs/3600,secs/60%60,secs%60);
}
static void set_text(lv_obj_t *o,const char *s)
{
    if(o && strcmp(lv_label_get_text(o),s))lv_label_set_text(o,s);
}
static void update_live(void)
{
    uint64_t now=now_ms(); char text[192];
    if(p.active==14)time_text(text,sizeof(text),p.elapsed+(p.started?now-p.started:0),true);
    else if(p.active==15){
        countdown_t *t=&p.timers[p.slot];
        if(t->done) time_text(text,sizeof(text),0,false);
        else {
            uint64_t remain=t->end?(t->end>now?t->end-now:0):t->paused_ms?t->paused_ms:t->seconds*1000ULL;
            time_text(text,sizeof(text),remain+999,false);
        }
    } else return;
    set_text(p.live,text);
}
static void tick(lv_timer_t *timer)
{
    (void)timer;
    if(!p.editing && p.panel==DASHBOARD)update_live();
}
static lv_obj_t *button(int x,int y,int w,const char *text,int command)
{
    return ft_button(p.parent,x,y,w,39,text,command,action);
}
static void disable(lv_obj_t *obj,bool disabled)
{
    if(disabled && obj){
        lv_obj_add_state(obj,LV_STATE_DISABLED);
        lv_obj_set_style_opa(obj,LV_OPA_40,LV_STATE_DISABLED);
    }
}
static void calculator_save(void)
{
    blob(p.active==41?"calc":"units",&p.data,sizeof(p.data),true);
}
static bool parse_duration(const char *s,unsigned *seconds)
{
    unsigned parts[3]={0};
    int fields=0;
    while(fields<3){
        if(!isdigit((unsigned char)*s))return false;
        unsigned v=0;
        do {
            v=v*10u+(unsigned)(*s++-'0');
            if(v>86400)return false;
        }while(isdigit((unsigned char)*s));
        parts[fields++]=v;
        if(*s!=':')break;
        s++;
        if(!*s || fields==3)return false;
    }
    if(*s)return false;
    unsigned total=parts[0];
    for(int i=1;i<fields;i++){
        if(parts[i]>59)return false;
        total=total*60u+parts[i];
    }
    if(total<1 || total>86400)return false;
    *seconds=total;return true;
}
static bool contains(const char *haystack,const char *needle) { return lang_contains(haystack,needle); }
/* App Finder accepts everyday tasks as well as the app or category name. */
static bool finder_match(unsigned id,const char *query)
{
    static const char *const terms[81] = {
        [1]=N_("launcher widgets dashboard shortcuts"), [2]=N_("brightness volume sound display"),
        [3]=N_("search favorites pins"), [5]=N_("battery charge charger usb source"),
        [6]=N_("ram psram heap performance memory"), [11]=N_("time hours minutes"),
        [12]=N_("wake up reminder"), [13]=N_("pomodoro break work concentrate"),
        [14]=N_("laps splits race elapsed"), [15]=N_("kitchen tea cooking countdown"),
        [21]=N_("folder browse copy rename move trash"), [22]=N_("card storage eject"),
        [23]=N_("custom wasm run package"), [24]=N_("write edit text document"),
        [27]=N_("verify hash checksum sha256"), [30]=N_("ebook reading bookmark"),
        [31]=N_("todo checklist priority errands groceries shopping"), [32]=N_("trip travel luggage kit"),
        [33]=N_("money spending cost budget"), [41]=N_("math arithmetic calculate"),
        [42]=N_("convert units distance length weight temperature"), [51]=N_("record recorder voice memo microphone"),
        [52]=N_("music wav playback"), [53]=N_("music rhythm beat bpm tempo"),
        [58]=N_("image picture photo jpeg bitmap"), [59]=N_("draw art paint sprite"),
        [71]=N_("wifi wireless hotspot password network"), [72]=N_("internet online dns https"),
        [73]=N_("ble wireless pair pairing sensor beacon nearby phone link"),
        [BROWSER_APP_ID]=N_("web internet search website bookmarks offline pages"),
        [VOICE_SHORTCUT_APP_ID]=N_("voice command teach phrase launch offline"),
        [76]=N_("share transfer upload download phone"), [80]=N_("ntp timezone sync time")
    };
    while(*query){
        while(isspace((unsigned char)*query))query++;
        if(!*query)break;
        char word[40];
        size_t n=0;
        while(*query && !isspace((unsigned char)*query)){
            if(n+1>=sizeof(word))return false;
            word[n++]=*query++;
        }
        word[n]=0;
        if(!contains(library_name(id),word) && !contains(library_name_english(id),word) && !contains(library_group(id),word) &&
           !(id<81 && terms[id] && (contains(tr(terms[id]),word) || contains(terms[id],word))))return false;
    }
    return true;
}
typedef struct {
    unsigned serial,count;
    char query[40],titles[5][49],ids[5][64];
} search_job_t;
/* Keep catalog order among equally good matches. Compare English names as
   well, so switching the interface language doesn't hide a known app. */
static unsigned finder_rank(unsigned id,const char *query)
{
    if(!*query)return 1;
    const char *name=library_name(id), *english=library_name_english(id);
    if(!lang_compare(name,query) || !lang_compare(english,query))return 1;
    if(contains(name,query) || contains(english,query))return 2;
    return finder_match(id,query)?3:0;
}
static void find_packages(void *arg)
{
    search_job_t *job=arg;
    job->count=guest_search(job->query,job->titles,job->ids,5);
}
static void packages_ready(void *arg)
{
    search_job_t *job=arg;
    if(p.active!=3 || p.search_serial!=job->serial)return;
    memcpy(p.sd_titles,job->titles,sizeof(p.sd_titles));
    memcpy(p.sd_ids,job->ids,sizeof(p.sd_ids));
    p.sd_count=job->count;
    if(!p.editing && !p.pinned && p.sd_count){
        p.finder_scroll=p.finder_list?lv_obj_get_scroll_y(p.finder_list):0;
        display();
    }
}
static void search_sd(void)
{
    p.sd_count=0;p.search_serial++;
    search_job_t *job=calloc(1,sizeof(*job));
    if(!job)return;
    job->serial=p.search_serial;
    snprintf(job->query,sizeof(job->query),"%s",p.query);
    if(!worker_submit(&p,job,find_packages,packages_ready))free(job);
}
static void finder(void)
{
    button(6,1,*p.query?138:193,*p.query?p.query:tr("Search apps"),1);
    if(*p.query)button(149,1,50,tr("Clear"),3);
    lv_obj_t *fav=button(204,1,110,p.pinned?tr("Show all"):tr("Favorites"),2);
    if(p.pinned)lv_obj_set_style_bg_color(fav,lv_color_hex(KIT_ROYAL),0);
    lv_obj_t *list=ft_scroll(p.parent,44,152);
    p.finder_list=list;
    uint8_t ids[100],rank[101]={0};
    unsigned apps=0;
    for(unsigned id=1;id<=100;id++)
        if(library_available(id) && (!p.pinned || p.favorites[id]))rank[id]=finder_rank(id,p.query);
    unsigned bands=p.query[0]?3:1;
    for(unsigned band=1;band<=bands;band++)
        for(unsigned id=1;id<=100;id++)
            if(rank[id]==band)ids[apps++]=(uint8_t)id;
    unsigned y=apps+(p.pinned?0:p.sd_count);
    /* Only the rows near the window are built; scrolling hands them on. */
    kit_rows_t rows=kit_rows(list,y,42,p.finder_scroll,display);
    for(unsigned n=0;n<rows.count;n++){
        unsigned i;
        lv_obj_t *box=kit_row(&rows,n,&i);
        if(i>=apps){
            char sd_name[58];snprintf(sd_name,sizeof(sd_name),"SD / %s",p.sd_titles[i-apps]);
            ft_button(box,1,0,298,38,sd_name,500+(int)(i-apps),action);
            continue;
        }
        unsigned id=ids[i];
        lv_obj_t *row=ft_button(box,1,0,231,39,library_name(id),100+(int)id,action);
        lv_obj_t *name=lv_obj_get_child(row,0);
        lv_obj_set_width(name,197);
        lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_LEFT,0);
        lv_obj_align(name,LV_ALIGN_LEFT_MID,29,0);
        app_icon_create(row,id,7,11,1);
        lv_obj_t *pin=ft_button(box,237,0,63,39,p.favorites[id]?tr("Unpin"):tr("Pin"),300+(int)id,action);
        if(p.favorites[id])lv_obj_set_style_bg_color(pin,lv_color_hex(KIT_DEEP),0);
    }
    if(!y)ft_text(list,6,8,280,p.pinned && !p.query[0]?tr("No favorites yet. Tap Show all, then Pin beside an app."):tr("No matching apps. Try a shorter name."),true);
}
static void power_summary(char *out, size_t n, sample_t s)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    const char *name = s.source == POWER_USB ? "USB" : tr("Battery");
    int cv = (s.battery_mv+5)/10;
    if (cv > 0) snprintf(out,n,"%s / ~%d.%02d V",name,cv/100,cv%100);
    else snprintf(out,n,"%s",s.source == POWER_USB ? tr("USB power") : tr("Battery estimate"));
#else
    snprintf(out,n,"%s / %s",tr(power_source_name(s.source)),tr(charge_state_name(s.charge)));
#endif
}
static void update_readings(void)
{
    if(!p.count || !p.reading)return;
    sample_t last=p.samples[(p.next+SAMPLE_COUNT-1)%SAMPLE_COUNT];
    bool power=p.active==5;
    char summary[100];
    if(power){
        if(last.battery>=0)kit_battery_text(summary,sizeof(summary),last.battery);
        else snprintf(summary,sizeof(summary),"%s",tr("Gauge unavailable"));
    }else snprintf(summary,sizeof(summary),tr("%d KiB"),p.external_memory?last.psram:last.heap);
    bool numeric = last.battery >= 0;
#ifdef CONFIG_DAYLIGHT_EMODOT
    numeric = last.battery >= 5;
#endif
    const lv_font_t *reading_font=power && !numeric?KIT_BODY:&day_pixel_timer;
    if(lv_obj_get_style_text_font(p.reading,0)!=reading_font)
        lv_obj_set_style_text_font(p.reading,reading_font,0);
    set_text(p.reading,summary);
    if(power)power_summary(summary,sizeof(summary),last);
    else snprintf(summary,sizeof(summary),tr("Low %u KiB / frame %u ms"),p.external_memory ? p.low_psram : p.low_internal,p.last_frame_ms);
    set_text(p.source,summary);
    sample_t oldest=p.samples[(p.next+SAMPLE_COUNT-p.count)%SAMPLE_COUNT];
    unsigned span=last.t-oldest.t;
    char elapsed[32];
    if(span<60)snprintf(elapsed,sizeof(elapsed),tr("%u s"),span);
    else snprintf(elapsed,sizeof(elapsed),tr("%u min %u s"),span/60,span%60);
    if(power){
        if(!span || last.battery<0 || oldest.battery<0)
            snprintf(summary,sizeof(summary),"%s",tr("Collecting battery trend"));
        else if(last.battery==oldest.battery)
            snprintf(summary,sizeof(summary),tr("Level steady over %s"),elapsed);
        else snprintf(summary,sizeof(summary),tr("%+d percentage points over %s"),last.battery-oldest.battery,elapsed);
    } else {
        int delta=p.external_memory?last.psram-oldest.psram:last.heap-oldest.heap;
        snprintf(summary,sizeof(summary),tr("%+d KiB over %s / worst frame %u ms"),delta,elapsed,p.slowest_frame_ms);
    }
    set_text(p.trend,summary);
}

static void monitor(void)
{
    bool power=p.active==5;
    char summary[100];
    if(p.panel==MONITOR_LOG) {
        ft_heading(p.parent,9,8,196,power?tr("Power history"):tr("Memory history"));
        button(226,1,87,tr("Live"),8);
        lv_obj_t *list=ft_scroll(p.parent,45,148);
        int y=0;
        for(unsigned off=0;off<p.count;off++){
            sample_t s=p.samples[(p.next+SAMPLE_COUNT-1-off)%SAMPLE_COUNT];
            if(power && off>0){
                sample_t newer=p.samples[(p.next+SAMPLE_COUNT-off)%SAMPLE_COUNT];
                if(s.battery==newer.battery && s.source==newer.source && s.charge==newer.charge)continue;
            }
            if(power){
                char pct[48];snprintf(pct,sizeof(pct),"%s",tr("Gauge unknown"));
                if(s.battery>=0)kit_battery_text(pct,sizeof(pct),s.battery);
                char detail[48];power_summary(detail,sizeof(detail),s);
                snprintf(summary,sizeof(summary),"%s / %s",pct,detail);
            }else snprintf(summary,sizeof(summary),tr("Internal %d KiB / PSRAM %d KiB"),s.heap,s.psram);
            ft_text(list,5,y,295,summary,false);
            unsigned age = p.last_sample - s.t;
            if (!age) snprintf(summary, sizeof(summary), "%s", tr("Latest reading"));
            else if (age < 60) snprintf(summary, sizeof(summary), tr("%u s earlier"), age);
            else snprintf(summary, sizeof(summary), tr("%u min earlier"), age / 60);
            ft_text(list,5,y+15,295,summary,false);y+=38;
        }
        return;
    }
    lv_obj_t *hero=ft_card(p.parent,8,2,304,72);
    ft_text(hero,12,8,273,power?tr("BATTERY"):p.external_memory?tr("EXTERNAL MEMORY FREE"):tr("INTERNAL MEMORY FREE"),false);
    p.reading=ft_heading(hero,11,28,276,tr("Waiting for a reading"));
    lv_obj_set_style_text_font(p.reading,&day_pixel_title,0);
    p.source=ft_heading(p.parent,10,85,302,"");
    p.trend=ft_text(p.parent,11,111,300,"",true);
    update_readings();
    if(power)button(8,148,304,tr("Power history"),8);
    else {
        button(8,148,160,tr("Memory history"),8);
        button(174,148,138,p.external_memory?tr("Internal RAM"):"PSRAM",9);
    }
}
static void watch(void)
{
    if(p.panel==WATCH_RESET){
        ft_heading(p.parent,10,12,300,tr("Reset stopwatch?"));
        ft_text(p.parent,10,51,298,tr("Elapsed time and recorded laps will be cleared."),true);
        button(7,142,147,tr("Keep laps"),7);button(161,142,151,tr("Reset"),5);return;
    }
    lv_obj_t *hero=ft_card(p.parent,8,1,304,54);
    p.live=ft_heading(hero,10,8,220,"");
    lv_obj_t *split=ft_button(hero,218,6,80,39,p.total_laps?tr("Totals"):tr("Splits"),6,action);
    lv_obj_set_style_bg_color(split,lv_color_hex(KIT_DEEP),0);
    lv_obj_set_style_text_font(p.live,&day_pixel_timer,0); update_live();
    /* Pause and Lap consume most of the width while timing. Reset stays
       separate and requires the existing confirmation. */
    ft_primary(p.parent,7,60,116,47,p.started?tr("Pause"):p.elapsed?tr("Resume"):tr("Start"),1,action);
    disable(ft_button(p.parent,128,60,106,47,tr("Lap"),2,action),!p.started || p.lap_count==LAP_COUNT);
    disable(ft_button(p.parent,239,60,74,47,tr("Reset"),3,action),p.started || !p.elapsed);
    lv_obj_t *list=ft_scroll(p.parent,113,81);
    if(!p.lap_count){ft_text(list,5,6,294,p.started?tr("Tap Lap to save a split."):tr("Start to time your first lap."),true);return;}
    uint64_t best=UINT64_MAX,worst=0;
    for(unsigned i=0;i<p.lap_count;i++){
        uint64_t lap=p.laps[i]-(i?p.laps[i-1]:0);
        if(lap<best)best=lap;
        if(lap>worst)worst=lap;
    }
    for(int i=(int)p.lap_count-1;i>=0;i--){
        uint64_t lap=p.laps[i]-(i?p.laps[i-1]:0);
        char t[32],line[112];time_text(t,sizeof(t),p.total_laps?p.laps[i]:lap,true);
        snprintf(line,sizeof(line),tr("Lap %d   %s   %s"),i+1,t,p.total_laps?tr("Total"):lap==best?tr("Fastest"):lap==worst?tr("Slowest"):"");
        ft_text(list,4,(p.lap_count-1-i)*22,294,line,false);
    }
}
static void countdown(void)
{
    countdown_t *t=&p.timers[p.slot];
    char label[40];
    if(p.panel==TIMER_SETUP){
        ft_text(p.parent,9,4,133,tr("NAME"),false);
        button(8,20,304,p.timer_name,20);
        ft_text(p.parent,9,69,300,tr("DURATION    HOURS : MINUTES : SECONDS"),false);
        time_text(label,sizeof(label),1000ULL*p.timer_seconds,false);
        ft_button(p.parent,8,78,304,30,label,21,action);
        const char *const presets[]={tr("1 min"),tr("5 min"),tr("15 min")};
        for(int i=0;i<3;i++)ft_button(p.parent,8+i*103,111,98,30,presets[i],30+i,action);
        ft_primary(p.parent,8,145,146,41,tr("Save timer"),22,action);button(164,146,148,tr("Cancel"),7);
        return;
    }
    for(unsigned i=0;i<TIMERS;i++){
        countdown_t *slot=&p.timers[i];
        lv_obj_t *b=ft_button(p.parent,6+104*i,1,100,46,slot->name,10+i,action);
        lv_obj_align(lv_obj_get_child(b,0),LV_ALIGN_TOP_MID,0,4);
        const char *status=slot->end?tr("Counting down"):slot->paused_ms?tr("Paused"):slot->done?tr("Done"):tr("Ready");
        lv_obj_t *state=kit_fitted(b,3,29,94,status,KIT_SMALL,slot->done?KIT_YELLOW:KIT_PAPER);
        lv_obj_set_style_text_align(state,LV_TEXT_ALIGN_CENTER,0);
        if(i==p.slot)lv_obj_set_style_bg_color(b,lv_color_hex(KIT_ROYAL),0);
    }
    lv_obj_t *hero=ft_card(p.parent,8,50,304,67);
    ft_text(hero,9,6,270,t->end?tr("COUNTING DOWN"):t->paused_ms?tr("PAUSED"):t->done?tr("FINISHED"):tr("DURATION"),false);
    p.live=ft_heading(hero,9,25,289,"");
    lv_obj_set_style_text_font(p.live,&day_pixel_timer,0);update_live();
    ft_primary(p.parent,8,138,149,46,t->end?tr("Pause"):t->paused_ms?tr("Resume"):t->done?tr("Dismiss"):tr("Start"),1,action);
    if(t->end)button(164,141,148,tr("+1 min"),24);
    else button(164,141,148,t->paused_ms?tr("Reset"):tr("Edit timer"),2);
}
/* The same list keeps its place; a new search, filter or panel starts at the top. */
static uint32_t display_key(void)
{
    if(p.editing)return KIT_FRESH;
    uint32_t key=kit_key(0,p.active<<8|(unsigned)p.panel<<1|(unsigned)p.pinned);
    return kit_key_text(key,p.query);
}
static void display_page(void)
{
    if(!p.parent)return;
    p.live=NULL;p.input=NULL;p.finder_list=NULL;p.reading=p.source=p.trend=NULL;ft_canvas(p.parent);
    if(p.editing) {
        char buf[40];time_text(buf,sizeof(buf),1000ULL*p.timer_seconds,false);
        const char *title=p.field==QUERY_FIELD?tr("Find app"):p.field==NAME_FIELD?tr("Timer name"):tr("Duration M:SS");
        const char *value=p.field==QUERY_FIELD?p.query:p.field==NAME_FIELD?p.timer_name:buf;
        p.input=ft_keyboard(p.parent,(keyboard_t){.title=title,.value=value,.limit=p.field==NAME_FIELD?19:39,
            .accept=p.field==QUERY_FIELD?tr("Search"):tr("Use"),
            .kind=p.field==QUERY_FIELD||p.field==NAME_FIELD?KEYS_TEXT:KEYS_TIME},action,90,91);
        return;
    }
    if(p.active==3)finder();
    else if(p.active==5 || p.active==6)monitor();
    else if(p.active==14)watch();
    else if(p.active==15)countdown();
}
static void display(void)
{
    if(!p.parent)return;
    kit_begin(p.parent,display_key());
    display_page();
    kit_end(p.parent);
    if(p.clock){
        bool running=p.active==14?p.started!=0:p.timers[p.slot].end!=0;
        if(running && !p.editing && p.panel==DASHBOARD)lv_timer_resume(p.clock);
        else lv_timer_pause(p.clock);
    }
}

static void action(int code)
{
    if(code==91){p.editing=false;display();return;}
    if(code==90 && p.input){
        const char *text=lv_textarea_get_text(p.input);
        if(p.active==3){p.finder_scroll=0;snprintf(p.query,sizeof(p.query),"%s",text);search_sd();}
        else if(p.field==NAME_FIELD){
            if(!*text || strlen(text)>=sizeof(p.timer_name)){
                keyboard_message(tr("Use a short name")); return;
            }
            snprintf(p.timer_name,sizeof(p.timer_name),"%s",text);
        } else if(!parse_duration(text,&p.timer_seconds)){
            keyboard_message(tr("Use M:SS or seconds")); return;
        }
        p.editing=false;display();return;
    }
    if(p.active==3){
        if(code==1){p.field=QUERY_FIELD;p.editing=true;}
        else if(code==2){p.pinned=!p.pinned;p.finder_scroll=0;}
        else if(code==3){p.finder_scroll=0;p.query[0]=0;search_sd();}
        else if(code>=301&&code<=400){int id=code-300;p.finder_scroll=p.finder_list?lv_obj_get_scroll_y(p.finder_list):0;p.favorites[id]=!p.favorites[id];blob("pins",p.favorites,sizeof(p.favorites),true);}
        else if(code>=500 && (unsigned)(code-500)<p.sd_count){guest_select_on_open(p.sd_ids[code-500]);p.launch(23);return;}
        else if(code>=101&&code<=200){p.launch(code-100);return;}
    } else if(p.active==14){
        uint64_t now=now_ms();
        if(code==1){if(p.started){p.elapsed+=now-p.started;p.started=0;}else p.started=now;}
        if(code==2 && p.started && p.lap_count<LAP_COUNT)p.laps[p.lap_count++]=p.elapsed+now-p.started;
        if(code==3 && !p.started)p.panel=WATCH_RESET;
        if(code==5 && p.panel==WATCH_RESET){p.elapsed=0;p.lap_count=0;p.panel=DASHBOARD;}
        if(code==6)p.total_laps=!p.total_laps;
        if(code==7)p.panel=DASHBOARD;
    } else if(p.active==15){
        countdown_t *t=&p.timers[p.slot];
        if(code>=10 && code<10+TIMERS)p.slot=code-10;
        else if(code==1){
            uint64_t now=now_ms();
            if(t->end){t->paused_ms=t->end>now?t->end-now:0;t->done=!t->paused_ms;t->end=0;}
            else if(t->done)t->done=false;
            else{t->end=now+(t->paused_ms?t->paused_ms:t->seconds*1000ULL);t->paused_ms=0;}
        } else if(code==2 && !t->end){
            if(t->paused_ms)t->paused_ms=0;
            else {snprintf(p.timer_name,sizeof(p.timer_name),"%s",t->name);
                  p.timer_seconds=t->seconds;p.panel=TIMER_SETUP;}
        } else if(code==7)p.panel=DASHBOARD;
        else if(code==24 && t->end){
            uint64_t now=now_ms();
            if(t->end>now && t->end-now<=86340000)t->end+=60000;
        } else if(code>=30 && code<=32 && p.panel==TIMER_SETUP){
            const unsigned durations[]={60,300,900};
            p.timer_seconds=durations[code-30];
        }
        else if(code==20 || code==21){p.field=code==20?NAME_FIELD:DURATION_FIELD;p.editing=true;}
        else if(code==22){
            snprintf(t->name,sizeof(t->name),"%s",p.timer_name);t->seconds=p.timer_seconds;t->done=false;
            char key[16],saved[48]={0};snprintf(key,sizeof(key),"timer%u",p.slot);
            snprintf(saved,sizeof(saved),"%s %u",t->name,t->seconds);blob(key,saved,sizeof(saved),true);
            p.panel=DASHBOARD;
        }
    } else if(p.active==6 && code==9){
        p.external_memory=!p.external_memory;
    } else if((p.active==5 || p.active==6) && code==8){
        p.panel=p.panel==MONITOR_LOG?DASHBOARD:MONITOR_LOG;
    }
    display();
}
bool programs_available(unsigned id)
{
    return id==3 || id==5 || id==6 || id==14 || id==15 || id==41 || id==42;
}
void programs_open(unsigned id,lv_obj_t *parent,void (*launch)(uint8_t))
{
    p.active=id;p.parent=parent;p.launch=launch;p.editing=false;p.panel=DASHBOARD;p.notice[0]=0;
    if(!p.favorites_loaded){
        blob("pins",p.favorites,sizeof(p.favorites),false);p.favorites_loaded=true;
        const char *const defaults[]={tr("Tea"),tr("Oven"),tr("Break")};
        for(unsigned i=0;i<TIMERS;i++){
            countdown_t *t=&p.timers[i];snprintf(t->name,sizeof(t->name),"%s",defaults[i]);t->seconds=60*(1+i);
            char key[16],saved[48]={0};snprintf(key,sizeof(key),"timer%u",i);
            if(blob(key,saved,sizeof(saved),false)){
                saved[sizeof(saved)-1]=0;char *space=strrchr(saved,' ');
                if(space && (size_t)(space-saved)<sizeof(t->name) && space>saved){
                    unsigned n=strtoul(space+1,NULL,10);if(n && n<=86400){*space=0;strcpy(t->name,saved);t->seconds=n;}
                }
            }
        }
    }
    if(id==3)search_sd();
    if(calculators_form(id,&p.form)){
        memset(&p.data,0,sizeof(p.data));
        if(!blob(id==41?"calc":"units",&p.data,sizeof(p.data),false))snprintf(p.data.text,sizeof(p.data.text),"%s",id==41?"":p.form.example);
        p.data.text[sizeof(p.data.text)-1]=0;p.data.result[sizeof(p.data.result)-1]=0;
        calculator_page_open(id,parent,&p.data,calculator_save);
        return;
    }
    if(id==14 || id==15)p.clock=lv_timer_create(tick,id==14?100:500,NULL);
    display();
}
bool programs_back(void)
{
    if(p.active==41 || p.active==42)return calculator_page_back();
    if(p.editing){action(91);return true;}
    if(p.panel!=DASHBOARD){p.panel=DASHBOARD;display();return true;}
    return false;
}
void programs_close(void)
{
    worker_cancel(&p);
    calculator_page_close();
    if(p.clock)lv_timer_delete(p.clock);
    p.clock=NULL;p.parent=NULL;p.live=NULL;p.input=NULL;p.active=0;p.editing=false;
}
uint64_t programs_next_countdown(void)
{
    uint64_t first=0;
    for (unsigned i = 0; i < TIMERS; ++i) {
        uint64_t end=p.timers[i].end;
        if(end && (!first || end<first))first=end;
    }
    return first;
}
bool programs_timer_active(void)
{
    return p.started || programs_next_countdown();
}

void programs_update(const view_t *v)
{
    uint64_t now=now_ms();
    for(unsigned i=0;i<TIMERS;i++)if(p.timers[i].end && now>=p.timers[i].end){
        p.timers[i].done=true;p.timers[i].end=0;
#ifdef ESP_PLATFORM
        memos_chime();
#endif
        if(p.active==15 && !p.editing)display();
    }
    if(p.sampled && v->uptime_seconds-p.last_sample<5)return;
    p.sampled=true;p.last_sample=v->uptime_seconds;
    int psram=0;
#ifdef ESP_PLATFORM
    psram=heap_caps_get_free_size(MALLOC_CAP_SPIRAM)/1024;
#endif
    p.samples[p.next]=(sample_t){v->uptime_seconds,v->heap_kb,psram,v->power.battery_pct,v->power.source,v->power.charge,
#ifdef CONFIG_DAYLIGHT_EMODOT
        v->power.battery_mv,
#endif
    };
    p.next=(p.next+1)%SAMPLE_COUNT;if(p.count<SAMPLE_COUNT)p.count++;
    if (v->heap_kb > 0 && (!p.low_internal || (unsigned)v->heap_kb < p.low_internal)) p.low_internal = v->heap_kb;
    if (psram > 0 && (!p.low_psram || (unsigned)psram < p.low_psram)) p.low_psram = psram;
    if((p.active==5 || p.active==6) && p.panel==DASHBOARD)update_readings();
}
bool programs_selftest(char *out,size_t size)
{
    unsigned seconds=0;
    if(!parse_duration("1:30",&seconds) || seconds!=90 || parse_duration("2:99",&seconds) ||
       parse_duration("0",&seconds) || parse_duration("24:00:01",&seconds)){
        snprintf(out,size,"Duration validation failed");return false;
    }
    if (finder_rank(11,"clock")!=1 || finder_rank(80,"clock")!=2 || finder_rank(51,"recorder")!=3 ||
        !finder_match(51, "voice recorder") || !finder_match(5, " USB battery ") || finder_match(72, "battery") ||
        !finder_match(73, "pair sensor") || finder_match(73, "hotspot") ||
        !library_available(BROWSER_APP_ID) || !finder_match(BROWSER_APP_ID, "web bookmarks") || !finder_match(VOICE_SHORTCUT_APP_ID, "voice command")) {
        snprintf(out, size, "App Finder keyword checks failed");
        return false;
    }
    return calculators_selftest(out,size);
}

void programs_frame(unsigned elapsed_ms)
{
    if(elapsed_ms){p.last_frame_ms=elapsed_ms;if(elapsed_ms>p.slowest_frame_ms)p.slowest_frame_ms=elapsed_ms;}
}

/* The stopwatch and the timers redraw several times a second, and lose nothing by closing. */
static bool programs_keep(void) { return p.active != 14 && p.active != 15; }
const app_host_t programs_host = {.serves = programs_available, .open = programs_open, .close = programs_close, .back = programs_back, .keep = programs_keep, .jobs = &p};
