#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Each built-in owns a 16px indexed sprite; scale is an integer pixel multiplier
   from 1 to 4. The icon object is 16 x scale pixels square and is not zoomed. */
lv_obj_t *app_icon_create(lv_obj_t *parent, unsigned id, int x, int y, int scale);
/* The sprite an icon of that size shows; NULL for an id without artwork. */
const lv_image_dsc_t *app_icon_sprite(unsigned id, int scale);
lv_obj_t *app_icon_guest(lv_obj_t *parent, const char *package_id, int x, int y, int scale);
bool app_tile_spaced(lv_obj_t *tile);
const lv_image_dsc_t *app_icon_source(unsigned id);
/* True when the double-size sprite exists and repeats every pixel of the
   16px one as a 2 x 2 block. */
bool app_icon_doubles(unsigned id);
#ifdef __cplusplus
}
#endif
