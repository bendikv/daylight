#include "file_tools_data.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "mbedtls/sha256.h"
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#endif

bool file_digest_progress(FILE *f,char hex[65],bool (*cancel)(void *),void *context,void (*report)(void *,uint64_t))
{
    unsigned char *chunk=malloc(4096),digest[32];if(!chunk)return false;
#ifdef ESP_PLATFORM
    mbedtls_sha256_context ctx;mbedtls_sha256_init(&ctx);bool ok=mbedtls_sha256_starts(&ctx,0)==0;
#elif defined(__APPLE__)
    CC_SHA256_CTX ctx;bool ok=CC_SHA256_Init(&ctx)==1;
#else
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();bool ok=ctx&&EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1;
#endif
    uint64_t read=0;
    while(ok){
        if(cancel&&cancel(context)){errno=ECANCELED;ok=false;break;}
        size_t n=fread(chunk,1,4096,f);
        if(n){
#ifdef ESP_PLATFORM
            ok=mbedtls_sha256_update(&ctx,chunk,n)==0;
#elif defined(__APPLE__)
            ok=CC_SHA256_Update(&ctx,chunk,(CC_LONG)n)==1;
#else
            ok=EVP_DigestUpdate(ctx,chunk,n)==1;
#endif
        }
        read+=n;
        if(report && n)report(context,read);
        if(n<4096){if(ferror(f))ok=false;break;}
    }
#ifdef ESP_PLATFORM
    if(ok)ok=mbedtls_sha256_finish(&ctx,digest)==0;
    mbedtls_sha256_free(&ctx);
#elif defined(__APPLE__)
    if(ok)ok=CC_SHA256_Final(digest,&ctx)==1;
#else
    if(ok)ok=EVP_DigestFinal_ex(ctx,digest,NULL)==1;
    EVP_MD_CTX_free(ctx);
#endif
    free(chunk);if(ok){for(int i=0;i<32;++i)snprintf(hex+i*2,3,"%02x",digest[i]);}
    return ok;
}
bool file_digest(FILE *f,char hex[65],bool (*cancel)(void *),void *context)
{
    return file_digest_progress(f,hex,cancel,context,NULL);
}
bool file_digest_text(const char *p,char hex[65],bool manifest)
{
    if(strlen(p)<64)return false;
    for(unsigned i=0;i<64;++i){if(!isxdigit((unsigned char)p[i]))return false;hex[i]=(char)tolower((unsigned char)p[i]);}
    hex[64]=0;
    return !p[64] || (manifest && isspace((unsigned char)p[64]));
}
bool file_read_companion(const char *path,const char *filename,char expected[65])
{
    FILE *f=fopen(path,"rb");if(!f)return false;
    char line[FILES_PATH+80],hex[65];bool ok=false;
    const char *leaf=strrchr(filename,'/');leaf=leaf?leaf+1:filename;
    for(unsigned i=0;i<128 && fgets(line,sizeof(line),f);++i){
        if(!strchr(line,'\n') && !feof(f))break;
        line[strcspn(line,"\r\n")]=0;
        if(!file_digest_text(line,hex,true))continue;
        char *name=line+64;
        while(*name==' ' || *name=='\t')++name;
        if(*name=='*')++name;
        if(!*name || !strcmp(name,leaf)){
            strcpy(expected,hex);ok=true;break;
        }
    }
    fclose(f);if(!ok)errno=EINVAL;return ok;
}
bool file_read_page(const char *path,uint64_t page,uint64_t *length,char out[BOOK_PAGE+5])
{
    struct stat st;if(stat(path,&st)||!S_ISREG(st.st_mode)||st.st_size<0)return false;
    *length=(uint64_t)st.st_size;
    if(page>=(*length?((*length-1)/BOOK_PAGE+1):1)){errno=ERANGE;return false;}
    // Assign each UTF-8 code point to the page in which its first byte appears.
    uint64_t pos=page*BOOK_PAGE;
    if(pos>(uint64_t)LONG_MAX){errno=EFBIG;return false;}
    FILE *f=fopen(path,"rb");if(!f)return false;
    bool ok=fseek(f,(long)pos,SEEK_SET)==0;size_t n=ok?fread(out,1,BOOK_PAGE+3,f):0;
    if(ferror(f))ok=false;
    fclose(f);
    if(!ok)return false;
    size_t start=0,end=n<BOOK_PAGE?n:BOOK_PAGE;
    if(page)while(start<n&&start<3&&((unsigned char)out[start]&0xc0)==0x80)++start;
    while(end<n&&((unsigned char)out[end]&0xc0)==0x80)++end;
    if(end<start||!files_utf8(out+start,end-start,true)){errno=EILSEQ;return false;}
    memmove(out,out+start,end-start);out[end-start]=0;return true;
}

static uint32_t hash_bytes(uint32_t h,const void *ptr,size_t n)
{
    const unsigned char *p=ptr;while(n--){h^=*p++;h*=16777619u;}return h;
}
static bool state_path(const char *root,const book_state_t *s,unsigned slot,bool create,char path[272])
{
    char dir[246];if(!files_state_directory(root,"READING",dir,sizeof(dir),create))return false;
    uint32_t hash=hash_bytes(2166136261u,s->relative,strlen(s->relative));
    hash=hash_bytes(hash,&s->volume,sizeof(s->volume));hash=hash_bytes(hash,&s->serial,sizeof(s->serial));
    snprintf(path,272,"%s/%08" PRIX32 ".%s",dir,hash,slot?"RDB":"RDA");return true;
}
typedef struct {uint32_t magic,checksum;book_state_t state;} record_t;
static bool same_title(const book_state_t *a,const book_state_t *b)
{return a->volume==b->volume&&a->serial==b->serial&&strcmp(a->relative,b->relative)==0;}
static int state_slot(const char *root,const book_state_t *id,unsigned k,book_state_t *r)
{
    char path[272];if(!state_path(root,id,k,false,path))return errno==ENOENT?0:-1;
    FILE *f=fopen(path,"rb");if(!f)return errno==ENOENT?0:-1;
    record_t disk;
    bool ok=fread(&disk,1,sizeof(disk),f)==sizeof(disk)&&fgetc(f)==EOF&&!ferror(f)&&disk.magic==0x424b3031u&&
        disk.checksum==hash_bytes(2166136261u,&disk.state,sizeof(disk.state))&&
        memchr(disk.state.relative,0,sizeof(disk.state.relative))&&disk.state.count<=BOOK_MARKS;
    fclose(f);if(!ok){errno=EIO;return -1;}
    if(!same_title(&disk.state,id)){errno=EEXIST;return -2;}
    *r=disk.state;return 1;
}
bool book_state_load(const char *root,book_state_t *s)
{
    book_state_t a,b;int first=state_slot(root,s,0,&a),second=state_slot(root,s,1,&b);
    if(first==-2||second==-2)return false;
    if(first!=1&&second!=1)return first==0&&second==0;
    uint64_t size=s->bytes;
    book_state_t found=first==1&&(second!=1||(int32_t)(a.version-b.version)>0)?a:b;
    if(found.bytes==size)*s=found;
    else s->version=found.version;
    return true;
}
bool book_state_save(const char *root,book_state_t *s)
{
    uint32_t next=s->version+1;char path[272];book_state_t prior;
    if(state_slot(root,s,next&1,&prior)==-2)return false;
    if(!state_path(root,s,next&1,true,path))return false;
    FILE *f=fopen(path,"wb");if(!f)return false;
    record_t rec={.magic=0x424b3031u};rec.state=*s;rec.state.version=next;
    rec.checksum=hash_bytes(2166136261u,&rec.state,sizeof(rec.state));
    bool ok=fwrite(&rec,1,sizeof(rec),f)==sizeof(rec)&&fflush(f)==0&&fsync(fileno(f))==0;
    if(fclose(f))ok=false;
    if(ok)ok=state_slot(root,s,next&1,&prior)==1&&prior.version==next;
    if(ok)s->version=next;
    return ok;
}
bool file_tools_data_test(const char *root,char *msg,size_t cap)
{
    char dir[240],path[272],meta[272],hex[65],old[65],page[BOOK_PAGE+5];uint64_t size=0;
    if(!files_private_test_dir(root,"BKT",dir,sizeof(dir))){snprintf(msg,cap,"Cannot reserve private fixture");return false;}
    snprintf(path,sizeof(path),"%s/book.txt",dir);FILE *f=fopen(path,"wb");bool ok=f&&fwrite("abc",1,3,f)==3;
    if(f&&fclose(f))ok=false;
    f=ok?fopen(path,"rb"):NULL;ok=f&&file_digest(f,hex,NULL,NULL)&&!strcmp(hex,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    if(f)fclose(f);
    char companion[272],reference[65]={0};snprintf(companion,sizeof(companion),"%s/book.txt.sha256",dir);
    if(ok)strcpy(old,hex);
    f=ok?fopen(companion,"wb"):NULL;
    ok=f && fprintf(f,"%064d  other.txt\n%s  book.txt\n",0,old)>0;
    if(f && fclose(f))ok=false;
    ok=ok && file_read_companion(companion,"book.txt",reference) && !strcmp(old,reference);
    f=ok?fopen(path,"ab"):NULL;ok=f!=NULL;
    if(ok){for(unsigned i=3;i<BOOK_PAGE-1;++i)fputc('x',f);ok=fputs("\xe2\x82\xac" "Second page",f)>=0;}
    if(f&&fclose(f))ok=false;
    f=ok?fopen(path,"rb"):NULL;ok=f&&file_digest(f,hex,NULL,NULL)&&strcmp(hex,reference)&&file_digest_text(old,hex,false);
    if(f)fclose(f);
    ok=ok&&file_read_page(path,0,&size,page)&&strlen(page)==BOOK_PAGE+2&&file_read_page(path,1,&size,page)&&!strcmp(page,"Second page");
    book_state_t state={.bytes=size,.page=1,.marks={1},.count=1};strcpy(state.relative,"book.txt");
    ok=ok&&book_state_save(dir,&state);state.page=0;state.count=0;
    ok=ok&&book_state_load(dir,&state)&&state.page==1&&state.count==1&&state.marks[0]==1;
    for(unsigned k=0;k<2;++k)if(state_path(dir,&state,k,false,meta))unlink(meta);
    snprintf(meta,sizeof(meta),"%s/READING/DAYSTATE.TAG",dir);unlink(meta);
    snprintf(meta,sizeof(meta),"%s/READING",dir);rmdir(meta);unlink(path);unlink(companion);if(rmdir(dir))ok=false;
    snprintf(msg,cap,"%s",ok?"SHA-256, changed content, UTF-8 page boundary and saved bookmark passed":"File tool fixture failed");return ok;
}
