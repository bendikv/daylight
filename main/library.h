#pragma once
#include "lvgl.h"
#include <stdint.h>
const char *library_name(unsigned id);
/* The name in English whatever the language, for a search that takes both. */
const char *library_name_english(unsigned id);
const char *library_group(unsigned id);
bool library_available(unsigned id);
unsigned library_count(void);
void library_open(lv_obj_t *parent, void (*launch)(uint8_t));
bool library_up(void);
