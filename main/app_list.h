#pragma once

#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

void app_list_create(lv_obj_t *screen, const uint8_t order[6], unsigned active_slot,
                     void (*open_app)(uint8_t id), void (*reordered)(const uint8_t order[6]));
void app_list_cancel_drag(void);

#ifdef __cplusplus
}
#endif
