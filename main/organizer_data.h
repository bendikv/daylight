#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
enum { ORG_MAX=40, ORG_LABEL=56, ORG_GROUP=40, ORG_DETAIL=24, ORG_EXTRA=8 };
typedef struct {
 char name[ORG_LABEL],group[ORG_GROUP],detail[ORG_DETAIL],extra[ORG_EXTRA];
 int64_t a;
 uint32_t flags;
} org_item_t;
typedef struct {
 uint32_t generation,count;
 org_item_t rows[ORG_MAX];
} org_db_t;
bool org_parse(unsigned id,const char *input,const org_db_t *db,org_item_t *out,char *error,size_t cap);
void org_format(unsigned id,const org_item_t *row,char *out,size_t cap);
const char *org_fields(unsigned id);
int64_t org_day(const char *date);
bool org_decimal(const char *s,int64_t *cents);
bool org_load(const char *root,unsigned id,org_db_t *db);
bool org_save(const char *root,unsigned id,org_db_t *db);
bool org_export(const char *root,unsigned id,const org_db_t *db,char *name,size_t cap);
bool org_data_test(const char *root,char *msg,size_t cap);
