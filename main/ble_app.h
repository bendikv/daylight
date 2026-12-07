#pragma once
#include <stdbool.h>
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Bluetooth app. Opening and closing it leaves the radio in its current
   state, so a link or a scan carries on while other apps are used. */
void ble_app_open(lv_obj_t *parent);
void ble_app_close(void);
bool ble_app_back(void);
#ifdef __cplusplus
}
#endif
