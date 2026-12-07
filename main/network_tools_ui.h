#pragma once
#include "lvgl.h"
#include "kit.h"
#include <stdbool.h>
#include <stddef.h>
typedef void (*netui_tap_fn)(int action);
lv_obj_t *netui_box(lv_obj_t *parent, int x, int y, int w, int h, int color);
lv_obj_t *netui_text(lv_obj_t *parent, int x, int y, int width, const char *s, bool small,
                     int color);
lv_obj_t *netui_button(lv_obj_t *parent, int x, int y, int w, int h, const char *s, int action,
                       netui_tap_fn callback, int color);
bool netui_load(const char *key, void *data, size_t size);
bool netui_save(const char *key, const void *data, size_t size);
