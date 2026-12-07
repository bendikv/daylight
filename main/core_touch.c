#include "core_touch.h"
#include "touch_input.h"

#include <stdlib.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"

enum { FT_DOWN = 0, FT_UP = 1, FT_CONTACT = 2, FT_RESERVED = 3, FT6336U_ADDRESS = 0x38 };

typedef struct {
    i2c_master_dev_handle_t i2c;
    lv_point_t last;
    uint16_t width, height;
    uint8_t id, previous_event;
    bool tracking, wait_for_clear;
} core_touch_t;

static void cancel_contact(lv_indev_t *pointer, core_touch_t *touch)
{
    if (touch->tracking) {
        touch->tracking = false;
        ui_cancel_touch();
        lv_indev_wait_release(pointer);
    }
    touch->wait_for_clear = true;
}

static void read_touch(lv_indev_t *pointer, lv_indev_data_t *data)
{
    core_touch_t *touch = lv_indev_get_driver_data(pointer);
    data->point = touch->last;
    data->state = LV_INDEV_STATE_RELEASED;

    // Read mode, count, event, ID and coordinates in one FT6336U report.
    // The generic FT5x06 reader samples count and coordinates separately and
    // maps invalid counts to a successful empty report, which can end a tap.
    uint8_t address = 0x00, frame[7];
    if (i2c_master_transmit_receive(touch->i2c, &address, 1, frame, sizeof(frame), 20) != ESP_OK ||
        (frame[0] & 0x70) || frame[2] > 1) {
        cancel_contact(pointer, touch);
        return;
    }

    uint8_t event = frame[3] >> 6, id = frame[5] >> 4;
    lv_point_t point = {
        .x = ((frame[3] & 0x0f) << 8) | frame[4],
        .y = ((frame[5] & 0x0f) << 8) | frame[6],
    };
    bool inside = point.x < touch->width && point.y < touch->height;
    if (frame[2] == 0) {
        // Some reports retain a valid final lift coordinate. Idle point
        // registers can also be stale or 0xff. Never jump to an idle value.
        if (touch->tracking && event == FT_UP && id != 0x0f) {
            if (id == touch->id && inside) data->point = touch->last = point;
            else cancel_contact(pointer, touch);
        }
        touch->tracking = false;
        touch->wait_for_clear = false;
        return;
    }
    if (touch->wait_for_clear) return;
    if (!inside || id == 0x0f || event == FT_RESERVED ||
        (touch->tracking && (id != touch->id || (touch->previous_event == FT_CONTACT && event == FT_DOWN)))) {
        cancel_contact(pointer, touch);
        return;
    }
    if (event == FT_UP) {
        if (touch->tracking) data->point = touch->last = point;
        touch->tracking = false;
        touch->wait_for_clear = true;
        return;
    }
    touch->tracking = true;
    touch->id = id;
    touch->previous_event = event;
    data->point = touch->last = point;
    data->state = LV_INDEV_STATE_PRESSED;
}

static void reset_touch(lv_event_t *event)
{
    lv_indev_t *pointer = lv_event_get_current_target(event);
    core_touch_t *touch = lv_indev_get_driver_data(pointer);
    if (touch->tracking) cancel_contact(pointer, touch);
}

static void delete_touch(lv_event_t *event)
{
    core_touch_t *touch = lv_event_get_user_data(event);
    i2c_master_bus_rm_device(touch->i2c);
    free(touch);
}

lv_indev_t *daylight_add_touch(lv_display_t *display, esp_lcd_touch_handle_t handle)
{
    if (!display || !handle) return NULL;
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK) return NULL;
    core_touch_t *touch = calloc(1, sizeof(*touch));
    if (!touch) return NULL;
    // The BSP's panel I/O uses an infinite I²C timeout. An additional handle
    // on the same serialized bus bounds an input read while the UI holds its lock.
    const i2c_device_config_t cfg = {
        .device_address = FT6336U_ADDRESS,
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz = CONFIG_BSP_I2C_CLK_SPEED_HZ,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &touch->i2c) != ESP_OK) {
        free(touch);
        return NULL;
    }
    lv_indev_t *pointer = lv_indev_create();
    if (!pointer || !lv_indev_get_read_timer(pointer)) {
        if (pointer) lv_indev_delete(pointer);
        i2c_master_bus_rm_device(touch->i2c);
        free(touch);
        return NULL;
    }
    // The CoreS3 BSP's native coordinate system is 320×240 without mirroring.
    touch->width = handle->config.x_max;
    touch->height = handle->config.y_max;
    touch->wait_for_clear = true;
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_mode(pointer, LV_INDEV_MODE_TIMER);
    lv_indev_set_display(pointer, display);
    lv_indev_set_driver_data(pointer, touch);
    lv_indev_set_read_cb(pointer, read_touch);
    lv_indev_add_event_cb(pointer, reset_touch, LV_EVENT_INDEV_RESET, NULL);
    lv_indev_add_event_cb(pointer, delete_touch, LV_EVENT_DELETE, touch);
    return pointer;
}
