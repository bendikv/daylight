#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>

bool instruments_available(unsigned id);
void instruments_open(unsigned id, lv_obj_t *parent);
void instruments_close(void);
bool instruments_back(void);
bool instruments_selftest(char *result, size_t capacity);
