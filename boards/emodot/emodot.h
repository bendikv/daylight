#pragma once
#include "driver/i2c_master.h"
i2c_master_bus_handle_t emodot_i2c(void);
unsigned emodot_backlight_duty(void);
int emodot_last_detached_mv(void);
void emodot_touch_stats(char *buf, size_t size);
#define EMODOT_PA_EN GPIO_NUM_46
