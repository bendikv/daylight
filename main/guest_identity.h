#pragma once
#include "files_store.h"
#include <string.h>

static inline bool guest_id_valid(const char *id)
{
    size_t n=id?strnlen(id,64):0;
    if(n<3 || n>63 || !strchr(id,'.') || !strncmp(id,"org.daylight.",13))return false;
    bool start=true;
    for(size_t i=0;i<n;i++) {
        char c=id[i];
        if(c=='.'){if(start || id[i-1]=='-')return false;start=true;}
        else {if(!(c>='a'&&c<='z') && !(c>='0'&&c<='9') && (c!='-' || start))return false;start=false;}
    }
    return !start && id[n-1]!='-';
}
static inline bool guest_title_valid(const char *title)
{
    size_t n=title?strnlen(title,49):0;
    if(!n || n>48 || !files_utf8(title,n,false))return false;
    for(size_t i=0;i<n;i++)if((unsigned char)title[i]<32 || title[i]==127)return false;
    return true;
}
static inline bool guest_hash_valid(const char *hash)
{
    return hash && strnlen(hash,65)==64 && strspn(hash,"0123456789abcdef")==64;
}
