#pragma once
#include "lvgl.h"
#include <stdint.h>
const char *library_name(unsigned id);
const char *library_group(unsigned id);
bool library_available(unsigned id);
void library_open(lv_obj_t *parent, void (*launch)(uint8_t));
bool library_up(void);
