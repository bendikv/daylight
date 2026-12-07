#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
bool organizer_available(unsigned id);
void organizer_open(unsigned id,lv_obj_t *parent);
bool organizer_back(void);
void organizer_close(void);
bool organizer_selftest(char *result,size_t capacity);
#ifdef __cplusplus
}
#endif
