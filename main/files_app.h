#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
void files_app_open(lv_obj_t *parent);
void files_app_open_sd(lv_obj_t *parent);
// A null relative path means the user canceled selection.
typedef void (*files_pick_cb)(unsigned volume,uint32_t generation,const char *relative);
void files_app_pick(lv_obj_t *parent,bool directory,files_pick_cb callback);
uint32_t files_app_card_generation(uint32_t *serial);
bool files_access_begin(unsigned volume,uint32_t generation,const char **root);
void files_access_end(unsigned volume);
bool files_app_back(void);
void files_app_close(void);
bool files_app_busy(void);
bool files_app_selftest(char *result, size_t capacity);
#ifdef ESP_PLATFORM
bool files_app_check_index(char *result, size_t capacity);
#endif
#ifdef __cplusplus
}
#endif
