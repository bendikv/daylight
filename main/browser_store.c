#include "browser_store.h"
#include "files_app.h"
#include "files_store.h"
#include "lang.h"
#include "settings.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#endif

static const char bookmark_area[] = "dl_browser";
static const char shelf[] = "DAYWEB";
static const char owner_tag[] = "OWNER.TXT";
static const char owner_id[] = "Daylight browser shelf 1\n";
static const char detail_magic[] = "DLPAGE5\n";
static const char pixels_magic[] = "DLPAGE4\n";
static const char image_magic[] = "DLPAGE3\n";
static const char file_magic[] = "DLPAGE2\n";
static const char older_magic[] = "DLPAGE1\n";
static const char file_end[] = "DONE";
enum {
    PATH_CAP = 272, SNAPSHOT_TEXT_MAX = 256 * 1024, STAGE_LIMIT = 256,
    PICTURE_HEADER = 6, PICTURE_CHECKSUM = 4,
    PICTURE_OVERHEAD = PICTURE_HEADER + PICTURE_CHECKSUM,
    SNAPSHOT_END_SIZE = 2 + sizeof(file_end) - 1,
    THUMBNAIL_WIDTH = 320, THUMBNAIL_HEIGHT = 240,
    THUMBNAIL_RECORD = THUMBNAIL_WIDTH * THUMBNAIL_HEIGHT * 2 + PICTURE_OVERHEAD,
    SNAPSHOT_V4_MAX = SNAPSHOT_TEXT_MAX + 2 + BROWSER_PAGE_IMAGE_MAX * THUMBNAIL_RECORD,
    SNAPSHOT_MAX = 12 * 1024 * 1024, PIXEL_IO_CHUNK = 4096, SD_SECTOR_BYTES = 512
};
_Static_assert(PIXEL_IO_CHUNK % SD_SECTOR_BYTES == 0, "Pixel reads must preserve sector alignment");

struct browser_saved_writer {
    uint32_t generation;
    long length;
    dev_t device;
    ino_t inode;
    unsigned count, next;
    uint16_t blocks[BROWSER_PAGE_IMAGE_MAX];
    char stage[13], title[BROWSER_PAGE_TITLE_MAX + 1];
};

const char *browser_store_message(browser_store_result_t result)
{
    switch (result) {
    case BROWSER_STORE_OK: return "";
    case BROWSER_STORE_EXISTS: return tr("Already bookmarked");
    case BROWSER_STORE_FULL: return tr("No more room in this list");
    case BROWSER_STORE_MISSING: return tr("The saved item is missing");
    case BROWSER_STORE_CARD: return tr("Card changed, removed or busy");
    case BROWSER_STORE_CONFLICT: return tr("DAYWEB belongs to other files");
    case BROWSER_STORE_IO: return tr("Could not read or write the saved data");
    case BROWSER_STORE_INVALID: return tr("This saved page is unreadable");
    }
    return tr("This saved page is unreadable");
}

static void bookmark_key(unsigned slot, char key[16])
{
    snprintf(key, 16, "bookmark_%02u_v1", slot);
}

static bool title_valid(const char *text, size_t length)
{
    return length <= BROWSER_PAGE_TITLE_MAX && files_utf8(text, length, true) &&
           !memchr(text, '\n', length) && !memchr(text, '\r', length) && !memchr(text, '\t', length);
}

static bool read_bookmark(const char *key, browser_bookmark_t *out)
{
    char bytes[WEB_URL_SIZE + BROWSER_PAGE_TITLE_MAX + 1];
    size_t count = settings_load(bookmark_area, key, bytes, sizeof(bytes));
    const char *separator = memchr(bytes, 0, count);
    if (!separator || separator == bytes || separator - bytes >= WEB_URL_SIZE || separator == bytes + count - 1 ||
        bytes[count - 1] || !web_url_valid(bytes)) return false;
    const char *title = separator + 1;
    size_t length = (size_t)(bytes + count - 1 - title);
    if (!title_valid(title, length)) return false;
    strcpy(out->url, bytes);
    memcpy(out->title, title, length + 1);
    return true;
}

size_t browser_bookmarks_list(browser_bookmark_t out[BROWSER_BOOKMARK_LIMIT])
{
    size_t count = 0;
    for (unsigned slot = 0; slot < BROWSER_BOOKMARK_LIMIT; ++slot) {
        char key[16];
        bookmark_key(slot, key);
        if (read_bookmark(key, &out[count])) ++count;
    }
    return count;
}

browser_store_result_t browser_bookmark_put(const char *url, const char *title)
{
    if (!url || strlen(url) >= WEB_URL_SIZE || !web_url_valid(url)) return BROWSER_STORE_INVALID;
    if (!title || !title_valid(title, strlen(title))) title = "";
    unsigned empty = BROWSER_BOOKMARK_LIMIT;
    for (unsigned slot = 0; slot < BROWSER_BOOKMARK_LIMIT; ++slot) {
        char key[16];
        browser_bookmark_t current;
        bookmark_key(slot, key);
        if (read_bookmark(key, &current)) {
            if (!strcmp(current.url, url)) return BROWSER_STORE_EXISTS;
        } else if (empty == BROWSER_BOOKMARK_LIMIT && !settings_has(bookmark_area, key)) {
            empty = slot;
        }
    }
    if (empty == BROWSER_BOOKMARK_LIMIT) return BROWSER_STORE_FULL;

    char key[16], bytes[WEB_URL_SIZE + BROWSER_PAGE_TITLE_MAX + 1];
    size_t url_bytes = strlen(url) + 1, title_bytes = strlen(title) + 1;
    memcpy(bytes, url, url_bytes);
    memcpy(bytes + url_bytes, title, title_bytes);
    bookmark_key(empty, key);
    return settings_write(bookmark_area, key, bytes, url_bytes + title_bytes) ? BROWSER_STORE_OK : BROWSER_STORE_IO;
}

browser_store_result_t browser_bookmark_remove(const char *url)
{
    if (!url) return BROWSER_STORE_INVALID;
    for (unsigned slot = 0; slot < BROWSER_BOOKMARK_LIMIT; ++slot) {
        char key[16];
        browser_bookmark_t current;
        bookmark_key(slot, key);
        if (read_bookmark(key, &current) && !strcmp(current.url, url))
            return settings_erase(bookmark_area, key) ? BROWSER_STORE_OK : BROWSER_STORE_IO;
    }
    return BROWSER_STORE_MISSING;
}

static int disk_stat(const char *path, struct stat *st)
{
#ifdef ESP_PLATFORM
    return stat(path, st); /* FAT has no symbolic links. */
#else
    return lstat(path, st);
#endif
}

static bool path_join(char out[PATH_CAP], const char *directory, const char *leaf)
{
    int count = snprintf(out, PATH_CAP, "%s/%s", directory, leaf);
    return count >= 0 && count < PATH_CAP;
}

/* An exclusive open is the only way this app creates a file. */
static FILE *new_file(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        int failure = errno;
        close(fd);
        unlink(path);
        errno = failure;
    }
    return file;
}

static bool close_new_file(FILE *file, const char *path, bool good)
{
    if (good) good = fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file)) good = false;
    if (!good) unlink(path); /* This file was created by the current operation. */
    return good;
}

static browser_store_result_t open_shelf(const char *root, char directory[PATH_CAP], bool create)
{
    char tag[PATH_CAP];
    if (!path_join(directory, root, shelf) || !path_join(tag, directory, owner_tag)) return BROWSER_STORE_IO;
    struct stat st;
    if (disk_stat(directory, &st)) {
        if (errno != ENOENT) return BROWSER_STORE_IO;
        if (!create) return BROWSER_STORE_MISSING;
        if (mkdir(directory, 0777)) return errno == EEXIST ? BROWSER_STORE_CONFLICT : BROWSER_STORE_IO;
        FILE *file = new_file(tag);
        if (file && close_new_file(file, tag, fwrite(owner_id, 1, sizeof(owner_id) - 1, file) == sizeof(owner_id) - 1))
            return BROWSER_STORE_OK;
        rmdir(directory);
        return BROWSER_STORE_IO;
    }
    /* An existing directory is used only if it carries the browser's marker.
       A file, a symlink or a different folder named DAYWEB is left alone. */
    if (!S_ISDIR(st.st_mode) || disk_stat(tag, &st) || !S_ISREG(st.st_mode) || st.st_size != (off_t)(sizeof(owner_id) - 1))
        return BROWSER_STORE_CONFLICT;
    FILE *file = fopen(tag, "rb");
    if (!file) return BROWSER_STORE_IO;
    char present[sizeof(owner_id) - 1];
    bool matches = fread(present, 1, sizeof(present), file) == sizeof(present) &&
                   !memcmp(present, owner_id, sizeof(present));
    fclose(file);
    return matches ? BROWSER_STORE_OK : BROWSER_STORE_CONFLICT;
}

static void page_key(unsigned slot, char key[13])
{
    snprintf(key, 13, "P%07X.DLW", slot);
}

static bool valid_key(const char *key)
{
    if (!key || strlen(key) != 12 || key[0] != 'P' || strcmp(key + 8, ".DLW")) return false;
    unsigned id = 0;
    for (int i = 1; i < 8; ++i) {
        const char *digits = "0123456789ABCDEF";
        const char *digit = strchr(digits, key[i]);
        if (!digit || id >= BROWSER_SAVED_LIMIT) return false;
        id = id * 16 + (unsigned)(digit - digits);
    }
    return id > 0 && id <= BROWSER_SAVED_LIMIT;
}

/* The record is independent of compiler packing and the page's RAM layout.
   Each length is a little-endian 16-bit value. The final marker identifies
   complete saves even when power loss leaves an unfinished file on the card. */
static unsigned from_pair(const unsigned char at[2]) { return at[0] + 256u * at[1]; }
static void to_pair(unsigned char at[2], size_t length)
{
    at[0] = (unsigned char)length;
    at[1] = (unsigned char)(length >> 8);
}

static uint32_t from_word(const unsigned char at[4])
{
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static void to_word(unsigned char at[4], uint32_t value)
{
    to_pair(at, value);
    to_pair(at + 2, value >> 16);
}

static uint32_t crc32_pixels(uint32_t previous, const unsigned char *data, size_t bytes)
{
#ifdef ESP_PLATFORM
    return esp_rom_crc32_le(previous, data, bytes);
#else
    uint32_t state = ~previous;
    for (size_t i = 0; i < bytes; ++i) {
        state ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            state = (state >> 1) ^ (state & 1 ? UINT32_C(0xedb88320) : 0);
    }
    return ~state;
#endif
}

static size_t picture_bytes(unsigned width, unsigned height, bool detail)
{
    if (!width || !height || width > (detail ? BROWSER_SAVED_IMAGE_WIDTH : THUMBNAIL_WIDTH) ||
        height > (detail ? BROWSER_SAVED_IMAGE_HEIGHT : THUMBNAIL_HEIGHT)) return 0;
    return (size_t)width * height * 2;
}

static unsigned scaled_span(unsigned span, unsigned current, unsigned smaller)
{
    unsigned result = span * smaller / current;
    return result ? result : 1;
}

static unsigned sample_at(unsigned position, unsigned source_span, unsigned output_span)
{
    return (2 * position + 1) * source_span / (2 * output_span);
}

static void fit_picture(unsigned *width, unsigned *height, unsigned max_width, unsigned max_height)
{
    if (*width <= max_width && *height <= max_height) return;
    if (max_width > *width) max_width = *width;
    if (max_height > *height) max_height = *height;
    if (max_width * *height <= max_height * *width) {
        *height = scaled_span(*height, *width, max_width);
        *width = max_width;
    } else {
        *width = scaled_span(*width, *height, max_height);
        *height = max_height;
    }
}

static void fit_picture_budget(unsigned *width, unsigned *height, size_t bytes)
{
    if ((size_t)*width * *height * 2 <= bytes) return;
    /* Search the longest side so even a narrow portrait keeps its ratio. */
    unsigned *major = *width >= *height ? width : height;
    unsigned *minor = major == width ? height : width;
    unsigned low = 1, high = *major - 1;
    while (low < high) {
        unsigned middle = (low + high + 1) / 2;
        if ((size_t)middle * scaled_span(*minor, *major, middle) * 2 <= bytes) low = middle;
        else high = middle - 1;
    }
    *minor = scaled_span(*minor, *major, low);
    *major = low;
}

static bool bytes_out(FILE *f, const void *data, size_t size)
{
    return !size || fwrite(data, 1, size, f) == size;
}

static bool text_in(FILE *f, char *text, size_t size)
{
    if (size && (fread(text, 1, size, f) != size || !files_utf8(text, size, true))) return false;
    text[size] = 0;
    return true;
}

typedef struct {
    char url[WEB_URL_SIZE], title[BROWSER_PAGE_TITLE_MAX + 1];
    unsigned blocks, version;
    bool truncated;
} snapshot_info_t;

static bool read_head(FILE *f, snapshot_info_t *info)
{
    char magic[sizeof(file_magic) - 1];
    unsigned char fields[7];
    if (fread(magic, 1, sizeof(magic), f) != sizeof(magic)) return false;
    if (!memcmp(magic, detail_magic, sizeof(magic))) info->version = 5;
    else if (!memcmp(magic, pixels_magic, sizeof(magic))) info->version = 4;
    else if (!memcmp(magic, image_magic, sizeof(magic))) info->version = 3;
    else if (!memcmp(magic, file_magic, sizeof(magic))) info->version = 2;
    else if (!memcmp(magic, older_magic, sizeof(magic))) info->version = 1;
    else return false;
    if (fread(fields, 1, sizeof(fields), f) != sizeof(fields)) return false;
    unsigned url = from_pair(fields), title = from_pair(fields + 2);
    info->blocks = from_pair(fields + 4);
    info->truncated = fields[6] == 1;
    return url && url < sizeof(info->url) && title < sizeof(info->title) && fields[6] <= 1 &&
           info->blocks <= BROWSER_PAGE_BLOCK_MAX && text_in(f, info->url, url) &&
           web_url_valid(info->url) && text_in(f, info->title, title) && title_valid(info->title, title);
}

static bool snapshot_size(const char *path, off_t *size)
{
    struct stat st;
    if (disk_stat(path, &st)) return false;
    if (!S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > SNAPSHOT_MAX) {
        errno = EINVAL;
        return false;
    }
    *size = st.st_size;
    return true;
}

static FILE *open_snapshot(const char *path)
{
    off_t size;
    if (!snapshot_size(path, &size)) return NULL;
    FILE *file = fopen(path, "rb");
    if (file && size > SNAPSHOT_TEXT_MAX) {
        char magic[sizeof(detail_magic) - 1];
        if (fread(magic, 1, sizeof(magic), file) != sizeof(magic) ||
            (memcmp(magic, detail_magic, sizeof(magic)) &&
             (size > SNAPSHOT_V4_MAX || memcmp(magic, pixels_magic, sizeof(magic)))) ||
            fseek(file, 0, SEEK_SET)) {
            fclose(file);
            errno = EINVAL;
            return NULL;
        }
    }
    return file;
}

static bool reached_end(FILE *file)
{
    char footer[sizeof(file_end) - 1];
    return fread(footer, 1, sizeof(footer), file) == sizeof(footer) &&
           !memcmp(footer, file_end, sizeof(footer)) && fgetc(file) == EOF && !ferror(file);
}

static bool write_anchors(FILE *file, const browser_page_t *page, size_t room)
{
    size_t count = browser_page_anchor_count(page);
    unsigned char field[2];
    if (count > BROWSER_PAGE_ANCHOR_MAX || room < sizeof(field)) return false;
    to_pair(field, count);
    if (!bytes_out(file, field, sizeof(field))) return false;
    room -= sizeof(field);
    for (size_t i = 0; i < count; ++i) {
        const char *name;
        size_t block;
        if (!browser_page_anchor_at(page, i, &name, &block) || block >= browser_page_count(page)) return false;
        size_t length = strlen(name);
        unsigned char row[3];
        if (!length || length > BROWSER_PAGE_ANCHOR_NAME_MAX || sizeof(row) + length > room) return false;
        to_pair(row, block);
        row[2] = (unsigned char)length;
        if (!bytes_out(file, row, sizeof(row)) || !bytes_out(file, name, length)) return false;
        room -= sizeof(row) + length;
    }
    return true;
}

static bool read_anchors(FILE *file, browser_page_t *page)
{
    unsigned char field[2];
    if (fread(field, 1, sizeof(field), file) != sizeof(field)) return false;
    unsigned count = from_pair(field);
    if (count > BROWSER_PAGE_ANCHOR_MAX) return false;
    for (unsigned i = 0; i < count; ++i) {
        unsigned char row[3];
        char name[BROWSER_PAGE_ANCHOR_NAME_MAX + 1];
        if (fread(row, 1, sizeof(row), file) != sizeof(row) || !row[2] || row[2] >= sizeof(name) ||
            !text_in(file, name, row[2]) || !browser_page_add_anchor(page, name, from_pair(row))) return false;
    }
    return true;
}

static bool write_page(FILE *file, const browser_page_t *page, const char *url, const char *title, const char *magic)
{
    size_t url_size = strlen(url), title_size = strlen(title), blocks = browser_page_count(page);
    unsigned char fields[7];
    to_pair(fields, url_size);
    to_pair(fields + 2, title_size);
    to_pair(fields + 4, blocks);
    fields[6] = browser_page_truncated(page);
    size_t total = sizeof(file_magic) - 1 + sizeof(fields) + url_size + title_size + sizeof(file_end) - 1;
    if (magic == detail_magic) total += 2; /* End-of-images marker. */
    if (!bytes_out(file, magic, sizeof(file_magic) - 1) || !bytes_out(file, fields, sizeof(fields)) ||
        !bytes_out(file, url, url_size) || !bytes_out(file, title, title_size)) return false;
    for (size_t i = 0; i < blocks; ++i) {
        browser_page_block_t block;
        if (!browser_page_block(page, i, &block)) return false;
        size_t text = strlen(block.text), href = block.href ? strlen(block.href) : 0;
        size_t src = block.src ? strlen(block.src) : 0;
        bool image = block.role == BROWSER_PAGE_IMAGE;
        unsigned char row[5] = {(unsigned char)block.role};
        to_pair(row + 1, text);
        to_pair(row + 3, href);
        /* V3 extends image rows with a two-byte source URL length. Ordinary
           rows retain their V1/V2 record layout. */
        unsigned char source_size[2];
        to_pair(source_size, src);
        total += sizeof(row) + text + href + src + (image ? sizeof(source_size) : 0);
        if (text > (image ? BROWSER_PAGE_ALT_MAX : BROWSER_PAGE_TEXT_MAX) ||
            href > BROWSER_PAGE_HREF_MAX || src > BROWSER_PAGE_HREF_MAX || image != (src > 0) ||
            total > SNAPSHOT_TEXT_MAX || !bytes_out(file, row, sizeof(row)) ||
            (image && !bytes_out(file, source_size, sizeof(source_size))) ||
            !bytes_out(file, block.text, text) || !bytes_out(file, block.href, href) ||
            !bytes_out(file, block.src, src)) return false;
    }
    return write_anchors(file, page, SNAPSHOT_TEXT_MAX - total);
}

/* V4 and V5 use one record per captured image. Its little-endian block number is
   one-based, so zero ends the list. The packed RGB565 payload follows the
   width and height, then a CRC32 protects the pixels. */
static bool index_pictures(FILE *file, const browser_page_t *page, bool detail, browser_saved_index_t *index)
{
    long start = ftell(file);
    if (start < 0 || start > SNAPSHOT_TEXT_MAX) return false;
    unsigned last = 0;
    for (unsigned count = 0;; ++count) {
        unsigned char fields[PICTURE_HEADER], checksum[PICTURE_CHECKSUM];
        if (fread(fields, 1, 2, file) != 2) return false;
        unsigned block = from_pair(fields);
        if (!block) {
            if (index) index->count = count;
            return true;
        }
        browser_page_block_t item;
        if (block <= last || count >= BROWSER_PAGE_IMAGE_MAX ||
            !browser_page_block(page, block - 1, &item) || item.role != BROWSER_PAGE_IMAGE ||
            fread(fields + 2, 1, sizeof(fields) - 2, file) != sizeof(fields) - 2) return false;
        unsigned width = from_pair(fields + 2), height = from_pair(fields + 4);
        size_t bytes = picture_bytes(width, height, detail);
        long offset = ftell(file);
        if (!bytes || offset < 0 || offset + (long)bytes + PICTURE_CHECKSUM > SNAPSHOT_MAX ||
            fseek(file, (long)bytes, SEEK_CUR) || fread(checksum, 1, sizeof(checksum), file) != sizeof(checksum)) return false;
        if (index) index->images[count] = (browser_saved_image_t){
            .offset = (uint32_t)offset, .crc32 = from_word(checksum), .block = (uint16_t)(block - 1),
            .width = (uint16_t)width, .height = (uint16_t)height
        };
        last = block;
    }
}

static bool read_snapshot(FILE *file, browser_page_t *page, const snapshot_info_t *info, browser_saved_index_t *index)
{
    browser_page_set_title(page, info->title);
    for (unsigned i = 0; i < info->blocks; ++i) {
        unsigned char row[5];
        char text[BROWSER_PAGE_TEXT_MAX + 1], href[BROWSER_PAGE_HREF_MAX + 1];
        if (fread(row, 1, sizeof(row), file) != sizeof(row) ||
            row[0] > (info->version < 3 ? BROWSER_PAGE_LINK : BROWSER_PAGE_IMAGE)) return false;
        unsigned text_size = from_pair(row + 1), href_size = from_pair(row + 3);
        bool image = row[0] == BROWSER_PAGE_IMAGE;
        unsigned char source_size[2];
        if (text_size >= sizeof(text) || href_size >= sizeof(href) ||
            (image ? text_size > BROWSER_PAGE_ALT_MAX : !text_size || (row[0] == BROWSER_PAGE_LINK) != (href_size > 0)) ||
            (image && fread(source_size, 1, sizeof(source_size), file) != sizeof(source_size)) ||
            !text_in(file, text, text_size) || !text_in(file, href, href_size)) return false;
        const char *link = href_size ? href : NULL;
        if (image) {
            char src[BROWSER_PAGE_HREF_MAX + 1];
            unsigned size = from_pair(source_size);
            if (!size || size >= sizeof(src) || !text_in(file, src, size) ||
                !browser_page_append_image(page, text, src, link)) return false;
        } else if (!browser_page_append(page, (browser_page_role_t)row[0], text, link)) return false;
    }
    if ((info->version >= 2 && !read_anchors(file, page)) ||
        (info->version >= 4 && !index_pictures(file, page, info->version >= 5, index)) || !reached_end(file)) return false;
    if (info->truncated) browser_page_mark_truncated(page);
    return true;
}

browser_store_result_t browser_saved_list(uint32_t generation, browser_saved_t out[BROWSER_SAVED_LIMIT], size_t *count)
{
    const char *root;
    *count = 0;
    if (!files_access_begin(1, generation, &root)) return BROWSER_STORE_CARD;
    char directory[PATH_CAP];
    browser_store_result_t result = open_shelf(root, directory, false);
    if (result == BROWSER_STORE_MISSING) result = BROWSER_STORE_OK;
    else if (result == BROWSER_STORE_OK) {
        for (unsigned slot = BROWSER_SAVED_LIMIT; slot > 0; --slot) {
            char key[13], path[PATH_CAP];
            page_key(slot, key);
            if (!path_join(path, directory, key)) { result = BROWSER_STORE_IO; break; }
            FILE *file = open_snapshot(path);
            if (!file) {
                if (errno == ENOENT || errno == EINVAL) continue;
                result = BROWSER_STORE_IO;
                break;
            }
            snapshot_info_t info;
            bool complete = read_head(file, &info) && !fseek(file, -(long)(sizeof(file_end) - 1), SEEK_END) &&
                            reached_end(file);
            fclose(file);
            if (!complete) continue;
            browser_saved_t *entry = &out[(*count)++];
            strcpy(entry->key, key);
            snprintf(entry->title, sizeof(entry->title), "%.*s", (int)sizeof(entry->title) - 1,
                     info.title[0] ? info.title : info.url);
        }
    }
    files_access_end(1);
    return result;
}

browser_store_result_t browser_saved_write(uint32_t generation, const browser_page_t *page, const char *url,
                                           browser_saved_t *saved)
{
    if (!page || !url || strlen(url) >= WEB_URL_SIZE || !web_url_valid(url)) return BROWSER_STORE_INVALID;
    const char *title = browser_page_title(page), *root;
    size_t blocks = browser_page_count(page);
    if (!title_valid(title, strlen(title)) || blocks > BROWSER_PAGE_BLOCK_MAX) return BROWSER_STORE_INVALID;
    if (!files_access_begin(1, generation, &root)) return BROWSER_STORE_CARD;
    char directory[PATH_CAP];
    browser_store_result_t result = open_shelf(root, directory, true);
    if (result == BROWSER_STORE_OK) {
        result = BROWSER_STORE_FULL;
        for (unsigned slot = 1; slot <= BROWSER_SAVED_LIMIT; ++slot) {
            char key[13], path[PATH_CAP];
            page_key(slot, key);
            if (!path_join(path, directory, key)) { result = BROWSER_STORE_IO; break; }
            FILE *file = new_file(path);
            if (!file && errno == EEXIST) continue;
            const char *magic = browser_page_image_count(page) ? image_magic : file_magic;
            if (file && close_new_file(file, path, write_page(file, page, url, title, magic) &&
                                              bytes_out(file, file_end, sizeof(file_end) - 1))) {
                if (saved) {
                    strcpy(saved->key, key);
                    snprintf(saved->title, sizeof(saved->title), "%s", title[0] ? title : url);
                }
                result = BROWSER_STORE_OK;
            } else result = BROWSER_STORE_IO;
            break;
        }
    }
    files_access_end(1);
    return result;
}

/* The card lease serializes all browser and file-manager mutations. On the
   simulator, link also provides an atomic no-replacement publish if another
   host process creates the same destination outside Daylight. */
static bool publish_snapshot(const char *stage, const char *destination)
{
#ifdef ESP_PLATFORM
    return rename(stage, destination) == 0;
#else
    if (link(stage, destination)) return false;
    unlink(stage);
    return true;
#endif
}

static browser_store_result_t next_snapshot(const char *directory, char key[13], char path[PATH_CAP])
{
    for (unsigned slot = 1; slot <= BROWSER_SAVED_LIMIT; ++slot) {
        struct stat st;
        page_key(slot, key);
        if (!path_join(path, directory, key)) return BROWSER_STORE_IO;
        if (disk_stat(path, &st)) return errno == ENOENT ? BROWSER_STORE_OK : BROWSER_STORE_IO;
    }
    return BROWSER_STORE_FULL;
}

browser_store_result_t browser_saved_begin(uint32_t generation, const browser_page_t *page, const char *url,
                                           browser_saved_writer_t **out)
{
    if (!out) return BROWSER_STORE_INVALID;
    *out = NULL;
    if (!page || !url || strlen(url) >= WEB_URL_SIZE || !web_url_valid(url)) return BROWSER_STORE_INVALID;
    const char *title = browser_page_title(page);
    size_t blocks = browser_page_count(page);
    if (!title_valid(title, strlen(title)) || blocks > BROWSER_PAGE_BLOCK_MAX) return BROWSER_STORE_INVALID;
    browser_saved_writer_t *writer = calloc(1, sizeof(*writer));
    if (!writer) return BROWSER_STORE_IO;
    writer->generation = generation;
    snprintf(writer->title, sizeof(writer->title), "%s", title[0] ? title : url);
    for (size_t i = 0; i < blocks; ++i) {
        browser_page_block_t block;
        if (browser_page_block(page, i, &block) && block.role == BROWSER_PAGE_IMAGE &&
            writer->count < BROWSER_PAGE_IMAGE_MAX) writer->blocks[writer->count++] = (uint16_t)i;
    }

    const char *root;
    if (!files_access_begin(1, generation, &root)) {
        free(writer);
        return BROWSER_STORE_CARD;
    }
    char directory[PATH_CAP], path[PATH_CAP], key[13];
    browser_store_result_t result = open_shelf(root, directory, true);
    if (result == BROWSER_STORE_OK) result = next_snapshot(directory, key, path);
    if (result == BROWSER_STORE_OK) {
        result = BROWSER_STORE_FULL;
        for (unsigned slot = 1; slot <= STAGE_LIMIT; ++slot) {
            snprintf(writer->stage, sizeof(writer->stage), "W%07X.TMP", slot);
            if (!path_join(path, directory, writer->stage)) { result = BROWSER_STORE_IO; break; }
            FILE *file = new_file(path);
            if (!file && errno == EEXIST) continue;
            result = BROWSER_STORE_IO;
            if (file && close_new_file(file, path, write_page(file, page, url, title, detail_magic))) {
                struct stat st;
                if (!disk_stat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= SNAPSHOT_TEXT_MAX) {
                    writer->length = (long)st.st_size;
                    writer->device = st.st_dev;
                    writer->inode = st.st_ino;
                    result = BROWSER_STORE_OK;
                } else unlink(path);
            }
            break;
        }
    }
    files_access_end(1);
    if (result == BROWSER_STORE_OK) *out = writer;
    else free(writer);
    return result;
}

static bool find_stage(const char *directory, const browser_saved_writer_t *writer, char path[PATH_CAP],
                       struct stat *st)
{
    return path_join(path, directory, writer->stage) && !disk_stat(path, st) && S_ISREG(st->st_mode) &&
           st->st_dev == writer->device && st->st_ino == writer->inode;
}

static FILE *open_stage(const char *path, const browser_saved_writer_t *writer, const struct stat *st)
{
    if (st->st_size != writer->length) return NULL;
    FILE *file = fopen(path, "r+b");
    if (!file) return NULL;
    char magic[sizeof(detail_magic) - 1];
    if (fread(magic, 1, sizeof(magic), file) != sizeof(magic) ||
        memcmp(magic, detail_magic, sizeof(magic)) || fseek(file, writer->length, SEEK_SET)) {
        fclose(file);
        return NULL;
    }
    return file;
}

static bool write_picture(FILE *file, size_t block, const browser_image_t *image, unsigned width, unsigned height)
{
    unsigned char header[PICTURE_HEADER], checksum[PICTURE_CHECKSUM];
    to_pair(header, block + 1);
    to_pair(header + 2, width);
    to_pair(header + 4, height);
    if (!bytes_out(file, header, sizeof(header))) return false;
    unsigned char row[BROWSER_SAVED_IMAGE_WIDTH * 2];
    size_t row_bytes = width * 2u;
    uint32_t crc = 0;
    for (unsigned y = 0; y < height; ++y) {
        const uint16_t *line = image->pixels + (size_t)sample_at(y, image->height, height) * image->width;
        for (unsigned x = 0; x < width; ++x) {
            unsigned source_x = width == image->width ? x : sample_at(x, image->width, width);
            to_pair(row + x * 2u, line[source_x]);
        }
        if (!bytes_out(file, row, row_bytes)) return false;
        crc = crc32_pixels(crc, row, row_bytes);
    }
    to_word(checksum, crc);
    return bytes_out(file, checksum, sizeof(checksum));
}

browser_store_result_t browser_saved_add_image(browser_saved_writer_t *writer, size_t block,
                                               const browser_image_t *image)
{
    if (!writer || !image || !image->pixels) return BROWSER_STORE_INVALID;
    unsigned width = image->width, height = image->height;
    if (!picture_bytes(width, height, true)) return BROWSER_STORE_INVALID;
    unsigned next = writer->next;
    while (next < writer->count && writer->blocks[next] < block) ++next;
    if (next == writer->count || writer->blocks[next] != block) return BROWSER_STORE_INVALID;
    size_t reserved = SNAPSHOT_END_SIZE + PICTURE_OVERHEAD + (writer->count - next - 1) * THUMBNAIL_RECORD;
    if ((size_t)writer->length > SNAPSHOT_MAX - reserved - 2) return BROWSER_STORE_FULL;
    /* Leave room for all later pictures, even when a page starts with many
       high-detail images. Resample in the writer without a second bitmap. */
    fit_picture_budget(&width, &height, SNAPSHOT_MAX - reserved - (size_t)writer->length);
    size_t bytes = picture_bytes(width, height, true);

    const char *root;
    if (!files_access_begin(1, writer->generation, &root)) return BROWSER_STORE_CARD;
    char directory[PATH_CAP], path[PATH_CAP];
    struct stat st;
    browser_store_result_t result = open_shelf(root, directory, false);
    if (result == BROWSER_STORE_OK) {
        FILE *file = find_stage(directory, writer, path, &st) ? open_stage(path, writer, &st) : NULL;
        result = BROWSER_STORE_IO;
        if (file && close_new_file(file, path, write_picture(file, block, image, width, height))) {
            writer->length += (long)bytes + PICTURE_OVERHEAD;
            writer->next = next + 1;
            result = BROWSER_STORE_OK;
        }
    }
    files_access_end(1);
    return result;
}

browser_store_result_t browser_saved_finish(browser_saved_writer_t *writer, browser_saved_t *saved)
{
    if (!writer) return BROWSER_STORE_INVALID;
    const char *root;
    if (!files_access_begin(1, writer->generation, &root)) {
        free(writer);
        return BROWSER_STORE_CARD;
    }
    char directory[PATH_CAP], stage[PATH_CAP], path[PATH_CAP], key[13];
    struct stat st;
    browser_store_result_t result = open_shelf(root, directory, false);
    if (result == BROWSER_STORE_OK) {
        if (!find_stage(directory, writer, stage, &st)) result = BROWSER_STORE_IO;
        else {
            result = next_snapshot(directory, key, path);
            if (result == BROWSER_STORE_OK) {
                const char end_of_images[2] = {0, 0};
                FILE *file = open_stage(stage, writer, &st);
                bool complete = file && close_new_file(file, stage, bytes_out(file, end_of_images, sizeof(end_of_images)) &&
                                                           bytes_out(file, file_end, sizeof(file_end) - 1));
                if (!complete || !publish_snapshot(stage, path)) result = BROWSER_STORE_IO;
                else if (saved) {
                    strcpy(saved->key, key);
                    strcpy(saved->title, writer->title);
                }
            }
            if (result != BROWSER_STORE_OK && find_stage(directory, writer, stage, &st)) unlink(stage);
        }
    }
    files_access_end(1);
    free(writer);
    return result;
}

void browser_saved_cancel(browser_saved_writer_t *writer)
{
    if (!writer) return;
    const char *root;
    if (files_access_begin(1, writer->generation, &root)) {
        char directory[PATH_CAP], path[PATH_CAP];
        struct stat st;
        if (open_shelf(root, directory, false) == BROWSER_STORE_OK && find_stage(directory, writer, path, &st))
            unlink(path);
        files_access_end(1);
    }
    free(writer);
}

browser_store_result_t browser_saved_open_indexed(uint32_t generation, const char *key, browser_page_t *page,
                                                  char url[WEB_URL_SIZE], browser_saved_index_t *index)
{
    if (!valid_key(key) || !page || !url || browser_page_count(page)) return BROWSER_STORE_INVALID;
    url[0] = 0;
    if (index) {
        index->count = 0;
        index->version = 0;
    }
    const char *root;
    if (!files_access_begin(1, generation, &root)) return BROWSER_STORE_CARD;
    char directory[PATH_CAP], path[PATH_CAP];
    browser_store_result_t result = open_shelf(root, directory, false);
    if (result == BROWSER_STORE_OK) {
        FILE *file = path_join(path, directory, key) ? open_snapshot(path) : NULL;
        if (!file) result = errno == ENOENT ? BROWSER_STORE_MISSING : BROWSER_STORE_INVALID;
        else {
            snapshot_info_t info;
            if (read_head(file, &info) && read_snapshot(file, page, &info, index)) {
                strcpy(url, info.url);
                if (index) index->version = info.version;
            }
            else {
                if (index) index->count = 0;
                result = BROWSER_STORE_INVALID;
            }
            fclose(file);
        }
    }
    files_access_end(1);
    return result;
}

browser_store_result_t browser_saved_open(uint32_t generation, const char *key, browser_page_t *page,
                                          char url[WEB_URL_SIZE])
{
    return browser_saved_open_indexed(generation, key, page, url, NULL);
}

static bool read_pixels(int fd, const browser_saved_image_t *entry, const browser_image_t *image,
                        bool (*cancelled)(void *), void *context)
{
    unsigned char checksum[PICTURE_CHECKSUM];
    uint32_t crc = 0;
    size_t source_stride = entry->width * 2u, bytes = source_stride * entry->height;
    bool scaled = image->width != entry->width || image->height != entry->height;
    unsigned char *raw = (unsigned char *)image->pixels;
    unsigned x = 0, y = 0;
    size_t sample_row = (size_t)sample_at(0, entry->height, image->height) * source_stride;
    /* FatFs combines whole sectors when the file position and internal DMA
       buffer are aligned. The prefix reads an incomplete first sector, and
       the carry byte preserves RGB565 pixels split at an odd file offset. */
    _Alignas(4) unsigned char scratch[4 + PIXEL_IO_CHUNK];
    unsigned char *buffer = scratch + 4;
    size_t misalignment = entry->offset % SD_SECTOR_BYTES;
    size_t limit = misalignment ? SD_SECTOR_BYTES - misalignment : PIXEL_IO_CHUNK;
    for (size_t at = 0; at < bytes;) {
        if (cancelled && cancelled(context)) return false;
        size_t chunk = bytes - at;
        if (chunk > limit) chunk = limit;
        if (read(fd, buffer, chunk) != (ssize_t)chunk) return false;
        crc = crc32_pixels(crc, buffer, chunk);
        size_t end = at + chunk;
        if (!scaled) {
            memcpy(raw + at, buffer, chunk);
        } else {
            while (y < image->height) {
                size_t sample = sample_row + 2u * sample_at(x, entry->width, image->width);
                if (sample + 2 > end) break;
                const unsigned char *pixel = sample < at ? buffer - 1 : buffer + (sample - at);
                image->pixels[(size_t)y * image->width + x] = (uint16_t)from_pair(pixel);
                if (++x == image->width) {
                    x = 0;
                    if (++y < image->height)
                        sample_row = (size_t)sample_at(y, entry->height, image->height) * source_stride;
                }
            }
            buffer[-1] = buffer[chunk - 1];
        }
        at = end;
        limit = PIXEL_IO_CHUNK;
    }
    if (scaled && y != image->height) return false;
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
    if (!scaled) {
        for (size_t i = 0; i < bytes / 2; ++i) image->pixels[i] = (uint16_t)from_pair(raw + i * 2);
    }
#endif
    return read(fd, checksum, sizeof(checksum)) == sizeof(checksum) &&
           entry->crc32 == from_word(checksum) && crc == entry->crc32;
}

static browser_store_result_t read_picture(int fd, off_t size, const browser_saved_image_t *entry, browser_image_t *image,
                                           unsigned max_width, unsigned max_height,
                                           bool (*cancelled)(void *), void *context)
{
    char magic[sizeof(detail_magic) - 1];
    if (read(fd, magic, sizeof(magic)) != sizeof(magic)) return BROWSER_STORE_INVALID;
    bool detail = !memcmp(magic, detail_magic, sizeof(magic));
    unsigned char header[PICTURE_HEADER];
    off_t start = (off_t)entry->offset - PICTURE_HEADER;
    if ((!detail && (size > SNAPSHOT_V4_MAX || memcmp(magic, pixels_magic, sizeof(magic)))) ||
        !picture_bytes(entry->width, entry->height, detail) ||
        lseek(fd, start, SEEK_SET) != start ||
        read(fd, header, sizeof(header)) != sizeof(header) || from_pair(header) != entry->block + 1u ||
        from_pair(header + 2) != entry->width || from_pair(header + 4) != entry->height) return BROWSER_STORE_INVALID;
    unsigned width = entry->width, height = entry->height;
    fit_picture(&width, &height, max_width, max_height);
    size_t bytes = (size_t)width * height * 2;
#ifdef ESP_PLATFORM
    uint16_t *pixels = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    uint16_t *pixels = malloc(bytes);
#endif
    if (!pixels) return BROWSER_STORE_IO;
    browser_image_t output = {(uint16_t)width, (uint16_t)height, pixels};
    if (!read_pixels(fd, entry, &output, cancelled, context) || (cancelled && cancelled(context))) {
        free(pixels);
        return BROWSER_STORE_INVALID;
    }
    *image = output;
    return BROWSER_STORE_OK;
}

browser_store_result_t browser_saved_load_image(uint32_t generation, const char *key,
                                                const browser_saved_image_t *entry,
                                                unsigned max_width, unsigned max_height,
                                                bool (*cancelled)(void *), void *context,
                                                browser_image_t *image)
{
    if (!image) return BROWSER_STORE_INVALID;
    *image = (browser_image_t){0};
    if (!valid_key(key) || !entry || !max_width || !max_height || entry->block >= BROWSER_PAGE_BLOCK_MAX)
        return BROWSER_STORE_INVALID;
    size_t size = picture_bytes(entry->width, entry->height, true);
    if (!size || entry->offset < sizeof(detail_magic) + PICTURE_HEADER || entry->offset > SNAPSHOT_MAX ||
        size + PICTURE_CHECKSUM > SNAPSHOT_MAX - entry->offset) return BROWSER_STORE_INVALID;
    if (cancelled && cancelled(context)) return BROWSER_STORE_INVALID;

    const char *root;
    if (!files_access_begin(1, generation, &root)) return BROWSER_STORE_CARD;
    char directory[PATH_CAP], path[PATH_CAP];
    browser_store_result_t result = open_shelf(root, directory, false);
    if (result == BROWSER_STORE_OK) {
        off_t file_size;
        int fd = path_join(path, directory, key) && snapshot_size(path, &file_size) ? open(path, O_RDONLY) : -1;
        if (fd >= 0) {
            result = BROWSER_STORE_INVALID;
            if ((size_t)file_size >= entry->offset + size + PICTURE_CHECKSUM)
                result = read_picture(fd, file_size, entry, image, max_width, max_height, cancelled, context);
            close(fd);
        } else result = errno == ENOENT ? BROWSER_STORE_MISSING : BROWSER_STORE_INVALID;
    }
    files_access_end(1);
    return result;
}

browser_store_result_t browser_saved_read_image_scaled(uint32_t generation, const char *key,
                                                       const browser_saved_image_t *entry,
                                                       unsigned max_width, unsigned max_height,
                                                       browser_image_t *image)
{
    return browser_saved_load_image(generation, key, entry, max_width, max_height, NULL, NULL, image);
}

browser_store_result_t browser_saved_read_image(uint32_t generation, const char *key,
                                                const browser_saved_image_t *entry, browser_image_t *image)
{
    return browser_saved_read_image_scaled(generation, key, entry, BROWSER_SAVED_IMAGE_WIDTH,
                                           BROWSER_SAVED_IMAGE_HEIGHT, image);
}
