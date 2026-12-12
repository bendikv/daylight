#include "browser.h"
#include "apps.h"
#include "browser_image.h"
#include "browser_net.h"
#include "browser_page.h"
#include "browser_search.h"
#include "browser_store.h"
#include "browser_viewer.h"
#include "files_app.h"
#include "keyboard.h"
#include "kit.h"
#include "lang.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "touch_input.h"
#include "worker.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum {
    MAX_LINES = 4096, HISTORY = 4, READER_WIDTH = 276, LINE_PITCH = 20,
    READER_TOP = 34, READER_BOTTOM = 158,
    READER_SLOTS = (READER_BOTTOM - READER_TOP + LINE_PITCH - 1) / LINE_PITCH + 2,
    IMAGE_ROWS = 6, IMAGE_HEIGHT = IMAGE_ROWS * LINE_PITCH, IMAGE_WIDTH = 288,
    IMAGE_SLOTS = 3, IMAGE_CACHE = 4, IMAGE_DELAY_MS = 140
};
enum { ADDRESS, RETRY, BACK, MARKS, MARK, OFFLINE, SAVE, CONNECT, REMOVE_MARKS,
       MARK_FIRST = 100, REMOVE_FIRST = 200, SAVED_FIRST = 300, LINK_FIRST = 1000 };
typedef enum { READING, BOOKMARKS, SAVED } screen_t;
typedef enum { FETCH, LIST_FILES, OPEN_FILE, WRITE_FILE } operation_t;

typedef struct { uint16_t block, offset, length; uint8_t picture; } line_t;
typedef enum { IMAGE_PENDING, IMAGE_LOADING, IMAGE_FAILED } image_state_t;
typedef struct { uint16_t line, block; uint8_t stored; image_state_t state; } picture_ref_t;
typedef struct { char url[WEB_URL_SIZE], fallback[WEB_URL_SIZE]; } image_source_t;
typedef struct {
    browser_page_t *page;
    line_t *lines;
    unsigned count, capacity, nsections;
    int sections[HISTORY];
    int scroll;
    bool offline, html;
    char url[WEB_URL_SIZE];
    char key[sizeof(((browser_saved_t *)0)->key)];
    uint32_t generation;
    browser_saved_index_t stored;
    picture_ref_t pictures[BROWSER_PAGE_IMAGE_MAX];
    uint8_t picture_count;
} reader_t;
typedef struct {
    lv_obj_t *row, *label;
    unsigned item;
    bool link, bullet, picture;
    char caption[320];
} reader_slot_t;

static void *external_realloc(void *previous, size_t size)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(previous, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(previous, size);
#endif
}

static void free_reader(reader_t *reader)
{
    if (!reader) return;
    browser_page_free(reader->page);
    free(reader->lines);
    free(reader);
}

static reader_t *new_reader(void)
{
    reader_t *reader = external_realloc(NULL, sizeof(*reader));
    if (!reader) return NULL;
    memset(reader, 0, sizeof(*reader));
    reader->page = browser_page_create();
    if (reader->page) return reader;
    free(reader);
    return NULL;
}

static bool add_line(reader_t *reader, line_t line)
{
    if (reader->count == MAX_LINES) return false;
    if (reader->count == reader->capacity) {
        unsigned capacity = reader->capacity ? reader->capacity * 2 : 128;
        line_t *lines = external_realloc(reader->lines, capacity * sizeof(*lines));
        if (!lines) return false;
        reader->lines = lines;
        reader->capacity = capacity;
    }
    reader->lines[reader->count++] = line;
    return true;
}

/* Wrap before touching LVGL. Each row points into the document, and only
   the small number of rows near the screen get LVGL objects. */
static size_t line_end(const char *text, size_t left, size_t *visible)
{
    size_t offset = 0, space = 0;
    unsigned width = 0;
    while (offset < left) {
        uint32_t code = '?';
        size_t length = pixel_font_next((const uint8_t *)text + offset, left - offset, &code);
        if (!length) length = 1;
        if (code == '\n') {
            *visible = offset;
            return offset + length;
        }
        if (!pixel_font_has(code)) code = '?';
        unsigned advance = lv_font_get_glyph_width(KIT_BODY, code, 0);
        if (offset && width + advance > READER_WIDTH) break;
        width += advance;
        if (code == ' ') space = offset;
        offset += length;
    }
    if (offset < left && space) offset = space;
    *visible = offset;
    while (*visible && text[*visible - 1] == ' ') --*visible;
    if (offset < left)
        while (offset < left && text[offset] == ' ') ++offset;
    return offset;
}

static bool layout(reader_t *reader)
{
    browser_page_block_t item;
    unsigned stored = 0;
    for (unsigned index = 0; browser_page_block(reader->page, index, &item); ++index) {
        bool embedded = stored < reader->stored.count && reader->stored.images[stored].block == index;
        if (embedded) ++stored;
        if (item.role == BROWSER_PAGE_IMAGE && (!reader->offline || embedded) &&
            reader->picture_count < BROWSER_PAGE_IMAGE_MAX) {
            unsigned picture = reader->picture_count++;
            reader->pictures[picture] = (picture_ref_t){.line = (uint16_t)reader->count, .block = (uint16_t)index,
                                                        .stored = embedded ? (uint8_t)stored : 0,
                                                        .state = IMAGE_PENDING};
            for (unsigned slice = 0; slice < IMAGE_ROWS; ++slice) {
                if (!add_line(reader, (line_t){.block = (uint16_t)index, .offset = (uint16_t)slice,
                                               .picture = (uint8_t)(picture + 1)})) {
                    reader->count = reader->pictures[picture].line;
                    --reader->picture_count;
                    goto limited;
                }
            }
        }
        size_t bytes = strlen(item.text);
        if (item.role == BROWSER_PAGE_IMAGE && reader->offline && !embedded && !bytes) {
            if (!add_line(reader, (line_t){.block = (uint16_t)index})) goto limited;
        }
        for (size_t offset = 0; offset < bytes;) {
            size_t visible;
            size_t consumed = line_end(item.text + offset, bytes - offset, &visible);
            if (!add_line(reader, (line_t){.block = (uint16_t)index, .offset = (uint16_t)offset,
                                           .length = (uint16_t)visible})) goto limited;
            offset += consumed;
        }
    }
    return reader->count != 0;

limited:
    browser_page_mark_truncated(reader->page);
    return reader->count != 0;
}

static const char *reader_title(const reader_t *reader)
{
    const char *title = browser_page_title(reader->page);
    return title[0] ? title : reader->url;
}

static void display_text(const char *source, char *text, size_t capacity)
{
    pixel_font_clean((const uint8_t *)source, strlen(source), text, capacity);
}

typedef struct {
    unsigned picture;
    browser_image_t bitmap;
} save_picture_t;
typedef struct {
    operation_t op;
    atomic_bool stop;
    uint32_t generation;
    reader_t *reader;
    browser_saved_t *files;
    size_t count;
    bool ok;
    atomic_uint saved_images, processed_images;
    unsigned previews_saved;
    save_picture_t images[IMAGE_CACHE];
    web_tls_result_t tls;
    char address[WEB_URL_SIZE], error[128];
    char key[sizeof(((browser_saved_t *)0)->key)];
} browser_job_t;
typedef struct {
    atomic_bool stop;
    unsigned picture;
    bool detail, keep_preview;
    bool ok;
    image_source_t source;
    uint32_t generation;
    char key[sizeof(((browser_saved_t *)0)->key)];
    browser_saved_image_t stored;
    browser_image_t bitmap, preview;
} image_job_t;
typedef struct {
    unsigned picture;
    uint32_t last_seen;
    browser_image_t bitmap;
    lv_image_dsc_t descriptor;
} cached_image_t;
static struct {
    lv_obj_t *root, *scroll;
    lv_obj_t *viewport, *save_label;
    void (*launch)(uint8_t);
    screen_t screen;
    bool remove_mode;
    uint32_t revision;
    reader_t *reader, *back[HISTORY];
    reader_slot_t *slots;
    bool building;
    unsigned history;
    browser_job_t *active;
    image_job_t *image_job, *viewer_job, *viewer_preview_job;
    browser_image_t viewer_bitmap;
    unsigned viewer_picture, viewer_preview_attempts;
    lv_timer_t *image_timer;
    lv_obj_t *image_views[IMAGE_SLOTS];
    cached_image_t image_cache[IMAGE_CACHE];
    uint32_t image_use;
    browser_bookmark_t *marks;
    browser_saved_t *saved;
    size_t mark_count, saved_count;
    uint32_t saved_generation;
    web_tls_result_t tls;
    char message[128], attempt[WEB_URL_SIZE];
    char saved_key[sizeof(((browser_saved_t *)0)->key)];
} ui;

static void paint(void);
static void activate(int action);
static bool jump_to(const char *fragment, bool remember);
static void schedule_images(void);
static void stop_images(void);
static void clear_images(void);
static void dismiss_viewer(void);
static void follow(unsigned block_number);
static cached_image_t *cache_thumbnail(unsigned picture, browser_image_t *bitmap);

static void tell(const char *message)
{
    snprintf(ui.message, sizeof(ui.message), "%s", message);
}

static void save_position(void)
{
    if (ui.reader && ui.screen == READING && ui.scroll)
        ui.reader->scroll = lv_obj_get_scroll_y(ui.scroll);
}

static void show(screen_t screen)
{
    save_position();
    if (screen != READING) stop_images();
    ui.screen = screen;
    ui.remove_mode = false;
    ui.scroll = NULL;
    tell("");
    ++ui.revision;
    paint();
}

static void adopt(reader_t *reader)
{
    clear_images();
    if (ui.reader && ui.reader->offline == reader->offline && !strcmp(ui.reader->url, reader->url)) {
        free_reader(ui.reader);
    } else if (ui.reader) {
        if (ui.history == HISTORY) {
            free_reader(ui.back[0]);
            memmove(ui.back, ui.back + 1, (HISTORY - 1) * sizeof(*ui.back));
            --ui.history;
        }
        ui.back[ui.history++] = ui.reader;
    }
    ui.reader = reader;
    ui.attempt[0] = 0;
    ui.saved_key[0] = 0;
    ui.scroll = NULL;
    show(READING);
    const char *fragment = strchr(reader->url, '#');
    if (fragment) jump_to(fragment, false);
}

static bool receiving_page(void *context, const char *address, bool html)
{
    browser_job_t *job = context;
    snprintf(job->reader->url, sizeof(job->reader->url), "%s", address);
    job->reader->html = html;
    return true;
}

static bool received(void *context, const char *bytes, size_t size)
{
    browser_job_t *job = context;
    return browser_page_feed(job->reader->page, bytes, size, !job->reader->html);
}

static bool stopped(void *context)
{
    browser_job_t *job = context;
    return atomic_load(&job->stop);
}

static bool resolve_picture(const char *base, const char *source, char url[WEB_URL_SIZE])
{
    return source && web_url_resolve(base, source, url) &&
           (strncmp(base, "https://", 8) || !strncmp(url, "https://", 8));
}

static bool picture_source(const reader_t *reader, unsigned block, image_source_t *source)
{
    browser_page_block_t item;
    if (!browser_page_block(reader->page, block, &item)) return false;
    if (!resolve_picture(reader->url, item.src, source->url)) source->url[0] = 0;
    if (!resolve_picture(reader->url, item.src_fallback, source->fallback) || !strcmp(source->url, source->fallback))
        source->fallback[0] = 0;
    return source->url[0] || source->fallback[0];
}

static bool fetch_picture(const image_source_t *source, bool detail, bool (*cancelled)(void *), void *context,
                          browser_image_t *image)
{
    unsigned width = detail ? BROWSER_IMAGE_DETAIL_WIDTH : IMAGE_WIDTH;
    unsigned height = detail ? BROWSER_IMAGE_DETAIL_HEIGHT : IMAGE_HEIGHT - 4;
    if (source->url[0] && browser_image_fetch(source->url, width, height, cancelled, context, image))
        return true;
    return source->fallback[0] && !cancelled(context) &&
           browser_image_fetch(source->fallback, width, height, cancelled, context, image);
}

static browser_store_result_t save_reader(browser_job_t *job, browser_saved_t *saved)
{
    reader_t *reader = job->reader;
    browser_saved_writer_t *writer = NULL;
    browser_store_result_t result = browser_saved_begin(job->generation, reader->page, reader->url, &writer);
    if (result != BROWSER_STORE_OK) return result;
    for (unsigned i = 0; i < reader->picture_count && !stopped(job); ++i) {
        unsigned block = reader->pictures[i].block;
        browser_image_t bitmap = {0};
        image_source_t source = {0};
        if (picture_source(reader, block, &source)) fetch_picture(&source, true, stopped, job, &bitmap);
        if (!bitmap.pixels && !stopped(job)) {
            for (unsigned cache = 0; cache < IMAGE_CACHE; ++cache) {
                save_picture_t *copy = &job->images[cache];
                if (copy->picture != i + 1) continue;
                bitmap = copy->bitmap;
                copy->bitmap = (browser_image_t){0};
                ++job->previews_saved;
                break;
            }
        }
        if (bitmap.pixels && !stopped(job)) {
            result = browser_saved_add_image(writer, block, &bitmap);
            if (result == BROWSER_STORE_OK) atomic_fetch_add(&job->saved_images, 1);
        }
        browser_image_free(&bitmap);
        atomic_fetch_add(&job->processed_images, 1);
        if (result != BROWSER_STORE_OK) break;
    }
    if (result == BROWSER_STORE_OK && !stopped(job)) return browser_saved_finish(writer, saved);
    browser_saved_cancel(writer);
    return stopped(job) ? BROWSER_STORE_IO : result;
}

static void browse_work(void *payload)
{
    browser_job_t *job = payload;
    if (stopped(job)) return;
    if (job->op == FETCH || job->op == OPEN_FILE) {
        job->reader = new_reader();
        if (!job->reader) {
            snprintf(job->error, sizeof(job->error), "%s", tr("No memory for this page"));
            return;
        }
    }
    if (job->op == FETCH) {
        web_sink_t stream = {
            .ctx = job, .begin = receiving_page, .chunk = received, .cancelled = stopped, .tls_result = &job->tls
        };
        bool ok = web_fetch(job->address, &stream, job->error, sizeof(job->error));
        browser_page_finish(job->reader->page);
        if ((ok || browser_page_truncated(job->reader->page)) && !stopped(job)) {
            job->ok = layout(job->reader);
            if (!job->ok) snprintf(job->error, sizeof(job->error), "%s", tr("This page has no readable text"));
        }
        return;
    }

    browser_store_result_t result;
    if (job->op == LIST_FILES) {
        job->files = external_realloc(NULL, BROWSER_SAVED_LIMIT * sizeof(*job->files));
        if (!job->files) {
            snprintf(job->error, sizeof(job->error), "%s", tr("No memory for saved pages"));
            return;
        }
        result = browser_saved_list(job->generation, job->files, &job->count);
    } else if (job->op == OPEN_FILE) {
        job->reader->offline = true;
        job->reader->generation = job->generation;
        memcpy(job->reader->key, job->key, sizeof(job->reader->key));
        result = browser_saved_open_indexed(job->generation, job->key, job->reader->page, job->reader->url,
                                            &job->reader->stored);
        if (result == BROWSER_STORE_OK && !layout(job->reader)) {
            snprintf(job->error, sizeof(job->error), "%s", tr("This page has no readable text"));
            return;
        }
    } else {
        browser_saved_t saved;
        result = save_reader(job, &saved);
        if (result == BROWSER_STORE_OK) memcpy(job->key, saved.key, sizeof(job->key));
    }
    job->ok = result == BROWSER_STORE_OK;
    if (!job->ok) snprintf(job->error, sizeof(job->error), "%s", browser_store_message(result));
}

static void browse_done(void *payload)
{
    browser_job_t *job = payload;
    if (ui.root && ui.active == job) {
        ui.active = NULL;
        if (job->op == FETCH) ui.tls = job->tls;
        else if (job->op == OPEN_FILE && job->ok) ui.tls = WEB_TLS_NONE;
        if (job->op == WRITE_FILE) job->reader = NULL;
        if (job->ok && (job->op == FETCH || job->op == OPEN_FILE)) {
            reader_t *reader = job->reader;
            job->reader = NULL;
            adopt(reader);
        } else if (job->ok && job->op == LIST_FILES) {
            free(ui.saved);
            ui.saved = job->files;
            job->files = NULL;
            ui.saved_count = job->count;
            ui.saved_generation = job->generation;
            paint();
        } else {
            const char *message = job->error[0] ? job->error : tr("Browser request failed");
            if (job->ok && job->op == WRITE_FILE) memcpy(ui.saved_key, job->key, sizeof(ui.saved_key));
            if (job->ok) {
                unsigned images = atomic_load(&job->processed_images), saved = atomic_load(&job->saved_images);
                message = !images ? tr("Page saved to SD") : saved < images ?
                          tr("Saved. Some images unavailable") : job->previews_saved ?
                          tr("Saved. Some images at preview size") : tr("Page and images saved");
            } else if (stopped(job)) {
                message = job->op == WRITE_FILE ? tr("Save cancelled") : tr("Page load stopped");
            }
            save_position();
            tell(message);
            paint();
        }
    }
    free_reader(job->reader);
    free(job->files);
    for (unsigned i = 0; i < IMAGE_CACHE; ++i) browser_image_free(&job->images[i].bitmap);
}

static bool start(operation_t op, const char *value, uint32_t generation)
{
    if (ui.active) return false;
    if (ui.viewer_picture) dismiss_viewer();
    browser_job_t *job = calloc(1, sizeof(*job));
    if (!job) {
        tell(tr("No memory for the request"));
        paint();
        return false;
    }
    atomic_init(&job->stop, false);
    atomic_init(&job->processed_images, 0);
    atomic_init(&job->saved_images, 0);
    job->op = op;
    job->generation = generation;
    if (op == FETCH) snprintf(job->address, sizeof(job->address), "%s", value);
    if (op == OPEN_FILE) snprintf(job->key, sizeof(job->key), "%s", value);
    if (op == WRITE_FILE) {
        /* The save owns the document until its worker completes. The screen
           retains the reader only while it is open, with a borrowed pointer. */
        job->reader = ui.reader;
        for (unsigned i = 0; i < IMAGE_CACHE; ++i) {
            const cached_image_t *image = &ui.image_cache[i];
            if (!image->bitmap.pixels) continue;
            size_t bytes = (size_t)image->bitmap.width * image->bitmap.height * sizeof(uint16_t);
            uint16_t *pixels = external_realloc(NULL, bytes);
            if (!pixels) continue;
            memcpy(pixels, image->bitmap.pixels, bytes);
            job->images[i] = (save_picture_t){image->picture, {image->bitmap.width, image->bitmap.height, pixels}};
        }
    }
    save_position();
    if (!worker_submit(&ui, job, browse_work, browse_done)) {
        for (unsigned i = 0; i < IMAGE_CACHE; ++i) browser_image_free(&job->images[i].bitmap);
        free(job);
        tell(tr("No memory for the request"));
        paint();
        return false;
    }
    stop_images();
    tell("");
    if (op == FETCH) ui.tls = WEB_TLS_NONE;
    ui.active = job;
    paint();
    return true;
}

static int bookmark_index(const char *url)
{
    for (size_t i = 0; i < ui.mark_count; ++i)
        if (!strcmp(ui.marks[i].url, url)) return (int)i;
    return -1;
}

static void bookmark_result(browser_store_result_t result, const char *success)
{
    if (result == BROWSER_STORE_OK) {
        ui.mark_count = browser_bookmarks_list(ui.marks);
        tell(success);
    } else tell(browser_store_message(result));
    paint();
}

static void click(lv_event_t *event)
{
    activate((int)(intptr_t)lv_event_get_user_data(event));
}

static lv_obj_t *control(lv_obj_t *parent, int x, int y, int width, int height,
                         const char *text, int action, int ink)
{
    return kit_button(parent, x, y, width, height, text, ink, KIT_PAPER, click, (void *)(intptr_t)action);
}

static void draw_reader_marks(lv_event_t *event)
{
    const reader_slot_t *slot = lv_event_get_user_data(event);
    lv_area_t area;
    lv_obj_get_coords(slot->row, &area);
    lv_layer_t *layer = lv_event_get_layer(event);
    if (slot->link || slot->picture) {
        kit_fill(layer, &area, 0, 0, 306, LINE_PITCH, KIT_PANEL);
    }
    if (slot->link && !slot->picture) {
        kit_fill(layer, &area, 2, 3, 2, 13, KIT_ROYAL);
        for (int n = 0; n < 4; ++n) {
            kit_fill(layer, &area, 291 + 2*n, 4 + n, 2, 1, KIT_SKY);
            kit_fill(layer, &area, 291 + 2*n, 11 - n, 2, 1, KIT_SKY);
        }
    } else if (slot->bullet) {
        kit_fill(layer, &area, 2, 8, 8, 2, KIT_SKY);
    }
}

static cached_image_t *cached_picture(unsigned picture)
{
    if (!picture) return NULL;
    for (unsigned i = 0; i < IMAGE_CACHE; ++i)
        if (ui.image_cache[i].picture == picture) return &ui.image_cache[i];
    return NULL;
}

static void fill_reader_slot(reader_slot_t *slot, unsigned index)
{
    if (slot->item == index) return;
    browser_page_block_t block;
    const line_t *line = &ui.reader->lines[index];
    if (!browser_page_block(ui.reader->page, line->block, &block)) return;
    slot->item = index;
    slot->link = block.href != NULL;
    slot->bullet = block.role == BROWSER_PAGE_LIST && !line->offset;
    slot->picture = line->picture != 0;
    if (slot->picture) {
        slot->caption[0] = 0;
        if (line->offset == IMAGE_ROWS / 2 - 1 && !cached_picture(line->picture)) {
            image_state_t state = ui.reader->pictures[line->picture - 1].state;
            snprintf(slot->caption, sizeof(slot->caption), "%s",
                     state == IMAGE_FAILED ? tr("Image unavailable") : tr("Loading image..."));
        } else if (line->offset == IMAGE_ROWS / 2 && !cached_picture(line->picture)) {
            pixel_font_clean((const uint8_t *)block.text, strlen(block.text), slot->caption, sizeof(slot->caption));
        }
    } else if (block.role == BROWSER_PAGE_IMAGE && !line->length) {
        snprintf(slot->caption, sizeof(slot->caption), "%s", tr("Image available online"));
    } else {
        pixel_font_clean((const uint8_t *)block.text + line->offset, line->length, slot->caption, sizeof(slot->caption));
    }
    int color = slot->picture ? KIT_MUTED : slot->link ? KIT_SKY : block.role == BROWSER_PAGE_HEADING ? KIT_YELLOW :
                block.role == BROWSER_PAGE_PREFORMATTED || block.role == BROWSER_PAGE_IMAGE ? KIT_MUTED : KIT_PAPER;
    lv_obj_set_y(slot->row, (int)index * LINE_PITCH);
    lv_obj_set_x(slot->label, block.role == BROWSER_PAGE_LIST ? 16 : 9);
    lv_obj_set_style_text_align(slot->label, slot->picture ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(slot->label, lv_color_hex(color), 0);
    lv_label_set_text_static(slot->label, slot->caption);
    lv_obj_invalidate(slot->row);
}

static unsigned visible_pictures(unsigned pictures[IMAGE_SLOTS])
{
    if (!ui.viewport || !ui.reader || !ui.reader->picture_count) return 0;
    int top = lv_obj_get_scroll_y(ui.viewport);
    if (top < 0) top = 0;
    int bottom = top + lv_obj_get_style_height(ui.viewport, LV_PART_MAIN);
    unsigned count = 0, previous = 0;
    for (unsigned i = (unsigned)top / LINE_PITCH;
         i < ui.reader->count && (int)i * LINE_PITCH < bottom && count < IMAGE_SLOTS; ++i) {
        unsigned picture = ui.reader->lines[i].picture;
        if (picture && picture != previous) {
            pictures[count++] = picture;
            previous = picture;
        }
    }
    return count;
}

/* The image widgets themselves also stay put while scrolling. Empty areas
   already have their final height before the worker fetches a bitmap. */
static void update_images(void)
{
    unsigned visible[IMAGE_SLOTS], count = visible_pictures(visible), used = 0;
    for (unsigned i = 0; i < count; ++i) {
        cached_image_t *image = cached_picture(visible[i]);
        if (!image || !ui.image_views[used]) continue;
        lv_obj_t *view = ui.image_views[used++];
        image->last_seen = ++ui.image_use;
        if (lv_image_get_src(view) != &image->descriptor) lv_image_set_src(view, &image->descriptor);
        int x = (306 - image->bitmap.width) / 2;
        int y = ui.reader->pictures[image->picture - 1].line * LINE_PITCH +
                (IMAGE_HEIGHT - image->bitmap.height) / 2;
        if (lv_obj_get_style_x(view, LV_PART_MAIN) != x || lv_obj_get_style_y(view, LV_PART_MAIN) != y)
            lv_obj_set_pos(view, x, y);
        if (lv_obj_has_flag(view, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(view, LV_OBJ_FLAG_HIDDEN);
    }
    for (unsigned i = used; i < IMAGE_SLOTS; ++i) {
        lv_obj_t *view = ui.image_views[i];
        if (view && !lv_obj_has_flag(view, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_reader(void);

static void drop_image(cached_image_t *image)
{
    if (!image->bitmap.pixels) return;
    for (unsigned i = 0; i < IMAGE_SLOTS; ++i) {
        lv_obj_t *view = ui.image_views[i];
        if (view && lv_image_get_src(view) == &image->descriptor) {
            lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(view, NULL);
        }
    }
    lv_image_cache_drop(&image->descriptor);
    browser_image_free(&image->bitmap);
    memset(image, 0, sizeof(*image));
}

static void stop_images(void)
{
    if (ui.image_timer) lv_timer_pause(ui.image_timer);
    image_job_t *job = ui.image_job;
    if (!job) return;
    ui.image_job = NULL;
    if (ui.reader) ui.reader->pictures[job->picture - 1].state = IMAGE_PENDING;
    atomic_store(&job->stop, true);
}

static void clear_images(void)
{
    if (ui.viewer_picture) dismiss_viewer();
    stop_images();
    for (unsigned i = 0; i < IMAGE_CACHE; ++i) drop_image(&ui.image_cache[i]);
}

static bool image_stopped(void *payload)
{
    image_job_t *job = payload;
    return atomic_load(&job->stop);
}

static void image_work(void *payload)
{
    image_job_t *job = payload;
    if (image_stopped(job)) return;
    if (job->key[0]) {
        unsigned width = job->detail ? BROWSER_IMAGE_DETAIL_WIDTH : IMAGE_WIDTH;
        unsigned height = job->detail ? BROWSER_IMAGE_DETAIL_HEIGHT : IMAGE_HEIGHT - 4;
        browser_store_result_t result = browser_saved_load_image(job->generation, job->key, &job->stored, width,
                                                                 height, image_stopped, job, &job->bitmap);
        job->ok = result == BROWSER_STORE_OK;
    } else job->ok = fetch_picture(&job->source, job->detail, image_stopped, job, &job->bitmap);
    if (job->ok && job->keep_preview && !image_stopped(job))
        browser_image_thumbnail(&job->bitmap, IMAGE_WIDTH, IMAGE_HEIGHT - 4, &job->preview);
}

static image_job_t *queue_picture(unsigned picture, bool detail, worker_routine_t done)
{
    const picture_ref_t *item = &ui.reader->pictures[picture - 1];
    image_job_t *job = calloc(1, sizeof(*job));
    if (!job) return NULL;
    atomic_init(&job->stop, false);
    job->picture = picture;
    job->detail = detail;
    job->keep_preview = detail && !cached_picture(picture);
    if (item->stored) {
        job->stored = ui.reader->stored.images[item->stored - 1];
        job->generation = ui.reader->generation;
        memcpy(job->key, ui.reader->key, sizeof(job->key));
    } else if (ui.reader->offline || !picture_source(ui.reader, item->block, &job->source)) {
        free(job);
        return NULL;
    }
    if (worker_submit(&ui, job, image_work, done)) return job;
    free(job);
    return NULL;
}

static unsigned viewer_neighbor(int direction)
{
    int picture = (int)ui.viewer_picture + direction;
    return ui.viewer_picture && picture > 0 && (unsigned)picture <= ui.reader->picture_count ? (unsigned)picture : 0;
}

static void stop_viewer_jobs(void)
{
    if (ui.viewer_job) atomic_store(&ui.viewer_job->stop, true);
    ui.viewer_job = NULL;
    if (ui.viewer_preview_job) atomic_store(&ui.viewer_preview_job->stop, true);
    ui.viewer_preview_job = NULL;
    ui.viewer_preview_attempts = 0;
}

static void dismiss_viewer(void)
{
    stop_viewer_jobs();
    ui.viewer_picture = 0;
    browser_viewer_close();
    browser_image_free(&ui.viewer_bitmap);
    update_reader();
    schedule_images();
}

static void follow_viewer_link(void)
{
    if (!ui.viewer_picture || !ui.reader) return;
    unsigned block = ui.reader->pictures[ui.viewer_picture - 1].block;
    dismiss_viewer();
    follow(block);
}

static void schedule_viewer_preview(void);

static void viewer_preview_done(void *payload)
{
    image_job_t *job = payload;
    if (ui.viewer_preview_job == job) {
        ui.viewer_preview_job = NULL;
        if (job->ok && !image_stopped(job)) {
            cached_image_t *preview = cache_thumbnail(job->picture, &job->bitmap);
            if (preview)
                browser_viewer_set_neighbor(job->picture > ui.viewer_picture ? 1 : -1, &preview->bitmap);
        }
        schedule_viewer_preview();
    }
    browser_image_free(&job->bitmap);
}

static void schedule_viewer_preview(void)
{
    if (!ui.viewer_picture || ui.viewer_job || ui.viewer_preview_job) return;
    /* Keep the selected detail load first, then fetch one adjacent thumbnail
       at a time. A new selection can stop speculative work immediately. */
    for (unsigned i = 0; i < 2; ++i) {
        unsigned picture = viewer_neighbor(i ? -1 : 1), bit = 1u << i;
        if (!picture || cached_picture(picture) || (ui.viewer_preview_attempts & bit)) continue;
        ui.viewer_preview_attempts |= bit;
        ui.viewer_preview_job = queue_picture(picture, false, viewer_preview_done);
        if (ui.viewer_preview_job) return;
    }
}

static void viewer_done(void *payload)
{
    image_job_t *job = payload;
    if (ui.viewer_job == job) {
        ui.viewer_job = NULL;
        if (job->ok && !image_stopped(job)) {
            ui.viewer_bitmap = job->bitmap;
            job->bitmap = (browser_image_t){0};
            browser_viewer_set_image(&ui.viewer_bitmap);
            if (job->preview.pixels) cache_thumbnail(job->picture, &job->preview);
            browser_viewer_set_status(ui.reader->offline && ui.reader->stored.version < 5 ?
                                      tr("Saved at preview size") : "");
        } else browser_viewer_set_status(tr("Full image unavailable"));
        schedule_viewer_preview();
    }
    browser_image_free(&job->bitmap);
    browser_image_free(&job->preview);
}

static bool select_viewer_picture(unsigned picture)
{
    if (!ui.reader || !picture || picture > ui.reader->picture_count) return false;
    browser_page_block_t block;
    if (!browser_page_block(ui.reader->page, ui.reader->pictures[picture - 1].block, &block)) return false;
    stop_viewer_jobs();
    browser_viewer_set_entry(block.text, block.href != NULL, picture, ui.reader->picture_count);
    browser_image_free(&ui.viewer_bitmap);
    ui.viewer_picture = picture;
    cached_image_t *preview = cached_picture(picture);
    if (preview) browser_viewer_set_image(&preview->bitmap);
    for (int direction = -1; direction <= 1; direction += 2) {
        cached_image_t *neighbor = cached_picture(viewer_neighbor(direction));
        if (neighbor) browser_viewer_set_neighbor(direction, &neighbor->bitmap);
    }
    ui.viewer_job = queue_picture(picture, true, viewer_done);
    browser_viewer_set_status(ui.viewer_job ? tr("Loading full image...") : tr("Full image unavailable"));
    schedule_viewer_preview();
    return true;
}

static void navigate_viewer(int direction)
{
    unsigned next = viewer_neighbor(direction);
    if (next) select_viewer_picture(next);
}

static void open_viewer(unsigned picture)
{
    if (ui.viewer_picture || !browser_viewer_open(dismiss_viewer, follow_viewer_link, navigate_viewer)) return;
    stop_images();
    if (!select_viewer_picture(picture)) dismiss_viewer();
}

static bool picture_in(const unsigned *visible, unsigned count, unsigned picture)
{
    for (unsigned i = 0; i < count; ++i)
        if (visible[i] == picture) return true;
    return false;
}

static cached_image_t *cache_victim(void)
{
    unsigned visible[IMAGE_SLOTS], n = ui.viewer_picture ? 0 : visible_pictures(visible);
    cached_image_t *oldest = NULL;
    for (unsigned i = 0; i < IMAGE_CACHE; ++i) {
        cached_image_t *image = &ui.image_cache[i];
        if (!image->picture) return image;
        if (ui.viewer_picture) {
            /* The canvas borrows the current and neighboring thumbnails. */
            if (image->picture + 1 >= ui.viewer_picture && image->picture <= ui.viewer_picture + 1) continue;
        } else if (picture_in(visible, n, image->picture)) continue;
        if (!oldest || image->last_seen < oldest->last_seen) oldest = image;
    }
    return oldest;
}

static cached_image_t *cache_thumbnail(unsigned picture, browser_image_t *bitmap)
{
    cached_image_t *image = cached_picture(picture);
    if (image) return image;
    image = cache_victim();
    if (!image) return NULL;
    drop_image(image);
    image->picture = picture;
    image->last_seen = ++ui.image_use;
    image->bitmap = *bitmap;
    *bitmap = (browser_image_t){0};
    image->descriptor = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = image->bitmap.width, .h = image->bitmap.height,
                   .stride = image->bitmap.width * 2u},
        .data_size = (uint32_t)image->bitmap.width * image->bitmap.height * 2u,
        .data = (const uint8_t *)image->bitmap.pixels
    };
    ui.reader->pictures[picture - 1].state = IMAGE_PENDING; /* Reusable if the bitmap ages out. */
    for (unsigned i = 0; i < READER_SLOTS; ++i)
        if (ui.slots[i].picture) ui.slots[i].item = UINT_MAX;
    return image;
}

static void image_done(void *payload)
{
    image_job_t *job = payload;
    if (ui.image_job == job) {
        ui.image_job = NULL;
        picture_ref_t *item = &ui.reader->pictures[job->picture - 1];
        item->state = image_stopped(job) ? IMAGE_PENDING : IMAGE_FAILED;
        if (job->ok && !image_stopped(job)) cache_thumbnail(job->picture, &job->bitmap);
        for (unsigned i = 0; i < READER_SLOTS; ++i)
            if (ui.slots[i].picture) ui.slots[i].item = UINT_MAX;
        update_reader();
        schedule_images();
    }
    browser_image_free(&job->bitmap);
}

static bool images_visible(void)
{
    return ui.viewport && ui.root && lv_obj_is_visible(ui.root) && ui.reader &&
           ui.reader->picture_count && !ui.active && !ui.viewer_picture && !keyboard_is_open();
}

static void image_tick(lv_timer_t *timer)
{
    if (ui.save_label && ui.active && !stopped(ui.active)) {
        char label[60];
        snprintf(label, sizeof(label), tr("Saving images %u/%u"), atomic_load(&ui.active->processed_images),
                 (unsigned)ui.reader->picture_count);
        if (strcmp(label, lv_label_get_text(ui.save_label))) lv_label_set_text(ui.save_label, label);
        return;
    }
    lv_timer_pause(timer);
    if (!images_visible() || ui.image_job) return;
    unsigned visible[IMAGE_SLOTS], count = visible_pictures(visible);
    for (unsigned i = 0; i < count; ++i) {
        unsigned picture = visible[i];
        picture_ref_t *item = &ui.reader->pictures[picture - 1];
        if (item->state != IMAGE_PENDING || cached_picture(picture)) continue;
        ui.image_job = queue_picture(picture, false, image_done);
        if (!ui.image_job) {
            item->state = IMAGE_FAILED;
            for (unsigned n = 0; n < READER_SLOTS; ++n)
                if (ui.slots[n].picture) ui.slots[n].item = UINT_MAX;
            update_reader();
            continue;
        }
        item->state = IMAGE_LOADING;
        return;
    }
}

static void schedule_images(void)
{
    if (!ui.image_timer || !images_visible() || ui.image_job) return;
    unsigned visible[IMAGE_SLOTS], n = visible_pictures(visible);
    for (unsigned i = 0; i < n; ++i) {
        unsigned picture = visible[i];
        if (ui.reader->pictures[picture - 1].state == IMAGE_PENDING && !cached_picture(picture)) {
            lv_timer_reset(ui.image_timer);
            lv_timer_resume(ui.image_timer);
            return;
        }
    }
}

/* Scrolling only moves stable row objects and updates their text buffers.
   The viewport owns the current pointer press even when a row is recycled. */
static void update_reader(void)
{
    if (!ui.viewport || ui.building) return;
    int first = lv_obj_get_scroll_y(ui.viewport) / LINE_PITCH - 1;
    int last_start = (int)ui.reader->count - READER_SLOTS;
    if (first > last_start) first = last_start;
    if (first < 0) first = 0;
    unsigned end = (unsigned)first + READER_SLOTS;
    if (end > ui.reader->count) end = ui.reader->count;
    for (unsigned index = (unsigned)first; index < end; ++index)
        fill_reader_slot(&ui.slots[index % READER_SLOTS], index);
    update_images();
}

static void reader_scrolled(lv_event_t *event)
{
    if (lv_event_get_target(event) != ui.viewport || ui.building) return;
    update_reader();
    if (ui.image_job) {
        unsigned visible[IMAGE_SLOTS], count = visible_pictures(visible);
        if (!picture_in(visible, count, ui.image_job->picture)) atomic_store(&ui.image_job->stop, true);
    }
    schedule_images();
}

static void reader_tapped(lv_event_t *event)
{
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input || !ui.viewport || ui.active || ui.viewer_picture) return;
    lv_point_t point;
    lv_area_t area;
    lv_indev_get_point(input, &point);
    lv_obj_get_coords(ui.viewport, &area);
    int y = point.y - area.y1 + lv_obj_get_scroll_y(ui.viewport);
    if (y < 0 || point.x - area.x1 >= 306) return;
    unsigned row = (unsigned)y / LINE_PITCH;
    if (row >= ui.reader->count) return;
    const line_t *line = &ui.reader->lines[row];
    if (line->picture) open_viewer(line->picture);
    else activate(LINK_FIRST + line->block);
}

static void make_reader(int top)
{
    ui.scroll = ui.viewport = kit_scroll(ui.root, 6, top, 308, READER_BOTTOM - top);
    lv_obj_add_flag(ui.viewport, LV_OBJ_FLAG_CLICKABLE);
    ui_bind_tap(ui.viewport, reader_tapped, NULL);
    lv_obj_add_event_cb(ui.viewport, reader_scrolled, LV_EVENT_SCROLL, NULL);
    /* The full document, rather than just the visible rows, defines the scroll range. */
    kit_box(ui.viewport, 0, 0, 1, (int)ui.reader->count * LINE_PITCH, KIT_CLEAR);
    for (unsigned i = 0; i < READER_SLOTS && i < ui.reader->count; ++i) {
        reader_slot_t *slot = &ui.slots[i];
        slot->item = UINT_MAX;
        slot->link = slot->bullet = slot->picture = false;
        slot->row = kit_box(ui.viewport, 0, (int)i * LINE_PITCH, 306, LINE_PITCH, KIT_CLEAR);
        slot->label = kit_fitted(slot->row, 9, 1, READER_WIDTH, "", KIT_BODY, KIT_PAPER);
        lv_label_set_long_mode(slot->label, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_add_event_cb(slot->row, draw_reader_marks, LV_EVENT_DRAW_MAIN, slot);
    }
    if (ui.reader->picture_count) {
        for (unsigned i = 0; i < IMAGE_SLOTS; ++i) {
            ui.image_views[i] = kit_image(ui.viewport, 0, 0, NULL);
            lv_obj_add_flag(ui.image_views[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void shelf_row(lv_obj_t *row, unsigned index)
{
    const bool marks = ui.screen == BOOKMARKS;
    const char *title = marks ? ui.marks[index].title : ui.saved[index].title;
    const char *detail = marks ? ui.marks[index].url : ui.saved[index].key;
    int action = marks ? (ui.remove_mode ? REMOVE_FIRST : MARK_FIRST) : SAVED_FIRST;
    char safe[WEB_URL_SIZE];
    display_text(title[0] ? title : detail, safe, sizeof(safe));
    lv_obj_t *tile = control(row, 0, 0, 304, 42, safe, action + (int)index, KIT_PANEL);
    lv_obj_t *label = lv_obj_get_child(tile, 0);
    lv_obj_set_style_text_font(label, KIT_BODY, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_width(label, 278);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 8, 3);
    display_text(detail, safe, sizeof(safe));
    kit_fitted(tile, 8, 25, 273, safe, KIT_SMALL, KIT_MUTED);
    kit_fitted(tile, 287, 4, 12, ui.remove_mode ? "-" : ">", KIT_BODY, KIT_SKY);
}

static lv_obj_t *context_line(int y, const char *text, int color)
{
    return kit_fitted(ui.root, 9, y, 302, text, KIT_SMALL, color);
}

typedef enum { WEBSITE, RIBBON, DOWNLOAD, SHELF_ICON } chrome_icon_t;
static void icon_draw(lv_event_t *event)
{
    static const uint16_t art[][12] = {
        {0x000, 0x3fc, 0x402, 0x7fe, 0x402, 0x472, 0x4aa, 0x4aa, 0x472, 0x402, 0x3fc, 0x000},
        {0x000, 0x1f8, 0x108, 0x108, 0x108, 0x108, 0x108, 0x108, 0x198, 0x168, 0x108, 0x000},
        {0x000, 0x060, 0x060, 0x060, 0x060, 0x268, 0x170, 0x0e0, 0x060, 0x402, 0x7fe, 0x000},
        {0x3f8, 0x208, 0x2fe, 0x282, 0x292, 0x2e2, 0x282, 0x28a, 0x2f2, 0x282, 0x0fe, 0x000},
    };
    unsigned code = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    lv_obj_t *obj = lv_event_get_target(event);
    lv_area_t origin;
    lv_obj_get_coords(obj, &origin);
    lv_layer_t *layer = lv_event_get_layer(event);
    for (int y = 0; y < 12; ++y) {
        uint16_t mask = art[code & 3][y];
        for (int x = 0; mask && x < 12; ++x, mask >>= 1)
            if (mask & 1) kit_fill(layer, &origin, x, y, 1, 1, code & 4 ? KIT_YELLOW : KIT_SKY);
    }
}

static void chrome_icon(lv_obj_t *parent, int x, int y, chrome_icon_t icon, bool accent)
{
    lv_obj_t *picture = kit_box(parent, x, y, 12, 12, KIT_CLEAR);
    lv_obj_add_event_cb(picture, icon_draw, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)((unsigned)icon | (accent ? 4 : 0)));
}

static void action_tile(int x, int width, const char *text, int action, chrome_icon_t icon, bool accent, bool enabled)
{
    lv_obj_t *tile = kit_box(ui.root, x, 161, width, 34, accent ? KIT_DEEP : KIT_PANEL);
    kit_on_tap(tile, click, (void *)(intptr_t)action);
    chrome_icon(tile, (width - 12) / 2, 2, icon, accent);
    lv_point_t size;
    lv_text_get_size(&size, text, KIT_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_font_t *font = size.x <= width - 6 ? KIT_BODY : KIT_SMALL;
    lv_obj_t *caption = kit_fitted(tile, 3, font == KIT_BODY ? 15 : 19, width - 6, text, font,
                                  enabled ? KIT_PAPER : KIT_LINE);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    kit_enable(tile, enabled);
}

static void landing(void)
{
    lv_obj_t *address = kit_box(ui.root, 6, 6, 308, 60, KIT_ROYAL);
    kit_on_tap(address, click, (void *)(intptr_t)ADDRESS);
    kit_bevel(address);
    chrome_icon(address, 14, 22, WEBSITE, false);
    kit_fitted(address, 40, 20, 237, tr("Search or address"), KIT_BODY, KIT_PAPER);
    kit_fitted(address, 280, 20, 16, ">", KIT_BODY, KIT_PAPER);
    lv_obj_t *marks = control(ui.root, 6, 76, 151, 57, tr("Bookmarks"), MARKS, KIT_PANEL);
    lv_obj_t *saved = control(ui.root, 163, 76, 151, 57, tr("Offline"), OFFLINE, KIT_PANEL);
    lv_obj_align(lv_obj_get_child(marks, 0), LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_obj_align(lv_obj_get_child(saved, 0), LV_ALIGN_BOTTOM_MID, 0, -5);
    chrome_icon(marks, 70, 7, RIBBON, true);
    chrome_icon(saved, 70, 7, SHELF_ICON, false);
    lv_obj_t *wifi = control(ui.root, 6, 146, 308, 43, tr("Wi-Fi"), CONNECT, KIT_PANEL);
    lv_obj_align(lv_obj_get_child(wifi, 0), LV_ALIGN_LEFT_MID, 13, 0);
    kit_fitted(wifi, 280, 12, 16, ">", KIT_BODY, KIT_SKY);
    ui.scroll = NULL;
}

static void reading(void)
{
    if (!ui.reader && !ui.attempt[0] && !ui.active) {
        landing();
        return;
    }
    const char *url = ui.active && ui.active->op == FETCH ? ui.active->address :
                      ui.attempt[0] ? ui.attempt : ui.reader ? ui.reader->url : tr("Search or address");
    lv_obj_t *bar = control(ui.root, 6, 2, 253, 28, url, ADDRESS, KIT_PANEL);
    lv_obj_t *label = lv_obj_get_child(bar, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(label, KIT_BODY, 0);
    lv_obj_set_size(label, 224, lv_font_get_line_height(KIT_BODY));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 23, 0);
    chrome_icon(bar, 6, 8, WEBSITE, false);
    if (ui.active) {
        kit_enable(bar, false);
        if (ui.active->op == FETCH || ui.active->op == WRITE_FILE)
            kit_enable(control(ui.root, 265, 2, 49, 28, tr("Stop"), BACK, KIT_PANEL), !stopped(ui.active));
    } else if (ui.attempt[0]) {
        control(ui.root, 265, 2, 49, 28, tr("Retry"), RETRY, KIT_ROYAL);
    } else if (ui.history || (ui.reader && ui.reader->nsections)) {
        control(ui.root, 265, 2, 49, 28, tr("Back"), BACK, KIT_PANEL);
    }

    const char *hint = ui.message;
    if (ui.reader && !hint[0])
        hint = ui.reader->offline ? tr("Offline copy") : browser_page_truncated(ui.reader->page) ?
               tr("Page limited to its readable beginning") : "";
    ui.scroll = NULL;
    if (ui.active && ui.active->op == FETCH) {
        context_line(46, stopped(ui.active) ? tr("Stopping...") : tr("Loading page..."), KIT_YELLOW);
    } else if (ui.reader && ui.slots) {
        if (ui.active) hint = stopped(ui.active) ? tr("Stopping...") : tr("Saving offline copy...");
        if (hint[0]) {
            lv_obj_t *status = context_line(34, hint, KIT_YELLOW);
            if (ui.active && ui.active->op == WRITE_FILE && ui.reader->picture_count && !stopped(ui.active))
                ui.save_label = status;
        }
        make_reader(hint[0] ? 48 : READER_TOP);
    } else {
        lv_obj_t *reason = kit_label(ui.root, 9, 60, hint, KIT_BODY, KIT_YELLOW);
        lv_obj_set_width(reason, 296);
        control(ui.root, 6, 108, 109, 40, tr("Wi-Fi"), CONNECT, KIT_PANEL);
    }
    const bool idle = !ui.active;
    bool has = ui.reader && bookmark_index(ui.reader->url) >= 0;
    kit_box(ui.root, 6, 158, 308, 1, KIT_LINE);
    action_tile(6, 103, has ? tr("Marked") : tr("Bookmark"), MARK, RIBBON, has, idle && ui.reader && ui.marks);
    const bool offline = ui.reader && ui.reader->offline;
    const bool on_card = offline || ui.saved_key[0];
    action_tile(114, 101, offline ? tr("Offline") : on_card ? tr("Saved") : tr("Save page"),
                on_card ? OFFLINE : SAVE, offline ? SHELF_ICON : DOWNLOAD, on_card, idle && ui.reader);
    action_tile(220, 94, tr("My pages"), MARKS, SHELF_ICON, false, idle);
}

static void shelf(void)
{
    bool marks = ui.screen == BOOKMARKS;
    kit_enable(control(ui.root, 6, 1, 112, 34, tr("Bookmarks"), MARKS, marks ? KIT_DEEP : KIT_PANEL), !ui.active);
    kit_enable(control(ui.root, 123, 1, 112, 34, tr("Offline"), OFFLINE, marks ? KIT_PANEL : KIT_DEEP), !ui.active);
    kit_enable(control(ui.root, 240, 1, 74, 34, tr("Back"), BACK, KIT_PANEL), !ui.active);
    size_t count = marks ? ui.mark_count : ui.saved_count;
    bool list_error = !marks && !count && !ui.active && ui.message[0];
    if (!list_error) context_line(41, ui.message, KIT_YELLOW);
    ui.scroll = NULL;
    if (ui.active) {
        context_line(67, ui.active->op == LIST_FILES ? tr("Reading saved pages...") : tr("Opening saved page..."), KIT_MUTED);
    } else if (!count) {
        lv_obj_t *message = kit_label(ui.root, 10, 57, list_error ? ui.message :
                                      marks ? tr("No bookmarks yet") : tr("No saved pages"),
                                      KIT_BODY, list_error ? KIT_YELLOW : KIT_PAPER);
        lv_obj_set_width(message, 300);
        control(ui.root, 8, 120, 304, 42, list_error ? tr("Retry") : tr("Search or address"),
                list_error ? OFFLINE : ADDRESS, KIT_ROYAL);
    } else {
        ui.scroll = kit_scroll(ui.root, 6, 56, 308, marks ? 100 : 139);
        kit_rows_t rows = kit_rows(ui.scroll, (unsigned)count, 46, 0, paint);
        for (unsigned i = 0; i < rows.count; ++i) {
            unsigned index;
            lv_obj_t *row = kit_row(&rows, i, &index);
            shelf_row(row, index);
        }
        if (marks)
            control(ui.root, 6, 162, 134, 34, ui.remove_mode ? tr("Done") : tr("Remove bookmark"), REMOVE_MARKS,
                    ui.remove_mode ? KIT_DEEP : KIT_PANEL);
    }
}

static void paint(void)
{
    if (!ui.root) return;
    ui.building = true;
    ui.viewport = NULL;
    ui.save_label = NULL;
    memset(ui.image_views, 0, sizeof(ui.image_views));
    kit_begin(ui.root, kit_key(ui.revision, (uint32_t)ui.screen));
    if (ui.screen == READING) reading();
    else shelf();
    kit_end(ui.root);
    ui.building = false;
    if (ui.image_timer && ui.save_label) lv_timer_resume(ui.image_timer);
    if (ui.viewport) {
        if (ui.reader->scroll) lv_obj_scroll_to_y(ui.viewport, ui.reader->scroll, LV_ANIM_OFF);
        ui.reader->scroll = 0;
        update_reader();
        schedule_images();
    }
}

bool browser_open_address(const char *address)
{
    char url[WEB_URL_SIZE];
    if (!ui.root || ui.active || !web_url_enter(address, url)) return false;
    save_position();
    ui.screen = READING;
    ui.scroll = NULL;
    ++ui.revision;
    snprintf(ui.attempt, sizeof(ui.attempt), "%s", url);
    return start(FETCH, url, 0);
}

bool browser_submit_address(const char *entry)
{
    char url[WEB_URL_SIZE];
    browser_address_t type = browser_search_address(entry, url);
    return (type == BROWSER_ADDRESS_URL || type == BROWSER_ADDRESS_SEARCH) && browser_open_address(url);
}

bool browser_open_sample(void)
{
    static const char sample[] =
        "<title>Daylight Browser check</title><h1>Daylight Browser check</h1>"
        "<p>This page can be kept and read offline.</p>"
        "<p><a href=\"https://example.com/\">Open an HTTPS page</a></p>"
        "<p>Use a bookmark to return to an address. The browser saves only when you choose Save.</p>"
        "<h2>SD card check</h2><p>Open the saved copy to check the card.</p>";
    if (!ui.root || ui.active) return false;
    reader_t *reader = new_reader();
    if (!reader) return false;
    snprintf(reader->url, sizeof(reader->url), "%s", "https://daylight.test/");
    browser_page_feed(reader->page, sample, sizeof(sample) - 1, false);
    browser_page_finish(reader->page);
    if (!layout(reader)) {
        free_reader(reader);
        return false;
    }
    save_position();
    adopt(reader);
    return true;
}

static void entered(const char *address, void *context)
{
    (void)context;
    if (!address) {
        keyboard_close();
        schedule_images();
        return;
    }
    char url[WEB_URL_SIZE];
    browser_address_t type = browser_search_address(address, url);
    if (type != BROWSER_ADDRESS_URL && type != BROWSER_ADDRESS_SEARCH) {
        keyboard_message(type == BROWSER_ADDRESS_TOO_LONG ? tr("Search or address is too long") :
                         tr("Enter a search or web address"));
        return;
    }
    keyboard_close();
    browser_open_address(url);
}

static bool browser_back(void)
{
    if (ui.viewer_picture) {
        dismiss_viewer();
        return true;
    }
    if (ui.active) {
        if (ui.active->op == FETCH || ui.active->op == WRITE_FILE) {
            atomic_store(&ui.active->stop, true);
            save_position();
            paint();
        }
        return true;
    }
    if (ui.screen != READING) {
        show(READING);
        return true;
    }
    if (ui.attempt[0]) {
        ui.attempt[0] = 0;
        tell("");
        paint();
        return true;
    }
    if (ui.reader && ui.reader->nsections && ui.scroll) {
        int y = ui.reader->sections[--ui.reader->nsections];
        lv_obj_scroll_to_y(ui.scroll, y, LV_ANIM_OFF);
        paint();
        return true;
    }
    if (ui.history) {
        clear_images();
        free_reader(ui.reader);
        ui.reader = ui.back[--ui.history];
        ui.back[ui.history] = NULL;
        ui.scroll = NULL;
        show(READING);
        return true;
    }
    return false;
}

bool browser_save_current(void)
{
    if (!ui.root || ui.active || !ui.reader || ui.reader->offline) return false;
    ui.saved_key[0] = 0;
    return start(WRITE_FILE, NULL, files_app_card_generation(NULL));
}

bool browser_open_saved(const char *key)
{
    return ui.root && !ui.active && strlen(key) < sizeof(ui.saved_key) &&
           start(OPEN_FILE, key, files_app_card_generation(NULL));
}

bool browser_reveal_image(unsigned ordinal)
{
    if (!ui.viewport || !ui.reader || ui.active || ui.viewer_picture || !ordinal || ordinal > ui.reader->picture_count)
        return false;
    lv_obj_scroll_to_y(ui.viewport, ui.reader->pictures[ordinal - 1].line * LINE_PITCH, LV_ANIM_OFF);
    update_reader();
    schedule_images();
    return true;
}

bool browser_toggle_bookmark(void)
{
    if (!ui.root || ui.active || !ui.reader || !ui.marks) return false;
    const char *url = ui.reader->url;
    bool exists = bookmark_index(url) >= 0;
    browser_store_result_t result = exists ? browser_bookmark_remove(url) :
                                           browser_bookmark_put(url, reader_title(ui.reader));
    bookmark_result(result, exists ? tr("Bookmark removed") : tr("Bookmark added"));
    return result == BROWSER_STORE_OK;
}

static bool jump_to(const char *fragment, bool remember)
{
    if (!ui.reader || !ui.scroll) return false;
    size_t block = 0;
    if (strcmp(fragment, "#") && strcmp(fragment, "#top") &&
        !browser_page_anchor(ui.reader->page, fragment, &block)) {
        tell(tr("Page section links are unavailable"));
        paint();
        return false;
    }
    unsigned row = 0;
    while (row + 1 < ui.reader->count && ui.reader->lines[row].block < block) ++row;
    if (remember) {
        unsigned *count = &ui.reader->nsections;
        if (*count == HISTORY) {
            memmove(ui.reader->sections, ui.reader->sections + 1, (HISTORY - 1) * sizeof(int));
            --*count;
        }
        ui.reader->sections[(*count)++] = lv_obj_get_scroll_y(ui.scroll);
    }
    tell("");
    lv_obj_scroll_to_y(ui.scroll, (int)row * LINE_PITCH, LV_ANIM_OFF);
    paint();
    return true;
}

static void follow(unsigned block_number)
{
    browser_page_block_t block;
    char destination[WEB_URL_SIZE];
    if (!ui.reader || !browser_page_block(ui.reader->page, block_number, &block) || !block.href) return;
    if (block.href[0] == '#') {
        jump_to(block.href, true);
        return;
    }
    if (!browser_search_link(ui.reader->url, block.href, destination)) {
        tell(tr("This link is unavailable"));
        paint();
        return;
    }
    const char *fragment = strchr(destination, '#');
    size_t bare = strcspn(ui.reader->url, "#");
    if (fragment && (size_t)(fragment - destination) == bare && !memcmp(destination, ui.reader->url, bare))
        jump_to(fragment, true);
    else
        browser_open_address(destination);
}

static void activate(int action)
{
    if (action == BACK) {
        browser_back();
        return;
    }
    if (ui.active) return;
    if (action >= LINK_FIRST) {
        follow((unsigned)(action - LINK_FIRST));
        return;
    }
    if (action >= SAVED_FIRST && action < SAVED_FIRST + (int)ui.saved_count) {
        start(OPEN_FILE, ui.saved[action - SAVED_FIRST].key, ui.saved_generation);
        return;
    }
    if (action >= REMOVE_FIRST && action < REMOVE_FIRST + (int)ui.mark_count) {
        bookmark_result(browser_bookmark_remove(ui.marks[action - REMOVE_FIRST].url), tr("Bookmark removed"));
        return;
    }
    if (action >= MARK_FIRST && action < MARK_FIRST + (int)ui.mark_count) {
        browser_open_address(ui.marks[action - MARK_FIRST].url);
        return;
    }
    switch (action) {
    case ADDRESS: {
        keyboard_t request = {.title = tr("Search or address"), .hint = tr("Enter a search or web address"),
                              .value = ui.attempt[0] ? ui.attempt : ui.reader ? ui.reader->url : "",
                              .accept = tr("Go"), .limit = WEB_URL_SIZE - 1, .kind = KEYS_TEXT,
                              .clear_button = true, .done = entered};
        keyboard_open(ui.root, &request);
        break;
    }
    case RETRY: browser_open_address(ui.attempt); break;
    case CONNECT: if (ui.launch) ui.launch(71); break;
    case MARKS: show(BOOKMARKS); break;
    case REMOVE_MARKS:
        ui.remove_mode = !ui.remove_mode;
        tell(ui.remove_mode ? tr("Tap the bookmark to remove") : "");
        paint();
        break;
    case MARK:
        browser_toggle_bookmark();
        break;
    case OFFLINE:
        free(ui.saved);
        ui.saved = NULL;
        ui.saved_count = 0;
        show(SAVED);
        start(LIST_FILES, NULL, files_app_card_generation(NULL));
        break;
    case SAVE:
        browser_save_current();
        break;
    }
}

void browser_report(char *message, size_t capacity)
{
    size_t links = 0;
    if (ui.reader) {
        browser_page_block_t block;
        for (size_t i = 0; browser_page_block(ui.reader->page, i, &block); ++i) links += block.href != NULL;
    }
    unsigned loaded = 0;
    uint32_t ready = 0, failed = 0;
    for (unsigned i = 0; i < IMAGE_CACHE; ++i) {
        if (!ui.image_cache[i].picture) continue;
        ++loaded;
        ready |= UINT32_C(1) << (ui.image_cache[i].picture - 1);
    }
    for (unsigned i = 0; ui.reader && i < ui.reader->picture_count; ++i)
        if (ui.reader->pictures[i].state == IMAGE_FAILED) failed |= UINT32_C(1) << i;
    unsigned zoom = 0, width = 0, height = 0;
    int x = 0, y = 0;
    if (ui.viewer_picture) browser_viewer_report(&zoom, &x, &y, &width, &height);
    unsigned previews = (cached_picture(viewer_neighbor(-1)) ? 1u : 0u) |
                        (cached_picture(viewer_neighbor(1)) ? 2u : 0u);
    snprintf(message, capacity, "state=%s tls=%s lines=%u links=%zu images=%zu loaded=%u offline=%d bookmarks=%zu saved=%s scroll=%ld "
             "embedded=%u ready=%08lx failed=%08lx view=%u detail=%s image=%ux%u zoom=%u pan=%d,%d previews=%u message=%s",
             !ui.root ? "closed" : ui.active ? "working" : ui.attempt[0] ? "failed" : ui.reader ? "page" : "start",
             web_tls_result_name(ui.tls), ui.reader ? ui.reader->count : 0, links,
             ui.reader ? browser_page_image_count(ui.reader->page) : 0, loaded,
             ui.reader && ui.reader->offline, ui.mark_count,
             ui.saved_key[0] ? ui.saved_key : "-", ui.viewport ? (long)lv_obj_get_scroll_y(ui.viewport) : 0L,
             ui.reader ? (unsigned)ui.reader->stored.count : 0, (unsigned long)ready, (unsigned long)failed,
             ui.viewer_picture, ui.viewer_job ? "loading" : ui.viewer_bitmap.pixels ? "ready" : "none",
             width, height, zoom, x, y, previews, ui.message);
}

static lv_indev_t *browser_pointer(void)
{
    lv_indev_t *pointer = lv_indev_get_next(NULL);
    while (pointer && lv_indev_get_type(pointer) != LV_INDEV_TYPE_POINTER) pointer = lv_indev_get_next(pointer);
    return pointer;
}

static lv_point_t center_of(lv_area_t area)
{
    return (lv_point_t){(area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2};
}

bool browser_check_open_viewer(unsigned ordinal)
{
    lv_indev_t *pointer = browser_pointer();
    if (!ui_check_pointer_idle(pointer) || !browser_reveal_image(ordinal)) return false;
    lv_obj_update_layout(ui.viewport);
    lv_area_t area;
    lv_obj_get_coords(ui.viewport, &area);
    int y = area.y1 + ui.reader->pictures[ordinal - 1].line * LINE_PITCH - lv_obj_get_scroll_y(ui.viewport);
    if (area.y1 < y) area.y1 = y;
    if (area.y2 >= y + IMAGE_HEIGHT) area.y2 = y + IMAGE_HEIGHT - 1;
    if (area.y1 > area.y2) return false;
    lv_point_t at = center_of(area);
    return ui_check_pointer_stroke(pointer, at, at) && ui.viewer_picture == ordinal && browser_viewer_active();
}

static bool tap_viewer_control(lv_indev_t *pointer, browser_viewer_control_t control)
{
    lv_area_t area;
    if (!browser_viewer_control_area(control, &area)) return false;
    lv_point_t at = center_of(area);
    return ui_check_pointer_stroke(pointer, at, at);
}

bool browser_check_close_viewer(void)
{
    return ui.viewer_picture && tap_viewer_control(browser_pointer(), BROWSER_VIEWER_BACK) && !ui.viewer_picture;
}

bool browser_check_swipe_viewer(int direction)
{
    lv_area_t area;
    if (!ui.viewer_picture || (direction != -1 && direction != 1) ||
        !browser_viewer_control_area(BROWSER_VIEWER_IMAGE, &area)) return false;
    lv_point_t at = center_of(area);
    int offset = lv_area_get_width(&area) / 4 * direction;
    lv_point_t start = {at.x + offset, at.y}, end = {at.x - offset, at.y};
    return ui_check_pointer_stroke(browser_pointer(), start, end) && ui.viewer_picture != 0;
}

typedef struct {
    unsigned picture;
    int direction, offset, span;
} slide_sample_t;

static void sample_held_slide(void *context)
{
    slide_sample_t *sample = context;
    bool visible = false;
    lv_area_t area;
    sample->picture = ui.viewer_picture;
    if (browser_viewer_swipe_state(&sample->offset, &sample->direction, &visible) && visible &&
        browser_viewer_neighbor_area(&area)) sample->span = lv_area_get_width(&area);
}

bool browser_check_slide(char *message, size_t capacity)
{
    unsigned picture = ui.viewer_picture, zoom = 0;
    lv_area_t area;
    if (!picture || !browser_viewer_report(&zoom, NULL, NULL, NULL, NULL) || zoom != 100 ||
        !browser_viewer_control_area(BROWSER_VIEWER_IMAGE, &area)) {
        snprintf(message, capacity, "Open an image at Fit before checking a swipe");
        return false;
    }
    lv_indev_t *pointer = browser_pointer();
    lv_point_t center = center_of(area);
    int travel = lv_area_get_width(&area) / 3, spans[2] = {0, 0};
    bool cancel = true;
    for (int direction = -1; direction <= 1; direction += 2) {
        unsigned neighbor = viewer_neighbor(direction);
        if (!neighbor) continue;
        if (!cached_picture(neighbor)) {
            snprintf(message, capacity, "Wait for the neighboring image previews");
            return false;
        }
        lv_point_t from = {center.x + travel * direction, center.y}, to = {center.x - travel * direction, center.y};
        slide_sample_t held = {0};
        bool touched = ui_check_pointer_return(pointer, from, to, sample_held_slide, &held);
        bool visible = false;
        int offset = 0;
        bool settled = browser_viewer_swipe_state(&offset, NULL, &visible) && !offset && !visible;
        spans[direction > 0] = held.span;
        cancel = cancel && touched && settled && held.offset == to.x - from.x && held.direction == direction &&
                 held.picture == picture && ui.viewer_picture == picture && held.span > 0;
    }
    snprintf(message, capacity, "image=%u previous_pixels=%d next_pixels=%d cancelled=%d", picture, spans[0], spans[1], cancel);
    return cancel && (spans[0] || spans[1]);
}

bool browser_check_viewer(char *message, size_t capacity)
{
    lv_indev_t *pointer = browser_pointer();
    lv_area_t image_area;
    if (!ui.viewer_bitmap.pixels || !ui_check_pointer_idle(pointer) ||
        !browser_viewer_control_area(BROWSER_VIEWER_IMAGE, &image_area)) {
        snprintf(message, capacity, "Open a full image and let go of the screen");
        return false;
    }
    int scroll = lv_obj_get_scroll_y(ui.viewport);
    uint32_t builds = kit_last().serial;
    unsigned picture = ui.viewer_picture;
    unsigned zoom = 0, width = 0, height = 0, double_zoom = 0, spread_zoom = 0, close_zoom = 0;
    snprintf(message, capacity, "Viewer check interrupted at Fit or double tap");
    if (!tap_viewer_control(pointer, BROWSER_VIEWER_FIT)) return false;
    lv_point_t start = center_of(image_area);
    lv_point_t tap_point = {start.x, start.y + 24};
    int anchored_y = 0;
    if (!ui_check_pointer_stroke(pointer, tap_point, tap_point) ||
        !ui_check_pointer_stroke(pointer, tap_point, tap_point) ||
        !browser_viewer_report(&double_zoom, NULL, &anchored_y, NULL, NULL) ||
        !tap_viewer_control(pointer, BROWSER_VIEWER_FIT)) return false;
    const lv_point_t narrow[2] = {{start.x - 24, start.y}, {start.x + 24, start.y}};
    const lv_point_t wide[2] = {{start.x - 46, start.y + 17}, {start.x + 46, start.y + 17}};
    int pinch_y = 0;
    snprintf(message, capacity, "Viewer check interrupted during pinch");
    if (!ui_check_pointer_pinch(pointer, narrow, wide) ||
        !browser_viewer_report(&spread_zoom, NULL, &pinch_y, NULL, NULL) ||
        !ui_check_pointer_pinch(pointer, wide, narrow) ||
        !browser_viewer_report(&close_zoom, NULL, NULL, NULL, NULL)) return false;
    for (unsigned i = 0; i < 6; ++i) {
        if (!tap_viewer_control(pointer, BROWSER_VIEWER_ZOOM_IN)) {
            snprintf(message, capacity, "Viewer check interrupted at Zoom + %u/6", i + 1);
            return false;
        }
    }
    int x = 0, y = 0, start_x = 0, start_y = 0;
    snprintf(message, capacity, "Viewer closed before pan");
    if (!browser_viewer_report(&zoom, &start_x, &start_y, &width, &height)) return false;
    /* Move left and down first, so the inward stroke has room even on
       images where one of the two axes is already clamped. */
    lv_point_t end = {start.x - 48, start.y + 52};
    /* A rejected press can leave LVGL waiting for a release. In that state
       the next edge stroke would go Back instead of dragging the canvas. */
    if (!ui_check_pointer_stroke(pointer, start, end) ||
        !browser_viewer_report(NULL, &x, &y, NULL, NULL)) {
        snprintf(message, capacity, "Viewer check interrupted during center drag");
        return false;
    }
    int center_x = x, center_y = y;
    bool center_moved = center_x < start_x || center_y > start_y;
    lv_point_t edge = {image_area.x1 + 8, start.y}, inward = {edge.x + 64, edge.y - 16};
    bool edge_drag = ui_check_pointer_stroke(pointer, edge, inward) &&
                     browser_viewer_report(NULL, &x, &y, NULL, NULL) &&
                     (x > center_x || y < center_y);
    bool steady = ui.viewport && lv_obj_get_scroll_y(ui.viewport) == scroll && kit_last().serial == builds &&
                  ui.viewer_picture == picture;
    snprintf(message, capacity, "image=%ux%u double=%u pinch=%u pinch_in=%u zoom=%u pan_delta=%d,%d stable_reader=%d center_drag=%d edge_drag=%d",
             width, height, double_zoom, spread_zoom, close_zoom, zoom, x - start_x, y - start_y, steady, center_moved, edge_drag);
    return double_zoom == 200 && anchored_y < 0 && spread_zoom == 192 && pinch_y > 0 && close_zoom == 100 &&
           center_moved && edge_drag && zoom == 800 && steady;
}

bool browser_check_scroll(char *message, size_t capacity)
{
    lv_indev_t *pointer = browser_pointer();
    if (!ui.root || !ui.slots || ui.active || ui.viewer_picture || !ui_check_pointer_idle(pointer)) {
        snprintf(message, capacity, "Open the Browser and let go of the screen");
        return false;
    }
    reader_t *sample = new_reader();
    if (!sample) return false;
    memcpy(sample->url, "https://daylight.test/", sizeof("https://daylight.test/"));
    for (unsigned i = 0; i < 400; ++i) {
        char line[40];
        snprintf(line, sizeof(line), "Scroll check row %u", i + 1);
        if (!browser_page_append(sample->page, BROWSER_PAGE_LINK, line, "#top")) {
            free_reader(sample);
            return false;
        }
    }
    if (!layout(sample)) {
        free_reader(sample);
        return false;
    }

    save_position();
    stop_images();
    reader_t *previous = ui.reader;
    screen_t screen = ui.screen;
    ui.reader = sample;
    ui.screen = READING;
    ui.scroll = NULL;
    ++ui.revision;
    paint();

    lv_obj_t *viewport = ui.viewport;
    lv_area_t area;
    lv_obj_get_coords(viewport, &area);
    lv_point_t low = {area.x1 + 100, area.y2 - 9}, high = {area.x1 + 100, area.y1 + 9};
    uint32_t builds = kit_last().serial;
    unsigned swipes = 0;
    while (swipes < 22) {
        int before = lv_obj_get_scroll_y(viewport);
        if (!ui_check_pointer_stroke(pointer, low, high) || ui.viewport != viewport ||
            kit_last().serial != builds || lv_obj_get_scroll_y(viewport) < before + 50) break;
        ++swipes;
    }
    long distance = lv_obj_get_scroll_y(viewport);
    bool reversed = ui_check_pointer_stroke(pointer, high, low) && lv_obj_get_scroll_y(viewport) < distance - 50;
    bool steady = kit_last().serial == builds;
    snprintf(message, capacity, "swipes=%u distance=%ld reversed=%d stable_view=%d", swipes, distance, reversed, steady);

    ui.reader = previous;
    ui.screen = screen;
    ui.scroll = NULL;
    ++ui.revision;
    paint();
    free_reader(sample);
    return swipes == 22 && distance > 1500 && reversed && steady;
}

static void close_browser(void)
{
    clear_images();
    if (ui.image_timer) lv_timer_delete(ui.image_timer);
    if (ui.active) atomic_store(&ui.active->stop, true);
    if (ui.active && ui.active->op == WRITE_FILE) ui.reader = NULL;
    free_reader(ui.reader);
    for (unsigned i = 0; i < ui.history; ++i) free_reader(ui.back[i]);
    free(ui.saved);
    free(ui.marks);
    free(ui.slots);
    memset(&ui, 0, sizeof(ui));
}

static bool serves(unsigned id) { return id == BROWSER_APP_ID; }

static void open_browser(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id;
    ui.root = content;
    ui.launch = launch;
    ui.marks = external_realloc(NULL, BROWSER_BOOKMARK_LIMIT * sizeof(*ui.marks));
    ui.slots = external_realloc(NULL, READER_SLOTS * sizeof(*ui.slots));
    if (ui.slots) memset(ui.slots, 0, READER_SLOTS * sizeof(*ui.slots));
    ui.image_timer = lv_timer_create(image_tick, IMAGE_DELAY_MS, NULL);
    if (ui.image_timer) lv_timer_pause(ui.image_timer);
    if (ui.marks) ui.mark_count = browser_bookmarks_list(ui.marks);
    paint();
}

static bool keep_browser(void)
{
    if (ui.active || keyboard_is_open()) return false;
    if (ui.viewer_picture) dismiss_viewer();
    stop_images();
    return true;
}

const app_host_t browser_host = {
    .serves = serves, .open = open_browser, .close = close_browser, .back = browser_back,
    .keep = keep_browser, .resume = schedule_images
};
