#include "file_tools.h"
#include "lang.h"
#include "worker.h"
#include "toast.h"
#include "kit.h"
#include "apps.h"
#include "file_tools_data.h"
#include "file_tools_ui.h"
#include "pixel_font.h"
#include "files_app.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef enum { LAND, PANEL, OPTIONS, KEYS, MARKS, ALERT, DISCARD, WAIT, PICK } screen_t;
typedef enum { OPEN=1,NEW,EDIT,UNDO,SAVE,FIND,APPLY,PREV,NEXT,MORE,BACK,EXPECTED,MANIFEST_READ,
    MANIFEST_SAVE,VERIFY,JUMP,MARK,BOOKMARKS,CANCEL,DROP,MAKE_NAME,RESUME,ABANDON,QUICK_NOTE,MARK_BASE=100,MARK_REMOVE_BASE=110 } cmd_t;
typedef enum { READ_FILE,READ_PAGE,WRITE,REHASH,LOAD_MANIFEST,WRITE_MANIFEST,WRITE_MARK } operation_t;
typedef struct {
    unsigned app,volume;uint32_t generation,serial;
    bool create,editable,quick_note,invalid_manifest,ok;atomic_bool canceled;
    operation_t op;book_state_t book;atomic_uint percent;uint64_t total;
    char path[FILES_PATH],original[FILES_TEXT+1],text[FILES_TEXT+1],hash[65],expected[65],message[128];
} request_t;
static struct {
    lv_obj_t *p,*field,*progress;lv_timer_t *progress_timer;screen_t state,back;cmd_t key,discard_action;
    request_t *doc,*pending;
    char previous[FILES_TEXT+1],search[64],notice[130],folder[FILES_PATH];
    bool have_undo,selected,mark_from_list;size_t match;
} t;
static request_t *saved_draft;
static struct { unsigned volume;uint32_t serial;char path[FILES_PATH]; } last_book;

static bool dirty(void)
{
    const request_t *j=t.doc;
    return j && t.selected && j->app==24 && j->editable &&
           ((j->create && !j->quick_note) || strcmp(j->text,j->original));
}
static void show(void);
static void action(int cmd);
static bool canceled(void *p){return atomic_load(&((request_t *)p)->canceled);}
static void digest_progress(void *ptr,uint64_t bytes)
{
    request_t *j=ptr;
    if(j->total)atomic_store(&j->percent,(unsigned)(100*(double)bytes/j->total));
}
static void update_progress(lv_timer_t *unused)
{
    (void)unused;
    if(!t.progress || !t.pending)return;
    char line[72];
    if(atomic_load(&t.pending->canceled))snprintf(line,sizeof(line),"%s",tr("Canceling..."));
    else snprintf(line,sizeof(line),tr("Reading file  %u%%"),atomic_load(&t.pending->percent));
    if(strcmp(lv_label_get_text(t.progress),line))lv_label_set_text(t.progress,line);
}
static bool path_for_manifest(const char *r,const char *relative,char p[272],char m[FILES_PATH])
{
    if(snprintf(m,FILES_PATH,"%s.sha256",relative)>=FILES_PATH){errno=ENAMETOOLONG;return false;}
    return files_resolve(r,m,p);
}
static bool apply_text(const char *r,request_t *j,const char *relative,const char *value,bool create,bool compare)
{
    files_job_t *op=calloc(1,sizeof(*op));files_result_t *out=malloc(sizeof(*out));
    if(!op||!out){free(op);free(out);errno=ENOMEM;return false;}
    files_store_t store={.roots={r,r},.canceled=canceled,.context=j};
    strcpy(op->path,relative);bool ok=true;
    if(compare){
        op->op=FS_READ;files_store_run(&store,op,out);
        ok=out->ok&&out->editable&&!strcmp(out->text,j->original);
        if(!ok)snprintf(j->message,sizeof(j->message),"%s",tr("File changed or unavailable. Your draft is still open."));
    }
    if(ok){
        op->op=create?FS_CREATE:FS_SAVE;strcpy(op->text,value);files_store_run(&store,op,out);
        ok=out->ok;snprintf(j->message,sizeof(j->message),"%s",out->message);
    }
    free(op);free(out);return ok;
}
static bool read_editor(const char *path,request_t *j)
{
    struct stat st;if(stat(path,&st)||!S_ISREG(st.st_mode)||st.st_size<0)return false;
    j->book.bytes=(uint64_t)st.st_size;j->editable=j->book.bytes<=FILES_TEXT;
    if(!j->editable)return file_read_page(path,j->book.page,&j->book.bytes,j->text);
    FILE *f=fopen(path,"rb");if(!f)return false;
    size_t n=fread(j->text,1,FILES_TEXT+1,f);bool ok=!ferror(f)&&n==j->book.bytes;
    fclose(f);
    if(ok&&!files_utf8(j->text,n,true)){errno=EILSEQ;ok=false;}
    if(ok){j->text[n]=0;strcpy(j->original,j->text);}
    return ok;
}
static bool book_records(request_t *j,bool save)
{
    const char *r;if(!files_access_begin(0,0,&r)){errno=EBUSY;return false;}
    bool ok=save?book_state_save(r,&j->book):book_state_load(r,&j->book);
    files_access_end(0);return ok;
}
static bool read_book_page(request_t *j)
{
    const char *r;char p[272];
    if(!files_access_begin(j->volume,j->generation,&r)){errno=EBUSY;return false;}
    bool ok=files_resolve(r,j->path,p)&&file_read_page(p,j->book.page,&j->book.bytes,j->text);
    files_access_end(j->volume);return ok;
}
static void work(void *arg)
{
    request_t *j=arg;const char *r;char path[272],manifest[FILES_PATH],mp[272];bool ok=false;
    errno=0;
    if(j->op==WRITE_MARK){j->ok=book_records(j,true);goto finish;}
    if(!files_access_begin(j->volume,j->generation,&r)){errno=EBUSY;goto finish;}
    if(!files_resolve(r,j->path,path))goto release;
    if(j->op==WRITE){
        if(j->quick_note && j->create){
            struct stat st;
            for(unsigned i=1;i<=9999;i++){
                snprintf(j->path,sizeof(j->path),"Note-%04u.txt",i);
                if(!files_resolve(r,j->path,path))goto release;
                if(stat(path,&st)==0)continue;
                if(errno!=ENOENT)goto release;
                ok=apply_text(r,j,j->path,j->text,true,false);
                if(ok)snprintf(j->message,sizeof(j->message),tr("Saved to Internal/Note-%04u.txt"),i);
                goto release;
            }
            snprintf(j->message,sizeof(j->message),"%s",tr("Quick note names are full. Rename older notes in Files."));
        }else ok=apply_text(r,j,j->path,j->text,j->create,!j->create);
        goto release;
    }
    if(j->op==WRITE_MANIFEST){
        if(!path_for_manifest(r,j->path,mp,manifest))goto release;
        char line[FILES_PATH+80];const char *name=strrchr(j->path,'/');
        snprintf(line,sizeof(line),"%s  %s\n",j->hash,name?name+1:j->path);
        ok=apply_text(r,j,manifest,line,true,false);if(ok)snprintf(j->message,sizeof(j->message),"%s",tr("Companion .sha256 saved"));goto release;
    }
    if(j->op==LOAD_MANIFEST || (j->app==27 && j->op==READ_FILE)){
        bool explicit_load=j->op==LOAD_MANIFEST;
        bool valid=path_for_manifest(r,j->path,mp,manifest) && file_read_companion(mp,j->path,j->expected);
        j->invalid_manifest=!valid && errno!=ENOENT && errno!=ENAMETOOLONG;
        if(!valid && explicit_load){
            if(errno==EINVAL)snprintf(j->message,sizeof(j->message),"%s",tr("No digest for this file in its companion."));
            goto release;
        }
    }
    if(j->app==27){
        FILE *f=fopen(path,"rb");if(!f)goto release;
        struct stat st;
        if(fstat(fileno(f),&st)==0 && st.st_size>0)j->total=(uint64_t)st.st_size;
        ok=file_digest_progress(f,j->hash,canceled,j,digest_progress);fclose(f);goto release;
    }
    if(j->app==24&&j->op==READ_FILE){ok=read_editor(path,j);goto release;}
    ok=file_read_page(path,j->book.page,&j->book.bytes,j->text);
release:
    files_access_end(j->volume);
    if(ok&&j->app==30){
        if(j->op==READ_FILE){
            if(!book_records(j,false)){snprintf(j->message,sizeof(j->message),"%s",tr("Reading record unavailable. Open it again after checking Internal."));ok=false;}
            else if(j->book.page)ok=read_book_page(j);
        }else if(j->op==READ_PAGE&&!book_records(j,true)){
            snprintf(j->message,sizeof(j->message),"%s",tr("Cannot save reading position"));ok=false;
        }
    }
    j->ok=ok;
finish:
    if(!j->ok&&!j->message[0]) {
        const char *msg=errno==EBUSY?tr("Volume busy or card changed"):errno==EILSEQ?tr("This page is not UTF-8 plain text"):errno==EEXIST?tr("Name already exists"):
            errno==ERANGE?tr("Page outside this book"):errno==ENOENT?tr("File or manifest missing"):errno==EFBIG?tr("File position exceeds this filesystem limit"):
            errno==ECANCELED?tr("Canceled"):tr("Storage operation failed");
        snprintf(j->message,sizeof(j->message),"%s",msg);
    }
}
static void note(const char *s,screen_t back)
{snprintf(t.notice,sizeof(t.notice),"%s",s);t.state=ALERT;t.back=back;show();}
static void complete(void *a)
{
    request_t *j=a;t.pending=NULL;
    if(t.progress_timer){lv_timer_delete(t.progress_timer);t.progress_timer=NULL;}
    t.progress=NULL;
    if(!j->ok){note(j->message,t.selected?PANEL:LAND);return;}
    if(j->op==WRITE){strcpy(j->original,j->text);j->create=false;j->quick_note=false;j->book.bytes=strlen(j->text);}
    bool removed_mark=j->op==WRITE_MARK && j->book.count<t.doc->book.count;
    *t.doc=*j;t.selected=true;
    if(j->app==30){
        last_book.volume=j->volume;last_book.serial=j->serial;
        snprintf(last_book.path,sizeof(last_book.path),"%s",j->path);
    }
    if(j->op==READ_FILE){t.have_undo=false;t.search[0]=0;t.match=0;}
    if(j->op==WRITE_MARK){
        t.state=t.mark_from_list?MARKS:PANEL;show();
        toast_show(TOAST_NOTE,removed_mark?tr("Bookmark removed"):tr("Bookmark saved"));
        return;
    }
    if(j->op==WRITE||j->op==WRITE_MANIFEST){
        note(j->message[0]?j->message:tr("Saved"),PANEL);return;
    }
    t.state=PANEL;show();
}
/* The app was left while a file was being written: say how it ended. */
static bool told(const void *arg,char *text,size_t size)
{
    const request_t *j=arg;
    if(j->op!=WRITE&&j->op!=WRITE_MARK&&j->op!=WRITE_MANIFEST)return false;
    const char *leaf=strrchr(j->path,'/');leaf=leaf?leaf+1:j->path;
    if(j->ok)snprintf(text,size,"%s: %.40s",j->op==WRITE_MARK?tr("Bookmarks saved"):tr("Saved"),leaf);
    else snprintf(text,size,tr("Not saved: %.48s"),j->message);
    return !j->ok;
}
static void submit(operation_t op, const request_t *src)
{
    request_t *j=malloc(sizeof(*j));if(!j){note(tr("Not enough memory"),t.selected?PANEL:LAND);return;}
    *j=*src;j->op=op;j->message[0]=0;j->ok=false;atomic_init(&j->canceled,false);atomic_init(&j->percent,0);j->total=0;
    if(!worker_submit_told(&t,j,work,complete,told)){free(j);note(tr("Worker unavailable"),t.selected?PANEL:LAND);return;}
    t.mark_from_list=op==WRITE_MARK && t.state==MARKS;
    t.pending=j;t.state=WAIT;show();
    if(t.progress)t.progress_timer=lv_timer_create(update_progress,220,NULL);
}
static void chosen(unsigned volume,uint32_t generation,const char *path)
{
    if(!path){t.state=t.selected?PANEL:LAND;show();return;}
    request_t *j=t.doc;unsigned app=j->app;memset(j,0,sizeof(*j));j->app=app;j->volume=volume;j->generation=generation;
    atomic_init(&j->canceled,false);
    if(volume)files_app_card_generation(&j->serial);
    t.selected=false;t.have_undo=false;t.search[0]=0;
    if(t.key==MAKE_NAME){strcpy(t.folder,path);t.state=KEYS;show();return;}
    strcpy(j->path,path);strcpy(j->book.relative,path);j->book.volume=volume;j->book.serial=j->serial;
    submit(READ_FILE,j);
}
static void pick(bool directory)
{t.key=directory?MAKE_NAME:OPEN;t.state=PICK;files_app_pick(t.p,directory,chosen);}
static void button(int x,int y,int w,int h,const char *s,cmd_t cmd){ft_button(t.p,x,y,w,h,s,(int)cmd,action);}
static uint64_t pages(const request_t *j){return j->book.bytes?(j->book.bytes-1)/BOOK_PAGE+1:1;}
static bool page_marked(const book_state_t *book)
{
    for(unsigned i=0;i<book->count;++i)if(book->marks[i]==book->page)return true;
    return false;
}
static uint32_t show_key(void)
{
    const request_t *j=t.doc;
    if(t.state==KEYS||t.state==PICK)return KIT_FRESH;
    uint32_t key=kit_key(0,(uint32_t)t.state<<8|(j?j->app:0));
    if(!j)return key;
    key=kit_key(key,(uint32_t)j->book.page);
    return kit_key_text(key,j->path);
}
static void show_page(void)
{
    if(!t.p)return;
    request_t *j=t.doc;t.field=t.progress=NULL;ft_canvas(t.p);
    if(!j){ft_text(t.p,7,35,299,tr("Not enough memory"),false);return;}
    if(t.state==WAIT){
        bool hashing=j->app==27 && t.pending && t.pending->op!=WRITE_MANIFEST;
        char reading[72];snprintf(reading,sizeof(reading),tr("Reading file  %u%%"),0u);
        const char *busy=hashing?reading:t.pending && (t.pending->op==WRITE || t.pending->op==WRITE_MARK || t.pending->op==WRITE_MANIFEST)?tr("Saving..."):tr("Opening file...");
        lv_obj_t *heading=ft_heading(t.p,10,43,298,busy);
        if(hashing){
            t.progress=heading;
            ft_text(t.p,10,83,298,t.pending->path,false);
            button(6,142,148,42,tr("Cancel"),CANCEL);
        }
        return;
    }
    if(t.state==ALERT){ft_text(t.p,8,30,302,t.notice,true);button(7,141,149,43,tr("Back"),BACK);return;}
    if(t.state==DISCARD){ft_text(t.p,8,30,301,tr("Discard the unsaved draft?"),true);button(7,136,147,43,tr("Keep draft"),BACK);button(160,136,151,43,tr("Discard"),DROP);return;}
    if(t.state==KEYS){
        const char *name=t.key==EXPECTED?tr("Expected SHA-256"):t.key==FIND?tr("Find text"):t.key==MAKE_NAME?tr("New file name"):t.key==JUMP?tr("Go to page"):tr("Edit draft");
        const char *initial=t.key==EDIT?j->text:t.key==EXPECTED?j->expected:t.key==FIND?t.search:t.key==MAKE_NAME?"note.txt":"";
        size_t limit=t.key==EDIT?FILES_TEXT:t.key==JUMP?12:t.key==MAKE_NAME?120:64;
        const char *accept=t.key==EDIT?(j->quick_note?tr("Save note"):tr("Apply")):t.key==FIND?tr("Find"):t.key==JUMP?tr("Go"):t.key==EXPECTED?tr("Check"):tr("Next");
        t.field=ft_keyboard(t.p,(keyboard_t){.title=name,.value=initial,.multiline=t.key==EDIT,.limit=limit,.accept=accept,
            .kind=t.key==EDIT?KEYS_SENTENCE:t.key==EXPECTED?KEYS_HEX:t.key==JUMP?KEYS_DIGITS:KEYS_TEXT},action,APPLY,BACK);
        return;
    }
    if(t.state==LAND){
        lv_obj_t *card=ft_card(t.p,7,6,306,j->app==24?87:112);
        const char *title=j->app==24?tr("Plain text"):j->app==27?tr("Check a file"):last_book.path[0]?tr("Last book"):tr("Your reading list");
        ft_heading(card,12,13,282,title);
        const char *intro=j->app==24?tr("Edit UTF-8 files up to 2 KiB. Larger documents open for reading."):
            j->app==27?tr("Compare a file with a trusted SHA-256 digest or its .sha256 companion."):
            last_book.path[0]?last_book.path:tr("Open plain text or Markdown. Daylight remembers your page.");
        ft_text(card,12,49,280,j->app==24?tr("Quick notes save in Internal storage."):intro,true);
        if(j->app==24){
            ft_primary(t.p,7,99,306,42,tr("Quick note"),QUICK_NOTE,action);
            button(7,149,149,42,tr("Open file"),OPEN);button(163,149,150,42,tr("New file"),NEW);
        }else if(j->app==30 && last_book.path[0]){
            ft_primary(t.p,7,132,149,46,tr("Continue"),RESUME,action);
            button(163,132,150,46,tr("Open file"),OPEN);
        }else{
            ft_primary(t.p,7,132,306,46,tr("Open file"),OPEN,action);
        }
        return;
    }
    if(t.state==MARKS){
        ft_heading(t.p,6,5,300,tr("Bookmarks"));
        lv_obj_t *list=ft_scroll(t.p,29,122);
        for(unsigned k=0;k<j->book.count;++k){
            char s[52];snprintf(s,sizeof(s),tr("Page %llu"),(unsigned long long)(j->book.marks[k]+1));
            ft_button(list,2,43*k,198,39,s,(int)(MARK_BASE+k),action);
            ft_button(list,205,43*k,97,39,tr("Remove"),(int)(MARK_REMOVE_BASE+k),action);
        }
        if(!j->book.count)ft_text(t.p,8,56,299,tr("No bookmarks for this book"),false);
        button(6,159,150,35,tr("Back"),BACK);return;
    }
    if(t.state==OPTIONS){
        button(5,2,151,40,tr("Open file"),OPEN);button(161,2,152,40,tr("Back"),BACK);
        if(j->app==24&&j->editable){button(5,47,151,40,tr("Find"),FIND);button(161,47,152,40,tr("New file"),NEW);
            if(dirty())button(5,92,151,40,tr("Discard draft"),ABANDON);}
        if(j->app==27){button(5,47,151,40,tr("Enter digest"),EXPECTED);button(161,47,152,40,tr("Load .sha256"),MANIFEST_READ);
            button(5,92,151,40,tr("Save .sha256"),MANIFEST_SAVE);}
        if(j->app==30||(!j->editable&&j->app==24)){button(5,47,151,40,tr("Go to page"),JUMP);}
        if(j->app==30){
            button(161,47,152,40,page_marked(&j->book)?tr("Unmark page"):tr("Mark page"),MARK);button(5,92,151,40,tr("Bookmarks"),BOOKMARKS);
        }
        return;
    }
    char location[FILES_PATH+12];const char *leaf=strrchr(j->path,'/');
    snprintf(location,sizeof(location),"%s / %s",j->volume?"SD":tr("Internal"),leaf?leaf+1:j->path);
    ft_text(t.p,7,10,j->app==30?102:216,location,false);
    if(j->app==30)button(114,1,115,34,page_marked(&j->book)?tr("Unmark page"):tr("Mark page"),MARK);
    button(232,1,81,34,tr("More"),MORE);
    if(j->app==27){
        lv_obj_t *card=ft_card(t.p,7,39,306,104);
        const char *verdict=!j->expected[0]?(j->invalid_manifest?tr("Check .sha256 file"):tr("No expected digest")):strcmp(j->hash,j->expected)?tr("Mismatch"):tr("Match");
        lv_obj_t *status=ft_heading(card,9,7,288,verdict);
        lv_obj_set_style_text_color(status,lv_color_hex(j->expected[0] && strcmp(j->hash,j->expected)?KIT_YELLOW:KIT_MUTED),0);
        /* Two fixed lines per digest show every hex digit. */
        bool mismatch=j->expected[0] && strcmp(j->hash,j->expected);
        char digest[70];
        ft_text(card,9,32,290,mismatch?tr("File SHA-256"):"SHA-256",false);
        snprintf(digest,sizeof(digest),"%.32s\n%.32s",j->hash,j->hash+32);
        ft_text(card,9,45,290,digest,true);
        if(mismatch){
            ft_text(card,9,69,290,tr("Expected SHA-256"),false);
            snprintf(digest,sizeof(digest),"%.32s\n%.32s",j->expected,j->expected+32);
            ft_text(card,9,81,290,digest,true);
        }
        if(j->expected[0]){
            ft_primary(t.p,7,146,147,45,tr("Verify again"),VERIFY,action);
            button(161,146,152,45,tr("Enter digest"),EXPECTED);
        }else{
            button(7,146,147,45,tr("Verify again"),VERIFY);
            ft_primary(t.p,161,146,152,45,tr("Enter digest"),EXPECTED,action);
        }
        return;
    }
    if(j->app==24&&j->editable){
        lv_obj_t *pane=ft_scroll(t.p,35,101);
        lv_obj_set_style_text_font(ft_text(pane,3,4,295,j->text[0]?j->text:tr("(empty)"),true),&day_pixel_body,0);
        ft_text(t.p,6,137,306,strcmp(j->text,j->original)||j->create?tr("Unsaved draft"):tr("Saved on disk"),false);
        if(dirty()) {
            button(5,155,t.have_undo?98:201,40,tr("Edit"),EDIT);
            ft_primary(t.p,211,155,102,40,tr("Save file"),SAVE,action);
        } else {
            ft_primary(t.p,5,155,t.have_undo?201:308,40,tr("Edit"),EDIT,action);
        }
        if(t.have_undo)button(dirty()?108:211,155,98,40,tr("Undo"),UNDO);
        return;
    }
    lv_obj_t *pane=ft_scroll(t.p,34,117);lv_obj_set_style_text_font(ft_text(pane,4,4,294,j->text[0]?j->text:tr("(empty)"),true),&day_pixel_body,0);
    lv_obj_t *track=ft_card(t.p,7,149,306,3);
    unsigned progress=(unsigned)(306*(double)(j->book.page+1)/pages(j));
    lv_obj_t *value=ft_card(track,0,0,progress?progress:1,3);
    lv_obj_set_style_bg_color(value,lv_color_hex(KIT_ROYAL),0);
    char s[62];snprintf(s,sizeof(s),"%" PRIu64 " / %" PRIu64,j->book.page+1,pages(j));button(108,153,95,42,s,JUMP);
    if(j->book.page)button(4,153,101,42,tr("Prev"),PREV);
    if(j->book.page+1<pages(j))button(207,153,106,42,tr("Next"),NEXT);
}
static void show(void)
{
    if(!t.p)return;
    kit_begin(t.p,show_key());
    show_page();
    kit_end(t.p);
}
static void go_page(uint64_t pg)
{
    if(pg>=pages(t.doc)){note(tr("Page outside this book"),PANEL);return;}
    request_t *j=malloc(sizeof(*j));if(!j){note(tr("Not enough memory"),PANEL);return;}
    *j=*t.doc;j->book.page=pg;submit(READ_PAGE,j);free(j);
}
static void action(int c)
{
    request_t *j=t.doc;if(!j)return;
    if(c>=MARK_REMOVE_BASE){
        unsigned k=(unsigned)(c-MARK_REMOVE_BASE);
        if(k>=j->book.count)return;
        request_t *copy=malloc(sizeof(*copy));
        if(!copy){note(tr("Not enough memory"),PANEL);return;}
        *copy=*j;
        memmove(copy->book.marks+k,copy->book.marks+k+1,(copy->book.count-k-1)*sizeof(uint64_t));
        --copy->book.count;
        submit(WRITE_MARK,copy);free(copy);return;
    }
    if(c>=MARK_BASE){unsigned k=c-MARK_BASE;if(k<j->book.count)go_page(j->book.marks[k]);return;}
    switch(c){
    case QUICK_NOTE:
        memset(j,0,sizeof(*j));atomic_init(&j->canceled,false);atomic_init(&j->percent,0);
        j->app=24;j->create=j->editable=j->quick_note=true;
        strcpy(j->path,tr("Quick note"));t.selected=true;t.have_undo=false;t.key=EDIT;t.state=KEYS;break;
    case OPEN:case NEW:
        if(dirty()){t.discard_action=(cmd_t)c;t.state=DISCARD;break;}
        pick(c==NEW);return;
    case ABANDON:t.discard_action=ABANDON;t.state=DISCARD;break;
    case DROP:
        if(t.discard_action==ABANDON){t.selected=false;t.have_undo=false;t.state=LAND;break;}
        pick(t.discard_action==NEW);return;
    case RESUME:{
        uint32_t serial=0,generation=0;
        if(last_book.volume){
            generation=files_app_card_generation(&serial);
            if(!serial || serial!=last_book.serial){note(tr("Insert the card containing this book"),LAND);return;}
        }
        t.key=OPEN;chosen(last_book.volume,generation,last_book.path);return;
    }
    case MORE:t.state=OPTIONS;break;
    case EXPECTED:case EDIT:case FIND:case JUMP:t.key=(cmd_t)c;t.state=KEYS;break;
    case UNDO:if(t.have_undo){strcpy(j->text,t.previous);t.have_undo=false;}t.state=PANEL;break;
    case SAVE:
        if(!j->create&&!strcmp(j->text,j->original)){note(tr("Already saved"),PANEL);return;}
        submit(WRITE,j);return;
    case VERIFY:submit(REHASH,j);return;
    case MANIFEST_READ:submit(LOAD_MANIFEST,j);return;
    case MANIFEST_SAVE:submit(WRITE_MANIFEST,j);return;
    case PREV:if(j->book.page)go_page(j->book.page-1);return;
    case NEXT:go_page(j->book.page+1);return;
    case BOOKMARKS:t.state=MARKS;break;
    case MARK:{
        for(unsigned k=0;k<j->book.count;++k)if(j->book.marks[k]==j->book.page){action((int)(MARK_REMOVE_BASE+k));return;}
        if(j->book.count==BOOK_MARKS){note(tr("Four bookmarks saved. Remove one in Bookmarks."),OPTIONS);return;}
        request_t *copy=malloc(sizeof(*copy));if(!copy){note(tr("Not enough memory"),PANEL);return;}*copy=*j;
        copy->book.marks[copy->book.count++]=copy->book.page;submit(WRITE_MARK,copy);free(copy);return;}
    case CANCEL:if(t.pending){atomic_store(&t.pending->canceled,true);update_progress(NULL);}return;
    case APPLY:{
        const char *s=lv_textarea_get_text(t.field);
        if(t.key==EDIT){size_t n=strlen(s);if(n>FILES_TEXT||!files_utf8(s,n,true)){keyboard_message(tr("Use up to 2048 UTF-8 bytes"));return;}
            if(j->quick_note && !n){keyboard_message(tr("Enter some text"));return;}
            if(strcmp(s,j->text)){strcpy(t.previous,j->text);strcpy(j->text,s);t.have_undo=true;}
            if(j->quick_note){submit(WRITE,j);return;}
            t.state=PANEL;}
        else if(t.key==MAKE_NAME){if(!files_join(j->path,sizeof(j->path),t.folder,s)){keyboard_message(tr("Enter a valid file name"));return;}j->editable=true;j->create=true;t.selected=true;t.key=EDIT;t.state=KEYS;}
        else if(t.key==EXPECTED){char exp[65];if(!file_digest_text(s,exp,false)){keyboard_message(tr("Enter 64 hex digits"));return;}strcpy(j->expected,exp);submit(REHASH,j);return;}
        else if(t.key==JUMP){char *end;errno=0;uint64_t n=strtoull(s,&end,10);if(!*s||*end||errno||!n||n>pages(j)){keyboard_message(tr("Page outside this book"));return;}go_page(n-1);return;}
        else if(t.key==FIND){
            size_t n=strlen(s);if(!n||n>=sizeof(t.search)){keyboard_message(tr("Enter 1 to 63 bytes"));return;}
            size_t start=!strcmp(t.search,s)&&t.match<strlen(j->text)?t.match+1:0;strcpy(t.search,s);
            const char *found=strstr(j->text+start,t.search);if(!found)found=strstr(j->text,t.search);
            if(!found){note("No match",PANEL);return;}t.match=(size_t)(found-j->text);char m[128];snprintf(m,sizeof(m),"Match at byte %u\n\n%.83s",(unsigned)t.match+1,found);
            note(m,PANEL);return;
        }break;}
    case BACK:
        if(t.state==ALERT)t.state=t.back;
        else if(t.state==KEYS && (t.key==MAKE_NAME || (t.key==EDIT && j->quick_note && !j->text[0]))){t.selected=false;t.state=LAND;}
        else t.state=t.selected?PANEL:LAND;
        break;
    default:return;
    }show();
}
bool file_tools_back(void)
{
    if(!t.p || !t.doc || t.state==LAND)return false;
    if(t.state==PICK){files_app_back();return true;}
    if(t.state==WAIT)return false;
    if(t.state==PANEL){t.selected=false;t.state=LAND;
        if(t.doc->app==24 && t.doc->editable && ((t.doc->create && !t.doc->quick_note) || strcmp(t.doc->original,t.doc->text))){
            t.selected=true;t.discard_action=ABANDON;t.state=DISCARD;
        }
        show();return true;
    }
    action(BACK);return true;
}
bool file_tools_available(unsigned id){return id==24||id==27||id==30;}
static void removed(lv_event_t *e){if(lv_event_get_target(e)==t.p)file_tools_close();}
void file_tools_close(void)
{
    if(t.p)lv_obj_remove_event_cb(t.p,removed);
    if(t.state==PICK)files_app_close();
    if(t.pending)atomic_store(&t.pending->canceled,true);
    if(t.progress_timer)lv_timer_delete(t.progress_timer);
    if(t.doc && t.selected && t.doc->app==24 && t.doc->editable){
        if(t.field && t.state==KEYS && t.key==EDIT){
            const char *value=lv_textarea_get_text(t.field);
            if(strlen(value)<=FILES_TEXT)strcpy(t.doc->text,value);
        }
        if(dirty()){
            free(saved_draft);saved_draft=t.doc;t.doc=NULL;
        }
    }
    worker_cancel(&t);free(t.doc);memset(&t,0,sizeof(t));
}
void file_tools_open(unsigned id,lv_obj_t *parent)
{
    file_tools_close();if(!file_tools_available(id))return;t.p=parent;
    if(id==24 && saved_draft){t.doc=saved_draft;saved_draft=NULL;t.selected=true;t.state=PANEL;}
    else{t.doc=calloc(1,sizeof(*t.doc));if(t.doc){t.doc->app=id;atomic_init(&t.doc->canceled,false);}t.state=LAND;}
    lv_obj_add_event_cb(parent,removed,LV_EVENT_DELETE,NULL);show();
}
bool file_tools_selftest(char *result,size_t cap)
{
    const char *root;if(!files_access_begin(0,0,&root)){snprintf(result,cap,"Internal unavailable");return false;}
    bool ok=file_tools_data_test(root,result,cap);files_access_end(0);return ok;
}

static void host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)launch;
    file_tools_open(id, content);
}
static bool host_keep(void) { return true; }
const app_host_t file_tools_host = {.serves = file_tools_available, .open = host_open, .close = file_tools_close, .back = file_tools_back, .keep = host_keep, .jobs = &t};
