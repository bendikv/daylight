#include "update.h"
#include "lang.h"
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include <stdatomic.h>
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

/* A USB update and a Wi-Fi update can arrive on different tasks. A receiver
   holds this until it has chosen or discarded its image. */
static atomic_flag flash_busy = ATOMIC_FLAG_INIT;
static esp_ota_handle_t handle;
static const esp_partition_t *target;
static size_t expected, received;
static bool receiving, judged, trial;
static uint32_t next_confirmation = UPDATE_TRIAL_S;

static bool try_flash(void) { return !atomic_flag_test_and_set(&flash_busy); }
static void release_flash(void) { atomic_flag_clear(&flash_busy); }

bool update_slots_ready(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!running || !other || other == running) return false;
#ifdef CONFIG_DAYLIGHT_EMODOT
    const esp_partition_t *lower = running->address < other->address ? running : other;
    const esp_partition_t *upper = lower == running ? other : running;
    const esp_partition_t *data = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    return lower->address == 0x370000 && lower->size == EMODOT_IMAGE_MAX &&
           upper->address == 0x620000 && upper->size == 0x300000 &&
           data && data->address == 0x611000 && data->size == 0x2000;
#else
    return true;
#endif
}

static size_t capacity_for(const esp_partition_t *part)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    /* A release must fit either slot. */
    if (part->size > EMODOT_IMAGE_MAX) return EMODOT_IMAGE_MAX;
#endif
    return part->size;
}

static bool confirmed(const esp_partition_t *part)
{
    esp_ota_img_states_t state;
    return part && esp_ota_get_state_partition(part, &state) == ESP_OK && state == ESP_OTA_IMG_VALID;
}

static const char *state_name(const esp_partition_t *part)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(part, &state) != ESP_OK) return "unconfirmed";
    switch (state) {
    case ESP_OTA_IMG_NEW: return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "trial";
    case ESP_OTA_IMG_VALID: return "confirmed";
    case ESP_OTA_IMG_INVALID: return "bad";
    case ESP_OTA_IMG_ABORTED: return "failed-trial";
    default: return "unconfirmed";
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
             (unsigned long)capacity_for(other));
#ifdef CONFIG_DAYLIGHT_EMODOT
    size_t used = strlen(out);
    const uint8_t *id = mine->app_elf_sha256;
    if (used < capacity) snprintf(out + used, capacity - used, " board=emodot build=%02x%02x%02x%02x",
                                  id[0], id[1], id[2], id[3]);
#endif
}

bool update_begin(size_t size, char *why, size_t capacity)
{
    if (!try_flash()) {
        snprintf(why, capacity, "%s", tr("Request busy / try again"));
        return false;
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    target = esp_ota_get_next_update_partition(NULL);
    if (!target || target == running || !update_slots_ready()) {
        snprintf(why, capacity, tr("This device has one copy of the firmware: install over USB once to make room for updates"));
        goto refused;
    }
    if (!confirmed(running) || esp_ota_get_boot_partition() != running) {
        snprintf(why, capacity, "%s", tr("The running firmware must be confirmed before updating"));
        goto refused;
    }
    if (size < 64 * 1024 || size > capacity_for(target)) {
        snprintf(why, capacity, tr("The update is %lu bytes; the room for it is %lu"), (unsigned long)size, (unsigned long)capacity_for(target));
        goto refused;
    }
    /* The flash is erased as the bytes arrive, not all at once before them. */
    esp_err_t error = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The flash refused: %s"), esp_err_to_name(error));
        goto refused;
    }
    expected = size;
    received = 0;
    receiving = true;
    return true;

refused:
    release_flash();
    return false;
}

bool update_write(const void *data, size_t size)
{
    if (!receiving || size > expected - received) return false;
    if (esp_ota_write(handle, data, size) != ESP_OK) return false;
    received += size;
    return true;
}

static void discard_target(void)
{
    /* esp_ota_abort frees the handle and leaves the bytes. Remove the image's
       header so the bootloader cannot use it even as an emergency fallback. */
    esp_partition_erase_range(target, 0, target->erase_size);
}

void update_abort(void)
{
    if (!receiving) return;
    esp_ota_abort(handle);
    discard_target();
    receiving = false;
    release_flash();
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
        goto rejected;
    }
    if (!acceptable(target, why, capacity)) goto rejected;
    error = esp_ota_set_boot_partition(target);
    if (error != ESP_OK) {
        snprintf(why, capacity, tr("The update could not be chosen: %s"), esp_err_to_name(error));
        goto rejected;
    }
    esp_app_desc_t theirs;
    esp_ota_get_partition_description(target, &theirs);
    snprintf(why, capacity, "slot=%s version=%s", target->label, theirs.version);
    release_flash();
    return true;

rejected:
    discard_target();
    release_flash();
    return false;
}

static bool choose_previous(char *why, size_t capacity)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!other || other == running || !update_slots_ready()) {
        snprintf(why, capacity, tr("This device has one copy of the firmware"));
        return false;
    }
    if (!acceptable(other, why, capacity)) return false;
    if (!confirmed(other)) {
        snprintf(why, capacity, "%s", tr("The other copy has not been confirmed"));
        return false;
    }
    if (!confirmed(running) || esp_ota_get_boot_partition() != running) {
        snprintf(why, capacity, "%s", tr("The running firmware must be confirmed before updating"));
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

bool update_back(char *why, size_t capacity)
{
    if (!try_flash()) {
        snprintf(why, capacity, "%s", tr("Request busy / try again"));
        return false;
    }
    bool chosen = choose_previous(why, capacity);
    release_flash();
    return chosen;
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
    if (!update_on_trial() || uptime_s < next_confirmation || !try_flash()) return false;
    next_confirmation = uptime_s + 5;
    const esp_partition_t *running = esp_ota_get_running_partition();
    bool valid = esp_ota_get_boot_partition() == running && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
    if (valid) trial = false;
    release_flash();
    return valid;
}
#else
bool update_slots_ready(void) { return true; }
void update_report(char *out, size_t capacity) { snprintf(out, capacity, "running=desktop other=none"); }
bool update_begin(size_t size, char *why, size_t capacity) { (void)size; snprintf(why, capacity, "Not on the desktop"); return false; }
bool update_write(const void *data, size_t size) { (void)data; (void)size; return false; }
bool update_finish(char *why, size_t capacity) { snprintf(why, capacity, "Not on the desktop"); return false; }
void update_abort(void) {}
bool update_back(char *why, size_t capacity) { snprintf(why, capacity, "Not on the desktop"); return false; }
bool update_beat(uint32_t uptime_s) { (void)uptime_s; return false; }
bool update_on_trial(void) { return false; }
#endif
