#include "sdkconfig.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "echo_panel.h"
#include "emodot.h"

#include <stdatomic.h>
#include <stdio.h>
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st77916.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Pinout: VIEWESMART/ESP32S3-EMO-Dot, examples/esp-idf/.../main/boards/emo-dot-1.8.
// On this board GPIO48 is QSPI D1, GPIO9 is SD clock. Never toggle either as a power rail.
enum { SIDE = 360 };
static const gpio_num_t touch_irq = GPIO_NUM_40;
static const char tag[] = "emo_panel";
static esp_lcd_panel_io_handle_t io;
static esp_lcd_panel_handle_t panel;
static i2c_master_dev_handle_t touch;
static atomic_uint touch_events;

/* UE018HV-RB39-A002 panel settings, adapted from vendor_specific_init_yysj
 * https://github.com/78/xiaozhi-esp32/blob/main/main/boards/espressif/esp-vocat/esp_vocat.cc
 * The generic ST77916 defaults configure a different glass and gamma curve.
 *
 * MIT License
 *
 * Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd.
 * Copyright (c) 2025 Project Contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#define R(cmd, value) {cmd, (const uint8_t[]){value}, 1, 0}
static const st77916_lcd_init_cmd_t panel_settings[] = {
    R(0xF0, 0x28), R(0xF2, 0x28), R(0x73, 0xF0), R(0x7C, 0xD1), R(0x83, 0xE0), R(0x84, 0x61),
    R(0xF2, 0x82), R(0xF0, 0x00), R(0xF0, 0x01), R(0xF1, 0x01), R(0xB0, 0x56), R(0xB1, 0x4D),
    R(0xB2, 0x24), R(0xB4, 0x87), R(0xB5, 0x44), R(0xB6, 0x8B), R(0xB7, 0x40), R(0xB8, 0x86),
    R(0xBA, 0x00), R(0xBB, 0x08), R(0xBC, 0x08), R(0xBD, 0x00), R(0xC0, 0x80), R(0xC1, 0x10),
    R(0xC2, 0x37), R(0xC3, 0x80), R(0xC4, 0x10), R(0xC5, 0x37), R(0xC6, 0xA9), R(0xC7, 0x41),
    R(0xC8, 0x01), R(0xC9, 0xA9), R(0xCA, 0x41), R(0xCB, 0x01), R(0xD0, 0x91), R(0xD1, 0x68),
    R(0xD2, 0x68), {0xF5, (const uint8_t[]){0x00, 0xA5}, 2, 0}, R(0xDD, 0x4F), R(0xDE, 0x4F),
    R(0xF1, 0x10), R(0xF0, 0x00), R(0xF0, 0x02),
    {0xE0, (const uint8_t[]){0xF0, 0x0A, 0x10, 0x09, 0x09, 0x36, 0x35, 0x33, 0x4A, 0x29, 0x15, 0x15, 0x2E, 0x34}, 14, 0},
    {0xE1, (const uint8_t[]){0xF0, 0x0A, 0x0F, 0x08, 0x08, 0x05, 0x34, 0x33, 0x4A, 0x39, 0x15, 0x15, 0x2D, 0x33}, 14, 0},
    R(0xF0, 0x10), R(0xF3, 0x10), R(0xE0, 0x07), R(0xE1, 0x00), R(0xE2, 0x00), R(0xE3, 0x00),
    R(0xE4, 0xE0), R(0xE5, 0x06), R(0xE6, 0x21), R(0xE7, 0x01), R(0xE8, 0x05), R(0xE9, 0x02),
    R(0xEA, 0xDA), R(0xEB, 0x00), R(0xEC, 0x00), R(0xED, 0x0F), R(0xEE, 0x00), R(0xEF, 0x00),
    R(0xF8, 0x00), R(0xF9, 0x00), R(0xFA, 0x00), R(0xFB, 0x00), R(0xFC, 0x00), R(0xFD, 0x00),
    R(0xFE, 0x00), R(0xFF, 0x00), R(0x60, 0x40), R(0x61, 0x04), R(0x62, 0x00), R(0x63, 0x42),
    R(0x64, 0xD9), R(0x65, 0x00), R(0x66, 0x00), R(0x67, 0x00), R(0x68, 0x00), R(0x69, 0x00),
    R(0x6A, 0x00), R(0x6B, 0x00), R(0x70, 0x40), R(0x71, 0x03), R(0x72, 0x00), R(0x73, 0x42),
    R(0x74, 0xD8), R(0x75, 0x00), R(0x76, 0x00), R(0x77, 0x00), R(0x78, 0x00), R(0x79, 0x00),
    R(0x7A, 0x00), R(0x7B, 0x00), R(0x80, 0x48), R(0x81, 0x00), R(0x82, 0x06), R(0x83, 0x02),
    R(0x84, 0xD6), R(0x85, 0x04), R(0x86, 0x00), R(0x87, 0x00), R(0x88, 0x48), R(0x89, 0x00),
    R(0x8A, 0x08), R(0x8B, 0x02), R(0x8C, 0xD8), R(0x8D, 0x04), R(0x8E, 0x00), R(0x8F, 0x00),
    R(0x90, 0x48), R(0x91, 0x00), R(0x92, 0x0A), R(0x93, 0x02), R(0x94, 0xDA), R(0x95, 0x04),
    R(0x96, 0x00), R(0x97, 0x00), R(0x98, 0x48), R(0x99, 0x00), R(0x9A, 0x0C), R(0x9B, 0x02),
    R(0x9C, 0xDC), R(0x9D, 0x04), R(0x9E, 0x00), R(0x9F, 0x00), R(0xA0, 0x48), R(0xA1, 0x00),
    R(0xA2, 0x05), R(0xA3, 0x02), R(0xA4, 0xD5), R(0xA5, 0x04), R(0xA6, 0x00), R(0xA7, 0x00),
    R(0xA8, 0x48), R(0xA9, 0x00), R(0xAA, 0x07), R(0xAB, 0x02), R(0xAC, 0xD7), R(0xAD, 0x04),
    R(0xAE, 0x00), R(0xAF, 0x00), R(0xB0, 0x48), R(0xB1, 0x00), R(0xB2, 0x09), R(0xB3, 0x02),
    R(0xB4, 0xD9), R(0xB5, 0x04), R(0xB6, 0x00), R(0xB7, 0x00), R(0xB8, 0x48), R(0xB9, 0x00),
    R(0xBA, 0x0B), R(0xBB, 0x02), R(0xBC, 0xDB), R(0xBD, 0x04), R(0xBE, 0x00), R(0xBF, 0x00),
    R(0xC0, 0x10), R(0xC1, 0x47), R(0xC2, 0x56), R(0xC3, 0x65), R(0xC4, 0x74), R(0xC5, 0x88),
    R(0xC6, 0x99), R(0xC7, 0x01), R(0xC8, 0xBB), R(0xC9, 0xAA), R(0xD0, 0x10), R(0xD1, 0x47),
    R(0xD2, 0x56), R(0xD3, 0x65), R(0xD4, 0x74), R(0xD5, 0x88), R(0xD6, 0x99), R(0xD7, 0x01),
    R(0xD8, 0xBB), R(0xD9, 0xAA), R(0xF3, 0x01), R(0xF0, 0x00), {0x21, NULL, 0, 0}, {0x11, NULL, 0, 0},
    {0x00, NULL, 0, 120},
};
#undef R

static void touch_edge(void *unused)
{
    (void)unused;
    atomic_fetch_add_explicit(&touch_events, 1, memory_order_relaxed);
}

static esp_err_t start_touch(i2c_master_bus_handle_t *out)
{
    const i2c_master_bus_config_t bus = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_2, .scl_io_num = GPIO_NUM_1,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus, out), tag, "codec and touch bus");
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x15, .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(*out, &dev, &touch), tag, "CST816S");
    // The CST816S may NACK even its ID until the first touch. Do not probe it on boot.
    const gpio_config_t irq = {
        .pin_bit_mask = 1ULL << touch_irq, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&irq), tag, "touch interrupt");
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    return gpio_isr_handler_add(touch_irq, touch_edge, NULL);
}

// Aggregate diagnostics only. No coordinates or touch history on the console.
static atomic_uint presses, rejected, bad_reads;

void emodot_touch_stats(char *buf, size_t size)
{
    snprintf(buf, size, "touch_irq=%u presses=%u rejected=%u reads_failed=%u",
             atomic_load(&touch_events), atomic_load(&presses),
             atomic_load(&rejected), atomic_load(&bad_reads));
}

int echo_panel_touch(int *x, int *y, bool *more)
{
    static unsigned seen;
    static panel_filter_t filter;
    static bool replay;
    *more = false;
    if (replay) {
        replay = false;
        *x = filter.x;
        *y = filter.y;
        return PANEL_DOWN;
    }
    unsigned edges = atomic_load_explicit(&touch_events, memory_order_relaxed);
    int before = filter.state;
    if (!touch || (before == PANEL_UP && edges == seen)) return PANEL_UP;
    seen = edges;
    const uint8_t reg = 0x02;
    uint8_t point[5];
    bool ok = i2c_master_transmit_receive(touch, &reg, 1, point, sizeof(point), 12) == ESP_OK;
    uint32_t now = esp_timer_get_time() / 1000;
    if (!ok) ++bad_reads;
    int result = panel_sample(&filter, now, edges, ok ? point : NULL, x, y);
    if (result == PANEL_DOWN && before == PANEL_PENDING) {
        ++presses;
        replay = *x != filter.x || *y != filter.y;
        *more = replay;
    }
    if (result == PANEL_BAD || (result == PANEL_UP && before == PANEL_PENDING)) ++rejected;
    return result;
}

static esp_err_t start_backlight(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 25000, .clk_cfg = LEDC_USE_XTAL_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = GPIO_NUM_42, .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_sel = LEDC_TIMER_0, .channel = LEDC_CHANNEL_0,
        .flags.output_invert = true, .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), tag, "PWM timer");
    return ledc_channel_config(&channel);
}

void echo_panel_brightness(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    // Only standby_show owns this channel. The combined set-and-update API
    // requires the fade ISR even for an immediate level change in IDF 5.5.
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, percent * 1023 / 100);
    if (err == ESP_OK) err = ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    if (err != ESP_OK) ESP_LOGE(tag, "backlight: %s", esp_err_to_name(err));
}

unsigned emodot_backlight_duty(void)
{
    return ledc_get_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

esp_err_t echo_panel_init(i2c_master_bus_handle_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    ESP_RETURN_ON_ERROR(start_backlight(), tag, "backlight");
    ESP_RETURN_ON_ERROR(start_touch(out), tag, "touch");

    const spi_bus_config_t bus = {
        .sclk_io_num = GPIO_NUM_41, .data0_io_num = GPIO_NUM_21, .data1_io_num = GPIO_NUM_48,
        .data2_io_num = GPIO_NUM_47, .data3_io_num = GPIO_NUM_45,
        .max_transfer_sz = SIDE * 16 * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), tag, "QSPI");
    esp_lcd_panel_io_spi_config_t link = ST77916_PANEL_IO_QSPI_CONFIG(GPIO_NUM_39, NULL, NULL);
    link.trans_queue_depth = 2; // Bound bounce buffers for unaligned or PSRAM-backed updates.
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &link, &io), tag, "panel link");
    static const st77916_vendor_config_t vendor = {
        .init_cmds = panel_settings, .init_cmds_size = sizeof(panel_settings) / sizeof(panel_settings[0]),
        .flags.use_qspi_interface = true,
    };
    const esp_lcd_panel_dev_config_t cfg = {
        .reset_gpio_num = GPIO_NUM_NC, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16, .vendor_config = (void *)&vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st77916(io, &cfg, &panel), tag, "ST77916");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), tag, "software reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), tag, "panel settings");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel, true), tag, "display on");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(panel, false), tag, "axis order");
    return esp_lcd_panel_mirror(panel, false, false);
}

esp_err_t echo_panel_draw(int x, int y, int w, int h, const uint16_t *rgb565_be)
{
    if (!panel) return ESP_ERR_INVALID_STATE;
    if (!rgb565_be || x < 0 || y < 0 || w < 1 || h < 1 || w > SIDE - x || h > SIDE - y)
        return ESP_ERR_INVALID_ARG;

    esp_err_t err = esp_lcd_panel_draw_bitmap(panel, x, y, x + w, y + h, rgb565_be);
    // IDF's parameter transaction drains queued DMA, even if a later chunk failed.
    // -1 with no payload sends no bytes and lets the caller recycle the buffer.
    esp_err_t done = esp_lcd_panel_io_tx_param(io, -1, NULL, 0);
    return err == ESP_OK ? done : err;
}

void echo_panel_power(bool on)
{
    if (!panel) return;
    // The ST77916 SPI driver lacks a disp_sleep callback. Use its 32-bit QSPI
    // command format for SLPIN/SLPOUT and keep GRAM and the shared I2C bus live.
    if (!on) esp_lcd_panel_disp_on_off(panel, false);
    int command = 0x02000000 | ((on ? 0x11 : 0x10) << 8);
    esp_err_t err = esp_lcd_panel_io_tx_param(io, command, NULL, 0);
    if (err != ESP_OK) ESP_LOGW(tag, "sleep command: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(on ? 120 : 10));
    if (on) esp_lcd_panel_disp_on_off(panel, true);
}
#endif
