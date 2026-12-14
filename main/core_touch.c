#include "core_touch.h"
#include "os_stage.h"
#if DAYLIGHT_STAGE >= 4
#include "arcade.h"
#endif
#include "touch_input.h"

#include <stdlib.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"

enum {
    FT_DOWN = 0, FT_UP = 1, FT_CONTACT = 2, FT_RESERVED = 3, FT6336U_ADDRESS = 0x38,
    FT_FIRST_POINT = 3, FT_SECOND_POINT = 9, FT_REPORT_SIZE = 13,
    FT_INTERRUPT_MODE = 0xa4, FT_TRIGGER_MODE = 1,
};

typedef struct {
    i2c_master_dev_handle_t i2c;
    const uint8_t *check_report;
    lv_point_t last;
    bezel_t bezel;
    uint16_t width, height, pair_ids;
    uint8_t id, previous_event;
    bool tracking, wait_for_clear, bezel_enabled;
} core_touch_t;

typedef struct {
    lv_point_t point;
    uint8_t id, event;
} ft_contact_t;

static ft_contact_t decode_contact(const uint8_t point[4])
{
    return (ft_contact_t){
        .point = {(point[0] & 0x0f) << 8 | point[1], (point[2] & 0x0f) << 8 | point[3]},
        .id = point[2] >> 4, .event = point[0] >> 6,
    };
}

static bool inside_panel(const core_touch_t *touch, lv_point_t point)
{
    return point.x < touch->width && point.y < touch->height;
}

static void cancel_bezel(core_touch_t *touch)
{
    bezel_action_t action = bezel_cancel(&touch->bezel);
    if (action) ui_touch_note_bezel(false, action);
}

static void cancel_contact(lv_indev_t *pointer, core_touch_t *touch)
{
    if (touch->tracking) {
        touch->tracking = false;
#if DAYLIGHT_STAGE >= 4
        arcade_cancel();
#endif
        ui_cancel_touch();
        lv_indev_wait_release(pointer);
    }
    touch->pair_ids = 0;
    cancel_bezel(touch);
    touch->wait_for_clear = true;
}

static void reject_report(lv_indev_t *pointer, core_touch_t *touch)
{
    cancel_contact(pointer, touch);
    ui_touch_note_contacts(NULL, UI_TOUCH_CONTACTS_INVALID);
}

static void read_pair(lv_indev_t *pointer, core_touch_t *touch, ft_contact_t a, ft_contact_t b)
{
    uint16_t ids = (1u << a.id) | (1u << b.id);
    if (a.id == b.id || a.id == 0x0f || b.id == 0x0f ||
        (a.event != FT_DOWN && a.event != FT_CONTACT) || (b.event != FT_DOWN && b.event != FT_CONTACT) ||
        !inside_panel(touch, a.point) || !inside_panel(touch, b.point) ||
        (touch->wait_for_clear && ids != touch->pair_ids) ||
        (touch->tracking && !(ids & (1u << touch->id)))) {
        reject_report(pointer, touch);
        return;
    }
    /* Slot order can change without changing the identities of the pair. */
#if DAYLIGHT_STAGE >= 4
    // A second finger must not release a throw or activate a side control.
    if (touch->tracking) arcade_cancel();
#endif
    touch->pair_ids = ids;
    touch->tracking = false;
    touch->wait_for_clear = true;
    const lv_point_t points[2] = {a.point, b.point};
    ui_touch_note_contacts(points, 2);
}

static void read_touch(lv_indev_t *pointer, lv_indev_data_t *data)
{
    core_touch_t *touch = lv_indev_get_driver_data(pointer);
    data->point = touch->last;
    data->state = LV_INDEV_STATE_RELEASED;

    // Read mode, count, and both contacts in one coherent FT6336U report.
    // The generic FT5x06 reader samples count and coordinates separately and
    // maps invalid counts to a successful empty report, which can end a tap.
    uint8_t address = 0x00, received[FT_REPORT_SIZE];
    const uint8_t *frame = touch->check_report;
    if (!frame) {
        if (i2c_master_transmit_receive(touch->i2c, &address, 1, received, sizeof(received), 20) != ESP_OK) {
            reject_report(pointer, touch);
            return;
        }
        frame = received;
    }
    if ((frame[0] & 0x70) || frame[2] > 2) {
        reject_report(pointer, touch);
        return;
    }
    ft_contact_t first = decode_contact(frame + FT_FIRST_POINT);
    if (touch->bezel.zone) {
        // The strip owns this contact until all fingers lift. Even an invalid
        // report or a second finger can't turn it into a display gesture.
        if (frame[2] == 2 ||
            (frame[2] == 1 && (first.event == FT_RESERVED ||
             (first.event == FT_DOWN && touch->previous_event == FT_CONTACT) ||
             !bezel_matches(&touch->bezel, first.id, first.point.x, first.point.y)))) {
            reject_report(pointer, touch);
            return;
        }
        if (!frame[2] && first.event == FT_UP && first.id != 0x0f &&
            !bezel_matches(&touch->bezel, first.id, first.point.x, first.point.y)) {
            reject_report(pointer, touch);
            return;
        }
        bool pressed = frame[2] && first.event != FT_UP;
        bezel_action_t action = pressed ? bezel_hold(&touch->bezel, lv_tick_get()) : bezel_release(&touch->bezel);
        touch->previous_event = first.event;
        ui_touch_note_contacts(NULL, frame[2]);
        ui_touch_note_bezel(pressed, action);
        touch->wait_for_clear = frame[2] != 0;
        return;
    }
    if (frame[2] == 2) {
        read_pair(pointer, touch, first, decode_contact(frame + FT_SECOND_POINT));
        return;
    }

    uint8_t event = first.event, id = first.id;
    lv_point_t point = first.point;
    bool inside = inside_panel(touch, point);
    touch->pair_ids = 0;
    if (frame[2] == 0) {
        // Some reports retain a valid final lift coordinate. Idle point
        // registers can also be stale or 0xff. Never jump to an idle value.
        if (touch->tracking && event == FT_UP && id != 0x0f) {
            if (id == touch->id && inside) data->point = touch->last = point;
            else cancel_contact(pointer, touch);
        }
        touch->tracking = false;
        touch->wait_for_clear = false;
        ui_touch_note_contacts(NULL, 0);
        return;
    }
    if (touch->wait_for_clear) {
        ui_touch_note_contacts(NULL, 1);
        return;
    }
    if (!inside && !touch->tracking && touch->bezel_enabled && (event == FT_DOWN || event == FT_CONTACT) &&
        bezel_begin(&touch->bezel, id, point.x, point.y, lv_tick_get())) {
        touch->previous_event = event;
        ui_touch_note_contacts(NULL, 1);
        ui_touch_note_bezel(true, BEZEL_NONE);
        return;
    }
    if (!inside || id == 0x0f || event == FT_RESERVED ||
        (touch->tracking && (id != touch->id || (touch->previous_event == FT_CONTACT && event == FT_DOWN)))) {
        reject_report(pointer, touch);
        return;
    }
    ui_touch_note_contacts(NULL, 1);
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
    if (touch->tracking || touch->pair_ids || touch->bezel.zone) cancel_contact(pointer, touch);
}

void daylight_check_touch_contacts(lv_indev_t *pointer, const lv_point_t points[2], unsigned count)
{
    core_touch_t *touch = lv_indev_get_driver_data(pointer);
    uint8_t frame[FT_REPORT_SIZE] = {0};
    frame[2] = count;
    for (unsigned i = 0; i < count && i < 2; ++i) {
        uint8_t *point = frame + (i ? FT_SECOND_POINT : FT_FIRST_POINT);
        point[0] = (FT_CONTACT << 6) | ((unsigned)points[i].x >> 8);
        point[1] = points[i].x;
        point[2] = (i << 4) | ((unsigned)points[i].y >> 8);
        point[3] = points[i].y;
    }
    touch->check_report = frame;
    lv_indev_read(pointer);
    touch->check_report = NULL;
}

static void delete_touch(lv_event_t *event)
{
    core_touch_t *touch = lv_event_get_user_data(event);
    cancel_bezel(touch);
    i2c_master_bus_rm_device(touch->i2c);
    free(touch);
}

lv_indev_t *daylight_add_touch(lv_display_t *display, esp_lcd_touch_handle_t handle, bool bezel)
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
    if (bezel) {
        // Polling still works in trigger mode and remains the IRQ fallback.
        const uint8_t trigger[] = {FT_INTERRUPT_MODE, FT_TRIGGER_MODE};
        i2c_master_transmit(touch->i2c, trigger, sizeof(trigger), 40);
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
    touch->bezel_enabled = bezel && touch->width == 320 && touch->height == 240;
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
