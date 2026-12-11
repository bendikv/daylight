#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"

#define SD_CARD_ROOT "/sd"
typedef enum { SD_UNKNOWN, SD_ABSENT, SD_PRESENT, SD_MOUNTED, SD_EJECTED, SD_UNSUPPORTED, SD_FAULT } sd_state_t;
typedef struct {
    sd_state_t state;
    uint32_t generation, serial;
    uint64_t capacity_bytes;
    char detail[64];
} sd_info_t;

void sd_card_status(sd_info_t *out);
esp_err_t sd_card_mount(void);
esp_err_t sd_card_eject(uint32_t generation);
esp_err_t sd_card_format(uint32_t generation, uint32_t serial);
esp_err_t sd_card_selftest(uint32_t generation);
esp_err_t sd_card_check_rate(uint32_t generation, char *message, size_t capacity);
bool sd_card_acquire(uint32_t generation, uint32_t timeout_ms);
void sd_card_release(void);
/* Under an acquired SD volume lease. False means the count is unknown.
   Reading the cached count never starts card I/O. */
bool sd_card_cached_free_bytes(uint64_t *bytes);
// Capture under the volume lock to validate cached directory metadata.
uint32_t sd_card_write_revision(void);

// Board initialization only. This owner retains SPI3 throughout the device lifetime.
esp_err_t sd_card_bus_init(void);
esp_err_t sd_card_lcd_io(esp_lcd_panel_io_handle_t *out);
/* Lets the display send a strip while the next one is drawn. more() is asked
   after each strip whether another strip of the same frame follows. */
void sd_card_lcd_pipeline(bool (*more)(void));
void sd_card_monitor_start(void);
/* Called in task context after an expander card switch edge. */
void sd_card_detect_event(void);
