#pragma once
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { ARCADE_OFF, ARCADE_GUIDE, ARCADE_PLAY, ARCADE_PAUSE, ARCADE_RESULT, ARCADE_PAIR, ARCADE_OVER, ARCADE_LOST } arcade_page_t;
enum { ARCADE_FIRST = 224, ARCADE_COUNT = 10, FIDGET_FIRST = ARCADE_FIRST+ARCADE_COUNT,
       FIDGET_COUNT = 14, FIDGET_END = FIDGET_FIRST+FIDGET_COUNT,
       FIDGET_ORIGINAL = 6, FIDGET_PAGES = 2 };
void fidget_tile(lv_obj_t *tile, int slot, int width, int height);
void arcade_tile(lv_obj_t *tile, int slot, int height);
void arcade_open(lv_obj_t *parent, int slot, void (*leave)(void));
const uint16_t *arcade_round_frame(void);
void arcade_cancel(void);
void arcade_pause(void);
bool arcade_back(void);
#ifdef ESP_PLATFORM
bool arcade_check(const char *cmd, char *reply, size_t size);
#endif
#ifndef ESP_PLATFORM
arcade_page_t arcade_inspect(int *selection, unsigned *clock, unsigned *score);
#endif
#ifdef __cplusplus
}
#endif
