#pragma once
#include "lvgl.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The landscape on the first page of the scenic Home: a sky in bands, the
   sun by day and the moon by night, three ranges of mountains. The sun
   rises at the left edge at six, stands highest at noon and sets at the
   right edge at eighteen; the moon takes the same road through the night.
   The colours go with the hour: night, dawn, day, dusk, and the mixtures
   between them.

   The picture is drawn into memory (PSRAM on the device, 120 KB) in cells
   of two by two pixels, and drawn again only when the light has moved a
   cell or the colours a step, about every five minutes. It is 320 wide and
   HOME_SCENE_TALL high. */
enum { HOME_SCENE_TALL = 188 };
/* minute: minutes after midnight, or -1 while the clock is not set (the
   picture is then a mid-morning).

   The three lines written on the sky are part of the picture: the time in
   the largest letters, the date beneath it, a line beneath that. They are
   white with a shadow, and dark where the sun, the moon or a cloud is behind
   them, pixel by pixel, so they read whatever passes.

   *changed, when given, is the part of the picture that is not as it was
   when last returned; an area whose x2 is left of its x1 when nothing is.
   NULL when there is no memory for the picture: the page then stands on the
   plain screen and writes its own lines. */
const lv_image_dsc_t *home_scene(int minute, const char *time, const char *date, const char *line, lv_area_t *changed);
/* Where the sun or the moon stands in the picture, in pixels. False when it
   is down among the mountains. */
bool home_scene_light(int *x, int *y, int *radius);
/* True where the picture is bright: the sun, the lit part of the moon, a cloud. */
bool home_scene_bright(int x, int y);
#ifdef CONFIG_DAYLIGHT_EMODOT
const uint16_t *home_scene_rim(int *palette);
#endif

#ifdef __cplusplus
}
#endif
