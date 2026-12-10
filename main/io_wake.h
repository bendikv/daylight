#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"

/* CoreS3 SE: AW9523B P0.4 (card) / P1.2 (touch) share GPIO21. */
void io_wake_bind(i2c_master_dev_handle_t port);
void io_wake_init(void (*notify_from_isr)(BaseType_t *yield));
void io_wake_stop(void);
/* Task context. Acknowledge both ports and return whether to sample touch now. */
bool io_wake_service(void);
bool io_wake_active(void);
bool io_wake_touch_seen(void);
uint32_t io_wake_events(void);
