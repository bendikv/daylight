#pragma once
#include "lvgl.h"
#include "pixel_font.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Daylight's UI kit: the one palette, the one set of widgets, and the way a
   page is redrawn. Every app builds its screen from these, so a button looks
   and behaves the same everywhere. */

enum {
    KIT_INK = 0x060810,    /* the screen */
    KIT_PANEL = 0x111931,  /* a card or a quiet button */
    KIT_RAISED = 0x22335C, /* a button on a card */
    KIT_LINE = 0x5574A8,   /* edges, and anything switched off */
    KIT_PAPER = 0xFCFFFF,  /* text */
    KIT_MUTED = 0xCBDAFF,  /* captions */
    KIT_ROYAL = 0x2848F5,  /* the main action */
    KIT_DEEP = 0x162E94,   /* a selected or secondary action */
    KIT_SKY = 0x94B0FF,    /* accents */
    KIT_YELLOW = 0xFFEB58, /* attention */
    KIT_CLEAR = -1         /* no background */
};
#define KIT_SMALL (&day_pixel_small)
#define KIT_BODY (&day_pixel_body)
#define KIT_TITLE (&day_pixel_title)
#define KIT_CLOCK (&day_pixel_clock)
void kit_battery_text(char *out, size_t size, int percent);

/* A plain rectangle that takes no touches and does not scroll. */
lv_obj_t *kit_box(lv_obj_t *parent, int x, int y, int w, int h, int fill);
/* Text as wide as it needs to be. */
lv_obj_t *kit_label(lv_obj_t *parent, int x, int y, const char *text, const lv_font_t *font, int ink);
/* Text in a fixed width, ending in dots when it does not fit. */
lv_obj_t *kit_fitted(lv_obj_t *parent, int x, int y, int w, const char *text, const lv_font_t *font, int ink);
/* A picture, such as an app icon. */
lv_obj_t *kit_image(lv_obj_t *parent, int x, int y, const void *source);
/* A track with a square handle, from 0 to range. Not reused by rebuilds. */
lv_obj_t *kit_slider(lv_obj_t *parent, int x, int y, int w, int range);
/* The raised edge and cut corners of a button. */
void kit_bevel(lv_obj_t *box);
/* Makes a box a control: it shows the press and calls back on a still tap. */
void kit_on_tap(lv_obj_t *obj, lv_event_cb_t callback, void *user);
/* A button: bevelled box, centred caption (set in the small font when the
   body font does not fit), tap callback. The caption is child 0. */
lv_obj_t *kit_button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, int fill, int ink,
                     lv_event_cb_t callback, void *user);
void kit_enable(lv_obj_t *control, bool enabled);
/* A box that scrolls vertically with a slim scrollbar. */
lv_obj_t *kit_scroll(lv_obj_t *parent, int x, int y, int w, int h);

/* A long list. Only the rows in and near the window exist, and as the list is
   scrolled the rows that leave are given to the items that arrive.

   Call kit_rows once per build, straight after kit_scroll and before anything
   else is put in the list: it gives the list its full length and says how many
   rows to build now. For each n below count, kit_row returns the item that row
   shows and the box to build it in: as wide as the list, pitch high, placed.
   again must rebuild the same page (the same key); it is called when scrolling
   brings other items near. start: where a list built anew begins, in pixels. */
typedef struct { lv_obj_t *list; unsigned first, count, pool; int pitch; } kit_rows_t;
kit_rows_t kit_rows(lv_obj_t *list, unsigned total, int pitch, int start, void (*again)(void));
lv_obj_t *kit_row(const kit_rows_t *rows, unsigned n, unsigned *item);
/* Scrolls an item to the top of the window, or as near as the list allows. */
void kit_rows_show(lv_obj_t *list, unsigned item);
/* How many items a long list holds, and which is the first built; false for any other object. */
bool kit_rows_of(lv_obj_t *list, unsigned *total, unsigned *first);

/* Custom drawing: a filled rectangle at (x, y) from origin's corner. Nothing
   is queued when it lies outside the strip being drawn. */
void kit_fill(lv_layer_t *layer, const lv_area_t *origin, int x, int y, int w, int h, int color);

/* Redrawing a page. Between kit_begin and kit_end an app builds its whole
   page as if from nothing. When key is the page shown last time, the kit
   reuses the boxes and labels already there: scroll positions stay, a finger
   that is down stays down, and only what changed is painted again. A new key
   empties root first. root must outlive the page. */
/* Building a page sets a dozen style properties on every object, and LVGL
   answers each one by refreshing the object and re-measuring its text: nearly
   two thirds of the time a page takes to build. Between kit_hold and
   kit_release that is postponed, and done once for the whole screen at the
   end. kit_begin and kit_end hold by themselves; a page built without them
   (the shell's own pages) brackets its building with these. Calls nest.
   repaint: also repaint the whole screen, for a page that was built anew. */
void kit_hold(void);
void kit_release(bool repaint);
void kit_begin(lv_obj_t *root, uint32_t key);
/* A key for a page that must always start from nothing, such as one that opens the keyboard. */
#define KIT_FRESH 0xFFFFFFFFu
/* True between kit_begin and kit_end for this root: it must not be emptied by hand. */
bool kit_rebuilding(const lv_obj_t *root);
void kit_end(lv_obj_t *root);
/* Builds a key from the parts of a page's state that make it a different
   page: start from 0 and add each part. */
uint32_t kit_key(uint32_t key, uint32_t part);
uint32_t kit_key_text(uint32_t key, const char *part);
/* Forget root, so its next kit_begin starts from nothing. */
void kit_forget(lv_obj_t *root);

typedef struct { uint32_t reused, made, removed, repainted, serial; } kit_stats_t;
/* What the last kit_begin/kit_end pair did; serial counts the pairs. */
kit_stats_t kit_last(void);
bool kit_selftest(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
