#include "files_app.h"
#include "lang.h"
#include "toast.h"
#include "worker.h"
#include "events.h"
#include "kit.h"
#include "apps.h"
#include "files_store.h"
#include "keyboard.h"
#include "pixel_font.h"
#include "touch_input.h"

#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "memos.h"
#include "sd_card.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#include <pthread.h>
#include <unistd.h>
#endif

typedef enum { VOLUMES, BROWSER, DETAIL, MENU, CARD, ENTRY, READER, CONFIRM, NOTICE, WORKING, SORT_ORDER } page_t;
typedef enum { NAME_FOLDER, NAME_FILE, NAME_RENAME, NAME_FILTER, NAME_PASTE, TEXT_CONTENT } input_t;
typedef enum {
    ACT_INTERNAL, ACT_SD, ACT_CARD, ACT_UP, ACT_MENU, ACT_BACK, ACT_PREV, ACT_NEXT, ACT_FOLDER,
    ACT_FILE, ACT_FILTER, ACT_SORT, ACT_TRASH_VIEW, ACT_RENAME, ACT_COPY, ACT_MOVE, ACT_PASTE,
    ACT_PASTE_AS, ACT_DELETE, ACT_RESTORE, ACT_PURGE, ACT_READ, ACT_EDIT, ACT_INPUT_SAVE,
    ACT_MOUNT, ACT_EJECT, ACT_CONFIRM, ACT_VOLUMES, ACT_CANCEL, ACT_REFRESH, ACT_CHOOSE, ACT_CANCEL_PICK,
    ACT_SORT_NAME, ACT_SORT_SIZE, ACT_SORT_DATE, ACT_CLEAR_CLIP, ACT_CLEAR_FILTER, ACT_SD_TRASH,
    ACT_OPEN_ROW=100, ACT_DETAIL_ROW=120
} command_t;

typedef struct { bool mounted, identified; uint32_t generation, serial; uint64_t bytes; char detail[64]; } card_t;
typedef struct { files_job_t job; files_result_t result; atomic_bool cancel; } work_t;
static work_t *active;
static atomic_bool exclusive;
// An active Files job owns this index until its UI-thread completion is delivered.
static files_index_t *directory_index;
static struct {
    lv_obj_t *parent, *field;
    bool sd_manager,card_trash;
    char *retry_value;
    page_t page, return_page;
    input_t input;
    unsigned volume, session;
    bool trash, have_clip, pick_directory;
    files_pick_cb picked;
    uint32_t generation, clip_generation;
    files_op_t clip_op, confirm;
    unsigned clip_volume;
    char path[FILES_PATH], selection[FILES_PATH], clip[FILES_PATH], filter[48];
    char notice[128], note[128];
    files_sort_t sort;
    files_entry_t entry;
    files_result_t *listing, *reader;
    card_t card;
} ui;

static const char *roots[2] = {"/notes/FILES","/sd"};
#ifndef ESP_PLATFORM
static char host_root[]="/tmp/daylight-files-XXXXXX";
static char host_internal[96], host_sd[96];
static pthread_once_t host_once=PTHREAD_ONCE_INIT;
static atomic_bool host_ready, host_mounted;
static atomic_uint host_generation=1, host_revision;
static void init_host(void)
{
    if (!mkdtemp(host_root)) return;
    snprintf(host_internal,sizeof(host_internal),"%s/Internal",host_root);
    snprintf(host_sd,sizeof(host_sd),"%s/SD",host_root);
    if (mkdir(host_internal,0700) || mkdir(host_sd,0700)) return;
    roots[0]=host_internal; roots[1]=host_sd;
    atomic_store(&host_ready,true);
}
#endif

static bool prepare_internal(void)
{
#ifdef ESP_PLATFORM
    if (!memos_internal_ready()) return false;
#else
    pthread_once(&host_once,init_host);
    if (!atomic_load(&host_ready)) return false;
#endif
    struct stat st;
    if (stat(roots[0],&st) == 0) return S_ISDIR(st.st_mode);
    return errno==ENOENT && mkdir(roots[0],0777)==0;
}

static card_t read_card(void)
{
    card_t v={0};
#ifdef ESP_PLATFORM
    sd_info_t info; sd_card_status(&info);
    v.mounted=info.state==SD_MOUNTED;
    v.identified=info.state==SD_MOUNTED || info.state==SD_UNSUPPORTED;
    v.generation=info.generation; v.serial=info.serial; v.bytes=info.capacity_bytes;
    snprintf(v.detail,sizeof(v.detail),"%s",info.detail);
#else
    pthread_once(&host_once,init_host);
    v.mounted=atomic_load(&host_mounted); v.identified=v.mounted;
    v.generation=atomic_load(&host_generation); v.serial=1;
    snprintf(v.detail,sizeof(v.detail),"%s",v.mounted?N_("Simulator card / mounted"):N_("Simulator card / ejected"));
#endif
    return v;
}

uint32_t files_app_card_generation(uint32_t *serial)
{ card_t c=read_card();if(serial)*serial=c.serial;return c.generation; }

bool files_access_begin(unsigned volume,uint32_t generation,const char **root)
{
    if (volume>1 || !root || atomic_exchange(&exclusive,true)) return false;
    bool ok;
    if (!volume) ok=prepare_internal();
#ifdef ESP_PLATFORM
    else ok=sd_card_acquire(generation,1500);
#else
    else { card_t s=read_card();ok=s.mounted && s.generation==generation; }
#endif
    if (ok) *root=roots[volume];
    else atomic_store(&exclusive,false);
    return ok;
}
void files_access_end(unsigned volume)
{
#ifdef ESP_PLATFORM
    if (volume==1) sd_card_release();
#else
    if (volume==1) atomic_fetch_add(&host_revision,1);
#endif
    atomic_store(&exclusive,false);
}

static bool was_canceled(void *ctx) { return atomic_load(&((work_t *)ctx)->cancel); }
bool files_app_busy(void) { return atomic_load(&exclusive); }

#ifdef ESP_PLATFORM
bool files_app_check_index(char *result, size_t capacity)
{
    uint32_t generation = files_app_card_generation(NULL);
    const char *root;
    if (!files_access_begin(1, generation, &root)) {
        snprintf(result, capacity, "Card unavailable");
        return false;
    }
    struct {
        files_job_t job;
        files_result_t cold, warm;
    } *test = heap_caps_calloc(1, sizeof(*test), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!test) {
        files_access_end(1);
        snprintf(result, capacity, "Index test needs PSRAM");
        return false;
    }
    files_index_t *index = NULL;
    files_store_t env = {.roots = {NULL, root}, .index = &index, .card_revision = sd_card_write_revision()};
    test->job = (files_job_t){.op = FS_LIST, .volume = 1, .card_generation = generation};
    int64_t start = esp_timer_get_time();
    files_store_run(&env, &test->job, &test->cold);
    int64_t cold = esp_timer_get_time() - start;
    start = esp_timer_get_time();
    files_store_run(&env, &test->job, &test->warm);
    int64_t warm = esp_timer_get_time() - start;
    bool stable = sd_card_write_revision() == env.card_revision;
    bool same = test->cold.ok && test->warm.ok && test->cold.count == test->warm.count &&
                test->cold.before == test->warm.before && test->cold.after == test->warm.after;
    for (int i = 0; same && i < test->cold.count; ++i) {
        const files_entry_t *a = &test->cold.entries[i], *b = &test->warm.entries[i];
        same = !strcmp(a->name, b->name) && a->bytes == b->bytes && a->modified == b->modified &&
               a->folder == b->folder;
    }
    bool ok = same && stable && test->warm.indexed;
    snprintf(result, capacity, "read-only cold_us=%" PRId64 " warm_us=%" PRId64 " count=%d index_hit=%d same=%d write_epoch_stable=%d",
             cold, warm, test->warm.count, test->warm.indexed, same, stable);
    files_index_clear(&index);
    free(test);
    files_access_end(1);
    return ok;
}
#endif

static void execute(work_t *w)
{
    files_job_t *j=&w->job; files_result_t *r=&w->result;
    bool uses_sd=j->volume==1 || ((j->op==FS_MOVE || j->op==FS_COPY) && j->destination==1);
    if (was_canceled(w)) { snprintf(r->message,sizeof(r->message),"%s",tr("Canceled")); return; }
    if (j->op==FS_SD_MOUNT || j->op==FS_SD_EJECT) {
        files_index_clear(&directory_index);
#ifdef ESP_PLATFORM
        esp_err_t err=j->op==FS_SD_MOUNT ? sd_card_mount() :
            sd_card_eject(j->card_generation);
        r->ok=err==ESP_OK;
        if (!r->ok) {
            sd_info_t sd; sd_card_status(&sd);
            const char *why = tr(sd.detail);
            if (j->op == FS_SD_EJECT && err == ESP_ERR_INVALID_STATE)
                why = sd.generation == j->card_generation && sd.state == SD_MOUNTED ?
                    tr("Finish the current file operation, then try again.") : tr("Card changed. Refresh its status.");
            else if (j->op == FS_SD_MOUNT && err == ESP_ERR_TIMEOUT && sd.generation == j->card_generation)
                why = tr("Finish the current file operation, then try again.");
            snprintf(r->message, sizeof(r->message), "%s", *why ? why : esp_err_to_name(err));
        }
#else
        if(j->op==FS_SD_MOUNT || j->card_generation==atomic_load(&host_generation)) {
            atomic_store(&host_mounted,j->op==FS_SD_MOUNT);atomic_fetch_add(&host_generation,1);r->ok=true;events_post(EVENT_CARD);
        } else snprintf(r->message,sizeof(r->message),"%s",tr("Card changed"));
#endif
        return;
    }
    bool uses_internal=j->volume==0 || ((j->op==FS_MOVE || j->op==FS_COPY) && j->destination==0);
    if (uses_internal && !prepare_internal()) {
        snprintf(r->message,sizeof(r->message),"%s",tr("Internal volume unavailable")); return;
    }
    files_store_t env={.roots={roots[0],roots[1]},.canceled=was_canceled,.context=w,.index=&directory_index};
    if (uses_sd) {
#ifdef ESP_PLATFORM
        if (!sd_card_acquire(j->card_generation,1500)) {
#else
        card_t card=read_card(); if (!card.mounted || card.generation!=j->card_generation) {
#endif
            files_index_clear(&directory_index);
            snprintf(r->message,sizeof(r->message),"%s",tr("Card changed, removed or busy")); return;
        }
#ifdef ESP_PLATFORM
        env.card_revision=sd_card_write_revision();
#else
        env.card_revision=atomic_load(&host_revision);
#endif
    }
    files_store_run(&env,j,r);
#ifdef ESP_PLATFORM
    if (uses_sd) sd_card_release();
#endif
}

/* On the shared worker (worker.h). */
static void run_worker(void *arg)
{
    work_t *w=arg; execute(w);
    atomic_store(&exclusive,false);
}

bool files_app_selftest(char *result,size_t capacity)
{
    if (!result || !capacity) return false;
    if(atomic_exchange(&exclusive,true)) {snprintf(result,capacity,"%s",tr("Files is busy"));return false;}
    bool ok=prepare_internal();
    if(ok) ok=files_store_selftest(roots[0],result,capacity);
    else snprintf(result,capacity,"%s",tr("Internal volume unavailable"));
    atomic_store(&exclusive,false);return ok;
}

static void draw(void);
static void submit(files_op_t op, const char *path, const char *to, const files_entry_t *cursor, bool backwards);
static void action(command_t command);
static void notify(const char *s,page_t back)
{
    snprintf(ui.notice,sizeof(ui.notice),"%s",s); ui.page=NOTICE;ui.return_page=back;draw();
}

/* The job ended: on the UI thread, and the worker frees it afterwards. */
static void finished(void *job)
{
    work_t *w=job;
    if(active==w)active=NULL;
    bool left=!ui.parent || w->job.session != ui.session;
    if (left || !lv_obj_is_visible(ui.parent)) {
        /* Files was left while it worked, or waits out of sight. Anything but a listing is news. */
        files_op_t late=w->job.op;
        if(late!=FS_LIST && late!=FS_TRASH_LIST && late!=FS_READ && *w->result.message)
            toast_show(w->result.ok?TOAST_NOTE:TOAST_WARN,w->result.message);
    }
    if (left) {
        files_index_clear(&directory_index);
        if(ui.parent && ui.page==WORKING) {ui.page=VOLUMES;draw();}
        return;
    }
    files_op_t op=w->job.op;
    if (!w->result.ok) {
        char why[128];snprintf(why,sizeof(why),"%s",w->result.message);
        bool removed=(w->job.volume==1 || w->job.destination==1) && read_card().generation!=w->job.card_generation;
        bool can_retry=op==FS_CREATE || op==FS_MKDIR || op==FS_RENAME || op==FS_SAVE;
        if(can_retry && !removed){
            const char *value=op==FS_SAVE?w->job.text:op==FS_RENAME?w->job.to:w->job.path;
            const char *leaf=op==FS_SAVE?NULL:strrchr(value,'/');
            free(ui.retry_value);
            ui.retry_value=strdup(leaf?leaf+1:value);
        }
        
        notify(why,op>=FS_SD_MOUNT || removed?CARD:can_retry?ENTRY:BROWSER);
        return;
    }
    if (op==FS_LIST || op==FS_TRASH_LIST || op==FS_READ) {
        files_result_t **slot=op==FS_READ?&ui.reader:&ui.listing;
        if(!*slot) *slot=malloc(sizeof(**slot));
        if (!*slot) {notify(tr("Not enough memory"),BROWSER);return;}
        **slot=w->result;ui.page=op==FS_READ?READER:BROWSER;draw();return;
    }
    if(op>=FS_SD_MOUNT) {ui.page=CARD;draw();return;}
    if(op==FS_MOVE || op==FS_COPY) ui.have_clip=false;
    snprintf(ui.note,sizeof(ui.note),"%s",*w->result.message?w->result.message:tr("Done"));
    submit(ui.trash?FS_TRASH_LIST:FS_LIST,ui.path,NULL,NULL,false);
}

static void submit(files_op_t op,const char *path,const char *to,const files_entry_t *cursor,bool backwards)
{
    if(active || atomic_exchange(&exclusive,true)) {notify(tr("Another file job is running"),VOLUMES);return;}
    work_t *w=calloc(1,sizeof(*w));
    if(!w) {atomic_store(&exclusive,false);notify(tr("Not enough memory"),BROWSER);return;}
    files_job_t *j=&w->job;
    j->op=op; j->volume=j->destination=ui.volume;j->session=ui.session;
    j->card_generation=ui.generation; j->card_serial=ui.card.serial;
    if(op==FS_MOVE || op==FS_COPY) {
        j->volume=ui.clip_volume;
        if(ui.clip_volume==1) j->card_generation=ui.clip_generation;
        if(ui.volume==1 && ui.clip_volume==1 && ui.generation!=ui.clip_generation) {
            free(w);atomic_store(&exclusive,false);notify(tr("Source card changed"),BROWSER);return;
        }
    }
    snprintf(j->path,sizeof(j->path),"%s",path?path:"");
    snprintf(j->to,sizeof(j->to),"%s",to?to:"");
    snprintf(j->filter,sizeof(j->filter),"%s",ui.filter);
    j->sort=ui.sort;j->backwards=backwards;if(cursor) j->cursor=*cursor;
    if(op==FS_SAVE && ui.field) snprintf(j->text,sizeof(j->text),"%s",lv_textarea_get_text(ui.field));
    atomic_init(&w->cancel,false);
    /* Its owner is never cancelled: a result for a page that has gone is
       dropped in finished(), which also lets the next job start. */
    if(!worker_submit(&active,w,run_worker,finished)) {free(w);atomic_store(&exclusive,false);notify(tr("Cannot start file job"),BROWSER);return;}
    active=w;ui.page=WORKING;draw();
}

static lv_obj_t *pos_box(lv_obj_t *p,int x,int y,int w,int h,int rgb)
{
    return kit_box(p,x,y,w,h,rgb);
}

static lv_obj_t *label(lv_obj_t *p,int x,int y,int w,const char *s,bool small)
{
    return kit_fitted(p,x,y,w,s,small?KIT_SMALL:KIT_BODY,small?KIT_MUTED:KIT_PAPER);
}

static void tapped(lv_event_t *e)
{
    action((command_t)(uintptr_t)lv_event_get_user_data(e));
}

static void button(lv_obj_t *p,int x,int y,int w,int h,const char *s,command_t id,bool small)
{
    kit_button(p,x,y,w,h,s,small?KIT_PANEL:KIT_ROYAL,KIT_PAPER,tapped,(void *)(uintptr_t)id);
}

static void drive_row(int y, const char *name, const char *detail, command_t action)
{
    lv_obj_t *row = kit_button(ui.parent, 7, y, 305, 49, name, KIT_RAISED, KIT_PAPER, tapped,
                               (void *)(uintptr_t)action);
    lv_obj_t *title = lv_obj_get_child(row, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 10, 4);
    label(row, 10, 29, 265, detail, true);
    kit_label(row, 281, 12, ">", KIT_BODY, KIT_SKY);
}

static void buttons(const char *const names[],const command_t ids[],int count)
{
    for(int i=0;i<count;++i)
        button(ui.parent,7+(i%3)*103,46+(i/3)*44,99,40,names[i],ids[i],true);
}

static const char *sort_name(void)
{
    return ui.sort==FILES_SIZE?tr("Size"):ui.sort==FILES_DATE?tr("Date"):tr("Name");
}

static void browser(void)
{
    button(ui.parent,5,2,42,30,tr("Up"),ACT_UP,true);
    char title[FILES_PATH+24];
    snprintf(title,sizeof(title),"%s%s%s",ui.volume?"SD":tr("Internal"),ui.trash?tr(" / Trash"):"/",ui.trash?"":ui.path);
    if(strlen(title)>31 && *ui.path) {
        const char *leaf=strrchr(ui.path,'/');
        if(leaf)snprintf(title,sizeof(title),"%s/.../%s",ui.volume?"SD":tr("Internal"),leaf+1);
    }
    label(ui.parent,53,10,125,title,true);
    button(ui.parent,181,2,64,30,*ui.filter?tr("Clear"):tr("Find"),*ui.filter?ACT_CLEAR_FILTER:ACT_FILTER,true);
    if(ui.picked) {
        if(ui.pick_directory)button(ui.parent,250,2,64,30,tr("Choose"),ACT_CHOOSE,true);
    } else button(ui.parent,250,2,64,30,tr("Menu"),ACT_MENU,true);
    lv_obj_t *list=pos_box(ui.parent,5,36,309,119,KIT_INK);
    lv_obj_add_flag(list,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_scroll_dir(list,LV_DIR_VER);
    if(ui.listing) for(int i=0;i<ui.listing->count;++i) {
        files_entry_t *e=&ui.listing->entries[i];char s[FILES_PATH+4];
        snprintf(s,sizeof(s),"%s%s",e->folder?"[+] ":"",e->label);
        bool detail=(!ui.picked && e->folder && !ui.trash);
        if(ui.picked && ui.pick_directory && !e->folder)
            label(list,8,i*39+12,289,s,true);
        else
            button(list,0,i*39,detail?240:301,36,s,ACT_OPEN_ROW+i,true);
        if(detail) button(list,244,i*39,57,36,tr("Info"),ACT_DETAIL_ROW+i,true);
    }
    if(!ui.listing || !ui.listing->count) label(list,9,12,285,*ui.filter?tr("No matches"):tr("Empty folder"),true);
    char info[120];
    if(ui.filter[0])snprintf(info,sizeof(info),tr("Filter: %.45s  /  Sort: %s"),ui.filter,sort_name());
    else if(ui.picked)snprintf(info,sizeof(info),"%s",ui.pick_directory?tr("Open a folder, then tap Choose"):tr("Tap a file to select it"));
    else snprintf(info,sizeof(info),tr("Sort: %s"),sort_name());
    const char *hint=ui.filter[0]?info:ui.note[0]?ui.note:ui.listing && *ui.listing->message?ui.listing->message:info;
    if(*hint) label(ui.parent,8,157,304,hint,true);
    if(ui.listing && ui.listing->before) button(ui.parent,5,170,63,28,tr("Prev"),ACT_PREV,true);
    if(ui.listing && ui.listing->after) button(ui.parent,72,170,63,28,tr("Next"),ACT_NEXT,true);
    button(ui.parent,141,170,78,28,tr("Drives"),ACT_VOLUMES,true);
    if(ui.picked)button(ui.parent,222,170,92,28,tr("Cancel"),ACT_CANCEL_PICK,true);
    else button(ui.parent,222,170,92,28,ui.have_clip&&!ui.trash?tr("Paste"):tr("Refresh"),ui.have_clip&&!ui.trash?ACT_PASTE:ACT_REFRESH,true);
}

static void typed(const char *text,void *context)
{
    (void)context;
    action(text?ACT_INPUT_SAVE:ACT_BACK);
}

/* A different folder, drive or page starts from the top; the same one keeps its place. */
static uint32_t page_key(void)
{
    if(ui.page==ENTRY)return KIT_FRESH;
    uint32_t key=kit_key(0,(uint32_t)ui.page);
    key=kit_key(key,ui.volume<<1|(unsigned)ui.trash);
    return kit_key_text(key,ui.path);
}
static void draw_page(void)
{
    ui.field=NULL;
    switch(ui.page) {
    case VOLUMES: {
        ui.card=read_card();
        label(ui.parent,8,5,304,ui.picked?(ui.pick_directory?tr("Choose a folder"):tr("Choose a file")):ui.have_clip?tr("Choose destination"):tr("Choose storage"),false);
        drive_row(32, tr("Internal"), tr("Device storage"), ACT_INTERNAL);
        drive_row(87, tr("SD card"), tr(ui.card.detail), ACT_SD);
        button(ui.parent,7,149,149,42,tr("SD manager"),ACT_CARD,true);
        if(ui.picked)button(ui.parent,161,149,151,42,tr("Cancel"),ACT_CANCEL_PICK,true);
        else if(ui.have_clip)button(ui.parent,161,149,151,42,tr("Clear selection"),ACT_CLEAR_CLIP,true);
        break;
    }
    case BROWSER: browser();break;
    case MENU: {
        char heading[80];snprintf(heading,sizeof(heading),tr("%s / Sort: %s"),ui.trash?tr("Trash"):tr("Folder"),sort_name());
        label(ui.parent,10,12,300,heading,false);
        const char *filter_label=ui.filter[0]?tr("Clear filter"):tr("Filter");
        command_t filter_action=ui.filter[0]?ACT_CLEAR_FILTER:ACT_FILTER;
        if(ui.trash) {
            const char *n[]={tr("Browse"),tr("Sort"),filter_label,tr("Drives")};command_t a[]={ACT_TRASH_VIEW,ACT_SORT,filter_action,ACT_VOLUMES};buttons(n,a,4);
        } else {
            const char *n[]={tr("New folder"),tr("New file"),filter_label,tr("Sort"),tr("Trash"),tr("Drives"),tr("Paste as"),tr("SD manager"),tr("Back")};
            command_t a[]={ACT_FOLDER,ACT_FILE,filter_action,ACT_SORT,ACT_TRASH_VIEW,ACT_VOLUMES,ACT_PASTE_AS,ACT_CARD,ACT_BACK};
            if(ui.have_clip)buttons(n,a,9);
            else {
                const char *plain[]={tr("New folder"),tr("New file"),filter_label,tr("Sort"),tr("Trash"),tr("Drives"),tr("SD manager"),tr("Back")};
                command_t options[]={ACT_FOLDER,ACT_FILE,filter_action,ACT_SORT,ACT_TRASH_VIEW,ACT_VOLUMES,ACT_CARD,ACT_BACK};
                buttons(plain,options,8);
            }
        }
        if(ui.trash)button(ui.parent,215,90,97,40,tr("Back"),ACT_BACK,true);
        break;
    }
    case DETAIL: {
        label(ui.parent,8,4,304,ui.entry.label,false);
        char desc[100],date[32]="";time_t when=ui.entry.modified;struct tm local;
        if(localtime_r(&when,&local)) strftime(date,sizeof(date),"  %Y-%m-%d %H:%M",&local);
        snprintf(desc,sizeof(desc),tr("%s  %llu bytes%s"),ui.entry.folder?tr("Folder"):tr("File"),(unsigned long long)ui.entry.bytes,date);
        label(ui.parent,8,28,302,desc,true);
        if(ui.trash) {
            if (ui.entry.incomplete) {
                const char *n[]={tr("Purge"),tr("Back")};command_t a[]={ACT_PURGE,ACT_BACK};buttons(n,a,2);
            } else {
                const char *n[]={tr("Restore"),tr("Purge"),tr("Back")};command_t a[]={ACT_RESTORE,ACT_PURGE,ACT_BACK};buttons(n,a,3);
            }
        } else {
            const char *n[]={ui.entry.folder?tr("Browse"):tr("Open text"),tr("Rename"),tr("Copy"),tr("Move"),tr("To trash"),tr("Back")};
            command_t a[]={ACT_READ,ACT_RENAME,ACT_COPY,ACT_MOVE,ACT_DELETE,ACT_BACK};buttons(n,a,6);
        }
        break;
    }
    case SORT_ORDER: {
        label(ui.parent,8,9,300,tr("Sort by"),false);
        const char *names[]={tr("Name"),tr("Size"),tr("Date")};
        for(int i=0;i<3;i++)
            button(ui.parent,7,40+48*i,305,43,names[i],ACT_SORT_NAME+i,i!=(int)ui.sort);
        break;
    }
    case CARD: {
        ui.card=read_card();ui.generation=ui.card.generation;
        lv_obj_t *card=pos_box(ui.parent,7,4,305,98,KIT_PANEL);
        label(card,11,10,280,ui.card.mounted?tr("CARD ONLINE"):tr("CARD STATUS"),true);
        label(card,11,30,281,tr(ui.card.detail),false);
        if(ui.card.identified && ui.card.bytes){
            uint64_t tenths=ui.card.bytes*10/(1024ULL*1024*1024);
            char capacity[88];snprintf(capacity,sizeof(capacity),tr("%llu.%llu GiB capacity"),(unsigned long long)(tenths/10),(unsigned long long)(tenths%10));
            label(card,11,66,278,capacity,true);
        }
        if(ui.card.mounted){
            button(ui.parent,7,114,148,42,tr("Browse"),ACT_SD,false);
            button(ui.parent,163,114,149,42,tr("Eject"),ACT_EJECT,true);
        }else button(ui.parent,7,114,305,42,tr("Mount"),ACT_MOUNT,false);
        button(ui.parent,7,163,96,33,tr("Refresh"),ACT_CARD,true);
        if(ui.card.mounted && !ui.picked)
            button(ui.parent,109,163,97,33,tr("SD Trash"),ACT_SD_TRASH,true);
        button(ui.parent,213,163,99,33,tr("Drives"),ACT_VOLUMES,true);
        break;
    }
    case ENTRY: {
        static const char *headings[]={N_("New folder"),N_("New file"),N_("Rename"),N_("Filter"),N_("Paste as"),N_("Edit text")};
        const char *data=ui.retry_value?ui.retry_value:ui.input==TEXT_CONTENT&&ui.reader?ui.reader->text:
            ui.input==NAME_RENAME?ui.entry.name:ui.input==NAME_FILTER?ui.filter:"";
        ui.field=keyboard_open(ui.parent,&(keyboard_t){.title=tr(headings[ui.input]),.value=data,
            .accept=ui.input==NAME_FILTER?tr("Find"):tr("Save"),
            .multiline=ui.input==TEXT_CONTENT,.limit=ui.input==TEXT_CONTENT?FILES_TEXT:FILES_PATH-1,
            .kind=ui.input==TEXT_CONTENT?KEYS_SENTENCE:KEYS_TEXT,.done=typed});
        free(ui.retry_value);ui.retry_value=NULL;
        break;
    }
    case READER: {
        label(ui.parent,8,3,205,ui.entry.label,true);button(ui.parent,241,0,71,29,tr("Back"),ACT_BACK,true);
        lv_obj_t *pane=pos_box(ui.parent,6,33,307,125,KIT_PANEL);lv_obj_add_flag(pane,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(pane,LV_DIR_VER);
        lv_obj_t *text=label(pane,5,5,290,ui.reader?ui.reader->text:"",true);lv_label_set_long_mode(text,LV_LABEL_LONG_MODE_WRAP);
        if(ui.reader && ui.reader->editable) button(ui.parent,7,163,126,33,tr("Edit text"),ACT_EDIT,true);
        else if(ui.reader) label(ui.parent,8,165,300,ui.reader->message,true);
        break;
    }
    case CONFIRM:
        label(ui.parent,9,18,304,ui.confirm==FS_SD_EJECT?tr("Eject SD card?"):ui.confirm==FS_PURGE?tr("Permanently delete?"):tr("Move to Trash?"),false);
        if(ui.confirm==FS_SD_EJECT) {
            lv_obj_t *hint=label(ui.parent,9,56,300,tr("Wait for Safe to remove before taking out the card."),true);
            lv_label_set_long_mode(hint,LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_height(hint,LV_SIZE_CONTENT);
        } else label(ui.parent,9,60,301,ui.entry.label,true);
        button(ui.parent,8,116,145,46,tr("Cancel"),ACT_BACK,true);
        button(ui.parent,159,116,151,46,ui.confirm==FS_PURGE?tr("Delete"):ui.confirm==FS_SD_EJECT?tr("Eject"):tr("Trash"),ACT_CONFIRM,false);break;
    case NOTICE:
        label(ui.parent,10,15,300,tr("Files"),false);
        { lv_obj_t *msg=label(ui.parent,10,54,292,ui.notice,true);lv_label_set_long_mode(msg,LV_LABEL_LONG_MODE_WRAP); }
        button(ui.parent,10,133,148,42,tr("Back"),ACT_BACK,true);break;
    case WORKING:
        label(ui.parent,10,22,300,tr("Working..."),false);
        if(active && active->job.op<FS_SD_MOUNT)
            button(ui.parent,8,110,145,45,tr("Cancel"),ACT_CANCEL,true);
        break;
    }
}
static void draw(void)
{
    if(!ui.parent)return;
    kit_begin(ui.parent,page_key());
    draw_page();
    kit_end(ui.parent);
}

static void browse(bool reset)
{
    if(reset) {ui.filter[0]=0;ui.note[0]=0;}
    submit(ui.trash?FS_TRASH_LIST:FS_LIST,ui.path,NULL,NULL,false);
}

static void enter(input_t mode) {ui.input=mode;ui.page=ENTRY;draw();}

static void paste(const char *name)
{
    if(!ui.have_clip) {notify(tr("Copy or move an item first"),BROWSER);return;}
    char to[FILES_PATH];
    if(!files_join(to,sizeof(to),ui.path,name)){notify(tr("Invalid or long destination name"),BROWSER);return;}
    submit(ui.clip_op,ui.clip,to,NULL,false);
}

static void action(command_t command)
{
    if(command>=ACT_OPEN_ROW) {
        bool details=command>=ACT_DETAIL_ROW;
        int idx=command-(details?ACT_DETAIL_ROW:ACT_OPEN_ROW);
        if(ui.page!=BROWSER || !ui.listing || idx<0 || idx>=ui.listing->count)return;
        ui.entry=ui.listing->entries[idx];
        if(ui.trash) snprintf(ui.selection,sizeof(ui.selection),"%s",ui.entry.name);
        else if(!files_join(ui.selection,sizeof(ui.selection),ui.path,ui.entry.name)) {
            notify(tr("Path is too long"),BROWSER);return;
        }
        if(!details && !ui.trash && ui.entry.folder) {
            strcpy(ui.path,ui.selection);browse(true);
        } else if (ui.picked && !ui.pick_directory && !ui.entry.folder) {
            files_pick_cb cb=ui.picked;char rel[FILES_PATH];strcpy(rel,ui.selection);unsigned vol=ui.volume;uint32_t gen=ui.generation;
            files_app_close();cb(vol,gen,rel);
        } else if (!ui.picked) { ui.page=DETAIL;draw(); }
        return;
    }
    char path[FILES_PATH];
    switch(command) {
    case ACT_CANCEL_PICK:
        if(ui.picked){files_pick_cb cb=ui.picked;files_app_close();cb(0,0,NULL);}break;
    case ACT_CHOOSE:
        if(ui.picked && ui.pick_directory) {
            files_pick_cb cb=ui.picked;char rel[FILES_PATH];strcpy(rel,ui.path);unsigned vol=ui.volume;uint32_t gen=ui.generation;
            files_app_close();cb(vol,gen,rel);
        }
        break;
    case ACT_VOLUMES: ui.card_trash=false;ui.page=VOLUMES;draw();break;
    case ACT_INTERNAL: case ACT_SD:
        ui.card=read_card();
        if(command==ACT_SD && !ui.card.mounted) {ui.page=CARD;draw();break;}
        ui.volume=command==ACT_SD;ui.generation=ui.card.generation;
        ui.path[0]=0;ui.trash=ui.card_trash=false;browse(true);break;
    case ACT_CARD: ui.page=CARD;draw();break;
    case ACT_SD_TRASH:
        ui.card=read_card();
        if(!ui.card.mounted || ui.picked){ui.page=CARD;draw();break;}
        ui.volume=1;ui.generation=ui.card.generation;ui.path[0]=0;ui.trash=ui.card_trash=true;browse(true);break;
    case ACT_MOUNT:submit(FS_SD_MOUNT,NULL,NULL,NULL,false);break;
    case ACT_EJECT:ui.confirm=FS_SD_EJECT;ui.page=CONFIRM;draw();break;
    case ACT_UP:
        if(ui.card_trash && ui.trash){ui.card_trash=ui.trash=false;ui.page=CARD;draw();break;}
        if(ui.sd_manager && ui.volume==1 && !*ui.path && !ui.trash){ui.page=CARD;draw();break;}
        if(ui.trash) {ui.trash=false;ui.path[0]=0;browse(true);break;}
        if(!*ui.path) {ui.page=VOLUMES;draw();break;}
        {char *slash=strrchr(ui.path,'/');if(slash)*slash=0;else ui.path[0]=0;}
        browse(true);break;
    case ACT_PREV:case ACT_NEXT:
        if(ui.listing && ui.listing->count)
            submit(ui.trash?FS_TRASH_LIST:FS_LIST,ui.path,NULL,
                   &ui.listing->entries[command==ACT_PREV?0:ui.listing->count-1],command==ACT_PREV);
        break;
    case ACT_REFRESH:
        if(!active) files_index_clear(&directory_index);
        browse(false);break;
    case ACT_MENU:ui.page=MENU;draw();break;
    case ACT_FOLDER:enter(NAME_FOLDER);break;
    case ACT_FILE:enter(NAME_FILE);break;
    case ACT_PASTE_AS:if(ui.have_clip)enter(NAME_PASTE);else notify(tr("Copy or move an item first"),BROWSER);break;
    case ACT_FILTER:enter(NAME_FILTER);break;
    case ACT_CLEAR_FILTER:ui.filter[0]=ui.note[0]=0;browse(false);break;
    case ACT_RENAME:enter(NAME_RENAME);break;
    case ACT_TRASH_VIEW:ui.card_trash=false;ui.trash=!ui.trash;ui.path[0]=0;browse(true);break;
    case ACT_CLEAR_CLIP:ui.have_clip=false;ui.note[0]=0;draw();break;
    case ACT_SORT:ui.page=SORT_ORDER;draw();break;
    case ACT_SORT_NAME:case ACT_SORT_SIZE:case ACT_SORT_DATE:
        ui.sort=(files_sort_t)(command-ACT_SORT_NAME);
        snprintf(ui.note,sizeof(ui.note),"%s",ui.sort==FILES_NAME?tr("Sorted by name"):ui.sort==FILES_SIZE?tr("Sorted by size"):tr("Sorted by date"));browse(false);break;
    case ACT_COPY:case ACT_MOVE:
        ui.have_clip=true;ui.clip_op=command==ACT_COPY?FS_COPY:FS_MOVE;
        ui.clip_volume=ui.volume;ui.clip_generation=ui.generation;strcpy(ui.clip,ui.selection);
        snprintf(ui.note,sizeof(ui.note),"%s",tr("Choose a folder or Drives, then Paste"));ui.page=BROWSER;draw();break;
    case ACT_PASTE:{const char *n=strrchr(ui.clip,'/');paste(n?n+1:ui.clip);break;}
    case ACT_RESTORE:submit(FS_RESTORE,ui.selection,NULL,NULL,false);break;
    case ACT_PURGE:case ACT_DELETE:
        ui.confirm=command==ACT_PURGE?FS_PURGE:FS_TRASH;ui.page=CONFIRM;draw();break;
    case ACT_CONFIRM:submit(ui.confirm,ui.confirm==FS_SD_EJECT?NULL:ui.selection,NULL,NULL,false);break;
    case ACT_READ:
        if(ui.entry.folder) {strcpy(ui.path,ui.selection);browse(true);}
        else submit(FS_READ,ui.selection,NULL,NULL,false);
        break;
    case ACT_EDIT:enter(TEXT_CONTENT);break;
    case ACT_INPUT_SAVE:{
        const char *s=ui.field?lv_textarea_get_text(ui.field):"";
        if(ui.input==TEXT_CONTENT) {
            if(strlen(s)>FILES_TEXT){notify(tr("Edited text exceeds byte limit"),READER);break;}
            submit(FS_SAVE,ui.selection,NULL,NULL,false);break;
        }
        if(ui.input==NAME_FILTER) {
            if(strlen(s)>=sizeof(ui.filter)){keyboard_message(tr("Use up to 47 bytes for the filter"));break;}
            strcpy(ui.filter,s);browse(false);break;
        }
        if(ui.input==NAME_PASTE) {paste(s);break;}
        if(!files_join(path,sizeof(path),ui.path,s)){keyboard_message(tr("Use a short name without / or special characters"));break;}
        if(ui.input==NAME_RENAME)submit(FS_RENAME,ui.selection,path,NULL,false);
        else submit(ui.input==NAME_FOLDER?FS_MKDIR:FS_CREATE,path,NULL,NULL,false);
        break;
    }
    case ACT_BACK:
        if(ui.page==NOTICE) {ui.page=ui.return_page;if(ui.page==BROWSER){browse(false);break;}}
        else if(ui.page==SORT_ORDER)ui.page=MENU;
        else if(ui.page==CONFIRM) ui.page=ui.confirm==FS_SD_EJECT?CARD:DETAIL;
        else if(ui.page==ENTRY) ui.page=ui.input==TEXT_CONTENT?READER:ui.input==NAME_RENAME?DETAIL:BROWSER;
        else if(ui.page==READER)ui.page=DETAIL;
        else ui.page=BROWSER;
        draw();break;
    case ACT_CANCEL:if(active)atomic_store(&active->cancel,true);break;
    default:break;
    }
}

static void parent_deleted(lv_event_t *event)
{
    if (lv_event_get_target(event)==ui.parent) files_app_close();
}

static void watch_card(unsigned which,void *user);
void files_app_close(void)
{
    if(ui.parent) lv_obj_remove_event_cb(ui.parent,parent_deleted);
    events_unwatch(watch_card,NULL);
    free(ui.retry_value);ui.retry_value=NULL;
    ++ui.session;ui.parent=NULL;ui.field=NULL;ui.picked=NULL;
    free(ui.reader);ui.reader=NULL;free(ui.listing);ui.listing=NULL;
    if(!active) files_index_clear(&directory_index);
    // Returning to the shell leaves accepted work running. Its completion is
    // reaped on the UI thread even when a different program is visible.
}

static void watch_card(unsigned which,void *user)
{
    (void)which;(void)user;
    if(!ui.parent)return;
    card_t current=read_card();
    if(!active && current.generation!=ui.card.generation) files_index_clear(&directory_index);
    if(ui.page!=CARD && ui.page!=VOLUMES)return;
    if(current.generation!=ui.card.generation || current.mounted!=ui.card.mounted ||
       strcmp(current.detail,ui.card.detail))draw();
}

bool files_app_back(void)
{
    if(!ui.parent)return false;
    if(ui.page==VOLUMES){
        if(!ui.picked)return false;
        action(ACT_CANCEL_PICK);return true;
    }
    if(ui.page==CARD){
        if(ui.sd_manager)return false;
        action(ACT_VOLUMES);return true;
    }
    if(ui.page==BROWSER){action(ACT_UP);return true;}
    if(ui.page==WORKING && ui.picked){
        if(active)atomic_store(&active->cancel,true);
        action(ACT_CANCEL_PICK);return true;
    }
    if(ui.page==WORKING)return false;
    action(ACT_BACK);return true;
}
static void open_page(lv_obj_t *parent,page_t page)
{
    files_app_close();
    ui.parent=parent;ui.sd_manager=page==CARD;ui.page=active?WORKING:page;
    events_watch(EVENT_CARD,watch_card,NULL);
    ui.path[0]=ui.selection[0]=ui.note[0]=ui.filter[0]=0;
    ui.trash=ui.card_trash=false;ui.volume=0;
    lv_obj_add_event_cb(parent,parent_deleted,LV_EVENT_DELETE,NULL);
    draw();
}
void files_app_open(lv_obj_t *parent) {open_page(parent,VOLUMES);}
void files_app_open_sd(lv_obj_t *parent) {open_page(parent,CARD);}

void files_app_pick(lv_obj_t *parent,bool directory,files_pick_cb callback)
{
    open_page(parent,VOLUMES);
    ui.picked=callback;ui.pick_directory=directory;draw();
}

static bool files_serves(unsigned id) { return id == 21 || id == 22; }
static void files_host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)launch;
    open_page(content, id == 22 ? CARD : VOLUMES);
}
static bool files_keep(void) { return true; }
const app_host_t files_host = {.serves = files_serves, .open = files_host_open, .close = files_app_close, .back = files_app_back, .keep = files_keep};
