#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t width, height;
    uint16_t *pixels; /* Native-endian RGB565, tightly packed. */
} browser_image_t;

enum { BROWSER_IMAGE_DETAIL_WIDTH = 1024, BROWSER_IMAGE_DETAIL_HEIGHT = 1280 };

/* Work on the browser worker. A successful call transfers ownership of
   pixels to the caller. Neither download nor decoding writes to storage. */
bool browser_image_fetch(const char *url, unsigned max_width, unsigned max_height,
                         bool (*cancelled)(void *), void *context, browser_image_t *out);
/* Copy to a separately owned, bounded RGB565 bitmap without enlarging the source. */
bool browser_image_thumbnail(const browser_image_t *source, unsigned max_width, unsigned max_height, browser_image_t *out);
void browser_image_free(browser_image_t *image);

#ifdef __cplusplus
}
#endif
