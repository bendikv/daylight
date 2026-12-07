#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
bool file_tools_available(unsigned id);
void file_tools_open(unsigned id,lv_obj_t *parent);
bool file_tools_back(void);
void file_tools_close(void);
bool file_tools_selftest(char *result,size_t capacity);
#ifdef __cplusplus
}
#endif
