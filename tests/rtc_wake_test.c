#include "rtc_wake.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct rtc_test { uint8_t register_bytes[16]; bool lose_alarm_write, lose_enabled_read; };

int i2c_master_transmit_receive(i2c_master_dev_handle_t dev, const uint8_t *reg, size_t address_size,
                                uint8_t *data, size_t count, int timeout)
{
    assert(timeout > 0 && address_size == 1 && *reg + count <= sizeof(dev->register_bytes));
    if (*reg == 1 && dev->lose_enabled_read && (dev->register_bytes[1] & 2)) {
        dev->lose_enabled_read = false;
        return -1;
    }
    memcpy(data, dev->register_bytes + *reg, count);
    return ESP_OK;
}

int i2c_master_transmit(i2c_master_dev_handle_t dev, const uint8_t *data, size_t count, int timeout)
{
    assert(timeout > 0 && count > 1 && data[0] + count - 1 <= sizeof(dev->register_bytes));
    if (data[0] == 1) {
        assert(count == 2);
        /* Writing a one keeps AF/TF exactly as they were. */
        dev->register_bytes[1] = (data[1] & ~12u) | (data[1] & dev->register_bytes[1] & 12u);
    } else if (!dev->lose_alarm_write) {
        memcpy(dev->register_bytes + data[0], data + 1, count - 1);
    }
    return ESP_OK;
}

int main(void)
{
    struct rtc_test dev = {0};
    rtc_wake_bind(&dev);
    const int64_t next = 1797226500; /* Monday 14 December 2026 05:35 local. */
    const int64_t now = next - 3 * 86400;
    assert(!rtc_wake_arm(now, now));
    assert(!rtc_wake_arm(now, next + 1));
    dev.register_bytes[1] = 0x15; /* a separate timer is enabled */
    assert(!rtc_wake_arm(now, next) && dev.register_bytes[1] == 0x15);
    dev.register_bytes[1] = 0x14; /* pulse mode and a timer flag are preserved */
    assert(rtc_wake_arm(now, next));
    assert(dev.register_bytes[1] == 0x16);
    assert(!memcmp(dev.register_bytes + 9, (uint8_t[]){0x35, 0x05, 0x14, 0x80}, 4));
    bool fired;
    dev.register_bytes[1] |= 8;
    assert(rtc_wake_disarm(&fired) && fired && dev.register_bytes[1] == 0x14);
    assert(rtc_wake_disarm(&fired) && !fired);

    dev.lose_alarm_write = true;
    assert(!rtc_wake_arm(now, next + 3600) && dev.register_bytes[1] == 0x14);
    dev.lose_alarm_write = false;
    dev.lose_enabled_read = true;
    assert(!rtc_wake_arm(now, next) && dev.register_bytes[1] == 0x14);
    puts("BM8563 calendar programming, flags, and failed readback passed.");
}
