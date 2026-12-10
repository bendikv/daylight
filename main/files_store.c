#include "files_store.h"
#include "lang.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { LOCAL_PATH = 272, CHUNK = 2048, MAX_DEPTH = 12, INDEX_ENTRIES = 4096, INDEX_NAMES = 256 * 1024 };
#define SERVICE_DIRECTORY "DLFM.SYS"

typedef struct {
    uint64_t bytes;
    int64_t modified;
    uint32_t name;
    bool folder;
} index_entry_t;

struct files_index {
    index_entry_t *entries;
    char *names;
    size_t count, capacity, used, names_capacity;
    uint32_t generation, revision;
    char path[LOCAL_PATH];
};

void files_index_clear(files_index_t **index)
{
    if (!*index) return;
    free((*index)->entries);
    free((*index)->names);
    free(*index);
    *index = NULL;
}

static void *index_resize(void *buffer, size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(buffer, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(buffer, bytes);
#endif
}

static files_index_t *index_create(const char *path, uint32_t generation, uint32_t revision)
{
    files_index_t *index = index_resize(NULL, sizeof(*index));
    if (!index) return NULL;
    *index = (files_index_t){.generation = generation, .revision = revision};
    strcpy(index->path, path);
    return index;
}

static bool index_append(files_index_t *index, const files_entry_t *entry)
{
    size_t length = strlen(entry->name) + 1;
    if (index->count == INDEX_ENTRIES || length > INDEX_NAMES - index->used) return false;
    if (index->count == index->capacity) {
        size_t capacity = index->capacity ? index->capacity * 2 : 32;
        index_entry_t *entries = index_resize(index->entries, capacity * sizeof(*entries));
        if (!entries) return false;
        index->entries = entries;
        index->capacity = capacity;
    }
    if (index->used + length > index->names_capacity) {
        size_t capacity = index->names_capacity ? index->names_capacity * 2 : 1024;
        while (capacity < index->used + length) capacity *= 2;
        char *names = index_resize(index->names, capacity);
        if (!names) return false;
        index->names = names;
        index->names_capacity = capacity;
    }
    memcpy(index->names + index->used, entry->name, length);
    index->entries[index->count++] = (index_entry_t){
        .bytes = entry->bytes, .modified = entry->modified, .name = (uint32_t)index->used, .folder = entry->folder,
    };
    index->used += length;
    return true;
}

static bool component_ok(const char *s)
{
    size_t n = strlen(s);
    if (!n || !files_utf8(s,n,false) || n >= FILES_PATH || s[n-1] == '.' || s[n-1] == ' ' ||
        !strcasecmp(s, SERVICE_DIRECTORY)) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        if (*p < 32 || *p == 127 || strchr("/\\:*?\"<>|", *p)) return false;
    return true;
}

bool files_join(char *out, size_t cap, const char *parent, const char *name)
{
    if (!component_ok(name)) return false;
    int len = snprintf(out, cap, "%s%s%s", parent, *parent ? "/" : "", name);
    return len >= 0 && (size_t)len < cap;
}

static int entry_stat(const char *path, struct stat *st)
{
#ifdef ESP_PLATFORM
    return stat(path, st); // FAT has no symlinks.
#else
    int ret = lstat(path, st);
    if (ret == 0 && S_ISLNK(st->st_mode)) { errno = EACCES; return -1; }
    return ret;
#endif
}

// Resolve one component at a time so a desktop symlink cannot escape a volume.
// An absent last component is allowed for creation.
bool files_resolve(const char *root, const char *rel, char out[LOCAL_PATH])
{
    if (!root || strlen(root) >= LOCAL_PATH || *rel == '/') { errno = EINVAL; return false; }
    strcpy(out, root);
    for (const char *p = rel; *p;) {
        const char *sep = strchr(p, '/');
        size_t len = sep ? (size_t)(sep-p) : strlen(p);
        char part[FILES_PATH];
        if (!len || len >= sizeof(part) || strlen(out)+len+2 > LOCAL_PATH) {
            errno = ENAMETOOLONG; return false;
        }
        memcpy(part, p, len); part[len] = 0;
        if (!component_ok(part) || (sep && !sep[1])) { errno = EINVAL; return false; }
        strcat(out, "/"); strcat(out, part);
        struct stat st;
        if (entry_stat(out, &st) != 0 && (errno != ENOENT || sep)) return false;
        if (!sep) break;
        p = sep+1;
    }
    return true;
}

static bool canceled(const files_store_t *store)
{
    if (store->canceled && store->canceled(store->context)) { errno = ECANCELED; return true; }
    return false;
}

static bool absent(const char *path)
{
    struct stat st;
    if (entry_stat(path, &st) == 0) { errno = EEXIST; return false; }
    return errno == ENOENT;
}

static bool close_sync(FILE *f, bool ok)
{
    int error = ok ? 0 : (errno ? errno : EIO);
    if (!error && (fflush(f) || fsync(fileno(f)))) error = errno;
    if (fclose(f) && !error) error = errno;
    if (error) errno = error;
    return !error;
}

static bool write_new(const char *path, const char *data, size_t n)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "wb");
    if (!f) { close(fd); return false; }
    return close_sync(f, fwrite(data, 1, n, f) == n);
}

static bool compose(char out[LOCAL_PATH], const char *dir, const char *name)
{
    int n = snprintf(out, LOCAL_PATH, "%s/%s", dir, name);
    if (n >= 0 && n < LOCAL_PATH) return true;
    errno = ENAMETOOLONG; return false;
}

static bool managed(const char *root, char dir[LOCAL_PATH], bool create)
{
    char tag[LOCAL_PATH], content[16];
    static const char marker[] = "DaylightFiles1";
    if (!compose(dir, root, SERVICE_DIRECTORY) || !compose(tag, dir, "OWNER.TXT")) return false;
    struct stat st;
    if (entry_stat(dir, &st) != 0) {
        if (!create || errno != ENOENT || mkdir(dir, 0777)) return false;
        return write_new(tag, marker, sizeof(marker));
    }
    if (!S_ISDIR(st.st_mode) || entry_stat(tag, &st) != 0) { errno = EACCES; return false; }
    FILE *f = fopen(tag, "rb");
    if (!f) return false;
    size_t n = fread(content, 1, sizeof(content), f);
    fclose(f);
    if (n == sizeof(marker) && !memcmp(content, marker, n)) return true;
    errno = EACCES; return false;
}

static bool work_paths(const char *root, char key[13], char meta[LOCAL_PATH], char object[LOCAL_PATH])
{
    static uint32_t next;
    char dir[LOCAL_PATH], name[13];
    if (!managed(root, dir, true)) return false;
    for (int i = 0; i < 8192; ++i) {
        snprintf(key, 13, "D%07X", (unsigned)(++next & 0xfffffff));
        snprintf(name, sizeof(name), "%.8s.INF", key); compose(meta, dir, name);
        snprintf(name, sizeof(name), "%.8s.DAT", key); compose(object, dir, name);
        char stage[LOCAL_PATH]; strcpy(stage,object); strcpy(stage+strlen(stage)-3,"TMP");
        if (absent(meta) && absent(object) && absent(stage)) return true;
        if (errno != EEXIST) return false;
    }
    errno = ENOSPC; return false;
}

static bool trash_paths(const char *root, const char *key, char meta[LOCAL_PATH],
                        char object[LOCAL_PATH], char original[FILES_PATH])
{
    if (strlen(key) != 8 || key[0] != 'D') { errno = EINVAL; return false; }
    for (int i = 1; i < 8; ++i)
        if (!isxdigit((unsigned char)key[i])) { errno = EINVAL; return false; }
    char dir[LOCAL_PATH], name[13];
    if (!managed(root, dir, false)) return false;
    snprintf(name, sizeof(name), "%.8s.INF", key); compose(meta, dir, name);
    snprintf(name, sizeof(name), "%.8s.DAT", key); compose(object, dir, name);
    struct stat st;
    if (entry_stat(meta, &st) || st.st_size <= 0 || (uint64_t)st.st_size >= FILES_PATH) {
        errno = EINVAL; return false;
    }
    FILE *f = fopen(meta, "rb");
    if (!f) return false;
    size_t n = fread(original, 1, (size_t)st.st_size, f);
    bool ok = !ferror(f) && n == (size_t)st.st_size && !memchr(original, 0, n);
    fclose(f);
    original[n] = 0;
    if (!ok) errno = EINVAL;
    return ok;
}

static bool to_trash(const char *root, const char *rel, const char *source,
                     char meta[LOCAL_PATH], char object[LOCAL_PATH])
{
    char key[13];
    if (!work_paths(root, key, meta, object) || !write_new(meta, rel, strlen(rel))) return false;
    if (rename(source, object) == 0) return true;
    int err = errno; unlink(meta); errno = err; return false;
}

static bool contains_text(const char *name, const char *filter)
{
    return lang_contains(name, filter);
}

static int compare(const files_entry_t *a, const files_entry_t *b, files_sort_t order)
{
    if (a->folder != b->folder) return a->folder ? -1 : 1;
    if (order == FILES_SIZE && a->bytes != b->bytes) return a->bytes > b->bytes ? -1 : 1;
    if (order == FILES_DATE && a->modified != b->modified) return a->modified > b->modified ? -1 : 1;
    int c = lang_compare(a->label, b->label);
    return c ? c : strcmp(a->name, b->name);
}

// Keep only the nearest eight items after/before the cursor, even in a large folder.
static void page_insert(const files_job_t *j, files_result_t *r, const files_entry_t *e)
{
    int sign = j->backwards ? -1 : 1;
    if (*j->cursor.name && sign * compare(e, &j->cursor, j->sort) <= 0) {
        if (j->backwards) r->after = true; else r->before = true;
        return;
    }
    int pos = 0;
    while (pos < r->count && sign * compare(&r->entries[pos], e, j->sort) <= 0) ++pos;
    if (r->count == FILES_PAGE) { if (j->backwards) r->before = true; else r->after = true; }
    if (pos == FILES_PAGE) return;
    if (r->count < FILES_PAGE) ++r->count;
    memmove(r->entries+pos+1, r->entries+pos, (r->count-1-pos)*sizeof(*e));
    r->entries[pos] = *e;
}

static void finish_page(const files_job_t *j, files_result_t *r, unsigned skipped)
{
    if (j->backwards) for (int i = 0; i < r->count / 2; ++i) {
        files_entry_t tmp = r->entries[i];
        r->entries[i] = r->entries[r->count - i - 1];
        r->entries[r->count - i - 1] = tmp;
    }
    if (skipped) snprintf(r->message, sizeof(r->message), tr_n(skipped, "%u entry unavailable", "%u entries unavailable"), skipped);
}

static bool indexed_page(const files_index_t *index, const files_store_t *s, const files_job_t *j, files_result_t *r)
{
    files_entry_t entry = {0};
    for (size_t i = 0; i < index->count; ++i) {
        if (canceled(s)) return false;
        const index_entry_t *row = &index->entries[i];
        const char *name = index->names + row->name;
        if (!contains_text(name, j->filter)) continue;
        strcpy(entry.name, name);
        strcpy(entry.label, name);
        entry.bytes = row->bytes;
        entry.modified = row->modified;
        entry.folder = row->folder;
        page_insert(j, r, &entry);
    }
    finish_page(j, r, 0);
    r->indexed = true;
    return true;
}

static bool list_dir(const files_store_t *s, const files_job_t *j, files_result_t *r,
                     const char *root, const char *path)
{
    bool trash = j->op == FS_TRASH_LIST;
    files_index_t **cache = !trash && j->volume == 1 ? s->index : NULL;
    if (cache && *cache) {
        const files_index_t *index = *cache;
        if (index->generation == j->card_generation && index->revision == s->card_revision && !strcmp(index->path, path))
            return indexed_page(index, s, j, r);
        files_index_clear(cache);
    }
    char dir[LOCAL_PATH];
    if (trash) {
        if (!managed(root, dir, false)) return errno == ENOENT;
        path = dir;
    }
    DIR *d = opendir(path);
    if (!d) return false;
    /* A too-large folder keeps streaming later pages without rebuilding the index. */
    files_index_t *index = cache && !j->cursor.name[0] ? index_create(path, j->card_generation, s->card_revision) : NULL;
    bool ok = true; unsigned skipped = 0;
    for (;;) {
        errno = 0; struct dirent *de = readdir(d);
        if (!de) { ok = errno == 0; break; }
        if (canceled(s)) { ok = false; break; }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !strcasecmp(de->d_name, SERVICE_DIRECTORY)) continue;
        files_entry_t e = {0}; char full[LOCAL_PATH];
        if (trash) {
            if (strlen(de->d_name) != 12 || de->d_name[0]!='D') continue;
            memcpy(e.name, de->d_name, 8);
            if (!strcasecmp(de->d_name+8,".TMP")) {
                e.name[0]='R'; e.incomplete=true;
                snprintf(e.label,sizeof(e.label),tr("Incomplete copy %.8s"),de->d_name);
                if (!compose(full,dir,de->d_name)) continue;
            } else {
                char meta[LOCAL_PATH];
                if (strcasecmp(de->d_name+8,".INF")) continue;
                if (!trash_paths(root, e.name, meta, full, e.label)) { ++skipped; continue; }
            }
        } else {
            if (!component_ok(de->d_name) || !compose(full, path, de->d_name)) { ++skipped; continue; }
            strcpy(e.name, de->d_name); strcpy(e.label, de->d_name);
        }
        bool matches = contains_text(e.label, j->filter);
        if (!matches && !index) continue;
        struct stat st;
        if (entry_stat(full, &st)) {
            if (matches) ++skipped;
            files_index_clear(&index);
            continue;
        }
        e.folder = S_ISDIR(st.st_mode); e.bytes = st.st_size; e.modified = st.st_mtime;
        if (index && !index_append(index, &e)) files_index_clear(&index);
        if (matches) page_insert(j, r, &e);
    }
    int err = errno; closedir(d); errno = err;
    if (index && ok && !skipped) *cache = index;
    else files_index_clear(&index);
    finish_page(j, r, skipped);
    return ok;
}

static bool read_text(const char *path, files_result_t *r)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(r->text, 1, FILES_TEXT, f);
    int next = fgetc(f);
    bool ok = !ferror(f);
    fclose(f);
    r->editable = next == EOF;
    r->text[n] = 0;
    if (next!=EOF && ((unsigned)next&0xc0)==0x80) {
        while(n && ((unsigned char)r->text[n-1]&0xc0)==0x80)--n;
        if(n)--n;
        r->text[n]=0;
    }
    if (!files_utf8(r->text,n,true)) {
        static const char hex[]="0123456789ABCDEF";
        r->editable = false;
        size_t show = n < 64 ? n : 64;
        unsigned char prefix[64]; memcpy(prefix,r->text,show);
        for(size_t i=0;i<show;++i){
            r->text[3*i]=hex[prefix[i]>>4];r->text[3*i+1]=hex[prefix[i]&15];
            r->text[3*i+2]=(i%8==7)?'\n':' ';
        }
        r->text[show*3]=0;
        snprintf(r->message,sizeof(r->message),tr("Binary preview - first %u bytes"),(unsigned)show);
        return ok;
    }
    if (!r->editable) snprintf(r->message, sizeof(r->message), tr("Preview - first %u bytes"), FILES_TEXT);
    return ok;
}

static bool duplicate_file(const files_store_t *s, const char *src, const char *dst)
{
    FILE *a = fopen(src, "rb");
    if (!a) return false;
    int fd = open(dst, O_WRONLY|O_EXCL|O_CREAT, 0666);
    FILE *b = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!b) { int err = errno; if (fd >= 0) close(fd); fclose(a); errno = err; return false; }
    uint8_t *buf = malloc(CHUNK*2);
    bool ok = buf != NULL;
    if (!ok) errno = ENOMEM;
    while (ok) {
        if (canceled(s)) { ok = false; break; }
        size_t n = fread(buf, 1, CHUNK, a);
        if (ferror(a) || fwrite(buf, 1, n, b) != n) { ok = false; break; }
        if (n != CHUNK) break;
    }
    ok = close_sync(b, ok);
    b = NULL;
    if (ok) { ok = fseek(a, 0, SEEK_SET) == 0 && (b = fopen(dst, "rb")) != NULL; }
    while (ok) {
        if (canceled(s)) { ok = false; break; }
        size_t n = fread(buf, 1, CHUNK, a), m = fread(buf+CHUNK, 1, CHUNK, b);
        if (ferror(a) || ferror(b) || n != m || memcmp(buf, buf+CHUNK, n)) { errno = EIO; ok = false; break; }
        if (n != CHUNK) break;
    }
    int err = errno;
    if (b) fclose(b);
    fclose(a); free(buf); errno = err; return ok;
}

static bool walk_tree(const files_store_t *s, const char *src, const char *dst, unsigned depth)
{
    if (canceled(s)) return false;
    if (depth > MAX_DEPTH) { errno = ENAMETOOLONG; return false; }
    struct stat st;
    if (entry_stat(src, &st)) return false;
    if (S_ISREG(st.st_mode)) return dst ? duplicate_file(s, src, dst) : unlink(src) == 0;
    if (!S_ISDIR(st.st_mode)) { errno = EINVAL; return false; }
    if (dst && mkdir(dst, 0777)) return false;
    // Close the iterator before descending. FatFs has a finite shared lock table.
    long position = 0;
    bool ok = false;
    char *sub = malloc(LOCAL_PATH*2);
    if (!sub) { errno = ENOMEM; return false; }
    for (;;) {
        if (canceled(s)) break;
        DIR *d = opendir(src);
        if (!d) break;
        if (position) seekdir(d, position);
        struct dirent *e;
        errno = 0;
        do { e = readdir(d); } while (e && (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")));
        if (!e) {
            int err = errno; closedir(d); errno = err;
            ok = !err && (dst || rmdir(src) == 0);
            break;
        }
        bool valid = component_ok(e->d_name) && compose(sub, src, e->d_name) &&
                     (!dst || compose(sub+LOCAL_PATH, dst, e->d_name));
        position = dst ? telldir(d) : 0;
        closedir(d);
        if (!valid || position < 0) { errno = EINVAL; break; }
        if (!walk_tree(s, sub, dst ? sub+LOCAL_PATH : NULL, depth+1)) break;
    }
    free(sub);
    return ok;
}

static bool publish(const files_store_t *s, const files_job_t *j, const char *src,
                    const char *dst, files_result_t *r)
{
    bool copying = j->op == FS_COPY || j->op == FS_MOVE;
    const char *root = s->roots[copying ? j->destination : j->volume];
    bool replace = j->op == FS_SAVE;
    struct stat st;
    if (replace) {
        if (entry_stat(dst, &st)) return false;
        if (!S_ISREG(st.st_mode) || st.st_size > FILES_TEXT) { errno = EFBIG; return false; }
    } else if (!absent(dst)) return false;
    char key[13], meta[LOCAL_PATH], object[LOCAL_PATH];
    if (!work_paths(root, key, meta, object)) return false;
    // A separate extension identifies an interrupted staging copy. Only published
    // objects are visible in the ordinary directory.
    char stage[LOCAL_PATH]; strcpy(stage,object); strcpy(stage+strlen(stage)-3,"TMP");
    if (!absent(stage)) { errno = EEXIST; return false; }
    bool ok = copying ? walk_tree(s, src, stage, 0) : write_new(stage, j->text, strlen(j->text));
    if (ok && canceled(s)) ok = false;
    if (ok && replace) ok = to_trash(root, j->path, dst, meta, object);
    bool backed_up = ok && replace;
    if (ok) ok = absent(dst) && rename(stage, dst) == 0;
    if (!ok) {
        int err = errno;
        if (backed_up && absent(dst) && rename(object, dst) == 0) unlink(meta);
        files_store_t cleanup = {.roots={s->roots[0],s->roots[1]}};
        walk_tree(&cleanup, stage, NULL, 0);
        errno = err;
        return false;
    }
    if (j->op == FS_MOVE && (canceled(s) || !to_trash(s->roots[j->volume], j->path, src, meta, object))) {
        snprintf(r->message,sizeof(r->message),"%s",tr("Copy verified. Source kept."));
        return false;
    }
    if (replace) snprintf(r->message,sizeof(r->message),"%s",tr("Saved. Earlier version in Trash."));
    return true;
}

static const char *reason(int err)
{
    switch (err) {
        case EACCES: case EPERM: return tr("Access denied");
        case EINVAL: return tr("Invalid name, path or operation");
        case ENAMETOOLONG: return tr("Name or folder depth too long");
        case EEXIST: return tr("Name already in use");
        case ENOENT: return tr("Item unavailable");
        case ENOSPC: return tr("Storage full");
        case EROFS: return tr("Volume is read-only");
        case ECANCELED: return tr("Canceled");
        case EFBIG: return tr("File too large to edit");
        case ENOMEM: return tr("Insufficient memory");
        case ENOTDIR: return tr("Folder unavailable");
        default: return tr("Storage I/O failed");
    }
}

void files_store_run(const files_store_t *s, const files_job_t *j, files_result_t *r)
{
    memset(r,0,sizeof(*r));
    char src[LOCAL_PATH], dst[LOCAL_PATH], object[LOCAL_PATH], meta[LOCAL_PATH], original[FILES_PATH];
    const char *root;
    bool ok = false;
    errno = EINVAL;
    if (j->volume > 1 || j->destination > 1 || canceled(s)) goto done;
    if (s->index && j->op != FS_LIST && j->op != FS_TRASH_LIST && j->op != FS_READ)
        files_index_clear(s->index);
    root = s->roots[j->volume];
    if (!files_resolve(root,j->path,src)) goto done;
    if (j->op != FS_LIST && j->op != FS_TRASH_LIST && !*j->path) { errno = EACCES; goto done; }
    switch (j->op) {
        case FS_LIST: case FS_TRASH_LIST: ok = list_dir(s,j,r,root,src); break;
        case FS_READ: ok = read_text(src,r); break;
        case FS_MKDIR: ok = mkdir(src,0777) == 0; break;
        case FS_CREATE: case FS_SAVE: ok = publish(s,j,NULL,src,r); break;
        case FS_RENAME: case FS_COPY: case FS_MOVE: {
            if (!*j->to || !files_resolve(s->roots[j->destination],j->to,dst)) break;
            size_t n = strlen(j->path);
            if (j->volume == j->destination && !strncasecmp(j->path,j->to,n) &&
                (!j->to[n] || j->to[n] == '/')) { errno = EINVAL; break; }
            if (j->op == FS_RENAME || (j->op == FS_MOVE && j->volume == j->destination)) {
                if (j->volume != j->destination) { errno = EINVAL; break; }
                ok = absent(dst) && rename(src,dst) == 0;
            } else ok = publish(s,j,src,dst,r);
            break;
        }
        case FS_TRASH: ok = to_trash(root,j->path,src,meta,object); break;
        case FS_PURGE: case FS_RESTORE:
            if (j->op==FS_PURGE && strlen(j->path)==8 && j->path[0]=='R' &&
                strspn(j->path+1,"0123456789ABCDEF")==7) {
                char dir[LOCAL_PATH], name[13]; snprintf(name,sizeof(name),"D%.7s.TMP",j->path+1);
                ok=managed(root,dir,false) && compose(object,dir,name) && walk_tree(s,object,NULL,0);
                break;
            }
            if (!trash_paths(root,j->path,meta,object,original)) break;
            if (j->op == FS_PURGE) ok = walk_tree(s,object,NULL,0);
            else ok = files_resolve(root,original,dst) && absent(dst) && rename(object,dst) == 0;
            if (ok && unlink(meta)) snprintf(r->message,sizeof(r->message),"%s",tr("Done. Trash index needs cleanup."));
            break;
        default: break;
    }
done:
    if (!ok && j->volume == 1 && s->index) files_index_clear(s->index);
    r->ok = ok;
    if (!ok && !r->message[0]) snprintf(r->message,sizeof(r->message),"%s (%d)",reason(errno),errno);
}

bool files_store_selftest(const char *root, char *msg, size_t cap)
{
    char sandbox[LOCAL_PATH]; struct stat st;
    if (!root || entry_stat(root,&st) || !S_ISDIR(st.st_mode)) { snprintf(msg,cap,"Internal volume unavailable"); return false; }
    unsigned i; bool created=false;
    for (i=0; i<256; ++i) {
        char name[13]; snprintf(name,sizeof(name),"TST%05X",i);
        if (!compose(sandbox,root,name)) break;
        if (mkdir(sandbox,0777)==0) {created=true;break;}
        if (errno!=EEXIST) { snprintf(msg,cap,"Cannot reserve test folder"); return false; }
    }
    if (!created) { snprintf(msg,cap,"No free private test folder"); return false; }
    files_job_t *j = calloc(1,sizeof(*j)); files_result_t *r = calloc(1,sizeof(*r));
    files_store_t env = {.roots={sandbox,sandbox}};
    char a[LOCAL_PATH], b[LOCAL_PATH]; compose(a,sandbox,"source.txt"); compose(b,sandbox,"copy.txt");
    bool ok = j && r && write_new(a,"original",8);
    if (ok) {
        strcpy(j->path,"source.txt"); strcpy(j->to,"copy.txt"); j->op=FS_COPY;
        files_store_run(&env,j,r); ok=r->ok;
        files_store_run(&env,j,r); ok=ok && !r->ok && errno==EEXIST;
        j->op=FS_SAVE; strcpy(j->text,"changed"); files_store_run(&env,j,r); ok=ok && r->ok;
        j->op=FS_TRASH_LIST; j->path[0]=0; files_store_run(&env,j,r);
        ok=ok && r->ok && r->count==1;
        if(ok) {
            strcpy(j->path,r->entries[0].name); j->op=FS_RESTORE; files_store_run(&env,j,r);
            ok=!r->ok && errno==EEXIST && unlink(a)==0;
            if (ok) { files_store_run(&env,j,r); ok=r->ok; }
            strcpy(j->path,"source.txt"); j->op=FS_READ; files_store_run(&env,j,r);
            ok=ok && r->ok && !strcmp(r->text,"original");
        }
    }
    // Remove only known test paths. Preserve unfamiliar contents in case of an
    // external modification or incomplete operation.
    unlink(a); unlink(b);
    char sys[LOCAL_PATH], tag[LOCAL_PATH]; compose(sys,sandbox,SERVICE_DIRECTORY); compose(tag,sys,"OWNER.TXT");
    unlink(tag); rmdir(sys); bool cleaned=rmdir(sandbox)==0;
    snprintf(msg,cap,"%s",ok && cleaned ? "Copy, collision, save and restore passed" : "File self-test failed; inspect test folder");
    free(j); free(r); return ok && cleaned;
}

bool files_state_directory(const char *root,const char *name,char *path,size_t cap,bool create)
{
    static const char marker[]="Daylight app data v1";
    if (!component_ok(name) || snprintf(path,cap,"%s/%s",root,name)>=(int)cap) {errno=EINVAL;return false;}
    char tag[LOCAL_PATH]; if(!compose(tag,path,"DAYSTATE.TAG"))return false;
    struct stat st;
    if(entry_stat(path,&st)) {
        if(errno!=ENOENT || !create || mkdir(path,0777))return false;
        if(write_new(tag,marker,sizeof(marker)))return true;
        return false;
    }
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return false;}
    char probe[sizeof(marker)+1];
    FILE *f=fopen(tag,"rb");if(!f){errno=EACCES;return false;}
    size_t n=fread(probe,1,sizeof(probe),f);bool ok=!ferror(f)&&n==sizeof(marker)&&!memcmp(marker,probe,n);
    fclose(f);if(!ok)errno=EACCES;return ok;
}
bool files_private_test_dir(const char *root,const char *prefix,char *path,size_t cap)
{
    if(strlen(prefix)!=3 || !component_ok(prefix)){errno=EINVAL;return false;}
    for(unsigned i=0;i<256;++i) {
        if(snprintf(path,cap,"%s/%s%05X",root,prefix,i)>=(int)cap){errno=ENAMETOOLONG;return false;}
        if(!mkdir(path,0700))return true;
        if(errno!=EEXIST)return false;
    }
    return false;
}
bool files_utf8(const char *bytes,size_t n,bool text_controls)
{
    const unsigned char *p=(const unsigned char *)bytes;
    for(size_t i=0;i<n;) {
        unsigned c=p[i++];
        if(c<0x80){if(!c || (text_controls && ((c<32 && c!=9 && c!=10 && c!=13)||c==127)))return false;continue;}
        unsigned count=c>=0xc2&&c<=0xdf?1:c>=0xe0&&c<=0xef?2:c>=0xf0&&c<=0xf4?3:0;
        if(!count || count>n-i)return false;
        unsigned lo=c==0xe0?0xa0:c==0xf0?0x90:0x80,hi=c==0xed?0x9f:c==0xf4?0x8f:0xbf;
        if(p[i]<lo||p[i]>hi)return false;
        while(count--){if((p[i++]&0xc0)!=0x80)return false;}
    }
    return true;
}
