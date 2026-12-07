#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#else
#include <pthread.h>
#endif

enum { QUIET_MS = 1500, TRIES = 3 };
typedef struct entry {
    struct entry *next;
    char area[16], key[16];
    bool integer, erase;
    uint8_t tries;
    uint64_t changed_ms;
    size_t size;
    uint8_t data[];
} entry_t;
static entry_t *waiting;

#ifdef ESP_PLATFORM
static SemaphoreHandle_t guard;
static void lock(void) { if (guard) xSemaphoreTake(guard, portMAX_DELAY); }
static void unlock(void) { if (guard) xSemaphoreGive(guard); }
static uint64_t now_ms(void) { return (uint64_t)esp_timer_get_time() / 1000; }
#else
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static void lock(void) { pthread_mutex_lock(&guard); }
static void unlock(void) { pthread_mutex_unlock(&guard); }
static uint64_t now_ms(void) { return 0; }
#endif

void settings_init(void)
{
#ifdef ESP_PLATFORM
    if (!guard) guard = xSemaphoreCreateMutex();
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) ESP_LOGE("daylight", "Settings memory unavailable: %s", esp_err_to_name(error));
#endif
}

static entry_t **find(const char *area, const char *key)
{
    entry_t **at = &waiting;
    while (*at && (strcmp((*at)->area, area) || strcmp((*at)->key, key))) at = &(*at)->next;
    return at;
}
static void discard(entry_t *entry)
{
    memset(entry->data, 0, entry->size); /* a value may be a key or a draft */
    free(entry);
}
static bool put(const char *area, const char *key, const void *value, size_t size, bool integer, bool erase)
{
    if (strlen(area) > 15 || strlen(key) > 15) return false;
    entry_t *entry = malloc(sizeof(*entry) + size);
    if (!entry) return false;
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->area, sizeof(entry->area), "%s", area);
    snprintf(entry->key, sizeof(entry->key), "%s", key);
    entry->integer = integer;
    entry->erase = erase;
    entry->size = size;
    entry->changed_ms = now_ms();
    if (size) memcpy(entry->data, value, size);
    lock();
    entry_t **at = find(area, key), *old = *at;
    entry->next = old ? old->next : NULL;
    *at = entry;
    unlock();
    if (old) discard(old);
    return true;
}
bool settings_write(const char *area, const char *key, const void *value, size_t size)
{
    return put(area, key, value, size, false, false);
}
bool settings_set_int(const char *area, const char *key, int32_t value)
{
    return put(area, key, &value, sizeof(value), true, false);
}
bool settings_erase(const char *area, const char *key) { return put(area, key, NULL, 0, false, true); }

/* 1: found in memory, 0: not waiting, -1: waiting to be erased or of another kind. */
static int from_memory(const char *area, const char *key, bool integer, void *value, size_t capacity, size_t *size)
{
    int found = 0;
    lock();
    entry_t *entry = *find(area, key);
    if (entry) {
        found = !entry->erase && entry->integer == integer && entry->size <= capacity ? 1 : -1;
        if (found == 1) {
            memcpy(value, entry->data, entry->size);
            *size = entry->size;
        }
    }
    unlock();
    return found;
}
size_t settings_load(const char *area, const char *key, void *value, size_t capacity)
{
    size_t size = 0;
    int found = from_memory(area, key, false, value, capacity, &size);
    if (found) return found == 1 ? size : 0;
#ifdef ESP_PLATFORM
    nvs_handle_t handle;
    if (nvs_open(area, NVS_READONLY, &handle) != ESP_OK) return 0;
    size = capacity;
    esp_err_t error = nvs_get_blob(handle, key, value, &size);
    nvs_close(handle);
    return error == ESP_OK ? size : 0;
#else
    return 0;
#endif
}
bool settings_read(const char *area, const char *key, void *value, size_t size)
{
    return size && settings_load(area, key, value, size) == size;
}
bool settings_has(const char *area, const char *key)
{
    bool has = false, known = false;
    lock();
    entry_t *entry = *find(area, key);
    if (entry) {
        known = true;
        has = !entry->erase;
    }
    unlock();
    if (known) return has;
#ifdef ESP_PLATFORM
    nvs_handle_t handle;
    if (nvs_open(area, NVS_READONLY, &handle) != ESP_OK) return false;
    nvs_type_t type;
    has = nvs_find_key(handle, key, &type) == ESP_OK;
    nvs_close(handle);
#endif
    return has;
}
int32_t settings_int(const char *area, const char *key, int32_t fallback)
{
    int32_t value = fallback;
    size_t size = 0;
    int found = from_memory(area, key, true, &value, sizeof(value), &size);
    if (found) return found == 1 ? value : fallback;
#ifdef ESP_PLATFORM
    nvs_handle_t handle;
    if (nvs_open(area, NVS_READONLY, &handle) != ESP_OK) return fallback;
    /* Values written before the store existed may be unsigned or one byte. */
    uint32_t wide;
    uint8_t narrow;
    if (nvs_get_i32(handle, key, &value) != ESP_OK) {
        if (nvs_get_u32(handle, key, &wide) == ESP_OK && wide <= INT32_MAX) value = (int32_t)wide;
        else if (nvs_get_u8(handle, key, &narrow) == ESP_OK) value = narrow;
        else value = fallback;
    }
    nvs_close(handle);
#endif
    return value;
}

#ifdef ESP_PLATFORM
static bool commit(const entry_t *entry)
{
    nvs_handle_t handle;
    if (nvs_open(entry->area, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t error;
    if (entry->erase) {
        error = nvs_erase_key(handle, entry->key);
        if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    } else if (entry->integer) {
        int32_t value;
        memcpy(&value, entry->data, sizeof(value));
        error = nvs_set_i32(handle, entry->key, value);
        if (error != ESP_OK) {
            /* The key was once written with another integer type. */
            nvs_erase_key(handle, entry->key);
            error = nvs_set_i32(handle, entry->key, value);
        }
    } else
        error = nvs_set_blob(handle, entry->key, entry->data, entry->size);
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    if (error != ESP_OK)
        ESP_LOGE("daylight", "Saving %s/%s failed: %s", entry->area, entry->key, esp_err_to_name(error));
    return error == ESP_OK;
}
static bool write_out(uint64_t quiet_ms)
{
    bool all = true;
    uint64_t now = now_ms();
    lock();
    for (entry_t **at = &waiting; *at;) {
        entry_t *entry = *at;
        if (now - entry->changed_ms < quiet_ms) {
            at = &entry->next;
            continue;
        }
        bool written = commit(entry);
        if (!written) all = false;
        if (written || ++entry->tries >= TRIES) {
            *at = entry->next;
            discard(entry);
        } else {
            entry->changed_ms = now;
            at = &entry->next;
        }
    }
    unlock();
    return all;
}
void settings_service(void)
{
    if (waiting) write_out(QUIET_MS);
}
bool settings_flush(void) { return write_out(0); }
#else
void settings_service(void) {}
bool settings_flush(void) { return true; }
#endif
unsigned settings_waiting(void)
{
    unsigned count = 0;
    lock();
    for (entry_t *entry = waiting; entry; entry = entry->next) ++count;
    unlock();
    return count;
}

bool resume_load(unsigned app, void *state, size_t size)
{
    char key[16];
    snprintf(key, sizeof(key), "app%u", app);
    return settings_read("dl_resume", key, state, size);
}
void resume_save(unsigned app, const void *state, size_t size)
{
    char key[16], now[64];
    snprintf(key, sizeof(key), "app%u", app);
    /* Opening and leaving an app without changing anything writes nothing. */
    if (size <= sizeof(now) && settings_read("dl_resume", key, now, size) && !memcmp(now, state, size)) return;
    settings_write("dl_resume", key, state, size);
}

/* Works on values that are waiting only, so it never writes the flash. */
static void forget_area(const char *area)
{
    lock();
    for (entry_t **at = &waiting; *at;) {
        entry_t *entry = *at;
        if (strcmp(entry->area, area)) {
            at = &entry->next;
            continue;
        }
        *at = entry->next;
        discard(entry);
    }
    unlock();
}
bool settings_selftest(char *message, size_t capacity)
{
#define NEED(condition, text) if (!(condition)) { forget_area(area); snprintf(message, capacity, "Settings: %s", text); return false; }
    static const char area[] = "dl_selftest";
    struct { int a; char b[6]; } small = {7, "seven"}, back = {0};
    char longer[40] = "a longer value under the same key", read[40];
    unsigned before = settings_waiting();
    NEED(settings_write(area, "shape_v1", &small, sizeof(small)), "a value is accepted");
    NEED(settings_read(area, "shape_v1", &back, sizeof(back)) && back.a == 7 && !strcmp(back.b, "seven"),
         "a value is readable before it is written out");
    NEED(!settings_read(area, "shape_v1", read, sizeof(read)) && !settings_read(area, "shape_v1", read, 4),
         "another size is another type");
    NEED(settings_write(area, "shape_v1", longer, sizeof(longer)) && settings_waiting() == before + 1,
         "a second write replaces the first");
    NEED(settings_load(area, "shape_v1", read, sizeof(read)) == sizeof(longer) && !strcmp(read, longer),
         "the newest value wins");
    NEED(settings_set_int(area, "count", -42) && settings_int(area, "count", 5) == -42 &&
         settings_int(area, "shape_v1", 5) == 5 && !settings_read(area, "count", read, 4),
         "numbers and structures do not mix");
    NEED(settings_has(area, "count") && settings_erase(area, "count") && !settings_has(area, "count") &&
         settings_int(area, "count", 5) == 5, "an erased value is gone at once");
    NEED(!settings_write(area, "a key name that is too long", &small, sizeof(small)), "long names are refused");
    forget_area(area);
    NEED(settings_waiting() == before, "the test leaves nothing behind");
    snprintf(message, capacity, "Settings passed: typed by size, newest wins, readable before written, erasable.");
    return true;
#undef NEED
}

bool settings_devicecheck(char *message, size_t capacity)
{
#ifdef ESP_PLATFORM
#define NEED(condition, text) if (!(condition)) { \
        settings_erase(area, "blob_v1"); settings_erase(area, "number"); settings_flush(); \
        snprintf(message, capacity, "Settings: %s", text); return false; }
    static const char area[] = "dl_check";
    uint8_t pattern[300], back[300];
    for (unsigned i = 0; i < sizeof(pattern); ++i) pattern[i] = (uint8_t)(i * 7 + 3);
    unsigned before = settings_waiting();
    NEED(settings_write(area, "blob_v1", pattern, sizeof(pattern)) && settings_waiting() == before + 1, "a value waits in memory");
    NEED(settings_flush() && settings_waiting() == 0, "waiting values are written out");
    memset(back, 0, sizeof(back));
    NEED(settings_read(area, "blob_v1", back, sizeof(back)) && !memcmp(back, pattern, sizeof(back)),
         "the value reads back from the flash");
    NEED(!settings_read(area, "blob_v1", back, sizeof(back) - 1), "another size is refused");
    /* A number first written as one byte, as older versions did, then through the store. */
    nvs_handle_t handle;
    NEED(nvs_open(area, NVS_READWRITE, &handle) == ESP_OK, "the area opens");
    bool old = nvs_set_u8(handle, "number", 70) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    NEED(old && settings_int(area, "number", -1) == 70, "an old one-byte number is still read");
    NEED(settings_set_int(area, "number", -1234) && settings_flush() && settings_int(area, "number", 0) == -1234,
         "a number replaces the old one-byte value");
    NEED(settings_erase(area, "blob_v1") && settings_erase(area, "number") && settings_flush() &&
         !settings_has(area, "blob_v1") && !settings_has(area, "number"), "the scratch keys are erased");
    snprintf(message, capacity, "settings flash round trip, size check, old number format and erase passed");
    return true;
#undef NEED
#else
    return settings_selftest(message, capacity);
#endif
}
