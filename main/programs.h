#pragma once
#include "lvgl.h"
#include "model.h"
#include <stdbool.h>
#include <stddef.h>
/* Each utility supplies its own input format, actions and result. User-entered
   text is persisted only after an explicit action. */
typedef struct {
    const char *hint, *example, *action[3];
} program_form_t;
typedef struct {
    char text[768], result[768];
    int64_t value[12];
} program_data_t;
bool calculators_form(unsigned id,program_form_t *form);
bool calculators_run(unsigned id,unsigned action,program_data_t *data);
bool calculators_selftest(char *out,size_t size);
bool programs_available(unsigned id);
void programs_open(unsigned id,lv_obj_t *parent,void (*launch)(uint8_t));
bool programs_back(void);
void programs_close(void);
void programs_update(const view_t *model);
/* Under the display lock. A cold timed wake loses these running clocks. */
bool programs_timer_active(void);
/* Earliest running countdown on the monotonic milliseconds clock; 0 if none.
   Read under the same display lock as timer edits and programs_update. */
uint64_t programs_next_countdown(void);
bool programs_selftest(char *out,size_t size);

void programs_frame(unsigned elapsed_ms);
