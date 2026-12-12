#include "guest_app.h"
#include "lang.h"
#include "kit.h"
#include "apps.h"
#include "guest_identity.h"
#include "os_stage.h"
#include "ui.h"
#include "guest_vm.h"
#include "files_store.h"
#include <pthread.h>
#include <fcntl.h>
#include "esp_random.h"
#include "sd_card.h"
#include "touch_input.h"
#include "pixel_font.h"
#include "cJSON.h"
#include "mbedtls/sha256.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "guest_fixture.h"

#define APP_DIR SD_CARD_ROOT "/DAYLIGHT/APPS"
enum { PAGE_SIZE=5 };
typedef struct { char id[64], title[49], hash[65]; unsigned pages; } package_t;
typedef enum { DISCOVER, REVIEW, RUN, PRESS, CLOSE, WAKE } op_t;
typedef struct {char id[64],hash[65];uint32_t generation;bool pinned;} selection_t;
typedef struct { op_t op; unsigned page, index, session; selection_t target; } job_t;
typedef struct {
    unsigned count, page, selected, gen, revision;
    bool more, running, review;
    char msg[160];
    package_t entries[PAGE_SIZE];
    guest_view_t vm;
} state_t;
static state_t ui_state, worker_state;
static QueueHandle_t jobs;
typedef struct {unsigned serial; bool ok; char message[128];} reply_t;
static QueueHandle_t replies;
static SemaphoreHandle_t client;
static unsigned diagnostic_serial;
static bool diagnostic_pending,diagnostic_busy,install_sample;
static bool run_check(char *,size_t);
static bool install_example(char *,size_t);
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static unsigned session, painted;
static bool package_details, view_changed;
static selection_t search_results[PAGE_SIZE],pending_selection,last_run;
static char last_run_title[sizeof(((package_t *)0)->title)];
static lv_obj_t *content,*guest_number;
static char rendered_id[64],rendered_button[49];
static unsigned rendered_gen;

static lv_timer_t *refresh;
static uint8_t *code;

static bool read_file(const char *path,size_t limit,uint8_t **out,size_t *len)
{
    FILE *f=fopen(path,"rb");
    if(!f) return false;
    bool ok=fseek(f,0,SEEK_END)==0;
    long n=ok?ftell(f):-1;
    ok=n>0 && (unsigned long)n<=limit && fseek(f,0,SEEK_SET)==0;
    uint8_t *buf=ok?heap_caps_malloc((size_t)n+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT):NULL;
    ok=buf && fread(buf,1,n,f)==(size_t)n && fgetc(f)==EOF && !ferror(f);
    fclose(f);
    if(!ok) { free(buf); return false; }
    buf[n]=0; *out=buf; *len=(size_t)n;
    return true;
}
static bool version_ok(const char *s)
{
    if(!s || strlen(s)>24) return false;
    for(int part=0;part<3;part++) {
        if(!isdigit((unsigned char)*s)) return false;
        while(isdigit((unsigned char)*s)) s++;
        if(part<2 && *s++!='.') return false;
    }
    return !*s;
}
static bool manifest_shape(const unsigned char *s,size_t n)
{
    unsigned depth=0;
    bool quoted=false;
    for(size_t i=0;i<n;i++){
        if(quoted){
            if(s[i]==92){if(++i>=n)return false;}
            else if(s[i]=='"')quoted=false;
        }else if(s[i]=='"')quoted=true;
        else if(s[i]=='{' || s[i]=='['){if(++depth>2)return false;}
        else if(s[i]=='}' || s[i]==']'){if(!depth)return false;depth--;}
    }
    return !depth && !quoted && files_utf8((const char *)s,n,false);
}
static bool inspect_dir(const char *dir,const char *id,package_t *p)
{
    if(!guest_id_valid(id)) return false;
    char path[200];
    snprintf(path,sizeof(path),"%s/manifest.json",dir);
    uint8_t *bytes=NULL; size_t size;
    if(!read_file(path,4096,&bytes,&size)) return false;
    cJSON *doc=NULL;
    if(manifest_shape(bytes,size) && !memchr(bytes,0,size) && !strstr((char*)bytes,"\\u0000"))
        doc=cJSON_ParseWithLengthOpts((char*)bytes,size+1,NULL,true);
    free(bytes);
    if(!cJSON_IsObject(doc)) { cJSON_Delete(doc); return false; }
    const char *keys[]={"format","abi","id","title","version","entry","sha256","max_pages","permissions"};
    cJSON *v[9]={0}; bool ok=true;
    for(cJSON *f=doc->child;f;f=f->next) {
        size_t i=0; while(i<9 && strcmp(f->string,keys[i])) i++;
        if(i==9 || v[i]) {ok=false;break;}
        v[i]=f;
    }
    for(int i=0;i<9;i++) ok=ok && v[i];
    if(ok) ok=cJSON_IsNumber(v[0]) && v[0]->valuedouble==1 && cJSON_IsNumber(v[1]) && v[1]->valuedouble==1 &&
        cJSON_IsString(v[2]) && !strcmp(v[2]->valuestring,id) && cJSON_IsString(v[3]) &&
        guest_title_valid(v[3]->valuestring) && cJSON_IsString(v[4]) && version_ok(v[4]->valuestring) &&
        cJSON_IsString(v[5]) && !strcmp(v[5]->valuestring,"main.wasm") && cJSON_IsString(v[6]) &&
        guest_hash_valid(v[6]->valuestring) &&
        cJSON_IsNumber(v[7]) && v[7]->valueint>=1 && v[7]->valueint<=8 && v[7]->valuedouble==v[7]->valueint &&
        cJSON_IsArray(v[8]) && cJSON_GetArraySize(v[8])==0;
    if(ok) {
        snprintf(p->id,sizeof(p->id),"%s",id); strcpy(p->title,v[3]->valuestring);
        strcpy(p->hash,v[6]->valuestring); p->pages=v[7]->valueint;
    }
    cJSON_Delete(doc);
    return ok;
}
static bool inspect(const char *base,const char *id,package_t *p)
{
    char dir[128];
    return guest_id_valid(id) && snprintf(dir,sizeof(dir),"%s/%s",base,id)<(int)sizeof(dir) && inspect_dir(dir,id,p);
}
static bool contains_text(const char *text,const char *query)
{
    return lang_contains(text,query);
}
size_t guest_search(const char *query,char titles[][49],char ids[][64],size_t limit)
{
    if(!titles || !ids || !query || !limit)return 0;
    if(limit>PAGE_SIZE)limit=PAGE_SIZE;
    size_t count=0;
    sd_info_t sd;sd_card_status(&sd);
    selection_t found[PAGE_SIZE]={0};
    if(sd.state==SD_MOUNTED && sd_card_acquire(sd.generation,200)){
        DIR *dir=opendir(APP_DIR);
        if(dir){
            struct dirent *e;
            while(count<limit && (e=readdir(dir))){
                package_t p;
                if(!inspect(APP_DIR,e->d_name,&p) || (!contains_text(p.title,query) && !contains_text(p.id,query)))continue;
                strcpy(titles[count],p.title);strcpy(ids[count],p.id);
                strcpy(found[count].id,p.id);strcpy(found[count].hash,p.hash);found[count].generation=sd.generation;
                ++count;
            }
            closedir(dir);
        }
        sd_card_release();
    }
    portENTER_CRITICAL(&lock);memcpy(search_results,found,sizeof(found));portEXIT_CRITICAL(&lock);
    return count;
}
void guest_select_on_open(const char *id)
{
    portENTER_CRITICAL(&lock);
    memset(&pending_selection,0,sizeof(pending_selection));
    if(id && *id)for(unsigned i=0;i<PAGE_SIZE;i++)if(!strcmp(search_results[i].id,id)){
        pending_selection=search_results[i];break;
    }
    portEXIT_CRITICAL(&lock);
}
void guest_select_pinned(const char *id,const char *hash)
{
    selection_t target={.pinned=true};
    if(guest_id_valid(id) && guest_hash_valid(hash)){
        strcpy(target.id,id);strcpy(target.hash,hash);
    }
    portENTER_CRITICAL(&lock);pending_selection=target;portEXIT_CRITICAL(&lock);
}
static void stop_vm(void) { guest_vm_close(); free(code); code=NULL; }
static bool read_verified_module(const char *base,const package_t *p,uint8_t **module,size_t *size,
                                 char *error,size_t capacity)
{
    char path[200],hash[65]; unsigned char digest[32];uint8_t *bytes=NULL;
    snprintf(path,sizeof(path),"%s/%s/main.wasm",base,p->id);
    if(!read_file(path,1024*1024,&bytes,size) || mbedtls_sha256(bytes,*size,digest,0)) {
        snprintf(error,capacity,"%s",N_("Cannot read app on this card."));free(bytes);return false;
    }
    for(unsigned i=0;i<32;i++) snprintf(hash+2*i,3,"%02x",digest[i]);
    if(strcmp(hash,p->hash)) {
        snprintf(error,capacity,"%s",N_("App checksum changed"));free(bytes);return false;
    }
    *module=bytes;return true;
}
static bool load_app(const char *base,const package_t *p,guest_view_t *view)
{
    size_t size;
    stop_vm();
    if(!read_verified_module(base,p,&code,&size,view->error,sizeof(view->error)))return false;
    if(guest_vm_open(code,size,p->pages,view))return true;
    stop_vm();return false;
}
static bool inspect_pin(const selection_t *pin,package_t *app,char *error,size_t capacity)
{
    if(!pin->id[0]){snprintf(error,capacity,"%s",N_("Invalid shortcut. Pin the app again."));return false;}
    if(!inspect(APP_DIR,pin->id,app)){snprintf(error,capacity,"%s",N_("App missing or invalid on this card."));return false;}
    if(strcmp(pin->hash,app->hash)){snprintf(error,capacity,"%s",N_("App changed. Pin the new version."));return false;}
    uint8_t *module=NULL;size_t bytes;
    bool ok=read_verified_module(APP_DIR,app,&module,&bytes,error,capacity);
    free(module);return ok;
}
bool guest_check_pinned(const char *id,char *message,size_t capacity)
{
    sd_info_t sd;sd_card_status(&sd);
    if(!id || sd.state!=SD_MOUNTED || !sd_card_acquire(sd.generation,1000)){
        snprintf(message,capacity,"Mounted card required");return false;
    }
    selection_t pin={.pinned=true};package_t app;
    char detail[80]="Package missing";bool valid=false,stale=false,missing=false;
    if(inspect(APP_DIR,id,&app)){
        strcpy(pin.id,app.id);strcpy(pin.hash,app.hash);
        valid=inspect_pin(&pin,&app,detail,sizeof(detail));
        if(valid){
            pin.hash[0]=pin.hash[0]=='0'?'1':'0';
            stale=!inspect_pin(&pin,&app,detail,sizeof(detail)) && !strcmp(detail,"App changed. Pin the new version.");
            snprintf(pin.id,sizeof(pin.id),"com.example.absent%08lx",(unsigned long)esp_random());
            missing=!inspect_pin(&pin,&app,detail,sizeof(detail)) && !strcmp(detail,"App missing or invalid on this card.");
        }
    }
    sd_card_release();
    snprintf(message,capacity,"sd_pin_valid=%d stale_rejected=%d missing_rejected=%d",valid,stale,missing);
    return valid && stale && missing;
}
static void discover(state_t *s)
{
    s->count=0; s->more=false;
    DIR *dir=opendir(APP_DIR);
    if (!dir) {snprintf(s->msg,sizeof(s->msg),"%s",N_("Copy apps to /DAYLIGHT/APPS"));return;}
    struct dirent *e; unsigned n=0,invalid=0;
    while((e=readdir(dir))) {
        if(e->d_name[0]=='.') continue;
        package_t p;
        if(!inspect(APP_DIR,e->d_name,&p)){invalid++;continue;}
        if(n++ < s->page*PAGE_SIZE) continue;
        if(s->count==PAGE_SIZE) {s->more=true;break;}
        s->entries[s->count++]=p;
    }
    closedir(dir);
    if(!s->count && !invalid)snprintf(s->msg,sizeof(s->msg),"%s",N_("Copy packages to /DAYLIGHT/APPS"));
    else if(invalid)snprintf(s->msg,sizeof(s->msg),tr("%u on this page / %u unsupported"),s->count,invalid);
    else snprintf(s->msg,sizeof(s->msg),tr_n(s->count,"Page %u / %u app","Page %u / %u apps"),s->page+1,s->count);
}
static void *work(void *arg)
{
    job_t job;
    for(;;) {
        TickType_t wait=worker_state.running || worker_state.review?pdMS_TO_TICKS(400):portMAX_DELAY;
        if(xQueueReceive(jobs,&job,wait)!=pdTRUE){
            if(!worker_state.running && !worker_state.review)continue;
            sd_info_t sd;sd_card_status(&sd);
            if(sd.state==SD_MOUNTED && sd.generation==worker_state.gen)continue;
            stop_vm();worker_state.running=false;worker_state.review=false;worker_state.count=0;
            snprintf(worker_state.msg,sizeof(worker_state.msg),"%s",N_("Card changed. Tap Refresh."));
            portENTER_CRITICAL(&lock);
            worker_state.revision=ui_state.revision+1;ui_state=worker_state;
            portEXIT_CRITICAL(&lock);
            continue;
        }
        portENTER_CRITICAL(&lock);
        bool check=diagnostic_pending,install=install_sample;
        unsigned serial=diagnostic_serial;
        diagnostic_pending=false;
        portEXIT_CRITICAL(&lock);
        if(check){
            reply_t reply={.serial=serial};
            reply.ok=install?install_example(reply.message,sizeof(reply.message)):
                             run_check(reply.message,sizeof(reply.message));
            portENTER_CRITICAL(&lock);diagnostic_busy=false;portEXIT_CRITICAL(&lock);
            xQueueOverwrite(replies,&reply);
        }
        if(job.op==WAKE)continue;
        state_t *s=&worker_state;
        portENTER_CRITICAL(&lock); unsigned current=session; portEXIT_CRITICAL(&lock);
        if(job.session!=current)continue;
        if(job.op==CLOSE || job.op==DISCOVER) {
            stop_vm(); memset(s,0,sizeof(*s));
        }
        if(job.op!=CLOSE) {
            sd_info_t sd; sd_card_status(&sd);
            if(job.op==DISCOVER) {s->gen=sd.generation;s->page=job.page;}
            if(!sd_card_acquire(s->gen,250)) {
                s->running=false;s->review=false;s->count=0;stop_vm();
                snprintf(s->msg,sizeof(s->msg),"%s",job.target.pinned?N_("Insert the SD card for this app."):N_("Card unavailable. Tap Refresh."));
            } else {
                if(job.op==DISCOVER){
                    if(job.target.pinned){
                        if(inspect_pin(&job.target,&s->entries[0],s->msg,sizeof(s->msg))){
                            s->selected=0;s->count=1;s->review=true;
                        }
                    }else if(!job.target.id[0])discover(s);
                    else if(job.target.generation==s->gen && inspect(APP_DIR,job.target.id,&s->entries[0]) &&
                            !strcmp(s->entries[0].hash,job.target.hash)){
                        s->selected=0;s->count=1;s->review=true;
                    }else snprintf(s->msg,sizeof(s->msg),"%s",N_("Search result changed. Browse again."));
                }
                else if(job.op==REVIEW && job.index<s->count) {
                    s->selected=job.index;s->review=true;
                } else if(job.op==RUN && s->review) {
                    s->review=false;
                    package_t latest;
                    package_t *chosen=&s->entries[s->selected];
                    bool unchanged=inspect(APP_DIR,chosen->id,&latest) && !strcmp(latest.hash,chosen->hash) &&
                        !strcmp(latest.title,chosen->title) && latest.pages==chosen->pages;
                    if(unchanged)s->running=load_app(APP_DIR,chosen,&s->vm);
                    else{stop_vm();s->running=false;snprintf(s->vm.error,sizeof(s->vm.error),"%s",N_("Package changed. Reopen to review."));}
                    if(s->running){
                        portENTER_CRITICAL(&lock);
                        strcpy(last_run.id,chosen->id);strcpy(last_run.hash,chosen->hash);last_run.generation=s->gen;
                        strcpy(last_run_title,chosen->title);
                        portEXIT_CRITICAL(&lock);
                    }
                    if(!s->running) snprintf(s->msg,sizeof(s->msg),"%s",s->vm.error);
                } else if(job.op==PRESS && s->running) {
                    s->running=guest_vm_press(&s->vm);
                    if(!s->running){stop_vm();snprintf(s->msg,sizeof(s->msg),"%s",s->vm.error);}
                }
                sd_card_release();
            }
        }
        portENTER_CRITICAL(&lock);
        if(job.session==session) {s->revision=ui_state.revision+1; ui_state=*s;}
        portEXIT_CRITICAL(&lock);
    }
    return NULL;
}
static bool init(void)
{
    if(jobs) return true;
    client=xSemaphoreCreateMutex();replies=xQueueCreate(1,sizeof(reply_t));jobs=xQueueCreate(4,sizeof(job_t));
    // WAMR sets its exec environment's thread ID with pthread_self(). ESP-IDF
    // asserts on raw FreeRTOS tasks, including the console task.
    pthread_attr_t attr;pthread_t thread;
    if(client && replies && jobs && pthread_attr_init(&attr)==0){
        bool ok=pthread_attr_setstacksize(&attr,16384)==0 && pthread_create(&thread,&attr,work,NULL)==0;
        pthread_attr_destroy(&attr);
        if(ok){pthread_detach(thread);return true;}
    }
    if(jobs)vQueueDelete(jobs);
    if(replies)vQueueDelete(replies);
    if(client)vSemaphoreDelete(client);
    jobs=NULL;replies=NULL;client=NULL;return false;
}
static void post(op_t op,unsigned index,unsigned page)
{
    job_t j={.op=op,.page=page,.index=index,.session=session};
    if(jobs) xQueueSend(jobs,&j,0);
}
static void show_details(bool show)
{
    package_details=show;
    view_changed=true;
    if(refresh)lv_timer_ready(refresh);
}
static void hit(lv_event_t *e)
{
    unsigned k=(uintptr_t)lv_event_get_user_data(e);
    if(k<PAGE_SIZE) post(REVIEW,k,0);
    else if(k==10) post(RUN,0,0);
    else if(k==11) post(PRESS,0,0);
    else if(k==14 || k==15)show_details(k==14);
    else if(k==12){
        job_t j={.op=DISCOVER,.session=session};
        portENTER_CRITICAL(&lock);j.target=last_run;portEXIT_CRITICAL(&lock);
        if(j.target.id[0] && jobs)xQueueSend(jobs,&j,0);
    }
#if DAYLIGHT_STAGE >= 4
    else if(k==13){
        package_t app;
        portENTER_CRITICAL(&lock);
        bool valid=ui_state.review && ui_state.selected<ui_state.count;
        if(valid)app=ui_state.entries[ui_state.selected];
        portEXIT_CRITICAL(&lock);
        if(valid)ui_pin_sd_app(app.id,app.title,app.hash);
    }
#endif
    else post(DISCOVER,0,k-20);
}
static lv_obj_t *label(lv_obj_t *parent,int x,int y,int width,const char *text,const lv_font_t *font)
{
    return kit_fitted(parent,x,y,width,text,font,KIT_PAPER);
}
static lv_obj_t *panel(int y,int h)
{
    return kit_box(content,7,y,306,h,KIT_PANEL);
}
static lv_obj_t *button(int x,int y,int width,const char *text,unsigned action,bool primary)
{
    return kit_button(content,x,y,width,42,text,primary?KIT_ROYAL:KIT_RAISED,KIT_PAPER,hit,(void*)(uintptr_t)action);
}
static void draw(lv_timer_t *timer)
{
    (void)timer;
    portENTER_CRITICAL(&lock);
    unsigned revision=ui_state.revision;
    portEXIT_CRITICAL(&lock);
    if(revision==painted && !view_changed)return;
    view_changed=false;
    state_t snapshot;
    portENTER_CRITICAL(&lock);snapshot=ui_state;portEXIT_CRITICAL(&lock);
    painted=snapshot.revision;
    const package_t *entry=&snapshot.entries[snapshot.selected];
    char number[24];snprintf(number,sizeof(number),"%ld",(long)snapshot.vm.number);
    if(snapshot.running && guest_number && rendered_gen==snapshot.gen &&
       !strcmp(entry->id,rendered_id) && !strcmp(snapshot.vm.button,rendered_button)){
        if(strcmp(lv_label_get_text(guest_number),number))lv_label_set_text(guest_number,number);
        return;
    }
    guest_number=NULL;lv_obj_clean(content);lv_obj_scroll_to_y(content,0,LV_ANIM_OFF);
    if(!snapshot.review)package_details=false;
    if(snapshot.review && package_details){
        lv_obj_t *card=panel(4,138);
        label(card,12,8,281,entry->title,&day_pixel_body);
        label(card,12,36,281,entry->id,&day_pixel_small);
        label(card,12,64,281,"SHA-256",&day_pixel_body);
        char half[33];
        snprintf(half,sizeof(half),"%.32s",entry->hash);
        label(card,12,94,281,half,&day_pixel_small);
        label(card,12,113,281,entry->hash+32,&day_pixel_small);
        button(7,152,306,tr("Back"),15,false);
    }else if(snapshot.review){
        lv_obj_t *card=panel(4,92);
        lv_point_t extent;
        lv_text_get_size(&extent,entry->title,&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
        const lv_font_t *title_font=extent.x<=281?&day_pixel_body:&day_pixel_small;
        lv_obj_t *name=label(card,12,4,281,entry->title,title_font);
        lv_label_set_long_mode(name,LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(name,27);
        label(card,12,32,281,entry->id,&day_pixel_small);
        label(card,12,51,281,tr("Unsigned app / No system permissions"),&day_pixel_small);
        char fingerprint[40];snprintf(fingerprint,sizeof(fingerprint),"SHA-256   %.16s...",entry->hash);
        label(card,12,70,281,fingerprint,&day_pixel_small);
        button(7,102,306,tr("Run once"),10,true);
#if DAYLIGHT_STAGE >= 4
        button(7,152,76,tr("Cancel"),20+snapshot.page,false);
        button(88,152,94,tr("Details"),14,false);
        button(187,152,126,tr("Pin to Home"),13,false);
#else
        button(7,152,148,tr("Cancel"),20+snapshot.page,false);
        button(161,152,152,tr("Details"),14,false);
#endif
    }else if(snapshot.running){
        lv_obj_t *card=panel(4,120);
        label(card,12,9,281,entry->title,&day_pixel_body);
        guest_number=label(card,12,48,281,number,&day_pixel_clock);
        strcpy(rendered_id,entry->id);strcpy(rendered_button,snapshot.vm.button);rendered_gen=snapshot.gen;
        button(7,140,119,tr("Close app"),20+snapshot.page,false);
        if(snapshot.vm.button[0])button(133,140,180,snapshot.vm.button,11,true);
    }else{
        char recent_title[sizeof(last_run_title)];
        portENTER_CRITICAL(&lock);
        bool recent=last_run.id[0] && last_run.generation==snapshot.gen;
        memcpy(recent_title,last_run_title,sizeof(recent_title));
        portEXIT_CRITICAL(&lock);
        button(216,3,97,tr("Refresh"),20+snapshot.page,false);
        if(recent){
            lv_obj_t *row=button(7,3,201,tr("Reopen last app"),12,true);
            lv_obj_t *caption=lv_obj_get_child(row,0);
            lv_obj_set_style_text_font(caption,&day_pixel_small,0);
            lv_obj_align(caption,LV_ALIGN_TOP_LEFT,8,4);
            lv_point_t extent;
            lv_text_get_size(&extent,recent_title,&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
            label(row,8,18,185,recent_title,extent.x<=185?&day_pixel_body:&day_pixel_small);
        }
        else label(content,9,11,198,snapshot.count?tr("On this card"):tr("App packages"),&day_pixel_body);
        label(content,9,57,302,tr(snapshot.msg),&day_pixel_small);
        int y=82;
        for(unsigned i=0;i<snapshot.count;i++,y+=47)
            button(7,y,306,snapshot.entries[i].title,i,i==0);
        if(snapshot.page){button(7,y,149,tr("Previous"),19+snapshot.page,false);}
        if(snapshot.more)button(163,y,150,tr("Next"),21+snapshot.page,false);
    }
}
bool guest_app_back(void)
{
    if(!content)return false;
    if(package_details){show_details(false);return true;}
    portENTER_CRITICAL(&lock);
    bool in_app=ui_state.running || ui_state.review;
    unsigned page=ui_state.page;
    portEXIT_CRITICAL(&lock);
    if(in_app || page){post(DISCOVER,0,in_app?page:page-1);return true;}
    return false;
}
void guest_app_open(lv_obj_t *parent)
{
    package_details=view_changed=false;
    content=parent;lv_obj_add_flag(content,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(content,LV_DIR_VER);
    if(!init()) {label(content,9,24,300,tr("App service unavailable"),&day_pixel_body);return;}
    portENTER_CRITICAL(&lock);session++; portEXIT_CRITICAL(&lock);
    painted=ui_state.revision;
    guest_number=NULL;label(content,9,24,300,tr("Reading app library..."),&day_pixel_body);
    job_t j={.op=DISCOVER,.session=session};
    portENTER_CRITICAL(&lock);j.target=pending_selection;memset(&pending_selection,0,sizeof(pending_selection));portEXIT_CRITICAL(&lock);
    xQueueSend(jobs,&j,0);refresh=lv_timer_create(draw,150,NULL);
}
void guest_app_close(void)
{
    if(refresh) lv_timer_delete(refresh);
    refresh=NULL;content=guest_number=NULL;
    portENTER_CRITICAL(&lock);session++; portEXIT_CRITICAL(&lock);
    if(jobs) {xQueueReset(jobs); post(CLOSE,0,0);}
}

void guest_service_init(void) { (void)init(); }

static bool write_fixture(const char *path,const unsigned char *buffer,size_t size,bool *created)
{
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0600);
    if(fd<0)return false;
    *created=true;
    bool ok=write(fd,buffer,size)==(ssize_t)size && fsync(fd)==0;
    if(close(fd))ok=false;
    return ok;
}
static bool run_check(char *message,size_t cap)
{
    bool ok=false, held=false, dir_created=false, pkg_created=false;
    bool wrote_manifest=false,wrote_module=false;
    sd_info_t sd; sd_card_status(&sd);
    char base[40]="",pkg[112]="", manifest[144]="", wasm[144]="";
    guest_view_t v={0}; package_t p;
    snprintf(message,cap,"No mounted card or app library in use");
    if(worker_state.running || !(held=sd_card_acquire(sd.generation,500))) goto done;
    for(unsigned i=0;i<128;i++) {
        snprintf(base,sizeof(base),SD_CARD_ROOT "/DLVM%04X",i);
        if(mkdir(base,0777)==0){dir_created=true;break;}
        if(errno!=EEXIST) break;
    }
    if(!dir_created){snprintf(message,cap,"Could not reserve test folder");goto done;}
    snprintf(pkg,sizeof(pkg),"%s/org.example.counter",base);
    if(mkdir(pkg,0777)!=0) goto done;
    pkg_created=true;
    snprintf(manifest,sizeof(manifest),"%s/manifest.json",pkg);
    snprintf(wasm,sizeof(wasm),"%s/main.wasm",pkg);
    ok=write_fixture(manifest,fixture_manifest,sizeof(fixture_manifest),&wrote_manifest) &&
        write_fixture(wasm,fixture_code,sizeof(fixture_code),&wrote_module) && inspect(base,"org.example.counter",&p) &&
        load_app(base,&p,&v) && v.number==0 && !strcmp(v.button,"Count") &&
        guest_vm_press(&v) && v.number==1 && guest_vm_press(&v) && v.number==2;
    stop_vm();
    if(ok) {
        p.hash[0]=p.hash[0]=='0'?'1':'0';
        ok=!load_app(base,&p,&v) && strstr(v.error,"checksum");
        stop_vm();
    }
    if(ok){
        unsigned ms=0;ok=guest_vm_budget_check(&ms);
        if(ok)snprintf(message,cap,"SD manifest + digest + VM Count 0/1/2 + rejected digest + budget trap %u ms",ms);
        else snprintf(message,cap,"Interpreter budget check failed");
    }else snprintf(message,cap,"%s",v.error[0]?v.error:"SD package validation failed");
done:
    if(dir_created){
        bool clean=true;
        if(wrote_manifest && unlink(manifest))clean=false;
        if(wrote_module && unlink(wasm))clean=false;
        if(pkg_created && rmdir(pkg))clean=false;
        if(rmdir(base))clean=false;
        if(!clean){ok=false;snprintf(message,cap,"Check could not remove its temporary folder %s",base);}
    }
    if(held) sd_card_release();
    if(!ok && !message[0])snprintf(message,cap,"Package check or cleanup failed");
    return ok;
}


static bool ensure_dir(const char *path,bool *made)
{
    if(mkdir(path,0777)==0){*made=true;return true;}
    struct stat st;
    return errno==EEXIST && stat(path,&st)==0 && S_ISDIR(st.st_mode);
}
static bool exact_file(const char *path,const unsigned char *expected,size_t n)
{
    uint8_t *data=NULL;size_t got=0;
    bool same=read_file(path,n,&data,&got) && got==n && !memcmp(data,expected,n);
    free(data);return same;
}
static bool example_matches(const char *dir)
{
    char manifest[144],wasm[144];
    snprintf(manifest,sizeof(manifest),"%s/manifest.json",dir);
    snprintf(wasm,sizeof(wasm),"%s/main.wasm",dir);
    package_t pkg;
    return inspect_dir(dir,"org.example.counter",&pkg) &&
        exact_file(manifest,fixture_manifest,sizeof(fixture_manifest)) &&
        exact_file(wasm,fixture_code,sizeof(fixture_code));
}
static bool install_example(char *message,size_t cap)
{
    const char *destination=APP_DIR "/org.example.counter";
    char stage[100]="",manifest[144],wasm[144];
    sd_info_t sd;sd_card_status(&sd);
    if(!sd_card_acquire(sd.generation,500)){snprintf(message,cap,"No mounted card");return false;}
    bool made_root=false,made_apps=false,made_stage=false,made_manifest=false,made_wasm=false,ok=false;
    struct stat st;
    snprintf(message,cap,"Could not prepare sample directory");
    if(!ensure_dir(SD_CARD_ROOT "/DAYLIGHT",&made_root) || !ensure_dir(APP_DIR,&made_apps))goto done;
    if(stat(destination,&st)==0){
        ok=S_ISDIR(st.st_mode) && example_matches(destination);
        snprintf(message,cap,"%s",ok?"Pocket Counter already installed":"Existing package differs. Left intact.");
        goto done;
    }
    if(errno!=ENOENT)goto done;
    for(int i=0;i<16;i++){
        snprintf(stage,sizeof(stage),APP_DIR "/DL%06X",(unsigned)(esp_random()&0xffffff));
        if(mkdir(stage,0777)==0){made_stage=true;break;}
        if(errno!=EEXIST)break;
    }
    if(!made_stage)goto done;
    snprintf(manifest,sizeof(manifest),"%s/manifest.json",stage);
    snprintf(wasm,sizeof(wasm),"%s/main.wasm",stage);
    snprintf(message,cap,"Could not verify or publish sample");
    if(!write_fixture(manifest,fixture_manifest,sizeof(fixture_manifest),&made_manifest) ||
       !write_fixture(wasm,fixture_code,sizeof(fixture_code),&made_wasm) || !example_matches(stage))goto done;
    // The volume is leased, and FatFs f_rename rejects an existing destination.
    if(stat(destination,&st)==0 || errno!=ENOENT || rename(stage,destination)!=0)goto done;
    made_stage=false;ok=true;
    snprintf(message,cap,"Installed Pocket Counter");
done:
    if(made_stage){
        if(made_wasm)unlink(wasm);
        if(made_manifest)unlink(manifest);
        if(rmdir(stage))snprintf(message,cap,"Installation failed. Incomplete stage %.60s",stage);
    }
    if(!ok && made_apps)rmdir(APP_DIR);
    if(!ok && made_root)rmdir(SD_CARD_ROOT "/DAYLIGHT");
    sd_card_release();
    return ok;
}
static bool service_request(bool install,char *message,size_t cap)
{
    if(!client || xSemaphoreTake(client,0)!=pdTRUE){snprintf(message,cap,"App service busy");return false;}
    portENTER_CRITICAL(&lock);
    bool available=!diagnostic_busy;
    unsigned seq=diagnostic_serial;
    if(available){
        seq=++diagnostic_serial;
        diagnostic_busy=true;diagnostic_pending=true;install_sample=install;
    }
    portEXIT_CRITICAL(&lock);
    bool ok=false;
    if(available){
        // A full queue already wakes the worker. A concurrent window close
        // can reset this wake message, but its close message also wakes it.
        job_t wake={.op=WAKE};
        xQueueSend(jobs,&wake,0);
        TickType_t until=xTaskGetTickCount()+pdMS_TO_TICKS(18000);
        snprintf(message,cap,"Package service timed out");
        reply_t r;
        for(;;){
            int32_t left=(int32_t)(until-xTaskGetTickCount());
            if(left<=0 || xQueueReceive(replies,&r,(TickType_t)left)!=pdTRUE)break;
            if(r.serial!=seq)continue;
            snprintf(message,cap,"%s",r.message);ok=r.ok;break;
        }
    }else snprintf(message,cap,"App service busy");
    xSemaphoreGive(client);
    return ok;
}
bool guest_app_selftest(char *message,size_t cap){return service_request(false,message,cap);}
bool guest_install_example(char *message,size_t cap){return service_request(true,message,cap);}

static bool guest_serves(unsigned id) { return id == 23; }
static void guest_host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id; (void)launch;
    guest_app_open(content);
}
const app_host_t guest_host = {.serves = guest_serves, .open = guest_host_open, .close = guest_app_close, .back = guest_app_back};
