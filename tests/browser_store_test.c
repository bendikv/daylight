#include "browser_store.h"
#include "files_app.h"
#include "lang.h"
#include "settings.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *card_root;
static bool leased;

bool files_access_begin(unsigned volume, uint32_t generation, const char **root)
{
    assert(volume == 1 && !leased);
    if (generation != 7) return false;
    leased = true;
    *root = card_root;
    return true;
}

void files_access_end(unsigned volume)
{
    assert(volume == 1 && leased);
    leased = false;
}

const char *tr(const char *text) { return text; }
const char *tr_n(unsigned long count, const char *one, const char *many) { return count == 1 ? one : many; }
int lang_compare(const char *a, const char *b) { return strcmp(a, b); }
bool lang_contains(const char *text, const char *part) { return strstr(text, part) != NULL; }

static void path_for(char out[272], const char *leaf)
{
    int written = snprintf(out, 272, "%s/%s", card_root, leaf);
    assert(written >= 0 && written < 272);
}

static void put(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(text, 1, strlen(text), file) == strlen(text));
    assert(fclose(file) == 0);
}

static void expect(const char *path, const char *text)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    char contents[64];
    size_t size = fread(contents, 1, sizeof(contents), file);
    assert(size == strlen(text) && !memcmp(contents, text, size));
    assert(fclose(file) == 0);
}

static bool cancel_image_read(void *context)
{
    unsigned *checks = context;
    return --*checks == 0;
}

static void test_saved_pictures(void)
{
    const char *url = "https://example.com/pictures";
    browser_page_t *page = browser_page_create();
    assert(page);
    /* This title keeps the tested RGB565 sample split across a sector boundary. */
    browser_page_set_title(page, "Offline browser snapshots");
    assert(browser_page_append_image(page, "", "one.png", NULL));
    assert(browser_page_append_image(page, "Unavailable", "missing.png", NULL));
    assert(browser_page_append(page, BROWSER_PAGE_BODY, "Read in between", NULL));
    assert(browser_page_append_image(page, "Linked photo", "two.jpg", "/photo"));
    assert(browser_page_append_image(page, "Portrait", "three.jpg", NULL));

    char occupied[272], stage[272];
    path_for(occupied, "DAYWEB/W0000001.TMP");
    path_for(stage, "DAYWEB/W0000002.TMP");
    put(occupied, "A pre-existing temporary file");
    browser_saved_writer_t *writer = NULL;
    assert(browser_saved_begin(6, page, url, &writer) == BROWSER_STORE_CARD && !writer && !leased);
    assert(browser_saved_begin(7, page, url, &writer) == BROWSER_STORE_OK && writer && !leased);
    assert(access(stage, F_OK) == 0);
    browser_saved_cancel(writer);
    assert(access(stage, F_OK) != 0 && !leased);
    expect(occupied, "A pre-existing temporary file");

    browser_saved_t entries[BROWSER_SAVED_LIMIT], saved;
    size_t listed;
    assert(browser_saved_list(7, entries, &listed) == BROWSER_STORE_OK);
    assert(browser_saved_begin(7, page, url, &writer) == BROWSER_STORE_OK && writer && !leased);
    uint16_t pixels[] = {0xf800, 0x07e0, 0x001f, 0xffff};
    browser_image_t small = {2, 2, pixels};
    assert(browser_saved_add_image(writer, 2, &small) == BROWSER_STORE_INVALID && !leased);
    assert(browser_saved_add_image(writer, 0, &small) == BROWSER_STORE_OK && !leased);
    assert(browser_saved_add_image(writer, 0, &small) == BROWSER_STORE_INVALID && !leased);

    /* Two full-size images cross the older text file limit. Only one bitmap
       is supplied or read at a time. The missing source keeps its alt text. */
    browser_image_t maximum = {BROWSER_SAVED_IMAGE_WIDTH, BROWSER_SAVED_IMAGE_HEIGHT, NULL};
    size_t words = (size_t)maximum.width * maximum.height;
    maximum.pixels = malloc(words * sizeof(*maximum.pixels));
    assert(maximum.pixels);
    for (size_t i = 0; i < words; ++i) maximum.pixels[i] = (uint16_t)(i * 7u);
    assert(browser_saved_add_image(writer, 3, &maximum) == BROWSER_STORE_OK && !leased);
    assert(browser_saved_add_image(writer, 4, &maximum) == BROWSER_STORE_OK && !leased);
    assert(browser_saved_add_image(writer, 1, &small) == BROWSER_STORE_INVALID && !leased);
    size_t staged;
    assert(browser_saved_list(7, entries, &staged) == BROWSER_STORE_OK && staged == listed);
    assert(browser_saved_finish(writer, &saved) == BROWSER_STORE_OK && !leased);
    assert(!strcmp(saved.title, "Offline browser snapshots") && access(stage, F_OK) != 0);
    assert(browser_saved_list(7, entries, &staged) == BROWSER_STORE_OK && staged == listed + 1);
    expect(occupied, "A pre-existing temporary file");

    browser_page_t *loaded = browser_page_create();
    browser_saved_index_t index;
    char location[WEB_URL_SIZE];
    assert(browser_saved_open_indexed(7, saved.key, loaded, location, &index) == BROWSER_STORE_OK && !leased);
    assert(!strcmp(location, url) && index.version == 5 && index.count == 3 && browser_page_image_count(loaded) == 4);
    assert(index.images[0].block == 0 && index.images[1].block == 3 && index.images[2].block == 4);
    browser_page_block_t block;
    assert(browser_page_block(loaded, 0, &block) && !*block.text && !strcmp(block.src, "one.png"));
    assert(browser_page_block(loaded, 1, &block) && !strcmp(block.text, "Unavailable"));
    assert(browser_page_block(loaded, 3, &block) && !strcmp(block.href, "/photo"));
    browser_page_free(loaded);

    browser_image_t sample;
    assert(browser_saved_read_image(6, saved.key, &index.images[0], &sample) == BROWSER_STORE_CARD && !sample.pixels);
    assert(browser_saved_read_image(7, saved.key, &index.images[0], &sample) == BROWSER_STORE_OK && !leased);
    assert(sample.width == small.width && sample.height == small.height && !memcmp(pixels, sample.pixels, sizeof(pixels)));
    free(sample.pixels);
    assert(browser_saved_read_image(7, saved.key, &index.images[2], &sample) == BROWSER_STORE_OK && !leased);
    assert(sample.width == maximum.width && sample.height == maximum.height &&
           !memcmp(maximum.pixels, sample.pixels, words * sizeof(*maximum.pixels)));
    free(sample.pixels);
    unsigned checks = 3;
    assert(browser_saved_load_image(7, saved.key, &index.images[2], maximum.width, maximum.height,
                                    cancel_image_read, &checks, &sample) == BROWSER_STORE_INVALID);
    assert(!checks && !sample.pixels && !leased);
    checks = 3;
    assert(browser_saved_load_image(7, saved.key, &index.images[2], 100, 120,
                                    cancel_image_read, &checks, &sample) == BROWSER_STORE_INVALID);
    assert(!checks && !sample.pixels && !leased);
    assert(browser_saved_read_image_scaled(7, saved.key, &index.images[2], 100, 120, &sample) == BROWSER_STORE_OK);
    assert(sample.width == 96 && sample.height == 120 && !leased);
    size_t offset = index.images[2].offset;
    size_t first_sector = (offset + 511) / 512 * 512;
    bool crosses_chunk = false;
    for (unsigned y = 0; y < sample.height; ++y) {
        unsigned row = (2 * y + 1) * maximum.height / (2 * sample.height);
        for (unsigned x = 0; x < sample.width; ++x) {
            unsigned column = (2 * x + 1) * maximum.width / (2 * sample.width);
            size_t source = (size_t)row * maximum.width + column;
            assert(sample.pixels[(size_t)y * sample.width + x] == maximum.pixels[source]);
            size_t high_byte = offset + 2 * source + 1;
            if (high_byte >= first_sector && (high_byte - first_sector) % 4096 == 0) crosses_chunk = true;
        }
    }
    assert(crosses_chunk);
    free(sample.pixels);
    free(maximum.pixels);

    /* Corrupt pixels are detected when accessed and leave other records
       readable. A corrupt frame header makes opening the snapshot fail. */
    char relative[35], saved_path[272];
    snprintf(relative, sizeof(relative), "DAYWEB/%s", saved.key);
    path_for(saved_path, relative);
    FILE *file = fopen(saved_path, "r+b");
    assert(file && fseek(file, index.images[0].offset, SEEK_SET) == 0 && fputc(1, file) == 1 && fclose(file) == 0);
    assert(browser_saved_read_image(7, saved.key, &index.images[0], &sample) == BROWSER_STORE_INVALID && !sample.pixels);
    assert(browser_saved_read_image_scaled(7, saved.key, &index.images[0], 1, 1, &sample) == BROWSER_STORE_INVALID && !sample.pixels);
    /* The preview never samples the first source row, but still checks its CRC. */
    browser_saved_image_t last_image = index.images[2];
    file = fopen(saved_path, "r+b");
    assert(file && fseek(file, last_image.offset, SEEK_SET) == 0 && fputc(1, file) == 1 && fclose(file) == 0);
    assert(browser_saved_read_image_scaled(7, saved.key, &last_image, 100, 120, &sample) == BROWSER_STORE_INVALID &&
           !sample.pixels && !leased);
    file = fopen(saved_path, "r+b");
    assert(file && fseek(file, last_image.offset, SEEK_SET) == 0 && fputc(0, file) == 0 && fclose(file) == 0);
    assert(browser_saved_read_image(7, saved.key, &index.images[1], &sample) == BROWSER_STORE_OK);
    free(sample.pixels);
    file = fopen(saved_path, "r+b");
    assert(file && fseek(file, index.images[1].offset - 6, SEEK_SET) == 0 && fputc(1, file) == 1 && fclose(file) == 0);
    loaded = browser_page_create();
    assert(browser_saved_open_indexed(7, saved.key, loaded, location, &index) == BROWSER_STORE_INVALID && !leased);
    assert(!index.count && !index.version && !*location);
    assert(truncate(saved_path, (off_t)last_image.offset + (off_t)(words * 2) + 3) == 0);
    assert(browser_saved_read_image_scaled(7, saved.key, &last_image, 100, 120, &sample) == BROWSER_STORE_INVALID &&
           !sample.pixels && !leased);
    browser_page_free(loaded);
    browser_page_free(page);
}

static void test_legacy_pixels(void)
{
    static const char legacy[] = "DLPAGE4\n"
        "\x13\x00" "\x00\x00" "\x01\x00" "\x00" "https://example.com"
        "\x05" "\x00\x00" "\x00\x00" "\x07\x00" "one.png"
        "\x00\x00" "\x01\x00" "\x02\x00" "\x02\x00"
        "\x00\xf8\xe0\x07\x1f\x00\xff\xff" "\x73\x39\x8b\x20" "\x00\x00" "DONE";
    const char *key = "P0000020.DLW";
    char path[272];
    path_for(path, "DAYWEB/P0000020.DLW");
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(legacy, 1, sizeof(legacy) - 1, file) == sizeof(legacy) - 1 && fclose(file) == 0);
    browser_page_t *page = browser_page_create();
    assert(page);
    browser_saved_index_t index;
    char url[WEB_URL_SIZE];
    assert(browser_saved_open_indexed(7, key, page, url, &index) == BROWSER_STORE_OK && !leased);
    assert(index.version == 4 && index.count == 1 && index.images[0].block == 0);
    browser_image_t image;
    assert(browser_saved_read_image(7, key, &index.images[0], &image) == BROWSER_STORE_OK);
    assert(image.width == 2 && image.height == 2 && image.pixels[0] == 0xf800 && image.pixels[3] == 0xffff);
    free(image.pixels);
    assert(browser_saved_read_image_scaled(7, key, &index.images[0], 1, 1, &image) == BROWSER_STORE_OK);
    assert(image.width == 1 && image.height == 1 && image.pixels[0] == 0xffff);
    free(image.pixels);
    browser_page_free(page);
}

static void test_saved_picture_budget(void)
{
    browser_page_t *page = browser_page_create();
    assert(page);
    for (unsigned i = 0; i < BROWSER_PAGE_IMAGE_MAX; ++i)
        assert(browser_page_append_image(page, "Picture", "large.jpg", NULL));
    const char *url = "https://example.com/album";
    browser_saved_writer_t *writer;
    assert(browser_saved_begin(7, page, url, &writer) == BROWSER_STORE_OK && !leased);
    browser_image_t maximum = {BROWSER_SAVED_IMAGE_WIDTH, BROWSER_SAVED_IMAGE_HEIGHT, NULL};
    size_t words = (size_t)maximum.width * maximum.height;
    maximum.pixels = calloc(words, sizeof(*maximum.pixels));
    assert(maximum.pixels);
    for (unsigned i = 0; i < BROWSER_PAGE_IMAGE_MAX; ++i)
        assert(browser_saved_add_image(writer, i, &maximum) == BROWSER_STORE_OK && !leased);
    browser_saved_t saved;
    assert(browser_saved_finish(writer, &saved) == BROWSER_STORE_OK && !leased);
    char leaf[35], path[272];
    snprintf(leaf, sizeof(leaf), "DAYWEB/%s", saved.key);
    path_for(path, leaf);
    struct stat info;
    assert(!stat(path, &info) && info.st_size > 10 * 1024 * 1024 && info.st_size <= 12 * 1024 * 1024);
    browser_page_free(page);

    page = browser_page_create();
    assert(page);
    browser_saved_index_t index;
    char location[WEB_URL_SIZE];
    assert(browser_saved_open_indexed(7, saved.key, page, location, &index) == BROWSER_STORE_OK && !leased);
    assert(index.version == 5 && index.count == BROWSER_PAGE_IMAGE_MAX);
    assert(index.images[0].width == maximum.width && index.images[0].height == maximum.height);
    const browser_saved_image_t *last = &index.images[index.count - 1];
    assert(last->width && last->height && last->width < maximum.width && last->height < maximum.height);
    assert(last->block == BROWSER_PAGE_IMAGE_MAX - 1);
    browser_image_t image;
    assert(browser_saved_read_image(7, saved.key, last, &image) == BROWSER_STORE_OK && !leased);
    assert(image.width == last->width && image.height == last->height && image.pixels[0] == 0);
    free(image.pixels);
    free(maximum.pixels);
    browser_page_free(page);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    card_root = argv[1];
    const char *url = "https://example.com/library";
    browser_bookmark_t bookmarks[BROWSER_BOOKMARK_LIMIT];
    assert(browser_bookmarks_list(bookmarks) == 0);
    assert(browser_bookmark_put("file:///private", "Ignored") == BROWSER_STORE_INVALID);
    assert(browser_bookmark_put(url, "Library") == BROWSER_STORE_OK);
    assert(browser_bookmark_put(url, "Second label") == BROWSER_STORE_EXISTS);
    assert(browser_bookmarks_list(bookmarks) == 1);
    assert(!strcmp(bookmarks[0].url, url) && !strcmp(bookmarks[0].title, "Library"));
    assert(browser_bookmark_remove(url) == BROWSER_STORE_OK && browser_bookmarks_list(bookmarks) == 0);
    assert(browser_bookmark_remove(url) == BROWSER_STORE_MISSING);
    for (unsigned i = 0; i < BROWSER_BOOKMARK_LIMIT; ++i) {
        char location[64];
        snprintf(location, sizeof(location), "https://example.com/page/%u", i);
        assert(browser_bookmark_put(location, "") == BROWSER_STORE_OK);
    }
    assert(browser_bookmarks_list(bookmarks) == BROWSER_BOOKMARK_LIMIT);
    assert(browser_bookmark_put(url, "") == BROWSER_STORE_FULL);

    browser_page_t *page = browser_page_create();
    assert(page);
    browser_page_set_title(page, "Offline library");
    assert(browser_page_append(page, BROWSER_PAGE_HEADING, "Read later", NULL));
    assert(browser_page_append(page, BROWSER_PAGE_BODY, "A useful page.", NULL));
    assert(browser_page_append(page, BROWSER_PAGE_LINK, "Next page", "../next"));
    assert(browser_page_append_image(page, "Page art", "../art.jpg?x=1&y=2", "/gallery"));
    assert(browser_page_add_anchor(page, "chapter-two", 1));
    browser_page_mark_truncated(page);

    browser_saved_t first, second, entries[BROWSER_SAVED_LIMIT];
    size_t count;
    char shelf[272], original[272], conflict[272], collision[272], relative[64];
    path_for(shelf, "DAYWEB");
    assert(browser_saved_list(7, entries, &count) == BROWSER_STORE_OK && count == 0);
    assert(access(shelf, F_OK) != 0);
    assert(browser_saved_write(6, page, url, &first) == BROWSER_STORE_CARD && !leased);
    assert(access(shelf, F_OK) != 0);
    assert(mkdir(shelf, 0700) == 0);
    path_for(original, "DAYWEB/OWNER.TXT");
    put(original, "Personal folder");
    assert(browser_saved_write(7, page, url, &first) == BROWSER_STORE_CONFLICT && !leased);
    assert(browser_saved_list(7, entries, &count) == BROWSER_STORE_CONFLICT && count == 0);
    expect(original, "Personal folder");
    path_for(conflict, "Personal");
    assert(rename(shelf, conflict) == 0);
    path_for(original, "Personal/OWNER.TXT");
    assert(browser_saved_write(7, page, url, &first) == BROWSER_STORE_OK && !leased);
    expect(original, "Personal folder");

    path_for(collision, "DAYWEB/P0000002.DLW");
    put(collision, "Existing bytes");
    browser_page_set_title(page, "");
    char long_url[WEB_URL_SIZE] = "https://example.com/";
    size_t prefix = strlen(long_url);
    memset(long_url + prefix, 'x', sizeof(long_url) - prefix - 1);
    assert(browser_saved_write(7, page, long_url, &second) == BROWSER_STORE_OK && !leased);
    assert(strcmp(first.key, second.key) && strcmp(second.key, "P0000002.DLW"));
    expect(collision, "Existing bytes");
    assert(browser_saved_list(7, entries, &count) == BROWSER_STORE_OK && count == 2);
    assert(!strcmp(entries[0].key, second.key) && strlen(entries[0].title) <= BROWSER_PAGE_TITLE_MAX);

    browser_page_t *loaded = browser_page_create();
    char location[WEB_URL_SIZE];
    assert(loaded);
    assert(browser_saved_open(7, "../Personal", loaded, location) == BROWSER_STORE_INVALID);
    assert(browser_saved_open(7, first.key, loaded, location) == BROWSER_STORE_OK && !leased);
    assert(!strcmp(location, url) && !strcmp(browser_page_title(loaded), "Offline library"));
    assert(browser_page_count(loaded) == 4 && browser_page_truncated(loaded));
    assert(browser_page_image_count(loaded) == 1);
    browser_page_block_t link;
    assert(browser_page_block(loaded, 2, &link) && link.role == BROWSER_PAGE_LINK);
    assert(!strcmp(link.text, "Next page") && !strcmp(link.href, "../next"));
    assert(browser_page_block(loaded, 3, &link) && link.role == BROWSER_PAGE_IMAGE);
    assert(!strcmp(link.text, "Page art") && !strcmp(link.href, "/gallery") &&
           !strcmp(link.src, "../art.jpg?x=1&y=2"));
    size_t target;
    assert(browser_page_anchor(loaded, "#chapter-two", &target) && target == 1);
    browser_page_free(loaded);

    /* A damaged file and any payload without the end marker remain on the
       simulated card but cannot replace a usable saved page. */
    snprintf(relative, sizeof(relative), "DAYWEB/%s", first.key);
    path_for(original, relative);
    put(original, "Interrupted");
    assert(browser_saved_list(7, entries, &count) == BROWSER_STORE_OK && count == 1);
    loaded = browser_page_create();
    assert(loaded);
    assert(browser_saved_open(7, first.key, loaded, location) == BROWSER_STORE_INVALID && !leased);
    assert(browser_saved_open(7, second.key, loaded, location) == BROWSER_STORE_OK && !leased);
    assert(!strcmp(location, long_url));
    browser_page_free(loaded);

    /* Earlier snapshots omit the anchor table and remain readable. */
    static const char legacy[] = "DLPAGE1\n"
        "\x13\x00" "\x06\x00" "\x01\x00" "\x00"
        "https://example.com" "Legacy"
        "\x00" "\x01\x00" "\x00\x00" "x" "DONE";
    char legacy_path[272];
    path_for(legacy_path, "DAYWEB/P0000004.DLW");
    FILE *file = fopen(legacy_path, "wb");
    assert(file && fwrite(legacy, 1, sizeof(legacy) - 1, file) == sizeof(legacy) - 1 && fclose(file) == 0);
    assert(browser_saved_list(7, entries, &count) == BROWSER_STORE_OK && count == 2);
    loaded = browser_page_create();
    assert(loaded);
    assert(browser_saved_open(7, "P0000004.DLW", loaded, location) == BROWSER_STORE_OK && !leased);
    assert(!strcmp(location, "https://example.com") && !strcmp(browser_page_title(loaded), "Legacy"));
    assert(browser_page_count(loaded) == 1 && browser_page_anchor_count(loaded) == 0);
    browser_page_free(loaded);

    static const char anchors_only[] = "DLPAGE2\n"
        "\x13\x00" "\x06\x00" "\x01\x00" "\x00"
        "https://example.com" "Legacy"
        "\x00" "\x01\x00" "\x00\x00" "x"
        "\x01\x00" "\x00\x00" "\x02" "id" "DONE";
    path_for(legacy_path, "DAYWEB/P0000005.DLW");
    file = fopen(legacy_path, "wb");
    assert(file && fwrite(anchors_only, 1, sizeof(anchors_only) - 1, file) == sizeof(anchors_only) - 1 && fclose(file) == 0);
    loaded = browser_page_create();
    assert(loaded);
    assert(browser_saved_open(7, "P0000005.DLW", loaded, location) == BROWSER_STORE_OK && !leased);
    assert(browser_page_anchor(loaded, "#id", &target) && target == 0);
    assert(browser_page_image_count(loaded) == 0);
    browser_page_free(loaded);

    /* V3 image rows must contain a bounded source with a supported scheme. */
    static const char bad_image[] = "DLPAGE3\n"
        "\x13\x00" "\x00\x00" "\x01\x00" "\x00"
        "https://example.com"
        "\x05" "\x00\x00" "\x00\x00" "\x0d\x00" "file:///photo"
        "\x00\x00" "DONE";
    path_for(legacy_path, "DAYWEB/P0000006.DLW");
    file = fopen(legacy_path, "wb");
    assert(file && fwrite(bad_image, 1, sizeof(bad_image) - 1, file) == sizeof(bad_image) - 1 && fclose(file) == 0);
    loaded = browser_page_create();
    assert(loaded);
    assert(browser_saved_open(7, "P0000006.DLW", loaded, location) == BROWSER_STORE_INVALID && !leased);
    browser_page_free(loaded);

    snprintf(relative, sizeof(relative), "DAYWEB/%s", second.key);
    char damaged[272];
    path_for(damaged, relative);
    file = fopen(damaged, "r+b");
    long length_position = -(long)(strlen("chapter-two") + strlen("DONE") + 1);
    assert(file && fseek(file, length_position, SEEK_END) == 0 && fputc(255, file) == 255 && fclose(file) == 0);
    loaded = browser_page_create();
    assert(loaded);
    assert(browser_saved_open(7, second.key, loaded, location) == BROWSER_STORE_INVALID && !leased);
    browser_page_free(loaded);
    browser_page_free(page);
    expect(original, "Interrupted");
    expect(collision, "Existing bytes");
    test_saved_pictures();
    test_legacy_pixels();
    test_saved_picture_budget();
    expect(collision, "Existing bytes");
}
