#include "instruments_internal.h"
#include "settings.h"
#include "kit.h"
#include "apps.h"
#include "files_app.h"
#include "files_store.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "memos.h"
#include "sd_card.h"
#include "esp_random.h"
#endif

const char *instrument_dir(void)
{
#ifdef ESP_PLATFORM
    const char *root="/notes/FILES";
    if(!memos_internal_ready())return NULL;
#else
    const char *root=NULL;
    if(!files_access_begin(0,0,&root))return NULL;
    files_access_end(0);
#endif
    if(mkdir(root,0700)!=0 && errno!=EEXIST)return NULL;
    return root;
}
bool instrument_output_path(char *out,size_t cap,const char *prefix,const char *ext)
{
    const char *root=instrument_dir();
    if(!root)return false;
    for(int i=0;i<16;++i){
#ifdef ESP_PLATFORM
        unsigned id=esp_random();
#else
        unsigned id=(unsigned)rand();
#endif
        if(snprintf(out,cap,"%s/%.2s%06X.%s",root,prefix,id&0xffffff,ext)>=(int)cap)return false;
        struct stat st;
        if(stat(out,&st)!=0 && errno==ENOENT)return true;
    }
    return false;
}
bool instrument_read_begin(const char *path,uint32_t generation)
{
    if(!path || !path[0])return false;
#ifdef ESP_PLATFORM
    if(!strncmp(path, "/sd/", 4))return sd_card_acquire(generation,150);
#else
    if(generation){
        const char *root=NULL;
        if(!files_access_begin(1,generation,&root))return false;
        size_t n=strlen(root);
        if(strncmp(root,path,n) || path[n]!='/'){files_access_end(1);return false;}
    }
#endif
    return true;
}
void instrument_read_end(const char *path,uint32_t generation)
{
#ifdef ESP_PLATFORM
    (void)generation;
    if(!strncmp(path, "/sd/", 4))sd_card_release();
#else
    (void)path;
    if(generation)files_access_end(1);
#endif
}
static bool matches(const char *ext,const char *name)
{
    const char *dot=strrchr(name,'.');
    if(!dot)return false;
    if(strcmp(ext,"IMAGE")==0)return !strcasecmp(dot,".bmp") || !strcasecmp(dot,".jpg") || !strcasecmp(dot,".jpeg");
    return !strcasecmp(dot+1,ext);
}
bool instrument_find_file(const char *ext,const char *previous,int step,char *out,size_t cap,uint32_t *generation,bool (*keep)(unsigned),unsigned token)
{
    const char *roots[]={instrument_dir(),
#ifdef ESP_PLATFORM
        "/notes/DAYLIGHT","/sd","/sd/MUSIC","/sd/PICTURES","/sd/DCIM","/sd/DAYLIGHT",
#endif
    };
    uint32_t card_gen=0;
    bool card_ready=false;
    char directory[256];
    const char *slash=previous?strrchr(previous,'/'):NULL;
    size_t count=sizeof(roots)/sizeof(*roots);
    if(slash){
        size_t n=(size_t)(slash-previous);
        if(!n || n>=sizeof(directory) || !instrument_read_begin(previous,*generation)){
            if(cap)out[0]=0;
            return false;
        }
        memcpy(directory,previous,n);directory[n]=0;roots[0]=directory;count=1;
    }
#ifdef ESP_PLATFORM
    if(!slash){
        sd_info_t sd;sd_card_status(&sd);
        if(sd.state==SD_MOUNTED){card_gen=sd.generation;card_ready=sd_card_acquire(card_gen,150);}
    }
#endif
    char first[256]="",last[256]="",chosen[256]="";
    for(size_t i=0;i<count;++i){
        if(keep && !keep(token))break;
        if(!roots[i] || (i>=2 && !card_ready))continue;
        DIR *dir=opendir(roots[i]);
        if(!dir)continue;
        struct dirent *e;
        while((!keep || keep(token)) && (e=readdir(dir))){
            if(e->d_type==DT_DIR || !matches(ext,e->d_name))continue;
            char full[256];
            if(snprintf(full,sizeof(full),"%s/%s",roots[i],e->d_name)>=(int)sizeof(full))continue;
            if(!*first || strcmp(full,first)<0)strcpy(first,full);
            if(!*last || strcmp(full,last)>0)strcpy(last,full);
            int c=strcmp(full,previous?previous:"");
            if(step<0?(c<0 && (!*chosen || strcmp(full,chosen)>0)):(c>0 && (!*chosen || strcmp(full,chosen)<0)))
                strcpy(chosen,full);
        }
        closedir(dir);
    }
    if(slash)instrument_read_end(previous,*generation);
#ifdef ESP_PLATFORM
    if(card_ready)sd_card_release();
#endif
    const char *result=*chosen?chosen:step<0?last:first;
    if(!*result || strlen(result)>=cap){if(cap)out[0]=0;return false;}
    if(!slash)*generation=!strncmp(result,"/sd/",4)?card_gen:0;
    strcpy(out,result);return true;
}
void instrument_save_int(const char *key,int value){settings_set_int("instruments",key,value);}
int instrument_load_int(const char *key,int fallback){return settings_int("instruments",key,fallback);}
lv_obj_t *instrument_label(lv_obj_t *p,int x,int y,int w,const char *s)
{
    lv_obj_t *b=kit_label(p,x,y,s,KIT_SMALL,KIT_PAPER);lv_obj_set_width(b,w);return b;
}
lv_obj_t *instrument_button(lv_obj_t *p,int x,int y,int w,const char *s,lv_event_cb_t cb,int cmd)
{
    return kit_button(p,x,y,w,34,s,KIT_DEEP,KIT_PAPER,cb,(void *)(intptr_t)cmd);
}

static lv_obj_t *picker;
static instrument_pick_cb picked;
static void close_picker(void)
{
    if(picker){files_app_close();lv_obj_delete(picker);picker=NULL;}
    picked=NULL;
}
static void picker_done(unsigned volume,uint32_t generation,const char *relative)
{
    instrument_pick_cb cb=picked;
    close_picker();
    if(!cb || !relative)return;
    const char *root=NULL;
    char path[272]="";
    if(files_access_begin(volume,generation,&root)){
        if(!files_resolve(root,relative,path) || strlen(path)>=256)path[0]=0;
        files_access_end(volume);
    }
    cb(path,volume?generation:0);
}
void instrument_browse(lv_obj_t *parent,instrument_pick_cb accept)
{
    if(picker)return;
    picker=kit_box(parent,0,0,LV_PCT(100),LV_PCT(100),KIT_INK);
    picked=accept;files_app_pick(picker,false,picker_done);
}
bool instruments_available(unsigned id){return id==52 || id==53 || id==58 || id==59;}
static unsigned current;
bool instruments_back(void)
{
    if(!picker)return false;
    files_app_back();
    return true;
}
void instruments_close(void)
{
    close_picker();
    if(current==52 || current==53)instrument_media_close();
    if(current==58 || current==59)instrument_image_close();
    current=0;
}
void instruments_open(unsigned id,lv_obj_t *p)
{
    instruments_close();
    if(!instruments_available(id))return;
    current=id;
    if(id==52 || id==53)instrument_media_open(id,p);
    else instrument_image_open(id,p);
}
bool instruments_selftest(char *result,size_t cap)
{
    bool audio=instrument_audio_test(),image=instrument_image_test();
    snprintf(result,cap,"WAV/tempo %s, bitmap/paint %s",audio?"PASS":"FAIL",image?"PASS":"FAIL");
    return audio && image;
}

static void host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)launch;
    instruments_open(id, content);
}
/* Pictures wait; the player and the recorder would go on with sound. */
static bool host_keep(void) { return current == 58 || current == 59; }
const app_host_t instruments_host = {.serves = instruments_available, .open = host_open, .close = instruments_close, .back = instruments_back, .keep = host_keep};
