#pragma once
#include "programs.h"

void calculator_page_open(unsigned id, lv_obj_t *parent, program_data_t *data, void (*save)(void));
bool calculator_page_back(void);
void calculator_page_close(void);
/* Label of the converter's source-unit button; it depends on the saved pair. */
const char *calculator_page_source_unit(void);
size_t calculator_unit_count(void);
const char *calculator_unit_name(size_t index);
const char *calculator_unit_fullname(size_t index);
int calculator_unit_family(size_t index);
