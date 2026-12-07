#pragma once

#include "esp_lcd_touch.h"
#include "lvgl.h"

// The caller holds the LVGL display lock. The BSP retains its touch handle.
lv_indev_t *daylight_add_touch(lv_display_t *display, esp_lcd_touch_handle_t touch);
