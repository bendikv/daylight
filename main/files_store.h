#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { FILES_PATH = 220, FILES_PAGE = 8, FILES_TEXT = 2048 };
typedef enum { FILES_NAME, FILES_SIZE, FILES_DATE } files_sort_t;
typedef enum {
    FS_LIST, FS_TRASH_LIST, FS_READ, FS_MKDIR, FS_CREATE, FS_SAVE, FS_RENAME,
    FS_COPY, FS_MOVE, FS_TRASH, FS_RESTORE, FS_PURGE,
    FS_SD_MOUNT, FS_SD_EJECT
} files_op_t;

typedef struct {
    char name[FILES_PATH];              // Exact key for directory navigation or a trash ID.
    char label[FILES_PATH];             // Original relative name for a trash item.
    uint64_t bytes;
    int64_t modified;
    bool folder, incomplete;
} files_entry_t;

typedef struct {
    files_op_t op;
    unsigned volume, destination;
    uint32_t session, card_generation, card_serial;
    char path[FILES_PATH], to[FILES_PATH], filter[48], text[FILES_TEXT + 1];
    files_entry_t cursor;
    files_sort_t sort;
    bool backwards;
} files_job_t;

typedef struct {
    files_entry_t entries[FILES_PAGE];
    int count;
    bool ok, before, after, editable, indexed;
    char message[128], text[FILES_TEXT + 1];
} files_result_t;

typedef struct files_index files_index_t;

typedef struct {
    const char *roots[2];
    bool (*canceled)(void *context);
    void *context;
    // Optional index. Use only while holding the volume lock for this generation and revision.
    files_index_t **index;
    uint32_t card_revision;
} files_store_t;

bool files_join(char *out, size_t cap, const char *parent, const char *name);
bool files_resolve(const char *root,const char *rel,char out[272]);
void files_store_run(const files_store_t *store, const files_job_t *job, files_result_t *result);
void files_index_clear(files_index_t **index);
bool files_store_selftest(const char *root, char *result, size_t cap);
bool files_state_directory(const char *root,const char *name,char *path,size_t capacity,bool create);
bool files_private_test_dir(const char *root,const char *prefix,char *path,size_t capacity);
bool files_utf8(const char *bytes,size_t size,bool text_controls);
