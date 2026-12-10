#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "model.h"

esp_err_t board_init(void);
bool board_is_cores3se(void);
void board_pin_lock(void);
void board_pin_unlock(void);
bool board_display_lock(uint32_t timeout_ms);
void board_display_unlock(void);
void board_set_brightness(int percent);
/* Puts the panel to sleep or wakes it. Its picture is kept, and drawing goes
   on into its memory while it sleeps. Waking takes 120 ms. */
void board_display_power(bool on);
power_state_t board_get_power(void);
/* One register of the power chip, for diagnosis; -1 when it does not answer. */
int board_pmic_register(uint8_t address);
/* What pin 0 is doing, sampled for 50 ms: the audio clock's pin, which the
   green light follows. "driven=0 low=0/10000 edges=0" is at rest. */
void board_pin0_probe(char *out, size_t capacity);
// Initialize once after board_init. Poll from one task for completed PWR clicks.
bool board_power_key_init(void);
bool board_take_power_click(void);
// Returns the PMIC command acknowledgement. Flush pending writes before calling.
bool board_power_off(void);
bool board_get_clock(int *hour, int *minute, int *second);
bool board_set_clock(int hour, int minute);
bool board_rtc_epoch(int64_t *seconds);
bool board_set_rtc_epoch(int64_t local_epoch);

enum { BOARD_HAS_BMI270 = 1, BOARD_HAS_LTR553 = 2 };
unsigned board_detect_peripherals(void);
int board_panel_id(void);
