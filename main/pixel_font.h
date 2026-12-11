#pragma once

#include "lvgl.h"

LV_FONT_DECLARE(day_pixel_small)
LV_FONT_DECLARE(day_pixel_body)
LV_FONT_DECLARE(day_pixel_title)
LV_FONT_DECLARE(day_pixel_timer)
LV_FONT_DECLARE(day_pixel_clock)

/* The four fonts are one set of glyphs at four sizes: ASCII, Latin-1 (accented
   Western European letters), Cyrillic for Russian, Ukrainian and Belarusian,
   and the dashes, quotes, ellipsis, euro and numero signs that phones put
   into names. Text is UTF-8. True when the fonts can draw this character. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool pixel_font_has(uint32_t code);
/* Reads the UTF-8 character at raw: its length in bytes, 1 to 4, with its
   code in *code; 0 when the bytes there are not one. */
size_t pixel_font_next(const uint8_t *raw, size_t length, uint32_t *code);
/* Copies text of unknown origin (a network's name, a device's name) for
   display: valid UTF-8 the fonts can draw is kept, every other character
   becomes '?', and it ends at the first zero byte. Never cuts a character in
   half. Returns the number of bytes written, not counting the final zero. */
size_t pixel_font_clean(const uint8_t *raw, size_t length, char *out, size_t capacity);
/* For a picture painted by hand: calls dot for every block of ink of one line
   of text set scale_x by scale_y to a glyph's pixel; x counts from the start
   of the line, y from the top of its capitals. Returns the line's width. */
int pixel_font_plot(const char *text, int scale_x, int scale_y, void (*dot)(int x, int y, int w, int h, void *context), void *context);
