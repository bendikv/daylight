#pragma once
#include "files_store.h"
#include <stdio.h>
enum { BOOK_PAGE = 384, BOOK_MARKS=4 };
typedef struct {
    char relative[FILES_PATH];
    uint32_t volume,serial,version;
    uint64_t bytes,page,marks[BOOK_MARKS];
    unsigned count;
} book_state_t;
bool file_digest_progress(FILE *f,char hex[65],bool (*cancel)(void *),void *context,void (*report)(void *,uint64_t));
bool file_digest(FILE *f,char hex[65],bool (*cancel)(void *),void *context);
bool file_digest_text(const char *input,char hex[65],bool manifest);
bool file_read_companion(const char *path,const char *filename,char expected[65]);
bool file_read_page(const char *path,uint64_t pg,uint64_t *length,char out[BOOK_PAGE+5]);
bool book_state_load(const char *root,book_state_t *state);
bool book_state_save(const char *root,book_state_t *state);
bool file_tools_data_test(const char *root,char *result,size_t cap);
