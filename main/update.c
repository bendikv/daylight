#include "update.h"
#include "lang.h"
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

static esp_ota_handle_t handle;
static const esp_partition_t *target;
static size_t expected, received;
static bool receiving, judged, trial;

static const char *state_name(const esp_partition_t *part)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(part, &state) != ESP_OK) return "installed";
    switch (state) {
    case ESP_OTA_IMG_NEW: return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "trial";
    case ESP_OTA_IMG_VALID: return "confirmed";
    case ESP_OTA_IMG_INVALID: return "bad";
    case ESP_OTA_IMG_ABORTED: return "failed-trial";
    default: return "installed";
    }
}

void update_report(char *out, size_t capacity)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    const esp_app_desc_t *mine = esp_app_get_description();
    if (!running || !other || other == running) {
        snprintf(out, capacity, "running=%s version=%s other=none", running ? running->label : "?", mine->version);
        return;
    }
    esp_app_desc_t theirs;
    bool holds = esp_ota_get_partition_description(other, &theirs) == ESP_OK;
    snprintf(out, capacity, "running=%s state=%s version=%s other=%s:%s%s%s room=%lu", running->label, state_name(running),
             mine->version, other->label, holds ? theirs.version : "empty", holds ? "," : "", holds ? state_name(other) : "",
             (unsigned long)other->size);
}

bool update_begin(size_t size, char *why, size_t capacity)
{
    update_abort();
    const esp_partition_t *running = esp_ota_get_running_partition();
    target = esp_ota_get_next_update_partition(NULL);
    if (!target || target == running) {
        snprintf(why, capacity, tr("This device has one copy of the firmware: install over USB once to make room for updates"));
        return false;
    }
    if (size < 64 * 1024 || size > target->size) {
        snprintf(why, capacity, tr("The update is %lu bytes; the room for it is %lu"), (unsigned long)size, (unsigned long)target->size);
        return false;
    }
    /* The flash is erased as the bytes arrive, not all at once before them. */
    esp_err_t error = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The flash refused: %s"), esp_err_to_name(error));
        return false;
    }
    expected = size;
    received = 0;
    receiving = true;
    return true;
}

bool update_write(const void *data, size_t size)
{
    if (!receiving || received + size > expected) return false;
    if (esp_ota_write(handle, data, size) != ESP_OK) return false;
    received += size;
    return true;
}

void update_abort(void)
{
    if (receiving) esp_ota_abort(handle);
    receiving = false;
}

/* Firmware in part is whole, and is this firmware for this board. */
static bool acceptable(const esp_partition_t *part, char *why, size_t capacity)
{
    esp_app_desc_t theirs;
    if (esp_ota_get_partition_description(part, &theirs) != ESP_OK) {
        snprintf(why, capacity, tr("No firmware there"));
        return false;
    }
    if (strcmp(theirs.project_name, esp_app_get_description()->project_name)) {
        snprintf(why, capacity, tr("That is firmware for something else (%.20s)"), theirs.project_name);
        return false;
    }
    return true;
}

bool update_finish(char *why, size_t capacity)
{
    if (!receiving || received != expected) {
        snprintf(why, capacity, tr("The update is incomplete: %lu of %lu bytes"), (unsigned long)received, (unsigned long)expected);
        update_abort();
        return false;
    }
    receiving = false;
    /* Checks the image from end to end against the hash it carries. */
    esp_err_t error = esp_ota_end(handle);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The update is damaged: %s"), esp_err_to_name(error));
        return false;
    }
    if (!acceptable(target, why, capacity)) return false;
    error = esp_ota_set_boot_partition(target);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The update could not be chosen: %s"), esp_err_to_name(error));
        return false;
    }
    esp_app_desc_t theirs;
    esp_ota_get_partition_description(target, &theirs);
    snprintf(why, capacity, "slot=%s version=%s", target->label, theirs.version);
    return true;
}

bool update_back(char *why, size_t capacity)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!other || other == running) {
        snprintf(why, capacity, tr("This device has one copy of the firmware"));
        return false;
    }
    if (!acceptable(other, why, capacity)) return false;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(other, &state) == ESP_OK && (state == ESP_OTA_IMG_INVALID || state == ESP_OTA_IMG_ABORTED)) {
        snprintf(why, capacity, tr("The other copy failed its trial"));
        return false;
    }
    /* Reads the whole copy and checks its hash before choosing it. */
    esp_err_t error = esp_ota_set_boot_partition(other);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The other copy does not pass the check: %s"), esp_err_to_name(error));
        return false;
    }
    esp_app_desc_t theirs;
    esp_ota_get_partition_description(other, &theirs);
    snprintf(why, capacity, "slot=%s version=%s", other->label, theirs.version);
    return true;
}

bool update_on_trial(void)
{
    if (!judged) {
        esp_ota_img_states_t state;
        const esp_partition_t *running = esp_ota_get_running_partition();
        trial = running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
        judged = true;
    }
    return trial;
}

bool update_beat(uint32_t uptime_s)
{
    if (!update_on_trial() || uptime_s < UPDATE_TRIAL_S) return false;
    trial = false;
    return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
}
#else
void update_report(char *out, size_t capacity) { snprintf(out, capacity, "running=desktop other=none"); }
bool update_begin(size_t size, char *why, size_t capacity) { (void)size; snprintf(why, capacity, "Not on the desktop"); return false; }
bool update_write(const void *data, size_t size) { (void)data; (void)size; return false; }
bool update_finish(char *why, size_t capacity) { snprintf(why, capacity, "Not on the desktop"); return false; }
void update_abort(void) {}
bool update_back(char *why, size_t capacity) { snprintf(why, capacity, "Not on the desktop"); return false; }
bool update_beat(uint32_t uptime_s) { (void)uptime_s; return false; }
bool update_on_trial(void) { return false; }
#endif
