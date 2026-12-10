#pragma once

#include "browser_image.h"
#include "browser_net.h"
#include "browser_page.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BROWSER_BOOKMARK_LIMIT = 12, BROWSER_SAVED_LIMIT = 48,
    BROWSER_SAVED_IMAGE_WIDTH = 1024, BROWSER_SAVED_IMAGE_HEIGHT = 1280
};
typedef enum {
    BROWSER_STORE_OK, BROWSER_STORE_EXISTS, BROWSER_STORE_FULL, BROWSER_STORE_MISSING,
    BROWSER_STORE_CARD, BROWSER_STORE_CONFLICT, BROWSER_STORE_IO, BROWSER_STORE_INVALID
} browser_store_result_t;

typedef struct {
    char url[WEB_URL_SIZE], title[BROWSER_PAGE_TITLE_MAX + 1];
} browser_bookmark_t;

typedef struct {
    char key[13], title[BROWSER_PAGE_TITLE_MAX + 1];
} browser_saved_t;

typedef struct {
    uint32_t offset, crc32;
    uint16_t block, width, height;
} browser_saved_image_t;

typedef struct {
    size_t count;
    unsigned version;
    browser_saved_image_t images[BROWSER_PAGE_IMAGE_MAX];
} browser_saved_index_t;

typedef struct browser_saved_writer browser_saved_writer_t;

/* Bookmarks live in internal settings and may be managed from the UI thread. */
size_t browser_bookmarks_list(browser_bookmark_t out[BROWSER_BOOKMARK_LIMIT]);
browser_store_result_t browser_bookmark_put(const char *url, const char *title);
browser_store_result_t browser_bookmark_remove(const char *url);

/* Call on the worker. The card generation is captured when the user asks for
   the operation. Requests never create a shelf until the user chooses Save. */
browser_store_result_t browser_saved_list(uint32_t generation, browser_saved_t out[BROWSER_SAVED_LIMIT], size_t *count);
browser_store_result_t browser_saved_write(uint32_t generation, const browser_page_t *page, const char *url,
                                           browser_saved_t *saved);
/* Stage a snapshot separately from the shelf. Each call owns the card only
   while accessing the file, so downloads can happen between calls. Append
   image blocks in ascending order. The caller retains each input bitmap.
   Pictures may be scaled to leave room for the rest of the page's images.
   Finish and cancel both consume the writer, even on error. */
browser_store_result_t browser_saved_begin(uint32_t generation, const browser_page_t *page, const char *url,
                                           browser_saved_writer_t **writer);
browser_store_result_t browser_saved_add_image(browser_saved_writer_t *writer, size_t block,
                                               const browser_image_t *image);
browser_store_result_t browser_saved_finish(browser_saved_writer_t *writer, browser_saved_t *saved);
void browser_saved_cancel(browser_saved_writer_t *writer);
/* Pass a fresh page. Discard it on error, since some blocks may already have loaded. */
browser_store_result_t browser_saved_open(uint32_t generation, const char *key, browser_page_t *page,
                                          char url[WEB_URL_SIZE]);
/* Opening a page indexes its embedded images without loading their pixels.
   The same card generation and snapshot key are required to read a bitmap.
   On success, release the returned bitmap with browser_image_free. */
browser_store_result_t browser_saved_open_indexed(uint32_t generation, const char *key, browser_page_t *page,
                                                  char url[WEB_URL_SIZE], browser_saved_index_t *index);
browser_store_result_t browser_saved_read_image(uint32_t generation, const char *key,
                                                const browser_saved_image_t *entry, browser_image_t *image);
/* Read and checksum the same source using a scanline and a smaller output
   bitmap, without allocating a full copy of the stored picture. */
browser_store_result_t browser_saved_read_image_scaled(uint32_t generation, const char *key,
                                                       const browser_saved_image_t *entry,
                                                       unsigned max_width, unsigned max_height,
                                                       browser_image_t *image);
/* The same read with a cancellation check between bounded card requests. */
browser_store_result_t browser_saved_load_image(uint32_t generation, const char *key,
                                                const browser_saved_image_t *entry,
                                                unsigned max_width, unsigned max_height,
                                                bool (*cancelled)(void *), void *context,
                                                browser_image_t *image);
const char *browser_store_message(browser_store_result_t result);

#ifdef __cplusplus
}
#endif
