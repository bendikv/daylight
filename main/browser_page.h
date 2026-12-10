#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BROWSER_PAGE_TITLE_MAX = 127,
    BROWSER_PAGE_TEXT_MAX = 1536,
    BROWSER_PAGE_HREF_MAX = 511,
    BROWSER_PAGE_ALT_MAX = 255,
    BROWSER_PAGE_IMAGE_MAX = 32,
    BROWSER_PAGE_BLOCK_MAX = 512,
    BROWSER_PAGE_ANCHOR_MAX = 96,
    BROWSER_PAGE_ANCHOR_NAME_MAX = 64
};

typedef enum {
    BROWSER_PAGE_BODY,
    BROWSER_PAGE_HEADING,
    BROWSER_PAGE_LIST,
    BROWSER_PAGE_PREFORMATTED,
    BROWSER_PAGE_LINK,
    BROWSER_PAGE_IMAGE
} browser_page_role_t;

typedef struct browser_page browser_page_t;
typedef struct {
    const char *text;
    const char *href; /* Link destination, including for a linked image. */
    browser_page_role_t role;
    const char *src; /* Resource URL for image blocks only. */
    const char *src_fallback; /* Original image URL when a responsive source was chosen. */
} browser_page_block_t;

browser_page_t *browser_page_create(void);
void browser_page_free(browser_page_t *page);
/* Bytes requested for the document and its dynamically sized text storage. */
size_t browser_page_allocated_bytes(const browser_page_t *page);

/* Feed one document in chunks, with the same plain_text flag on every call.
   A false result stops the download. Finish keeps the successfully read prefix. */
bool browser_page_feed(browser_page_t *page, const void *data, size_t size, bool plain_text);
void browser_page_finish(browser_page_t *page);

const char *browser_page_title(const browser_page_t *page);
size_t browser_page_count(const browser_page_t *page);
size_t browser_page_image_count(const browser_page_t *page);
/* Borrowed strings remain valid until the next mutation of this document. */
bool browser_page_block(const browser_page_t *page, size_t index, browser_page_block_t *out);
bool browser_page_truncated(const browser_page_t *page);
/* A page fragment may start with '#'. Names are case-sensitive UTF-8. */
bool browser_page_anchor(const browser_page_t *page, const char *fragment, size_t *block);
size_t browser_page_anchor_count(const browser_page_t *page);
/* The returned name has the same lifetime as the block strings. */
bool browser_page_anchor_at(const browser_page_t *page, size_t index, const char **name, size_t *block);

/* Restore the contents of a finished document from offline storage. */
bool browser_page_append(browser_page_t *page, browser_page_role_t role, const char *text, const char *href);
bool browser_page_append_image(browser_page_t *page, const char *alt, const char *src, const char *href);
bool browser_page_add_anchor(browser_page_t *page, const char *name, size_t block);
void browser_page_set_title(browser_page_t *page, const char *title);
void browser_page_mark_truncated(browser_page_t *page);

#ifdef __cplusplus
}
#endif
