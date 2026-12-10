#include "files_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static void path_for(char path[272], const char *root, const char *name)
{
    int n = snprintf(path, 272, "%s/%s", root, name);
    assert(n > 0 && n < 272);
}

static void put_file(const char *root, const char *name, unsigned size)
{
    char path[272];
    path_for(path, root, name);
    FILE *file = fopen(path, "wb");
    assert(file);
    for (unsigned i = 0; i < size; ++i) assert(fputc('a', file) == 'a');
    assert(fclose(file) == 0);
    struct utimbuf times = {.actime = 1700000000 + size, .modtime = 1700000000 + size};
    assert(utime(path, &times) == 0);
}

static void folder(const char *root, const char *name)
{
    char path[272];
    path_for(path, root, name);
    assert(mkdir(path, 0777) == 0);
}

static void same_result(const files_store_t *store, const files_job_t *job, files_result_t *result)
{
    files_store_t uncached = *store;
    uncached.index = NULL;
    files_result_t plain;
    files_store_run(&uncached, job, &plain);
    files_store_run(store, job, result);
    assert(plain.ok && result->ok);
    assert(plain.count == result->count && plain.before == result->before && plain.after == result->after);
    assert(!strcmp(plain.message, result->message));
    for (int i = 0; i < plain.count; ++i) {
        const files_entry_t *want = &plain.entries[i], *got = &result->entries[i];
        assert(!strcmp(want->name, got->name) && !strcmp(want->label, got->label));
        assert(want->bytes == got->bytes && want->modified == got->modified && want->folder == got->folder);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *root = argv[1];
    folder(root, "Archive");
    folder(root, "Pictures");
    for (unsigned i = 0; i < 40; ++i) {
        char name[96];
        snprintf(name, sizeof(name), "Note%02u - a saved note with a longer filename.txt", i);
        put_file(root, name, i);
    }
    put_file(root, "Ёлка.txt", 100);

    files_index_t *index = NULL;
    files_store_t store = {.roots = {root, root}, .index = &index};
    files_job_t job = {.op = FS_LIST, .volume = 1, .destination = 1, .card_generation = 7};
    files_result_t result;
    for (files_sort_t order = FILES_NAME; order <= FILES_DATE; ++order) {
        job.sort = order;
        job.cursor.name[0] = 0;
        job.backwards = false;
        same_result(&store, &job, &result);
        assert(index && result.count == FILES_PAGE && !result.before && result.after);
        job.cursor = result.entries[FILES_PAGE - 1];
        same_result(&store, &job, &result);
        assert(result.before && result.after);
        job.cursor = result.entries[0];
        job.backwards = true;
        same_result(&store, &job, &result);
        assert(!result.before && result.after);
    }

    job.cursor.name[0] = 0;
    job.backwards = false;
    strcpy(job.filter, "ёлКА");
    same_result(&store, &job, &result);
    assert(result.count == 1 && !strcmp(result.entries[0].name, "Ёлка.txt"));

    /* Simulate another writer under the volume lock and then replacing the card. */
    put_file(root, "Ёлка.txt", 200);
    ++store.card_revision;
    same_result(&store, &job, &result);
    assert(result.entries[0].bytes == 200);
    char path[272];
    path_for(path, root, "Ёлка.txt");
    assert(unlink(path) == 0);
    ++job.card_generation;
    same_result(&store, &job, &result);
    assert(index && result.count == 0);

    /* The manual Refresh path discards a prior result before asking for page one. */
    put_file(root, "Ёлка.txt", 300);
    files_index_clear(&index);
    same_result(&store, &job, &result);
    assert(index && result.count == 1 && result.entries[0].bytes == 300);

    job.op = FS_READ;
    strcpy(job.path, "Removed since listing.txt");
    files_store_run(&store, &job, &result);
    assert(!result.ok && !index);
    job.op = FS_LIST;
    job.path[0] = 0;
    same_result(&store, &job, &result);
    assert(index);
    job.op = FS_MKDIR;
    strcpy(job.path, "New folder");
    files_store_run(&store, &job, &result);
    assert(result.ok && !index);

    folder(root, "Large");
    char large[272];
    path_for(large, root, "Large");
    for (unsigned i = 0; i < 4097; ++i) {
        char name[16];
        snprintf(name, sizeof(name), "%04u.txt", i);
        put_file(large, name, 0);
    }
    job.op = FS_LIST;
    job.sort = FILES_NAME;
    job.filter[0] = 0;
    strcpy(job.path, "Large");
    same_result(&store, &job, &result);
    assert(!index && result.count == FILES_PAGE && result.after);
    strcpy(job.filter, "4096");
    same_result(&store, &job, &result);
    assert(!index && result.count == 1 && !strcmp(result.entries[0].name, "4096.txt"));
    return 0;
}
