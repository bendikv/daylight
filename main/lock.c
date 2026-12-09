#include "lock.h"
#include "lang.h"
#include "kit.h"
#include "pixel_font.h"
#include "settings.h"
#include "touch_input.h"
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#include "mbedtls/sha256.h"
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <stdlib.h>
#else
#include <openssl/evp.h>
#include <stdlib.h>
#endif

/* What is kept of a PIN: SHA-256 over the salt and the PIN, fed back through
   itself ROUNDS times. With at most eight digits no hash keeps a PIN from
   someone who can read the flash and try them all; this keeps the PIN itself
   out of the flash, and a wrong try on the device costs a tenth of a second. */
enum { ROUNDS = 2000, SALT = 16, HASH = 32 };
typedef struct { uint8_t version, length, salt[SALT], hash[HASH]; } stored_t;
static const char AREA[] = "dl_lock", PIN_KEY[] = "pin_v1", FAILS_KEY[] = "fails_v1";

enum { KEYS = 12, ERASE = 9, ZERO = 10, COLUMN = 100, ROW = 48, KEY_W = 96, KEY_H = 44, PAD_X = 12, PAD_Y = 44 };

static struct {
    bool loaded, set, scratch, locked, wrong;
    stored_t pin;
    uint8_t failed;
    uint32_t wait_from, wait_ms;
    lv_obj_t *root, *pad, *dots, *caption, *clock, *power;
    lv_timer_t *timer;
    char typed[LOCK_PIN_MOST + 1];
    uint8_t count;
    int8_t held;
} lock = {.held = -1};

static void sha256(const uint8_t *data, size_t size, uint8_t out[HASH])
{
#ifdef ESP_PLATFORM
    mbedtls_sha256(data, size, out, 0);
#elif defined(__APPLE__)
    CC_SHA256(data, (CC_LONG)size, out);
#else
    EVP_Digest(data, size, out, NULL, EVP_sha256(), NULL);
#endif
}
static void wipe(void *memory, size_t size)
{
    volatile uint8_t *byte = memory;
    while (size--) *byte++ = 0;
}
static void derive(const char *pin, size_t length, const uint8_t salt[SALT], uint8_t out[HASH])
{
    uint8_t block[HASH + SALT + LOCK_PIN_MOST];
    memcpy(block + HASH, salt, SALT);
    memcpy(block + HASH + SALT, pin, length);
    sha256(block + HASH, SALT + length, out);
    for (int round = 1; round < ROUNDS; ++round) {
        memcpy(block, out, HASH);
        sha256(block, HASH + SALT + length, out);
    }
    wipe(block, sizeof(block));
}
static unsigned wait_after(unsigned failed)
{
    static const uint16_t seconds[] = {30, 60, 120, 300, 900};
    if (failed < LOCK_FREE_TRIES) return 0;
    unsigned step = failed - LOCK_FREE_TRIES;
    return seconds[step < 4 ? step : 4];
}
static void start_wait(void)
{
    lock.wait_ms = wait_after(lock.failed) * 1000u;
    lock.wait_from = lv_tick_get();
}
static void load(void)
{
    if (lock.loaded) return;
    lock.loaded = true;
    stored_t kept;
    lock.set = settings_read(AREA, PIN_KEY, &kept, sizeof(kept)) && kept.version == 1 && kept.length >= LOCK_PIN_LEAST &&
               kept.length <= LOCK_PIN_MOST;
    if (!lock.set) return;
    lock.pin = kept;
    int32_t failed = settings_int(AREA, FAILS_KEY, 0);
    lock.failed = (uint8_t)(failed < 0 ? 0 : failed > 250 ? 250 : failed);
    /* A restart does not shorten a wait: it begins again. */
    start_wait();
}
static void keep_failed(void)
{
    if (lock.scratch) return;
    if (lock.failed) settings_set_int(AREA, FAILS_KEY, lock.failed);
    else settings_erase(AREA, FAILS_KEY);
    settings_flush();
}

bool lock_enabled(void)
{
    load();
    return lock.set;
}
bool lock_pin_ok(const char *pin)
{
    size_t length = pin ? strlen(pin) : 0;
    if (length < LOCK_PIN_LEAST || length > LOCK_PIN_MOST) return false;
    for (size_t i = 0; i < length; ++i)
        if (pin[i] < '0' || pin[i] > '9') return false;
    return true;
}
static bool set_pin(const char *pin, bool scratch)
{
    load();
    if (!lock_pin_ok(pin)) return false;
    stored_t next = {.version = 1, .length = (uint8_t)strlen(pin)};
#ifdef ESP_PLATFORM
    esp_fill_random(next.salt, SALT);
#else
    for (int i = 0; i < SALT; ++i) next.salt[i] = (uint8_t)rand();
#endif
    derive(pin, next.length, next.salt, next.hash);
    if (!scratch && !(settings_write(AREA, PIN_KEY, &next, sizeof(next)) && settings_flush())) return false;
    lock.pin = next;
    lock.set = true;
    lock.scratch = scratch;
    lock.failed = 0;
    lock.wait_ms = 0;
    if (!scratch) settings_erase(AREA, FAILS_KEY);
    return true;
}
bool lock_set(const char *pin) { return set_pin(pin, false); }
unsigned lock_wait_s(void)
{
    if (!lock.wait_ms) return 0;
    uint32_t spent = lv_tick_elaps(lock.wait_from);
    if (spent >= lock.wait_ms) {
        lock.wait_ms = 0;
        return 0;
    }
    return (lock.wait_ms - spent + 999) / 1000;
}
lock_answer_t lock_try(const char *pin)
{
    load();
    if (!lock.set) return LOCK_RIGHT;
    if (lock_wait_s()) return LOCK_WAIT;
    bool right = false;
    if (lock_pin_ok(pin) && strlen(pin) == lock.pin.length) {
        uint8_t hash[HASH], differs = 0;
        derive(pin, lock.pin.length, lock.pin.salt, hash);
        for (int i = 0; i < HASH; ++i) differs |= (uint8_t)(hash[i] ^ lock.pin.hash[i]);
        wipe(hash, sizeof(hash));
        right = !differs;
    }
    if (right) {
        if (lock.failed) {
            lock.failed = 0;
            keep_failed();
        }
        return LOCK_RIGHT;
    }
    if (lock.failed < 250) ++lock.failed;
    keep_failed();
    start_wait();
    return LOCK_WRONG;
}

/* ---- the lock screen ---- */
static void release(void)
{
    lock.locked = false;
    wipe(lock.typed, sizeof(lock.typed));
    lock.count = 0;
    lock.held = -1;
    lock.wrong = false;
    if (lock.timer) lv_timer_delete(lock.timer);
    lock.timer = NULL;
    if (lock.root) {
        /* Usually called from a touch on the pad itself. */
        lv_obj_add_flag(lock.root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete_async(lock.root);
    }
    lock.root = lock.pad = lock.dots = lock.caption = lock.clock = lock.power = NULL;
    lv_display_trigger_activity(NULL);
}
void lock_clear(void)
{
    load();
    if (!lock.scratch) {
        settings_erase(AREA, PIN_KEY);
        settings_erase(AREA, FAILS_KEY);
        settings_flush();
    }
    wipe(&lock.pin, sizeof(lock.pin));
    lock.set = lock.scratch = false;
    lock.failed = 0;
    lock.wait_ms = 0;
    if (lock.locked) release();
}
bool lock_locked(void) { return lock.locked; }

static void say(void)
{
    if (!lock.caption) return;
    unsigned wait = lock_wait_s();
    char text[96];
    if (wait >= 60) snprintf(text, sizeof(text), tr("Wrong PIN. Wait %u:%02u"), wait / 60, wait % 60);
    else if (wait) snprintf(text, sizeof(text), tr("Wrong PIN. Wait %u s"), wait);
    else snprintf(text, sizeof(text), "%s", lock.wrong ? tr("Wrong PIN") : tr("Enter PIN"));
    if (strcmp(lv_label_get_text(lock.caption), text)) lv_label_set_text(lock.caption, text);
    lv_obj_set_style_text_color(lock.caption, lv_color_hex(lock.wrong || wait ? KIT_YELLOW : KIT_MUTED), 0);
    lv_obj_align(lock.caption, LV_ALIGN_TOP_MID, 0, 7);
}
static void count_down(lv_timer_t *timer)
{
    bool waiting = lock_wait_s() != 0;
    /* When the wait is over the screen asks again, as if nothing had been typed. */
    if (!waiting) lock.wrong = false;
    say();
    if (waiting) return;
    lv_timer_pause(timer);
    if (lock.pad) lv_obj_invalidate(lock.pad);
}
static void block(lv_layer_t *layer, int x, int y, int w, int h, int color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex((uint32_t)color);
    dsc.bg_opa = LV_OPA_COVER;
    lv_area_t area = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &dsc, &area);
}
static lv_area_t key_area(int key)
{
    lv_area_t box;
    lv_obj_get_coords(lock.pad, &box);
    int x = box.x1 + PAD_X + key % 3 * COLUMN, y = box.y1 + 2 + key / 3 * ROW;
    return (lv_area_t){x, y, x + KEY_W - 1, y + KEY_H - 1};
}
static char key_digit(int key) { return key < 9 ? (char)('1' + key) : key == ZERO ? '0' : 0; }
static void draw_pad(lv_event_t *event)
{
    /* The same Erase as the keyboard's, seven cells of two pixels. */
    static const uint8_t erase[7] = {0x00, 0x1f, 0x29, 0x45, 0x29, 0x1f, 0x00};
    lv_layer_t *layer = lv_event_get_layer(event);
    const bool waiting = lock_wait_s() != 0;
    for (int key = 0; key < KEYS - 1; ++key) {
        lv_area_t a = key_area(key);
        const bool down = key == lock.held, command = key == ERASE;
        int fill = command ? KIT_PANEL : KIT_RAISED, ink = command ? KIT_MUTED : KIT_PAPER, edge = command ? KIT_RAISED : KIT_LINE;
        if (waiting) fill = KIT_PANEL, ink = KIT_LINE, edge = KIT_RAISED;
        if (down) fill = KIT_YELLOW, ink = KIT_INK, edge = KIT_YELLOW;
        block(layer, a.x1, a.y1, KEY_W, KEY_H, fill);
        block(layer, a.x1, a.y2 - 1, KEY_W, 2, edge);
        if (command) {
            int left = a.x1 + KEY_W / 2 - 7, top = a.y1 + (KEY_H - 2) / 2 - 7;
            for (int r = 0; r < 7; ++r)
                for (int c = 0; c < 7; ++c)
                    if (erase[r] & (0x40 >> c)) block(layer, left + 2 * c, top + 2 * r, 2, 2, ink);
            continue;
        }
        char text[2] = {key_digit(key), 0};
        lv_point_t size;
        lv_text_get_size(&size, text, &day_pixel_title, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_draw_label_dsc_t dsc;
        lv_draw_label_dsc_init(&dsc);
        dsc.text = text;
        dsc.text_local = 1;
        dsc.font = &day_pixel_title;
        dsc.color = lv_color_hex((uint32_t)ink);
        lv_area_t at;
        at.x1 = a.x1 + (KEY_W - size.x) / 2 + 1;
        at.y1 = a.y1 + (KEY_H - 2 - size.y) / 2 + 1;
        at.x2 = at.x1 + size.x;
        at.y2 = at.y1 + size.y;
        lv_draw_label(layer, &dsc, &at);
    }
}
/* One square for each digit of the PIN, filled as they are typed. */
static void draw_dots(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t box;
    lv_obj_get_coords(lock.dots, &box);
    const int n = lock.pin.length, pitch = 14, left = box.x1 + (box.x2 - box.x1 + 1 - (n * pitch - 6)) / 2;
    for (int i = 0; i < n; ++i) {
        int x = left + i * pitch;
        if (i < lock.count) block(layer, x, box.y1, 8, 8, lock.wrong ? KIT_YELLOW : KIT_PAPER);
        else {
            block(layer, x, box.y1, 8, 8, KIT_LINE);
            block(layer, x + 2, box.y1 + 2, 4, 4, KIT_INK);
        }
    }
}
static int key_at(lv_point_t point)
{
    lv_area_t box;
    lv_obj_get_coords(lock.pad, &box);
    int column = (point.x - box.x1 - PAD_X + (COLUMN - KEY_W) / 2) / COLUMN, row = (point.y - box.y1) / ROW;
    if (point.y < box.y1 - 12) return -1;
    if (column < 0) column = 0;
    if (column > 2) column = 2;
    if (row < 0) row = 0;
    if (row > 3) row = 3;
    int key = row * 3 + column;
    return key == KEYS - 1 ? -1 : key;
}
static void hold(int key)
{
    if (key == lock.held) return;
    lock.held = (int8_t)key;
    lv_obj_invalidate(lock.pad);
}
static void press(int key)
{
    if (key == ERASE) {
        if (lock.count) lock.typed[--lock.count] = 0;
    } else if (lock.count < lock.pin.length) {
        lock.typed[lock.count++] = key_digit(key);
        lock.typed[lock.count] = 0;
    }
    lock.wrong = false;
    if (lock.count == lock.pin.length) {
        lock_answer_t answer = lock_try(lock.typed);
        wipe(lock.typed, sizeof(lock.typed));
        lock.count = 0;
        if (answer == LOCK_RIGHT) {
            release(); /* the screen is going: nothing after this */
            return;
        }
        lock.wrong = true;
        if (lock_wait_s() && lock.timer) lv_timer_resume(lock.timer);
    }
    say();
    lv_obj_invalidate(lock.dots);
    lv_obj_invalidate(lock.pad);
}
static void touched(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_indev_t *pointer = lv_indev_active();
    lv_point_t point = {0, 0};
    if (pointer) lv_indev_get_point(pointer, &point);
    if (!lock.pad) return;
    if (lock_wait_s()) {
        hold(-1);
        return;
    }
    /* As on the keyboard: a key is typed when the finger lifts, so a slide
       to the neighbour corrects a miss and a slide up off the keys cancels. */
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) hold(key_at(point));
    else if (code == LV_EVENT_RELEASED) {
        int key = lock.held;
        hold(-1);
        if (key >= 0) press(key);
    } else hold(-1);
}

void lock_engage(void)
{
    load();
    if (!lock.set || lock.locked) return;
    lv_obj_t *root = kit_box(lv_layer_top(), 0, 0, 320, 240, KIT_INK);
    if (!root) return;
    lock.root = root;
    lock.locked = true;
    lock.count = 0;
    lock.held = -1;
    lock.wrong = false;
    /* Nothing under the lock may be touched or stroked through it. */
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lock.clock = kit_label(root, 12, 9, "", &day_pixel_title, KIT_PAPER);
    lock.power = kit_label(root, 0, 0, "", &day_pixel_small, KIT_MUTED);
    lock.caption = kit_label(root, 0, 0, "", &day_pixel_small, KIT_MUTED);
    lock.dots = kit_box(root, 90, 25, 140, 8, KIT_INK);
    lock.pad = kit_box(root, 0, PAD_Y, 320, 240 - PAD_Y, KIT_INK);
    lock.timer = lv_timer_create(count_down, 500, NULL);
    if (!lock.clock || !lock.power || !lock.caption || !lock.dots || !lock.pad || !lock.timer) {
        /* Not enough memory to draw it: the plain cover stays, and a restart asks again. */
        return;
    }
    if (!lock_wait_s()) lv_timer_pause(lock.timer);
    lv_obj_add_event_cb(lock.dots, draw_dots, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(lock.pad, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(lock.pad, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(lock.pad, draw_pad, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(lock.pad, touched, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(lock.pad, touched, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(lock.pad, touched, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(lock.pad, touched, LV_EVENT_PRESS_LOST, NULL);
    say();
}
lock_answer_t lock_open(const char *pin)
{
    lock_answer_t answer = lock_try(pin);
    /* A check's PIN does not outlive the unlock it was set for. */
    if (answer == LOCK_RIGHT && lock.scratch) lock_clear();
    else if (answer == LOCK_RIGHT && lock.locked) release();
    else if (lock.locked && lock.pad) {
        lock.wrong = answer == LOCK_WRONG || lock.wrong;
        if (lock_wait_s() && lock.timer) lv_timer_resume(lock.timer);
        say();
        lv_obj_invalidate(lock.pad);
    }
    return answer;
}
void lock_refresh(bool clock_valid, int hour, int minute, int percent)
{
    if (!lock.locked || !lock.clock || !lock.power) return;
    char text[16];
    if (clock_valid) snprintf(text, sizeof(text), "%02d:%02d", hour, minute);
    else snprintf(text, sizeof(text), "--:--");
    if (strcmp(lv_label_get_text(lock.clock), text)) lv_label_set_text(lock.clock, text);
    if (percent >= 0) snprintf(text, sizeof(text), "%d%%", percent);
    else text[0] = 0;
    if (strcmp(lv_label_get_text(lock.power), text)) lv_label_set_text(lock.power, text);
    lv_obj_align(lock.power, LV_ALIGN_TOP_RIGHT, -12, 14);
}
bool lock_key_point(char key, lv_point_t *centre)
{
    if (!lock.locked || !lock.pad) return false;
    int index = key == 'x' ? ERASE : key == '0' ? ZERO : key >= '1' && key <= '9' ? key - '1' : -1;
    if (index < 0) return false;
    lv_obj_update_layout(lock.root);
    lv_area_t area = key_area(index);
    centre->x = (area.x1 + area.x2) / 2;
    centre->y = (area.y1 + area.y2) / 2;
    return true;
}

/* ---- checks ---- */
bool lock_selftest(char *message, size_t capacity)
{
    /* The owner's PIN, count and wait are put back at the end. The lock
       screen is not touched. */
    const bool loaded = (load(), lock.loaded), set = lock.set, scratch = lock.scratch;
    const stored_t pin = lock.pin;
    const uint8_t failed = lock.failed;
    const uint32_t wait_from = lock.wait_from, wait_ms = lock.wait_ms;
    const char *wrong = NULL;
    uint8_t known[HASH];
    static const uint8_t abc[4] = {0xba, 0x78, 0x16, 0xbf};
    sha256((const uint8_t *)"abc", 3, known);
    if (memcmp(known, abc, sizeof(abc))) wrong = "SHA-256 gives the wrong answer";
    else if (lock_pin_ok("123") || lock_pin_ok("123456789") || lock_pin_ok("12a4") || lock_pin_ok("") || lock_pin_ok(NULL) ||
             !lock_pin_ok("0000") || !lock_pin_ok("12345678"))
        wrong = "A PIN is 4 to 8 digits";
    else if (wait_after(4) || wait_after(5) != 30 || wait_after(6) != 60 || wait_after(8) != 300 || wait_after(9) != 900 ||
             wait_after(200) != 900)
        wrong = "The waits after wrong tries are not as written";
    else {
        lock.set = false;
        lock.wait_ms = 0;
        if (lock_try("anything") != LOCK_RIGHT) wrong = "Without a PIN nothing is asked";
        else if (set_pin("12a4", true) || !set_pin("2580", true) || !lock.set) wrong = "A PIN could not be set";
        else if (!memcmp(lock.pin.hash, "2580", 4) || lock.pin.length != 4) wrong = "The PIN itself is kept";
        else if (lock_try("2581") != LOCK_WRONG || lock_try("258") != LOCK_WRONG || lock_try("25800") != LOCK_WRONG ||
                 lock.failed != 3 || lock_wait_s())
            wrong = "A wrong PIN was not counted";
        else if (lock_try("2580") != LOCK_RIGHT || lock.failed) wrong = "The right PIN was refused";
        else {
            for (int i = 0; i < LOCK_FREE_TRIES && !wrong; ++i)
                if (lock_try("0000") != LOCK_WRONG) wrong = "Five wrong tries are free";
            if (!wrong && (lock_wait_s() != 30 || lock_try("2580") != LOCK_WAIT || lock.failed != LOCK_FREE_TRIES))
                wrong = "The sixth try has to wait";
            if (!wrong) {
                /* The wait runs out; the right PIN then opens and clears the count. */
                lock.wait_from = lv_tick_get() - lock.wait_ms;
                if (lock_wait_s() || lock_try("2580") != LOCK_RIGHT || lock.failed) wrong = "The wait did not end";
            }
        }
    }
    lock.loaded = loaded, lock.set = set, lock.scratch = scratch, lock.pin = pin, lock.failed = failed;
    lock.wait_from = wait_from, lock.wait_ms = wait_ms;
    if (wrong) snprintf(message, capacity, "%s", wrong);
    return !wrong;
}

static lv_indev_t *installed_pointer(void)
{
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev))
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) return indev;
    return NULL;
}
static uint32_t hash_ms; /* what working out one PIN takes on this processor */
bool lock_devicecheck_begin(char *message, size_t capacity)
{
    if (lock_enabled()) {
        snprintf(message, capacity, "lock skipped: a PIN is set, and the check does not touch it");
        return false;
    }
    uint32_t began = lv_tick_get();
    if (!set_pin("2580", true)) {
        snprintf(message, capacity, "The lock did not take a PIN");
        return false;
    }
    hash_ms = lv_tick_elaps(began);
    return true;
}
static bool strike(lv_indev_t *pointer, char key)
{
    lv_point_t at;
    return lock_key_point(key, &at) && ui_check_pointer_stroke(pointer, at, at);
}
bool lock_devicecheck_finish(char *message, size_t capacity)
{
    lv_indev_t *pointer = installed_pointer();
    bool mine = lock.set && lock.scratch, shown = mine && lock.locked && lock.pad, wrong = false, erased = false, right = false;
    if (shown && pointer && ui_check_pointer_idle(pointer)) {
        /* A wrong PIN keeps it shut and is counted; Erase takes a digit back;
           the right PIN opens it. */
        wrong = strike(pointer, '1') && strike(pointer, '1') && strike(pointer, '1') && strike(pointer, '1') && lock.locked &&
                lock.failed == 1;
        erased = wrong && strike(pointer, '2') && strike(pointer, '9') && strike(pointer, 'x') && lock.count == 1;
        right = erased && strike(pointer, '5') && strike(pointer, '8') && strike(pointer, '0') && !lock.locked;
    }
    if (mine) lock_clear();
    snprintf(message, capacity, "lock shown=%d wrong=%d erase=%d right=%d hash_ms=%u", shown, wrong, erased, right,
             (unsigned)hash_ms);
    return shown && wrong && erased && right && !lock.set && !lock.locked;
}
