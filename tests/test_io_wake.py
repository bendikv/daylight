"""Drive the production expander wake handler through a fake GPIO and I²C bus."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = Path(os.environ.get("DAYLIGHT_IO_WAKE_SOURCE", ROOT / "main/io_wake.c"))

HEADERS = {
    "driver/i2c_master.h": """
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef void *i2c_master_dev_handle_t;
typedef int esp_err_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_STATE };
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t *, size_t, uint8_t *, size_t, int);
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t, const uint8_t *, size_t, int);
""",
    "freertos/FreeRTOS.h": """
#pragma once
typedef int BaseType_t;
enum { pdFALSE };
#define portYIELD_FROM_ISR() ((void)0)
""",
    "driver/gpio.h": """
#pragma once
#include "driver/i2c_master.h"
typedef int gpio_num_t;
enum { GPIO_NUM_21 = 21, GPIO_MODE_INPUT = 1, GPIO_INTR_DISABLE = 0, GPIO_INTR_LOW_LEVEL = 4 };
typedef struct { uint64_t pin_bit_mask; int mode, intr_type; } gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *);
esp_err_t gpio_install_isr_service(int);
esp_err_t gpio_isr_handler_add(int, void (*)(void *), void *);
esp_err_t gpio_isr_handler_remove(int);
esp_err_t gpio_intr_enable(int);
esp_err_t gpio_intr_disable(int);
esp_err_t gpio_wakeup_enable(int, int);
esp_err_t gpio_wakeup_disable(int);
int gpio_get_level(int);
""",
    "esp_sleep.h": """
#include "driver/i2c_master.h"
esp_err_t esp_sleep_enable_gpio_wakeup(void);
""",
    "board.h": """
#include <stdbool.h>
bool board_is_cores3se(void);
void board_pin_lock(void);
void board_pin_unlock(void);
""",
    "sd_card.h": "void sd_card_detect_event(void);\n",
}

FIXTURE = r"""
#include "driver/gpio.h"
#include "io_wake.h"
#include <assert.h>

enum { CARD = 1 << 4, TOUCH = 1 << 2 };
static uint8_t aw[256] = {[0] = CARD, [1] = TOUCH, [6] = 0xa5, [7] = 0x5a};
static int wakes, card_changes, level = 1;
static bool attached, irq_enabled, wake_enabled, stuck, lose_port1_read;
static void (*handler)(void *);

bool board_is_cores3se(void) { return true; }
void board_pin_lock(void) {}
void board_pin_unlock(void) {}
void sd_card_detect_event(void) { ++card_changes; }

static void notify(BaseType_t *yield)
{
    assert(*yield == pdFALSE);
    ++wakes;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t port, const uint8_t *address, size_t count,
                                     uint8_t *data, size_t length, int timeout)
{
    assert(port == aw && count == 1 && timeout > 0);
    for (size_t i = 0; i < length; ++i) data[i] = aw[*address + i];
    if (*address <= 1 && *address + length > 1) {
        // Model a transaction that deasserts INTN before a bus failure is reported.
        level = !stuck;
        if (lose_port1_read) {
            lose_port1_read = false;
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t port, const uint8_t *data, size_t length, int timeout)
{
    assert(port == aw && length == 2 && timeout > 0);
    aw[data[0]] = data[1];
    return ESP_OK;
}

esp_err_t gpio_config(const gpio_config_t *cfg)
{
    assert(cfg->pin_bit_mask == (1ULL << GPIO_NUM_21) && cfg->mode == GPIO_MODE_INPUT);
    return ESP_OK;
}
esp_err_t gpio_install_isr_service(int flags) { (void)flags; return ESP_OK; }
esp_err_t esp_sleep_enable_gpio_wakeup(void) { return ESP_OK; }
esp_err_t gpio_intr_enable(int pin) { assert(pin == GPIO_NUM_21); irq_enabled = true; return ESP_OK; }
esp_err_t gpio_intr_disable(int pin) { assert(pin == GPIO_NUM_21); irq_enabled = false; return ESP_OK; }
esp_err_t gpio_isr_handler_add(int pin, void (*isr)(void *), void *arg)
{
    assert(pin == GPIO_NUM_21 && isr && !arg);
    handler = isr;
    attached = irq_enabled = true;
    return ESP_OK;
}
esp_err_t gpio_isr_handler_remove(int pin)
{
    assert(pin == GPIO_NUM_21);
    attached = irq_enabled = false;
    return ESP_OK;
}
esp_err_t gpio_wakeup_enable(int pin, int mode)
{
    assert(pin == GPIO_NUM_21 && mode == GPIO_INTR_LOW_LEVEL);
    wake_enabled = true;
    return ESP_OK;
}
esp_err_t gpio_wakeup_disable(int pin)
{
    assert(pin == GPIO_NUM_21);
    wake_enabled = false;
    return ESP_OK;
}
int gpio_get_level(int pin) { assert(pin == GPIO_NUM_21); return level; }

static void drive_low(void)
{
    assert(attached && irq_enabled && handler);
    level = 0;
    handler(NULL);
    assert(!irq_enabled);
}

int main(void)
{
    io_wake_bind(aw);
    io_wake_init(notify);
    assert(io_wake_active() && wake_enabled && irq_enabled);
    assert((aw[0x05] & TOUCH) && (aw[0x13] & TOUCH));
    assert(aw[6] == (uint8_t)~CARD && aw[7] == (uint8_t)~TOUCH);

    drive_low();
    lose_port1_read = true;
    assert(!io_wake_service());
    assert(level == 1 && io_wake_active());
    // No new edge is possible until service notices the unfinished rearm.
    (void)io_wake_service();
    assert(irq_enabled && io_wake_active());

    aw[0] ^= CARD;
    drive_low();
    assert(io_wake_service());
    assert(card_changes == 1 && irq_enabled && wakes == 2);

    stuck = true;
    drive_low();
    for (int i = 0; i < 3; ++i) {
        assert(io_wake_active());
        assert(!io_wake_service());
    }
    assert(!io_wake_active() && !io_wake_touch_seen());
    assert(!irq_enabled && !wake_enabled && !attached);
    assert(aw[6] == 0xa5 && aw[7] == 0x5a);
    assert(!io_wake_service());

    stuck = false;
    level = 1;
    io_wake_init(notify);
    assert(io_wake_active() && wake_enabled && irq_enabled);
    drive_low();
    assert(io_wake_service() && io_wake_touch_seen());

    drive_low();
    for (int i = 0; i < 3; ++i) {
        assert(io_wake_active());
        lose_port1_read = true;
        assert(!io_wake_service());
        assert(level == 1);
    }
    assert(!io_wake_active() && !io_wake_touch_seen());
    assert(!irq_enabled && !wake_enabled && !attached);
    assert(aw[6] == 0xa5 && aw[7] == 0x5a);
}
"""


class IoWake(unittest.TestCase):
    def test_retry_rearm_and_stuck_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            for name, text in HEADERS.items():
                header = directory / name
                header.parent.mkdir(parents=True, exist_ok=True)
                header.write_text(text)
            driver = directory / "io_wake.c"
            shutil.copyfile(SOURCE, driver)
            shutil.copyfile(SOURCE.with_suffix(".h"), directory / "io_wake.h")
            program = directory / "io-wake-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
                 str(driver), "-x", "c", "-", "-o", str(program)],
                input=FIXTURE, text=True, check=True,
            )
            subprocess.run([str(program)], check=True)


if __name__ == "__main__":
    unittest.main()
