#include "io_wake.h"

#include "board.h"
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "sd_card.h"
#include <stdatomic.h>

enum {
    CARD_SW = 1u << 4, TOUCH_INT = 1u << 2,
    AW_DIRECTION1 = 0x05, AW_INT0 = 0x06, AW_INT1 = 0x07, AW_MODE1 = 0x13,
};
static const gpio_num_t signal_pin = GPIO_NUM_21;
static i2c_master_dev_handle_t expander;
static void (*notify)(BaseType_t *);
static atomic_bool active, pending, touch_seen;
static atomic_uint events;
static uint8_t prior_card, mask0, mask1;
static unsigned failures;
static bool retry;

void io_wake_bind(i2c_master_dev_handle_t port) { expander = port; }
bool io_wake_active(void) { return atomic_load(&active); }
bool io_wake_touch_seen(void) { return io_wake_active() && atomic_load(&touch_seen); }
uint32_t io_wake_events(void) { return atomic_load(&events); }

static bool read(uint8_t reg, uint8_t *value)
{
    return i2c_master_transmit_receive(expander, &reg, 1, value, 1, 40) == ESP_OK;
}

static bool write(uint8_t reg, uint8_t value)
{
    uint8_t bytes[] = {reg, value};
    return i2c_master_transmit(expander, bytes, sizeof(bytes), 40) == ESP_OK;
}

static void restore_masks(void)
{
    board_pin_lock();
    write(AW_INT0, mask0);
    write(AW_INT1, mask1);
    board_pin_unlock();
}

static void interrupt(void *unused)
{
    (void)unused;
    /* INTN remains low until both AW9523B input registers are read. */
    gpio_intr_disable(signal_pin);
    atomic_store(&pending, true);
    BaseType_t should_yield = pdFALSE;
    notify(&should_yield);
    if (should_yield) portYIELD_FROM_ISR();
}

void io_wake_init(void (*notify_from_isr)(BaseType_t *yield))
{
    if (!expander || !notify_from_isr || !board_is_cores3se() || io_wake_active()) return;
    const gpio_config_t pin = {
        .pin_bit_mask = 1ULL << signal_pin, .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&pin) != ESP_OK) return;
    board_pin_lock();
    uint8_t mode, direction, ignored;
    bool saved = read(AW_INT0, &mask0) && read(AW_INT1, &mask1);
    // The BSP configures reset and output latches, but AW9523B pins start as
    // outputs. P1.2 must be a GPIO input to assert INTN on touch transitions.
    bool input = read(AW_MODE1, &mode) && read(AW_DIRECTION1, &direction) &&
                 write(AW_DIRECTION1, direction | TOUCH_INT) && write(AW_MODE1, mode | TOUCH_INT);
    /* This driver services these two sources. Keep other expander inputs
       masked rather than waking for the audio codec or floating pins. */
    bool set = saved && input && write(AW_INT0, (uint8_t)~CARD_SW) && write(AW_INT1, (uint8_t)~TOUCH_INT) &&
               read(0, &prior_card) && read(1, &ignored);
    board_pin_unlock();
    if (!set) {
        if (saved) restore_masks();
        return;
    }
    prior_card &= CARD_SW;
    notify = notify_from_isr;
    failures = 0;
    retry = false;
    atomic_store(&pending, false);
    atomic_store(&touch_seen, false);
    esp_err_t service = gpio_install_isr_service(0);
    if ((service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
        gpio_wakeup_enable(signal_pin, GPIO_INTR_LOW_LEVEL) != ESP_OK ||
        esp_sleep_enable_gpio_wakeup() != ESP_OK || gpio_isr_handler_add(signal_pin, interrupt, NULL) != ESP_OK) {
        gpio_wakeup_disable(signal_pin);
        restore_masks();
        return;
    }
    atomic_store(&active, true);
}

void io_wake_stop(void)
{
    if (!atomic_exchange(&active, false)) return;
    gpio_isr_handler_remove(signal_pin);
    gpio_wakeup_disable(signal_pin);
    restore_masks();
}

bool io_wake_service(void)
{
    if (!io_wake_active()) return false;
    if (!atomic_exchange(&pending, false) && !retry && gpio_get_level(signal_pin)) return false;
    uint8_t card, touch;
    bool read_inputs = read(0, &card) && read(1, &touch);
    if (read_inputs) {
        card &= CARD_SW;
        if (card != prior_card) sd_card_detect_event();
    }
    if (!read_inputs || !gpio_get_level(signal_pin) || gpio_intr_enable(signal_pin) != ESP_OK) {
        /* A read can clear INTN and still fail. Keep retrying with the line
           high so a transient failure cannot leave the ISR disabled. */
        retry = true;
        if (read_inputs) prior_card = card;
        if (++failures >= 3) io_wake_stop();
        return false;
    }
    failures = 0;
    if (!retry && card == prior_card) atomic_store(&touch_seen, true);
    retry = false;
    prior_card = card;
    atomic_fetch_add(&events, 1);
    return true;
}
