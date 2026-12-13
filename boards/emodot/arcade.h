#pragma once
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { ARCADE_OFF, ARCADE_GUIDE, ARCADE_PLAY, ARCADE_PAUSE, ARCADE_RESULT } arcade_page_t;
enum { ARCADE_FIRST = 224, ARCADE_COUNT = 10 };
void arcade_tile(lv_obj_t *tile, int slot, int height);
void arcade_open(lv_obj_t *parent, int slot, void (*leave)(void));
const uint16_t *arcade_round_frame(void);
void arcade_cancel(void);
void arcade_pause(void);
bool arcade_back(void);
#ifndef ESP_PLATFORM
arcade_page_t arcade_inspect(int *selection, unsigned *clock, unsigned *score);
#endif
#ifdef __cplusplus
}
#endif
