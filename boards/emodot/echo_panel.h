#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

// EMO-Dot 1.8. LCD traffic is synchronous. Serialize draw and power transitions.
esp_err_t echo_panel_init(i2c_master_bus_handle_t *out);
esp_err_t echo_panel_draw(int x, int y, int w, int h, const uint16_t *rgb565_be);
void echo_panel_brightness(int percent);
void echo_panel_power(bool on);
enum { PANEL_BAD = -1, PANEL_UP, PANEL_DOWN };
int echo_panel_touch(int *x, int *y);
