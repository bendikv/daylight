#include "instruments_internal.h"
#include "lang.h"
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
    lv_obj_t *parent, *main, *info, *time, *slider, *beat[8], *key[STEP+1];
    lv_timer_t *timer;
    char path[256], notice[80], resume_key[16];
    int bpm, meter;
    uint32_t generation,duration,resume,origin,tap;
    uint16_t tap_intervals[4];
    unsigned tap_count, tap_index;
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
    if(!ui.path[0]) strcpy(ui.notice,N_("Browse Internal or SD for a WAV file"));
    else if(!ui.duration) strcpy(ui.notice,N_("Use 16-bit PCM WAV, 8-48 kHz"));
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
    if(!job){strcpy(ui.notice,N_("Not enough memory to open the file"));return;}
    snprintf(job->path,sizeof(job->path),"%s",path);
    job->generation=generation; job->direction=direction; job->autoplay=autoplay;
    job->serial=atomic_fetch_add(&selection,1)+1;
    ui.loading=true;
    strcpy(ui.notice,N_("Opening WAV..."));
    if(!worker_submit(&ui,job,read_metadata,selected)) {
        free(job);ui.loading=false;strcpy(ui.notice,N_("Could not start file browser"));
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
    char big[100],small[200];
    if(ui.was_active && !a.active){
        ui.was_active=false;
        if(a.failed && ui.running)strcpy(ui.notice,ui.id==53?N_("Visual beats / speaker busy"):N_("Could not play the WAV file"));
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
        snprintf(big,sizeof(big),"%s",file?file+1:tr("Choose a WAV file"));
        uint32_t pos=a.active && ui.running?a.elapsed:ui.resume;
        if(lv_obj_has_state(ui.slider,LV_STATE_PRESSED))
            pos=(uint64_t)lv_slider_get_value(ui.slider)*ui.duration/1000;
        else lv_slider_set_value(ui.slider,ui.duration?(uint64_t)pos*1000/ui.duration:0,LV_ANIM_OFF);
        unsigned seconds=pos/1000, total=(ui.duration+999)/1000;
        snprintf(small,sizeof(small),"%u:%02u / %u:%02u",seconds/60,seconds%60,total/60,total%60);
        label(ui.time,ui.duration?small:"");
        snprintf(small,sizeof(small),"%s",!ui.duration?tr("Browse Internal or SD to select a recording."):
                 ui.running?tr("Playing"):ui.resume?tr("Paused"):tr("Ready"));
        lv_obj_set_state(ui.key[PLAY],LV_STATE_CHECKED,ui.duration!=0);
        lv_obj_set_state(ui.key[BROWSE],LV_STATE_CHECKED,ui.duration==0);
        lv_obj_set_state(ui.slider,LV_STATE_DISABLED,!ui.duration || ui.loading || a.active);
        key(PLAY,ui.running?tr("Pause"):ui.resume?tr("Resume"):tr("Play"),!ui.duration || ui.loading || (a.active && !ui.running));
        key(PREVIOUS,tr("Previous"),a.active || ui.loading); key(NEXT,tr("Next"),a.active || ui.loading);
        key(BROWSE,tr("Browse"),a.active); key(QUEUE,ui.queue?tr("Queue on"):tr("Queue off"),false);
    }else{
        uint32_t elapsed=ui.was_active && a.active?a.elapsed:lv_tick_get()-ui.origin;
        unsigned beat=ui.running?((uint64_t)elapsed*ui.bpm/60000)%ui.meter+1:0;
        snprintf(big,sizeof(big),tr("%d BPM"),ui.bpm);
        snprintf(small,sizeof(small),tr("%d beats per bar   /   %s"),ui.meter,ui.sound?tr("Click on"):tr("Silent"));
        for(int i=0;i<8;i++){
            lv_obj_set_flag(ui.beat[i],LV_OBJ_FLAG_HIDDEN,i>=ui.meter);
            uint32_t rgb=beat==i+1?(i==0?KIT_YELLOW:KIT_SKY):KIT_RAISED;
            lv_color_t want=lv_color_hex(rgb);
            if(!lv_color_eq(lv_obj_get_style_bg_color(ui.beat[i],0),want))
                lv_obj_set_style_bg_color(ui.beat[i],want,0);
        }
        key(PLAY,ui.running?tr("Stop"):tr("Start"),false);
        key(BPM_DOWN,ui.fine?tr("-1 BPM"):tr("-5 BPM"),ui.bpm<=30);
        key(BPM_UP,ui.fine?tr("+1 BPM"):tr("+5 BPM"),ui.bpm>=240);
        key(STEP,ui.fine?tr("Step 1"):tr("Step 5"),false);
        key(CLICK,ui.sound?tr("Mute click"):tr("Use click"),false);
    }
    if(ui.notice[0])snprintf(small,sizeof(small),"%s",tr(ui.notice));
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
                if(!ui.running)strcpy(ui.notice,N_("Speaker busy or WAV unavailable"));
            }else{
                ui.running=true;ui.origin=lv_tick_get();
                if(ui.sound && !play())strcpy(ui.notice,N_("Speaker busy / visual beat active"));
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
        ui.tap=0;ui.tap_count=ui.tap_index=0;
        ui.bpm+=(cmd==BPM_DOWN?-1:1)*(ui.fine?1:5);if(ui.bpm<30)ui.bpm=30;if(ui.bpm>240)ui.bpm=240;
        break;
    case METER:ui.meter=ui.meter==8?2:ui.meter+1;break;
    case TAP:{
        uint32_t now=lv_tick_get(),delta=now-ui.tap;
        if(ui.tap && delta>=250 && delta<=2000){
            ui.tap_intervals[ui.tap_index]=(uint16_t)delta;
            ui.tap_index=(ui.tap_index+1)%4;
            if(ui.tap_count<4)++ui.tap_count;
            unsigned sum=0;
            for(unsigned i=0;i<ui.tap_count;++i)sum+=ui.tap_intervals[i];
            ui.bpm=(60000*ui.tap_count+sum/2)/sum;
        }else{
            ui.tap_count=ui.tap_index=0;
            strcpy(ui.notice,N_("Tap again on the next beat"));
        }
        ui.tap=now;break;
    }
    case CLICK:
        ui.sound=!ui.sound;
        if(ui.running){
            if(ui.sound){ui.origin=lv_tick_get();if(!play())strcpy(ui.notice,N_("Visual beats / speaker busy"));}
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
        lv_obj_set_y(ui.info,58);
        ui.time=kit_fitted(p,10,33,300,"",KIT_BODY,KIT_SKY);
        ui.slider=kit_slider(p,17,82,286,1000);
        lv_obj_add_event_cb(ui.slider,seek_done,LV_EVENT_RELEASED,NULL);
        media_key(8,103,148,tr("Play"),PLAY,false);media_key(162,103,150,tr("Browse"),BROWSE,false);
        lv_obj_set_style_bg_color(ui.key[PLAY],lv_color_hex(KIT_ROYAL),LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(ui.key[BROWSE],lv_color_hex(KIT_ROYAL),LV_STATE_CHECKED);
        media_key(8,149,99,tr("Previous"),PREVIOUS,false);media_key(111,149,98,tr("Next"),NEXT,false);
        media_key(213,149,99,tr("Queue off"),QUEUE,false);
    }else{
        lv_obj_set_width(ui.main,111);
        media_key(124,1,91,tr("-5 BPM"),BPM_DOWN,false);
        media_key(220,1,92,tr("+5 BPM"),BPM_UP,false);
        for(int i=0;i<8;i++){
            ui.beat[i]=lv_obj_create(p);lv_obj_remove_style_all(ui.beat[i]);
            lv_obj_set_pos(ui.beat[i],10+i*38,71);lv_obj_set_size(ui.beat[i],33,12);
            lv_obj_set_style_bg_opa(ui.beat[i],LV_OPA_COVER,0);
            lv_obj_remove_flag(ui.beat[i],LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
        }
        media_key(8,98,148,tr("Start"),PLAY,true);
        media_key(162,98,150,tr("Tap tempo"),TAP,false);
        media_key(8,147,96,tr("Step 5"),STEP,false);
        media_key(109,147,90,tr("Meter"),METER,false);
        media_key(204,147,108,tr("Mute click"),CLICK,false);
    }
    ui.timer=lv_timer_create(refresh,750,NULL);
    if(id==52 && last_track.path[0])select_file(last_track.path,last_track.generation,0,false);
    refresh(NULL);
}
