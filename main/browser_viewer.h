#pragma once

#include "browser_image.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BROWSER_VIEWER_BACK,
    BROWSER_VIEWER_IMAGE,
    BROWSER_VIEWER_ZOOM_OUT,
    BROWSER_VIEWER_FIT,
    BROWSER_VIEWER_ZOOM_IN,
    BROWSER_VIEWER_LINK,
} browser_viewer_control_t;

/* Call under the display lock. The browser owns the bitmaps and keeps their
   pixels alive until they are replaced, the entry changes, or the viewer closes. */
bool browser_viewer_open(void (*dismiss)(void), void (*follow)(void), void (*navigate)(int direction));
/* Select another image at Fit and detach the previous bitmaps. Ordinal starts at 1.
   A left swipe requests direction +1 and a right swipe requests direction -1. */
void browser_viewer_set_entry(const char *description, bool linked, unsigned ordinal, unsigned total);
void browser_viewer_set_image(const browser_image_t *image);
/* Direction +1 is the next image, -1 is the previous. NULL clears that preview. */
void browser_viewer_set_neighbor(int direction, const browser_image_t *preview);
void browser_viewer_set_status(const char *text);
bool browser_viewer_active(void);
void browser_viewer_close(void);

/* Diagnostics and interaction tests. Outputs are optional. Zoom is relative
   to fit and x/y give the image center's offset from the viewport center. */
bool browser_viewer_report(unsigned *zoom_percent, int *x, int *y, unsigned *width, unsigned *height);
bool browser_viewer_control_area(browser_viewer_control_t control, lv_area_t *area);
/* Offset is in screen pixels. Direction is 0 when no neighbor is exposed. */
bool browser_viewer_swipe_state(int *offset, int *direction, bool *preview_visible);
/* The portion of the adjacent bitmap currently visible in the canvas. */
bool browser_viewer_neighbor_area(lv_area_t *area);

#ifdef __cplusplus
}
#endif
