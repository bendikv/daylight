#pragma once
#include "driver/i2c_master.h"
#include <stdbool.h>
#include <stdint.h>

/* Shares the BM8563 handle used by the wall clock. Only the app task arms it. */
void rtc_wake_bind(i2c_master_dev_handle_t clock);
/* A calendar alarm is minute-aligned. Read back every field before sleeping. */
bool rtc_wake_arm(int64_t now, int64_t when);
/* Disable the alarm interrupt and clear its flag, leaving the timer alone. */
bool rtc_wake_disarm(bool *fired);
