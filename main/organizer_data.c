#include "organizer_data.h"
#include "lang.h"
#include "files_store.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static bool store(char *dst,size_t cap,const char *s)
{
 if(strlen(s)>=cap)return false;
 strcpy(dst,s);return true;
}
static bool integer(const char *s,int64_t *v)
{
 if(!*s)return false;
 char *end;errno=0;long long a=strtoll(s,&end,10);
 if(errno||*end||a<0||a>1000000000LL)return false;
 *v=a;return true;
}
bool org_decimal(const char *s,int64_t *cents)
{
 if(!isdigit((unsigned char)*s))return false;
 int64_t whole=0;
 while(isdigit((unsigned char)*s)){whole=whole*10+*s++-'0';if(whole>1000000000)return false;}
 int part=0;if(*s=='.'){++s;if(!isdigit((unsigned char)*s))return false;part=10*(*s++-'0');if(isdigit((unsigned char)*s))part+=*s++-'0';}
 if(*s)return false;
 *cents=whole*100+part;return true;
}
int64_t org_day(const char *s)
{
 int y=0,m=0,d=0;char extra;
 if(strlen(s)!=10 || sscanf(s,"%4d-%2d-%2d%c",&y,&m,&d,&extra)!=3 || y<1970 || y>2150 || m<1 || m>12)return -1;
 const int months[]={31,28,31,30,31,30,31,31,30,31,30,31};
 bool leap=y%4==0&&(y%100!=0||y%400==0);
 if(d<1||d>months[m-1]+(m==2&&leap))return -1;
 y-=m<=2;int era=y/400;int yoe=y-era*400;
 return era*146097LL+yoe*365+yoe/4-yoe/100+(153*(m+(m>2?-3:9))+2)/5+d-1-719468;
}
const char *org_fields(unsigned id)
{
 return id==31?N_("Title / priority 1-3 / due YYYY-MM-DD or -"):id==32?N_("Item / kit name / quantity"):N_("Purchase / category / currency / amount");
}
bool org_parse(unsigned id,const char *input,const org_db_t *db,org_item_t *r,char *err,size_t cap)
{
 if(strlen(input)>700){snprintf(err,cap,"%s",N_("Record exceeds 700 bytes"));return false;}
 (void)db;
 char copy[702];strcpy(copy,input);char *f[6]={"","","","","",""};char *p=copy;int n=0;
 do{if(n==6){snprintf(err,cap,"%s",N_("Too many lines"));return false;}f[n++]=p;char *end=strchr(p,'\n');if(!end)break;*end=0;p=end+1;}while(p);
 memset(r,0,sizeof(*r));
 const char *why=NULL;
 if(n!=(id==33?4:3))why=N_("Check the number of fields");
 else if(!*f[0])why=id==31?N_("Enter a task title"):id==32?N_("Enter an item name"):N_("Enter a purchase name");
 else if(!store(r->name,sizeof(r->name),f[0]))why=N_("Shorten the name to 55 bytes");
 else if(id==31){
     if(!integer(f[1],&r->a) || r->a<1 || r->a>3)why=N_("Choose priority 1, 2 or 3");
     else if(*f[2] && strcmp(f[2],"-") && org_day(f[2])<0)why=N_("Use a valid date as YYYY-MM-DD");
     else if(!store(r->detail,sizeof(r->detail),f[2]))why=N_("Due date is too long");
 }else if(id==32 || id==33){
     if(!*f[1])why=id==32?N_("Enter a kit name"):N_("Enter a category");
     else if(!store(r->group,sizeof(r->group),f[1]))why=N_("Shorten the group to 39 bytes");
     else if(id==32 && (!integer(f[2],&r->a) || !r->a))why=N_("Enter a positive whole quantity");
     else if(id==33){
         if(strlen(f[2])!=3)why=N_("Use a 3-letter currency such as USD");
         else for(int i=0;i<3;i++){
             unsigned char c=(unsigned char)f[2][i];
             if(!((c>='a' && c<='z') || (c>='A' && c<='Z')))why=N_("Currency uses letters A to Z");
             r->extra[i]=(char)toupper(c);
         }
         if(!why && !org_decimal(f[3],&r->a))why=N_("Use an amount such as 12.50");
     }
 }else why=N_("Unknown record type");
 bool ok=why==NULL;
 if(why)snprintf(err,cap,"%s",why);
 return ok;
}
void org_format(unsigned id,const org_item_t *r,char *out,size_t cap)
{
 
 switch(id){
 case 31:snprintf(out,cap,"%s\n%" PRId64 "\n%s",r->name,r->a,r->detail);break;
 case 32:snprintf(out,cap,"%s\n%s\n%" PRId64,r->name,r->group,r->a);break;
 case 33:snprintf(out,cap,"%s\n%s\n%s\n%" PRId64 ".%02" PRId64,r->name,r->group,r->extra,r->a/100,r->a%100);break;
 default:*out=0;break;
 }
}

typedef struct{uint32_t magic,version,id,bytes,checksum;} header_t;
static uint32_t checksum(const void *ptr,size_t n)
{
 const uint8_t *p=ptr;uint32_t c=0xffffffff;
 while(n--){c^=*p++;for(int i=0;i<8;++i)c=(c>>1)^((0u-(c&1u))&0xedb88320u);}return ~c;
}
static bool database_path(const char *root,unsigned id,int slot,char s[272],bool create)
{
 if(id<31||id>33||strlen(root)>232){errno=EINVAL;return false;}
 char dir[254];if(!files_state_directory(root,"ORGANIZE",dir,sizeof(dir),create))return false;
 snprintf(s,272,"%s/O%02u%c.DAT",dir,id,slot?'B':'A');return true;
}
static int load_slot(const char *root,unsigned id,int slot,org_db_t *db)
{
 char path[272];if(!database_path(root,id,slot,path,false))return errno==ENOENT?0:-1;
 FILE *f=fopen(path,"rb");if(!f)return errno==ENOENT?0:-1;
 memset(db,0,sizeof(*db));header_t h;bool ok=fread(&h,1,sizeof(h),f)==sizeof(h)&&h.magic==0x4f524744&&h.version==1&&h.id==id&&h.bytes>=offsetof(org_db_t,rows)&&h.bytes<=sizeof(*db)&&
  fread(db,1,h.bytes,f)==h.bytes&&h.checksum==checksum(db,h.bytes)&&db->count<=ORG_MAX&&
  h.bytes==offsetof(org_db_t,rows)+db->count*sizeof(org_item_t);
 fclose(f);if(!ok)return -1;
 for(unsigned i=0;i<db->count;++i){
  org_item_t *r=&db->rows[i];
  if(!memchr(r->name,0,sizeof(r->name))||!memchr(r->group,0,sizeof(r->group))||
    !memchr(r->detail,0,sizeof(r->detail))||!memchr(r->extra,0,sizeof(r->extra)))return -1;
 }

 return 1;
}
bool org_load(const char *root,unsigned id,org_db_t *db)
{
 org_db_t *b=malloc(sizeof(*b));if(!b)return false;
 int sa=load_slot(root,id,0,db),sb=load_slot(root,id,1,b);
 if(sb==1&&(sa!=1||(int32_t)(b->generation-db->generation)>0))*db=*b;
 free(b);
 if(sa==1||sb==1)return true;
 if(sa<0||sb<0){errno=EIO;return false;}
 memset(db,0,sizeof(*db));
 return true;
}
bool org_save(const char *root,unsigned id,org_db_t *db)
{
 uint32_t old=db->generation;db->generation++;
 char path[272];
 if(!database_path(root,id,db->generation&1,path,true)){db->generation=old;return false;}
 FILE *f=fopen(path,"wb");if(!f){db->generation=old;return false;}
 size_t bytes=offsetof(org_db_t,rows)+db->count*sizeof(org_item_t);
 header_t h={0x4f524744,1,id,bytes,checksum(db,bytes)};
 bool ok=fwrite(&h,1,sizeof(h),f)==sizeof(h)&&fwrite(db,1,bytes,f)==bytes&&fflush(f)==0&&fsync(fileno(f))==0;
 if(fclose(f))ok=false;
 if(ok){org_db_t *check=malloc(sizeof(*check));ok=check&&load_slot(root,id,db->generation&1,check)==1&&check->generation==db->generation;free(check);}
 if(!ok)db->generation=old;
 return ok;
}
static void csv(FILE *f,const char *s)
{
 fputc('"',f);for(;*s;++s){if(*s=='"')fputc('"',f);fputc(*s,f);}fputc('"',f);
}
bool org_export(const char *root,unsigned id,const org_db_t *db,char *name,size_t cap)
{
 if(strlen(root)>235)return false;
 char path[272];FILE *f=NULL;int fd=-1;
 for(int n=1;n<1000;++n){
  snprintf(name,cap,"ORG%02u%03d.%s",id,n,"CSV");
  snprintf(path,sizeof(path),"%s/%s",root,name);fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0666);
  if(fd>=0)break;
  if(errno!=EEXIST)return false;
 }
 if(fd<0)return false;
 f=fdopen(fd,"wb");if(!f){close(fd);unlink(path);return false;}
 if(id==33)fputs("Purchase,Category,Currency,Amount\r\n",f);
 else fputs("Name,Data\r\n",f);
 for(unsigned i=0;i<db->count;++i){const org_item_t *r=&db->rows[i];
  if(id==33){csv(f,r->name);fputc(',',f);csv(f,r->group);fputc(',',f);csv(f,r->extra);fprintf(f,",%" PRId64 ".%02" PRId64 "\r\n",r->a/100,r->a%100);}
  else {char info[700];org_format(id,r,info,sizeof(info));csv(f,r->name);fputc(',',f);csv(f,info);fputs("\r\n",f);}
 }
 bool ok=!ferror(f)&&fflush(f)==0&&fsync(fd)==0;if(fclose(f))ok=false;if(!ok)unlink(path);return ok;
}

bool org_data_test(const char *root,char *msg,size_t cap)
{
    char dir[230],path[272],name[30]={0},error[90],exported[350]={0};
    if(!files_private_test_dir(root,"ORT",dir,sizeof(dir))){snprintf(msg,cap,"Cannot reserve organizer fixture");return false;}
    org_db_t *db=calloc(1,sizeof(*db)),*readback=calloc(1,sizeof(*db));
    bool ok=db&&readback;
    if(ok){
        db->count=2;ok=org_parse(33,"Tea, mild\nMeals\nusd\n3.25",db,&db->rows[0],error,sizeof(error))&&
            org_parse(33,"Soup\nMeals\nUSD\n4.75",db,&db->rows[1],error,sizeof(error))&&org_save(dir,33,db);
    }
    ok=ok&&org_load(dir,33,readback)&&readback->count==2&&readback->rows[0].a+readback->rows[1].a==800&&
        org_export(dir,33,readback,name,sizeof(name));
    if(ok){
        snprintf(path,sizeof(path),"%s/%s",dir,name);FILE *f=fopen(path,"rb");
        ok=f&&fread(exported,1,sizeof(exported)-1,f)>0&&!ferror(f)&&
            strstr(exported,"\"Tea, mild\",\"Meals\",\"USD\",3.25\r\n")&&strstr(exported,"\"Soup\",\"Meals\",\"USD\",4.75\r\n");
        if(f)fclose(f);
    }
    if(ok){
        strcpy(db->rows[0].name,"Replacement");ok=org_save(dir,33,db)&&org_load(dir,33,readback)&&!strcmp(readback->rows[0].name,"Replacement");
        if(ok&&database_path(dir,33,db->generation&1,path,false)){
            FILE *f=fopen(path,"wb");ok=f&&fputs("torn test record",f)>=0;
            if(f&&fclose(f))ok=false;
            ok=ok&&org_load(dir,33,readback)&&!strcmp(readback->rows[0].name,"Tea, mild");
        }else ok=false;
    }
    if(ok){
        memset(db,0,sizeof(*db));db->count=1;
        ok=org_parse(31,"Inspect\n2\n2028-02-29",db,&db->rows[0],error,sizeof(error))&&org_save(dir,31,db);
        db->rows[0].flags=1;ok=ok&&org_save(dir,31,db)&&org_load(dir,31,readback)&&readback->rows[0].flags==1;
    }
    if(ok){
        memset(db,0,sizeof(*db));db->count=3;
        for(unsigned i=0;i<3;++i){ok=ok&&org_parse(32,"Cable\nField kit\n2",db,&db->rows[i],error,sizeof(error));db->rows[i].flags=1;}
        ok=ok&&org_save(dir,32,db);for(unsigned i=0;i<3;++i)db->rows[i].flags=0;
        ok=ok&&org_save(dir,32,db)&&org_load(dir,32,readback)&&readback->count==3;
        for(unsigned i=0;i<3;++i)ok=ok&&readback->rows[i].flags==0;
    }
    if(name[0]){snprintf(path,sizeof(path),"%s/%s",dir,name);unlink(path);}
    for(unsigned id=31;id<=33;++id)for(int k=0;k<2;++k)if(database_path(dir,id,k,path,false))unlink(path);
    snprintf(path,sizeof(path),"%s/ORGANIZE/DAYSTATE.TAG",dir);unlink(path);
    snprintf(path,sizeof(path),"%s/ORGANIZE",dir);rmdir(path);
    if(rmdir(dir))ok=false;
    free(db);free(readback);
    snprintf(msg,cap,"%s",ok?"Tasks, trip reset, expenses CSV and snapshot recovery passed":"Organizer fixture failed");return ok;
}
