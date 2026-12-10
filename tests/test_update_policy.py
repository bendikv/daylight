"""Exercise the firmware OTA policy with in-memory ESP-IDF slots."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

OTA_API = """
#pragma once
#include <stddef.h>
typedef int esp_err_t;
typedef int esp_ota_handle_t;
typedef struct { const char *label; size_t size, erase_size; } esp_partition_t;
typedef struct { char project_name[32], version[32]; } esp_app_desc_t;
typedef enum {
    ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID,
    ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED
} esp_ota_img_states_t;
#define ESP_OK 0
#define OTA_WITH_SEQUENTIAL_WRITES ((size_t)-1)
const char *esp_err_to_name(esp_err_t);
const esp_app_desc_t *esp_app_get_description(void);
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_boot_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *, esp_app_desc_t *);
esp_err_t esp_partition_erase_range(const esp_partition_t *, size_t, size_t);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
esp_err_t esp_ota_write(esp_ota_handle_t, const void *, size_t);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
"""

SCENARIO = """
#include <assert.h>
#include "esp_ota_ops.h"
#include "update.h"

enum { IMAGE_SIZE = 65536 };
static const esp_partition_t running = {"ota_0", 0x270000, 4096};
static const esp_partition_t inactive = {"ota_1", 0x270000, 4096};
static const esp_app_desc_t image = {"daylight", "0.9.0"};
static const esp_partition_t *boot = &running;
static esp_ota_img_states_t active_state = ESP_OTA_IMG_VALID, inactive_state;
static bool image_present = true, has_state, writing, fails_validation, fails_confirmation;
static unsigned erased, chosen, confirmation_attempts;
static const char data[IMAGE_SIZE] = {0};

const char *tr(const char *english) { return english; }
const char *esp_err_to_name(esp_err_t code) { (void)code; return "test error"; }
const esp_app_desc_t *esp_app_get_description(void) { return &image; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &running; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return boot; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p)
{ assert(p == NULL); return &inactive; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *state)
{
    if (p == &inactive && !has_state) return -1;
    *state = p == &running ? active_state : inactive_state;
    return ESP_OK;
}
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *out)
{
    if (p == &inactive && !image_present) return -1;
    *out = image;
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t offset, size_t size)
{
    assert(p == &inactive && offset == 0 && size == inactive.erase_size);
    image_present = false;
    ++erased;
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    ++confirmation_attempts;
    if (fails_confirmation) return -1;
    active_state = ESP_OTA_IMG_VALID;
    return ESP_OK;
}
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *handle)
{
    assert(!writing && p == &inactive && size == OTA_WITH_SEQUENTIAL_WRITES);
    writing = true;
    has_state = false;
    *handle = 1;
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *bytes, size_t size)
{ assert(writing && handle == 1 && bytes && size); image_present = true; return ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t handle)
{ assert(writing && handle == 1); writing = false; return ESP_OK; }
esp_err_t esp_ota_end(esp_ota_handle_t handle)
{ esp_ota_abort(handle); return fails_validation ? -1 : ESP_OK; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{ assert(p == &inactive && image_present); boot = p; ++chosen; return ESP_OK; }

int main(void)
{
    char reason[160];
    assert(!update_back(reason, sizeof(reason)) && chosen == 0);
    has_state = true;
    const esp_ota_img_states_t unconfirmed[] = {ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY,
        ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED};
    for (size_t i = 0; i < sizeof(unconfirmed) / sizeof(*unconfirmed); ++i) {
        inactive_state = unconfirmed[i];
        assert(!update_back(reason, sizeof(reason)) && chosen == 0);
    }
    inactive_state = ESP_OTA_IMG_VALID;
    active_state = ESP_OTA_IMG_PENDING_VERIFY;
    assert(!update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(!update_back(reason, sizeof(reason)));
    active_state = ESP_OTA_IMG_VALID;
    assert(update_back(reason, sizeof(reason)) && chosen == 1);
    assert(!update_begin(IMAGE_SIZE, reason, sizeof(reason))); // restart still pending
    boot = &running;

    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(!update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(!update_back(reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE / 2));
    assert(!update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 1 && !image_present && chosen == 1);

    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE));
    update_abort();
    assert(!writing && erased == 2 && !image_present && chosen == 1);
    assert(!update_back(reason, sizeof(reason)));

    fails_validation = true;
    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE));
    assert(!update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 3 && !image_present && chosen == 1);

    fails_validation = false;
    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE));
    assert(update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 3 && chosen == 2 && boot == &inactive);

    boot = &running;
    active_state = ESP_OTA_IMG_PENDING_VERIFY;
    fails_confirmation = true;
    assert(!update_beat(UPDATE_TRIAL_S - 1) && confirmation_attempts == 0);
    assert(!update_beat(UPDATE_TRIAL_S) && confirmation_attempts == 1);
    assert(!update_beat(UPDATE_TRIAL_S + 1) && confirmation_attempts == 1);
    fails_confirmation = false;
    assert(update_beat(UPDATE_TRIAL_S + 5));
    assert(!update_on_trial() && active_state == ESP_OTA_IMG_VALID);
    return 0;
}
"""


class UpdatePolicy(unittest.TestCase):
    def test_only_confirmed_slots_and_discard_failed_receives(self):
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp)
            for header in ("esp_app_desc.h", "esp_ota_ops.h", "esp_partition.h"):
                (stage / header).write_text('#include "ota_api.h"\n')
            (stage / "ota_api.h").write_text(OTA_API)
            (stage / "scenario.c").write_text(SCENARIO)
            executable = stage / "scenario"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DESP_PLATFORM",
                 "-I", str(stage), "-I", str(ROOT / "main"),
                 str(stage / "scenario.c"), str(ROOT / "main/update.c"),
                 "-o", str(executable)], check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
