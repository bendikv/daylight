#include "instruments_internal.h"
#include "worker.h"
#include "kit.h"
#include "file_tools_ui.h"
#include "pixel_font.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum { PLAY=1, PREVIOUS, NEXT, SEEK, QUEUE, BPM_DOWN, BPM_UP, METER, TAP, CLICK, BROWSE, STEP };
static struct {
    unsigned id;
    lv_obj_t *parent, *main, *info, *slider, *beat[8], *key[STEP+1];
    lv_timer_t *timer;
    char path[256], notice[80], resume_key[16];
    int bpm, meter;
    uint32_t generation,duration,resume,origin,tap;
    bool running,was_active,queue,sound,loading,fine;
} ui;
static struct { char path[256];uint32_t generation; } last_track;
static atomic_uint selection;
typedef struct {
    char path[256];
    uint32_t generation,duration;
    unsigned serial;
    int direction;
    bool autoplay,wrap;
} metadata_t;

static void refresh(lv_timer_t *timer);
static bool play(void)
{
    ui.was_active=instrument_audio_start(ui.id,ui.path,ui.generation,ui.resume,ui.bpm,ui.meter);
    return ui.was_active;
}
static bool current(unsigned token) { return atomic_load(&selection)==token; }
static void read_metadata(void *ptr)
{
    metadata_t *job=ptr;
    if(job->direction) {
        char old[sizeof(job->path)];
        snprintf(old,sizeof(old),"%s",job->path);
        if(!instrument_find_file("WAV",old,job->direction,job->path,sizeof(job->path),
                                 &job->generation,current,job->serial)) return;
        job->wrap = strcmp(job->path,old)<=0;
    }
    if(!current(job->serial) || !job->path[0] || !instrument_read_begin(job->path,job->generation)) return;
    instrument_wav_t wav;
    if(instrument_wav_open(job->path,&wav)) {
        job->duration=(uint64_t)wav.bytes*1000/(2*wav.channels*wav.rate);
        fclose(wav.file);
    }
    instrument_read_end(job->path,job->generation);
}
static void selected(void *ptr)
{
    metadata_t *job=ptr;
    if(!current(job->serial) || ui.id!=52) return;
    ui.loading=false;
    snprintf(ui.path,sizeof(ui.path),"%s",job->path);
    ui.duration=job->duration;
    ui.generation=job->generation;
    unsigned hash=2166136261u;
    for(const char *p=ui.path;*p;p++) hash=(hash^(unsigned char)*p)*16777619u;
    snprintf(ui.resume_key,sizeof(ui.resume_key),"w%08x",hash);
    ui.resume=(uint32_t)instrument_load_int(ui.resume_key,0);
    if(ui.resume>=ui.duration) ui.resume=0;
    ui.notice[0]=0;
    if(!ui.path[0]) strcpy(ui.notice,"Browse Internal or SD for a WAV file");
    else if(!ui.duration) strcpy(ui.notice,"Use 16-bit PCM WAV, 8-48 kHz");
    else{
        snprintf(last_track.path,sizeof(last_track.path),"%s",ui.path);
        last_track.generation=ui.generation;
        if(job->autoplay && !job->wrap) ui.running=play();
    }
    refresh(NULL);
}
static void select_file(const char *path,uint32_t generation,int direction,bool autoplay)
{
    metadata_t *job=calloc(1,sizeof(*job));
    if(!job){strcpy(ui.notice,"Not enough memory to open the file");return;}
    snprintf(job->path,sizeof(job->path),"%s",path);
    job->generation=generation; job->direction=direction; job->autoplay=autoplay;
    job->serial=atomic_fetch_add(&selection,1)+1;
    ui.loading=true;
    strcpy(ui.notice,"Opening WAV...");
    if(!worker_submit(&ui,job,read_metadata,selected)) {
        free(job);ui.loading=false;strcpy(ui.notice,"Could not start file browser");
    }
}
static void from_browser(const char *path,uint32_t gen){select_file(path,gen,0,false);refresh(NULL);}
static void label(lv_obj_t *l,const char *s)
{
    if(l && strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s);
}
static void key(int id,const char *s,bool disabled)
{
    lv_obj_t *b=ui.key[id];
    if(!b)return;
    label(lv_obj_get_child(b,0),s);
    lv_obj_set_state(b,LV_STATE_DISABLED,disabled);
}
static void refresh(lv_timer_t *timer)
{
    (void)timer;
    instrument_audio_status_t a=instrument_audio_status();
    char big[100],small[128];
    if(ui.was_active && !a.active){
        ui.was_active=false;
        if(a.failed && ui.running)strcpy(ui.notice,ui.id==53?"Visual beats / speaker busy":"Could not play the WAV file");
        if(ui.id==52 && ui.running){
            ui.running=false;
            if(a.finished && !a.failed){
                ui.resume=0;instrument_save_int(ui.resume_key,0);
                if(ui.queue)select_file(ui.path,ui.generation,1,true);
            }
        }
    }
    if(ui.id==52){
        const char *file=strrchr(ui.path,'/');
        snprintf(big,sizeof(big),"%s",file?file+1:"Choose a WAV file");
        uint32_t pos=a.active && ui.running?a.elapsed:ui.resume;
        if(lv_obj_has_state(ui.slider,LV_STATE_PRESSED))
            pos=(uint64_t)lv_slider_get_value(ui.slider)*ui.duration/1000;
        else lv_slider_set_value(ui.slider,ui.duration?(uint64_t)pos*1000/ui.duration:0,LV_ANIM_OFF);
        snprintf(small,sizeof(small),"%lu / %lu s    Queue %s",(unsigned long)(pos/1000),
                 (unsigned long)((ui.duration+999)/1000),ui.queue?"on":"off");
        if(!ui.duration && !ui.notice[0])strcpy(small,"Browse Internal or SD to select a recording.");
        lv_obj_set_state(ui.slider,LV_STATE_DISABLED,!ui.duration || ui.loading || a.active);
        key(PLAY,ui.running?"Pause":ui.resume?"Resume":"Play",!ui.duration || ui.loading || (a.active && !ui.running));
        key(PREVIOUS,"Previous",a.active || ui.loading); key(NEXT,"Next",a.active || ui.loading);
        key(BROWSE,"Browse",a.active); key(QUEUE,ui.queue?"Queue on":"Queue off",false);
    }else{
        uint32_t elapsed=ui.was_active && a.active?a.elapsed:lv_tick_get()-ui.origin;
        unsigned beat=ui.running?((uint64_t)elapsed*ui.bpm/60000)%ui.meter+1:0;
        snprintf(big,sizeof(big),"%d BPM",ui.bpm);
        snprintf(small,sizeof(small),"%d beats per bar   /   %s",ui.meter,ui.sound?"Click on":"Silent");
        for(int i=0;i<8;i++){
            lv_obj_set_flag(ui.beat[i],LV_OBJ_FLAG_HIDDEN,i>=ui.meter);
            uint32_t rgb=beat==i+1?(i==0?KIT_YELLOW:KIT_SKY):KIT_RAISED;
            lv_color_t want=lv_color_hex(rgb);
            if(!lv_color_eq(lv_obj_get_style_bg_color(ui.beat[i],0),want))
                lv_obj_set_style_bg_color(ui.beat[i],want,0);
        }
        key(PLAY,ui.running?"Stop":"Start",false);
        key(BPM_DOWN,ui.fine?"-1 BPM":"-5 BPM",ui.bpm<=30);
        key(BPM_UP,ui.fine?"+1 BPM":"+5 BPM",ui.bpm>=240);
        key(STEP,ui.fine?"Step 1":"Step 5",false);
        key(CLICK,ui.sound?"Mute click":"Use click",false);
    }
    if(ui.notice[0])snprintf(small,sizeof(small),"%s",ui.notice);
    label(ui.main,big);label(ui.info,small);
    lv_timer_set_period(ui.timer,ui.running?(ui.id==53?48:240):750);
}
static void seek_done(lv_event_t *event)
{
    (void)event;
    if(ui.running || !ui.duration)return;
    ui.resume=(uint64_t)lv_slider_get_value(ui.slider)*(ui.duration-1)/1000;
    instrument_save_int(ui.resume_key,ui.resume);
    refresh(NULL);
}
static void control(lv_event_t *e)
{
    int cmd=(int)(intptr_t)lv_event_get_user_data(e);
    instrument_audio_status_t a=instrument_audio_status();ui.notice[0]=0;
    switch(cmd){
    case PLAY:
        if(ui.running){
            if(ui.id==52){ui.resume=a.elapsed;instrument_save_int(ui.resume_key,ui.resume);}
            instrument_audio_stop();ui.running=false;
        } else if(!a.active){
            if(ui.id==52){
                ui.running=ui.duration && play();
                if(!ui.running)strcpy(ui.notice,"Speaker busy or WAV unavailable");
            }else{
                ui.running=true;ui.origin=lv_tick_get();
                if(ui.sound && !play())strcpy(ui.notice,"Speaker busy / visual beat active");
            }
        }
        break;
    case PREVIOUS:case NEXT:
        if(!a.active)select_file(ui.path,ui.generation,cmd==PREVIOUS?-1:1,false);
        break;
    case BROWSE: if(!a.active)instrument_browse(ui.parent,from_browser);break;
    case QUEUE:ui.queue=!ui.queue;break;
    case STEP:ui.fine=!ui.fine;break;
    case BPM_DOWN:case BPM_UP:
        ui.bpm+=(cmd==BPM_DOWN?-1:1)*(ui.fine?1:5);if(ui.bpm<30)ui.bpm=30;if(ui.bpm>240)ui.bpm=240;
        break;
    case METER:ui.meter=ui.meter==8?2:ui.meter+1;break;
    case TAP:{
        uint32_t now=lv_tick_get(),delta=now-ui.tap;
        if(ui.tap && delta>=250 && delta<=2000)ui.bpm=60000/delta;
        else strcpy(ui.notice,"Tap again on the next beat");
        ui.tap=now;break;
    }
    case CLICK:
        ui.sound=!ui.sound;
        if(ui.running){
            if(ui.sound){ui.origin=lv_tick_get();if(!play())strcpy(ui.notice,"Visual beats / speaker busy");}
            else instrument_audio_stop();
        }
        break;
    }
    if(ui.id==53)instrument_audio_tempo(ui.bpm,ui.meter);
    refresh(NULL);
}
void instrument_media_close(void)
{
    atomic_fetch_add(&selection,1);worker_cancel(&ui);
    if(ui.timer)lv_timer_delete(ui.timer);
    if(ui.id==52 && ui.running && instrument_audio_status().active)
        instrument_save_int(ui.resume_key,instrument_audio_status().elapsed);
    if(ui.id==53){
        int preferences=ui.bpm+(ui.meter<<8)+(ui.sound?1<<12:0);
        if(instrument_load_int("metronome",120+(4<<8)+(1<<12))!=preferences)
            instrument_save_int("metronome",preferences);
    }
    instrument_audio_stop();
    memset(&ui,0,sizeof(ui));
}
static void media_key(int x,int y,int w,const char *text,int id,bool primary)
{
    lv_obj_t *b=instrument_button(ui.parent,x,y,w,text,control,id);
    lv_obj_set_height(b,40);
    if(primary)lv_obj_set_style_bg_color(b,lv_color_hex(KIT_ROYAL),0);
    ui.key[id]=b;
}
void instrument_media_open(unsigned id,lv_obj_t *p)
{
    ui.parent=p;ui.id=id;
    int preferences=instrument_load_int("metronome",120+(4<<8)+(1<<12));
    ui.bpm=preferences&255;ui.meter=(preferences>>8)&15;ui.sound=(preferences&(1<<12))!=0;
    if(ui.bpm<30 || ui.bpm>240)ui.bpm=120;
    if(ui.meter<2 || ui.meter>8)ui.meter=4;
    ui.main=instrument_label(p,10,4,300,"");lv_obj_set_style_text_font(ui.main,&day_pixel_title,0);
    lv_label_set_long_mode(ui.main,LV_LABEL_LONG_DOT);
    ui.info=instrument_label(p,10,44,300,"");
    if(id==52){
        ui.slider=kit_slider(p,17,80,286,1000);
        lv_obj_add_event_cb(ui.slider,seek_done,LV_EVENT_RELEASED,NULL);
        media_key(8,103,148,"Play",PLAY,true);media_key(162,103,150,"Browse",BROWSE,true);
        media_key(8,149,99,"Previous",PREVIOUS,false);media_key(111,149,98,"Next",NEXT,false);
        media_key(213,149,99,"Queue off",QUEUE,false);
    }else{
        lv_obj_set_width(ui.main,188);
        media_key(216,1,95,"Step 5",STEP,false);
        for(int i=0;i<8;i++){
            ui.beat[i]=lv_obj_create(p);lv_obj_remove_style_all(ui.beat[i]);
            lv_obj_set_pos(ui.beat[i],10+i*38,71);lv_obj_set_size(ui.beat[i],33,12);
            lv_obj_set_style_bg_opa(ui.beat[i],LV_OPA_COVER,0);
            lv_obj_remove_flag(ui.beat[i],LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
        }
        const int ids[]={PLAY,BPM_DOWN,BPM_UP,TAP,METER,CLICK};
        const char *const labels[]={"Start","-5 BPM","+5 BPM","Tap tempo","Meter","Mute click"};
        for(int i=0;i<6;i++)media_key(8+102*(i%3),102+46*(i/3),98,labels[i],ids[i],i==0);
    }
    ui.timer=lv_timer_create(refresh,750,NULL);
    if(id==52 && last_track.path[0])select_file(last_track.path,last_track.generation,0,false);
    refresh(NULL);
}
