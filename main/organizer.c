#include "organizer.h"
#include "lang.h"
#include "worker.h"
#include "kit.h"
#include "apps.h"
#include "organizer_data.h"
#include "file_tools_ui.h"
#include "pixel_font.h"
#include "files_app.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "board.h"
#endif

typedef enum { LIST,OPTIONS,FORM,KEY,ITEM,TOTALS,CONFIRM,BUSY,MESSAGE,CHOICES,FORM_CHOICES,PRIORITY } state_t;
typedef enum { LOAD,SAVE,EXPORT } io_t;
enum{NEW=1,MORE,BACK,EDIT,TOGGLE,COMPLETED,FILTER,TRIP,SUMS,EXPORT_CSV,
     REMOVE,ACCEPT,FORM_SAVE,KEY_SAVE,RELOAD,ALL_GROUPS,CHOOSE_GROUP,TODAY,TOMORROW,NO_DATE,NEEDED,REPEAT,PICK_CATEGORY,PRIORITY_BASE=35,FIELD_BASE=40,ROW_BASE=100,TOGGLE_ROW=200,GROUP_ROW=300};
typedef struct{unsigned id;io_t op;bool ok;int64_t today;org_db_t db;char message[160];} job_t;
static struct{
 lv_obj_t *p,*field,*list;unsigned id,index;int scroll;bool completed,new_record,needed;int64_t today;
 state_t state,job_origin,filter_origin;int key,confirm;char query[40],form[4][100],status[160];org_db_t *db;
} o;
static const char *const field_names[3][4]={
 {N_("Task"),N_("Priority 1-3"),N_("Due YYYY-MM-DD"),""},
 {N_("Item"),N_("Kit"),N_("Quantity"),""},
 {N_("Purchase"),N_("Category"),N_("Currency"),N_("Amount")}};
static int fields(void){return o.id==33?4:3;}
static void render(void);
static void command(int cmd);
static void list_scrolled(void)
{
 o.scroll=lv_obj_get_scroll_y(o.list);
 render();
}
static bool matches(const char *s,const char *q)
{
 return lang_contains(s,q);
}
static bool visible(const org_item_t *r)
{
 if(o.id==31&&!!r->flags!=o.completed)return false;
 if(!*o.query)return true;
 if(o.id==31)return matches(r->name,o.query);
 return !lang_compare(r->group,o.query);
}
static void row_detail(const org_item_t *r,char *s,size_t n)
{
 if(o.id==31)snprintf(s,n,tr("Priority %lld   /   %s"),(long long)r->a,org_day(r->detail)>=0?r->detail:tr("No due date"));
 if(o.id==32)snprintf(s,n,tr("%s   /   %s   /   Qty %lld"),r->flags?tr("Packed"):tr("To pack"),r->group,(long long)r->a);
 if(o.id==33)snprintf(s,n,"%s  %" PRId64 ".%02" PRId64 "   /   %s",r->extra,r->a/100,r->a%100,r->group);
}
static void io_run(void *ptr)
{
 job_t *j=ptr;const char *root;
 if(!files_access_begin(0,0,&root)){snprintf(j->message,sizeof(j->message),"%s",N_("Storage busy or unavailable"));return;}
 if(j->op==LOAD){
  j->ok=org_load(root,j->id,&j->db);j->today=-1;
  if(j->id==31){
#ifdef ESP_PLATFORM
   int64_t epoch;if(board_rtc_epoch(&epoch))j->today=epoch/86400;
#else
   time_t epoch=time(NULL);struct tm tm;char local[16];
   if(localtime_r(&epoch,&tm)&&strftime(local,sizeof(local),"%Y-%m-%d",&tm))j->today=org_day(local);
#endif
  }
 }
 if(j->op==SAVE)j->ok=org_save(root,j->id,&j->db);
 if(j->op==EXPORT){char name[32];j->ok=org_export(root,j->id,&j->db,name,sizeof(name));
  if(j->ok)snprintf(j->message,sizeof(j->message),tr("Exported to Internal/%s"),name);}
 files_access_end(0);
 if(!j->ok)snprintf(j->message,sizeof(j->message),"%s",j->op==LOAD?N_("Could not load records"):j->op==SAVE?N_("Could not save records"):N_("Could not export records"));
}
/* The app was left while a list was being written: say how it ended. */
static bool io_told(const void *ptr,char *text,size_t size)
{
 const job_t *j=ptr;const char *list=j->id==31?tr("Tasks"):j->id==32?tr("Packing list"):tr("Expenses");
 if(j->ok)snprintf(text,size,j->op==EXPORT?tr("%s exported"):tr("%s saved"),list);
 else snprintf(text,size,tr("%s not saved: %.36s"),list,tr(j->message));
 return !j->ok;
}
static void io_done(void *ptr)
{
 job_t *j=ptr;
 if(j->ok&&j->op==LOAD)o.today=j->today;
 if(j->ok&&j->op!=EXPORT){if(!o.db)o.db=malloc(sizeof(*o.db));if(o.db)*o.db=j->db;else snprintf(j->message,sizeof(j->message),"%s",N_("Not enough memory"));}
 snprintf(o.status,sizeof(o.status),"%s",j->message);
 if(!j->ok && j->op==SAVE && o.job_origin==FORM)o.state=FORM;
 else o.state=j->ok&&o.db&&j->op!=EXPORT?LIST:MESSAGE;
 if(o.state==LIST && j->op==SAVE && o.job_origin==FORM && o.new_record){
  /* New records are appended. Bring the saved entry into view. */
  if(o.id==31)o.completed=false;
  if(!visible(&o.db->rows[o.db->count-1]))o.query[0]=0;
  o.scroll=ORG_MAX*51;
 }
 render();
}
static job_t *job(io_t op)
{
 job_t *j=calloc(1,sizeof(*j));if(!j){snprintf(o.status,sizeof(o.status),"%s",N_("Not enough memory"));o.state=MESSAGE;render();return NULL;}
 j->id=o.id;j->op=op;if(o.db)j->db=*o.db;return j;
}
static void submit(job_t *j)
{
 if(!j)return;
 if(worker_submit_told(&o,j,io_run,io_done,j->op==LOAD?NULL:io_told)){o.job_origin=o.state;o.state=BUSY;render();}
 else{free(j);strcpy(o.status,N_("Cannot start write"));o.state=MESSAGE;render();}
}
static void button(int x,int y,int w,int h,const char *s,int c){ft_button(o.p,x,y,w,h,s,c,command);}
static void fill_form(void)
{
 memset(o.form,0,sizeof(o.form));
 if(o.new_record){if(o.id==31){strcpy(o.form[1],"2");strcpy(o.form[2],"-");}if(o.id==32)strcpy(o.form[2],"1");
 if(o.id==33)strcpy(o.form[2],o.db->count?o.db->rows[o.db->count-1].extra:"USD");
 if(o.id!=31 && *o.query)snprintf(o.form[1],sizeof(o.form[1]),"%s",o.query);
 return;}
 char buf[400];org_format(o.id,&o.db->rows[o.index],buf,sizeof(buf));char *p=buf;
 for(int i=0;i<fields();++i){char *q=strchr(p,'\n');if(q)*q=0;snprintf(o.form[i],sizeof(o.form[i]),"%.99s",p);if(!q)break;p=q+1;}
}
static uint32_t render_key(void)
{
 if(o.state==KEY)return KIT_FRESH;
 uint32_t key=kit_key(0,o.id<<16|(unsigned)o.state<<8|(unsigned)o.completed);
 key=kit_key(key,o.needed);key=kit_key(key,o.state==LIST?0:o.index);
 return kit_key_text(key,o.query);
}
static void render_page(void)
{
 if(!o.p)return;
 o.field=NULL;o.list=NULL;ft_canvas(o.p);
 if(o.state==BUSY){ft_heading(o.p,10,57,298,o.job_origin==FORM?tr("Saving record..."):tr("Reading records..."));return;}
 if(o.state==MESSAGE){ft_text(o.p,9,26,302,tr(o.status),true);button(7,130,148,42,o.db?tr("Back"):tr("Retry"),o.db?BACK:RELOAD);return;}
 if(o.state==KEY){
  bool filter=o.key<0;const char *title=filter?(o.id==31?tr("Find task"):o.id==32?tr("Filter kit"):tr("Filter category")):tr(field_names[o.id-31][o.key]);
  /* Each field gets the keys it can use: a pad for priority, date, quantity and amount. */
  keyboard_kind_t kind=filter?KEYS_TEXT:o.id==31&&o.key==1?KEYS_DIGITS:o.id==31&&o.key==2?KEYS_DATE:
      o.id==32&&o.key==2?KEYS_DIGITS:o.id==33&&o.key==3?KEYS_NUMBER:KEYS_TEXT;
  o.field=ft_keyboard(o.p,(keyboard_t){.title=title,.value=filter?o.query:o.form[o.key],.limit=filter?39:95,
      .accept=filter?tr("Find"):tr("Done"),.kind=kind},command,KEY_SAVE,BACK);
  return;
 }
 if(o.state==PRIORITY){
  ft_heading(o.p,8,6,302,tr("Task priority"));
  const char *labels[]={tr("1 / High"),tr("2 / Normal"),tr("3 / Low")};
  for(int i=0;i<3;i++){
   if(atoi(o.form[1])==i+1)ft_primary(o.p,7,38+48*i,306,42,labels[i],PRIORITY_BASE+i,command);
   else button(7,38+48*i,306,42,labels[i],PRIORITY_BASE+i);
  }
  return;
 }
 if(o.state==CHOICES || o.state==FORM_CHOICES){
  ft_heading(o.p,8,5,298,o.id==32?tr("Choose kit"):tr("Choose category"));
  lv_obj_t *list=ft_scroll(o.p,35,154);int y=0;
  if(o.state==CHOICES){ft_button(list,0,y,303,37,o.id==32?tr("All kits"):tr("All categories"),ALL_GROUPS,command);y+=40;}
  for(unsigned i=0;i<o.db->count;i++){
   const char *g=o.db->rows[i].group;bool first=true;
   for(unsigned k=0;k<i;k++)if(!lang_compare(g,o.db->rows[k].group))first=false;
   if(first){ft_button(list,0,y,303,37,g,GROUP_ROW+i,command);y+=40;}
  }
  return;
 }
 if(o.state==FORM){
  for(int i=0;i<fields();++i){
   char s[190];snprintf(s,sizeof(s),"%s: %s",tr(field_names[o.id-31][i]),o.form[i][0]?o.form[i]:tr("Tap to enter"));
   bool pick_category=o.id==33 && i==1 && o.db->count;
   button(5,1+i*33,pick_category?210:309,31,s,FIELD_BASE+i);
   if(pick_category)button(220,1+i*33,94,31,tr("Choose"),PICK_CATEGORY);
  }
  if(o.id==31){
   if(o.today>=0){
    button(5,101,95,32,tr("Today"),TODAY);button(105,101,101,32,tr("Tomorrow"),TOMORROW);
   }
   button(212,101,102,32,tr("No date"),NO_DATE);
  }
  if(o.status[0]){
   lv_obj_t *err=ft_text(o.p,8,137,303,tr(o.status),false);lv_obj_set_style_text_color(err,lv_color_hex(KIT_YELLOW),0);
  }
  button(5,155,145,40,tr("Cancel"),BACK);ft_primary(o.p,155,155,159,40,tr("Save"),FORM_SAVE,command);return;
 }
 if(o.state==CONFIRM){
  ft_text(o.p,7,30,301,o.confirm==TRIP?(o.query[0]?tr("Start a fresh run for this kit?"):tr("Reset packed marks for all kits?")):tr("Delete this record?"),true);
  if(o.confirm==REMOVE && o.index<o.db->count)ft_heading(o.p,7,58,302,o.db->rows[o.index].name);
  button(7,120,145,43,tr("Cancel"),BACK);button(158,120,153,43,o.confirm==TRIP?tr("Reset marks"):tr("Delete"),ACCEPT);return;
 }
 if(o.state==OPTIONS){
  const char *choice=o.id==31?(o.completed?tr("Active tasks"):tr("Completed")):o.id==32?tr("New trip"):tr("Totals");
  button(5,10,153,46,choice,o.id==31?COMPLETED:o.id==32?TRIP:SUMS);
  button(161,10,153,46,o.id==32?tr("Choose kit"):o.id==33?tr("Category filter"):tr("Find task"),o.id==31?FILTER:CHOOSE_GROUP);
  button(5,64,153,45,tr("Export CSV"),EXPORT_CSV);button(161,64,153,45,tr("Back"),BACK);return;
 }
 if(o.state==TOTALS){
  char text[1800];size_t at=(size_t)snprintf(text,sizeof(text),tr("Totals / %s\n\n"),o.query[0]?o.query:tr("All categories"));
  for(unsigned i=0;i<o.db->count;++i){
   org_item_t *r=&o.db->rows[i];if(!visible(r))continue;
   bool earlier=false;for(unsigned k=0;k<i;++k)if(visible(&o.db->rows[k])&&!strcmp(r->extra,o.db->rows[k].extra))earlier=true;
   if(earlier)continue;
   int64_t sum=0;for(unsigned k=i;k<o.db->count;++k)if(visible(&o.db->rows[k])&&!strcmp(r->extra,o.db->rows[k].extra))sum+=o.db->rows[k].a;
   at+=(size_t)snprintf(text+at,sizeof(text)-at,"%s  %" PRId64 ".%02" PRId64 "\n",r->extra,sum/100,sum%100);
  }
  lv_obj_t *pane=ft_scroll(o.p,2,140);lv_obj_set_style_text_font(ft_text(pane,3,3,292,text,true),&day_pixel_body,0);button(4,150,150,43,tr("Back"),BACK);return;
 }
 if(o.state==ITEM&&o.index<o.db->count){
  const org_item_t *row=&o.db->rows[o.index];
  char info[220];
  if(o.id==31)snprintf(info,sizeof(info),tr("Priority %lld   /   %s\nDue  %s"),(long long)row->a,row->flags?tr("Complete"):tr("Active"),org_day(row->detail)>=0?row->detail:tr("No due date"));
  else if(o.id==32)snprintf(info,sizeof(info),tr("%s   /   %s\nQuantity  %lld"),row->group,row->flags?tr("Packed"):tr("To pack"),(long long)row->a);
  else snprintf(info,sizeof(info),"%s\n%s  %" PRId64 ".%02" PRId64,row->group,row->extra,row->a/100,row->a%100);
  lv_obj_t *pane=ft_scroll(o.p,2,108);
  lv_obj_t *name=ft_heading(pane,6,5,291,row->name);
  lv_obj_update_layout(name);
  ft_text(pane,6,lv_obj_get_height(name)+13,292,info,true);
  button(4,114,100,35,tr("Edit"),EDIT);button(108,114,104,35,tr("Delete"),REMOVE);button(216,114,100,35,tr("Back"),BACK);
  if(o.id!=33)button(4,155,210,39,o.id==31?(o.db->rows[o.index].flags?tr("Reopen task"):tr("Mark complete")):(o.db->rows[o.index].flags?tr("Unpack item"):tr("Pack item")),TOGGLE);
  else ft_primary(o.p,4,155,309,39,tr("Repeat purchase"),REPEAT,command);
  return;
 }
 char status[150];
 snprintf(status,sizeof(status),"%s%s%s",o.id==31?(o.completed?tr("Completed"):tr("Active")):o.id==32?tr("Packing lists"):tr("Expenses"),*o.query?" / ":"",o.query);
 if(o.id==31&&!o.completed&&o.today>=0){
  unsigned due=0;for(unsigned i=0;i<o.db->count;++i){int64_t d=org_day(o.db->rows[i].detail);if(visible(&o.db->rows[i])&&d>=0&&d<=o.today)++due;}
  snprintf(status,sizeof(status),tr("Active / %u due%s%.39s"),due,*o.query?" / ":"",o.query);
 }
 unsigned total=0,marked=0;
 for(unsigned i=0;i<o.db->count;++i)if(visible(&o.db->rows[i])){++total;marked+=o.db->rows[i].flags?1:0;}
 if(o.id==32)snprintf(status,sizeof(status),tr("%u / %u packed%s%.39s"),marked,total,*o.query?" / ":"",o.query);
 if(o.id==33)snprintf(status,sizeof(status),tr_n(total,"%u purchase%s%.39s","%u purchases%s%.39s"),total,*o.query?" / ":"",o.query);
 ft_text(o.p,7,9,198,status,false);button(206,1,107,32,tr("Options"),MORE);
 o.list=ft_scroll(o.p,38,113);
 unsigned count=0;
 uint8_t indices[ORG_MAX];
 for(unsigned i=0;i<o.db->count;++i)
  if(visible(&o.db->rows[i]) && !(o.id==32 && o.needed && o.db->rows[i].flags))indices[count++]=i;
 if(count){
  kit_rows_t rows=kit_rows(o.list,count,51,o.scroll,list_scrolled);
  for(unsigned n=0;n<rows.count;++n){
   unsigned position;
   lv_obj_t *box=kit_row(&rows,n,&position);
   unsigned i=indices[position];
   char text[150];row_detail(&o.db->rows[i],text,sizeof(text));
   bool toggle=o.id!=33;
   ft_row(box,0,toggle?239:303,o.db->rows[i].name,text,ROW_BASE+(int)i,command);
   if(toggle)ft_button(box,244,0,59,47,o.id==32?(o.db->rows[i].flags?tr("Undo"):tr("Pack")):(o.completed?tr("Undo"):tr("Done")),TOGGLE_ROW+i,command);
  }
 }else{
  const char *empty=o.id==32 && o.needed && total && marked==total?tr("Everything packed"):*o.query?tr("No matching records"):o.id==31?(o.completed?tr("No completed tasks"):tr("No active tasks")):o.id==32?tr("Nothing to pack yet"):tr("No expenses yet");
  lv_obj_t *card=ft_card(o.list,1,1,302,98);
  ft_heading(card,10,11,282,empty);
  const char *help=o.id==32 && o.needed && marked==total && total?tr("Tap All items to review this kit."):*o.query?tr("Clear the filter to see all records."):o.id==31?(o.completed?tr("Completed tasks appear here."):tr("Tap New to add your first task.")):o.id==32?tr("Add the first item to a kit."):tr("Add a purchase and its amount.");
  ft_text(card,10,55,280,help,true);
 }
 ft_primary(o.p,5,156,102,40,tr("New"),NEW,command);
 if(o.id==31)button(110,156,98,40,o.completed?tr("Active"):tr("Completed"),COMPLETED);
 else if(o.id==32)button(110,156,98,40,o.needed?tr("All items"):tr("To pack"),NEEDED);
 else button(110,156,98,40,tr("Totals"),SUMS);
 if(*o.query)button(212,156,102,40,tr("Clear filter"),ALL_GROUPS);
 else if(o.id==31)button(212,156,102,40,tr("Find task"),FILTER);
 else button(212,156,102,40,o.id==32?tr("Choose kit"):tr("Category"),CHOOSE_GROUP);

}
static void render(void)
{
    if(!o.p)return;
    kit_begin(o.p,render_key());
    render_page();
    kit_end(o.p);
}
static void command(int c)
{
 if(o.state==LIST && o.list)o.scroll=lv_obj_get_scroll_y(o.list);
 if(c>=GROUP_ROW){
  unsigned i=(unsigned)(c-GROUP_ROW);if(!o.db||i>=o.db->count)return;
  if(o.state==FORM_CHOICES){
   snprintf(o.form[1],sizeof(o.form[1]),"%s",o.db->rows[i].group);o.status[0]=0;o.state=FORM;
  }else{
   snprintf(o.query,sizeof(o.query),"%s",o.db->rows[i].group);o.scroll=0;o.state=LIST;
  }
  render();return;
 }
 if(c>=TOGGLE_ROW){
  unsigned i=(unsigned)(c-TOGGLE_ROW);if(!o.db||i>=o.db->count||o.id==33)return;
  o.index=i;c=TOGGLE;
 }else if(c>=ROW_BASE){unsigned n=c-ROW_BASE;if(!o.db||n>=o.db->count)return;o.index=n;o.state=ITEM;render();return;}
 if(c>=FIELD_BASE&&c<FIELD_BASE+fields()){o.key=c-FIELD_BASE;o.status[0]=0;o.state=o.id==31&&o.key==1?PRIORITY:KEY;render();return;}
 if(c>=PRIORITY_BASE && c<PRIORITY_BASE+3){
  snprintf(o.form[1],sizeof(o.form[1]),"%d",c-PRIORITY_BASE+1);o.state=FORM;render();return;
 }
 switch(c){
 case TODAY:case TOMORROW:{
  if(o.today<0)return;
  time_t epoch=(time_t)((o.today+(c==TOMORROW))*86400);struct tm day;
  if(gmtime_r(&epoch,&day) && strftime(o.form[2],sizeof(o.form[2]),"%Y-%m-%d",&day))o.status[0]=0;
  break;}
 case NO_DATE:strcpy(o.form[2],"-");o.status[0]=0;break;
 case NEEDED:o.needed=!o.needed;o.scroll=0;break;
 case REPEAT:
  if(o.db->count>=ORG_MAX){strcpy(o.status,N_("Record limit reached"));o.state=MESSAGE;break;}
  o.status[0]=0;o.new_record=false;fill_form();o.new_record=true;o.state=FORM;break;
 case CHOOSE_GROUP:o.filter_origin=o.state;o.state=CHOICES;break;
 case PICK_CATEGORY:o.state=FORM_CHOICES;break;
 case ALL_GROUPS:o.query[0]=0;o.scroll=0;o.state=LIST;break;
 case NEW:case EDIT:o.status[0]=0;o.new_record=c==NEW;if(o.new_record&&o.db->count==ORG_MAX){strcpy(o.status,N_("Record limit reached"));o.state=MESSAGE;break;}fill_form();o.state=FORM;break;
 case MORE:o.state=OPTIONS;break;
 case COMPLETED:o.completed=!o.completed;o.scroll=0;o.state=LIST;break;
 case FILTER:o.filter_origin=o.state;o.key=-1;o.state=KEY;break;
 case KEY_SAVE:{const char *s=lv_textarea_get_text(o.field);size_t cap=o.key<0?sizeof(o.query):sizeof(o.form[0]);
  if(strlen(s)>=cap){strcpy(o.status,N_("Value exceeds byte limit"));o.state=MESSAGE;break;}
  if(o.key<0){strcpy(o.query,s);o.scroll=0;o.state=LIST;}else{strcpy(o.form[o.key],s);o.state=FORM;}break;}
 case FORM_SAVE:{
  char input[450];snprintf(input,sizeof(input),"%s\n%s\n%s%s%s",o.form[0],o.form[1],o.form[2],fields()==4?"\n":"",fields()==4?o.form[3]:"");
  org_item_t row;if(!org_parse(o.id,input,o.db,&row,o.status,sizeof(o.status))){o.state=FORM;break;}
  job_t *j=job(SAVE);if(!j)return;unsigned at=o.new_record?j->db.count++:o.index;row.flags=o.new_record?0:j->db.rows[at].flags;j->db.rows[at]=row;submit(j);return;}
 case TOGGLE:{
  job_t *j=job(SAVE);if(!j)return;
  j->db.rows[o.index].flags^=1;
  submit(j);return;}
 case TRIP:case REMOVE:o.confirm=c;o.state=CONFIRM;break;
 case ACCEPT:{job_t *j=job(SAVE);if(!j)return;if(o.confirm==TRIP){
  for(unsigned i=0;i<j->db.count;++i)if(visible(&j->db.rows[i]))j->db.rows[i].flags=0;
 }else{memmove(j->db.rows+o.index,j->db.rows+o.index+1,(j->db.count-o.index-1)*sizeof(org_item_t));--j->db.count;}
 if(o.confirm==TRIP)o.scroll=0;
 submit(j);return;}
 case SUMS:o.state=TOTALS;break;
 case EXPORT_CSV:submit(job(EXPORT));return;
 case RELOAD:submit(job(LOAD));return;
 case BACK:
  if(o.state==PRIORITY || o.state==FORM_CHOICES)o.state=FORM;
  else if(o.state==CHOICES)o.state=o.filter_origin;
  else if(o.state==KEY)o.state=o.key<0?o.filter_origin:FORM;
  else if(o.state==FORM&&!o.new_record)o.state=ITEM;
  else if(o.state==CONFIRM)o.state=o.confirm==TRIP?OPTIONS:ITEM;
  else o.state=LIST;
  break;
 default:return;
 }render();
}
bool organizer_back(void)
{
 if(!o.p || o.state==LIST || o.state==BUSY || (o.state==MESSAGE && !o.db))return false;
 command(BACK);return true;
}
bool organizer_available(unsigned id){return id>=31&&id<=33;}
void organizer_close(void){worker_cancel(&o);free(o.db);o.db=NULL;o.p=NULL;}
static void removed(lv_event_t *e){if(lv_event_get_target(e)==o.p)organizer_close();}
void organizer_open(unsigned id,lv_obj_t *parent)
{
 organizer_close();if(!organizer_available(id))return;
 memset(&o,0,sizeof(o));o.p=parent;o.id=id;
 lv_obj_add_event_cb(parent,removed,LV_EVENT_DELETE,NULL);submit(job(LOAD));
}
bool organizer_selftest(char *result,size_t cap)
{
 org_db_t *db=calloc(1,sizeof(*db));if(!db){snprintf(result,cap,"No memory");return false;}
 char error[100];org_item_t r;bool ok=org_parse(31,"Inspect\n2\n2028-02-29",db,&r,error,sizeof(error))&&r.a==2;
 ok=ok&&!org_parse(31,"Bad\n2\n2027-02-29",db,&r,error,sizeof(error));
 ok=ok&&org_parse(32,"Cable\nField kit\n3",db,&r,error,sizeof(error))&&r.a==3;
 ok=ok&&org_parse(33,"Tea\nMeals\nUSD\n3.25",db,&r,error,sizeof(error))&&r.a==325;
 int64_t two=0;ok=ok&&org_decimal("4.75",&two)&&r.a+two==800&&!org_decimal("1.123",&two);
 free(db);if(!ok){snprintf(result,cap,"Organizer value checks failed");return false;}
 const char *root;if(!files_access_begin(0,0,&root)){snprintf(result,cap,"Internal unavailable");return false;}
 ok=org_data_test(root,result,cap);files_access_end(0);return ok;
}

static void host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)launch;
    organizer_open(id, content);
}
static bool host_keep(void) { return true; }
const app_host_t organizer_host = {.serves = organizer_available, .open = host_open, .close = organizer_close, .back = organizer_back, .keep = host_keep, .jobs = &o};
