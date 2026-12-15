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
typedef struct { const char *label; size_t size, erase_size, address; } esp_partition_t;
enum { ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_DATA_OTA = 0 };
typedef struct { char project_name[32], version[32]; unsigned char app_elf_sha256[32]; } esp_app_desc_t;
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
const esp_partition_t *esp_partition_find_first(int, int, const char *);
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
#include <string.h>
#include "esp_ota_ops.h"
#include "update.h"

enum { IMAGE_SIZE = 65536 };
#ifdef CONFIG_DAYLIGHT_EMODOT
static esp_partition_t running = {"ota_0", 0x290000, 4096, 0x370000};
static esp_partition_t inactive = {"ota_1", 0x300000, 4096, 0x620000};
static esp_partition_t otadata = {"otadata", 0x2000, 4096, 0x611000};
static bool missing_otadata;
static const esp_app_desc_t image = {"daylight_emodot", "0.9.0", {0x12,0x34,0x56,0x78}};
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_OTA && !label);
    return missing_otadata ? NULL : &otadata;
}
#else
static const esp_partition_t running = {"ota_0", 0x270000, 4096, 0x10000};
static const esp_partition_t inactive = {"ota_1", 0x270000, 4096, 0x280000};
static const esp_app_desc_t image = {"daylight", "0.9.0", {0}};
#endif
static const esp_partition_t *boot = &running;
static const esp_partition_t *next_slot = &inactive;
static esp_ota_img_states_t active_state = ESP_OTA_IMG_VALID, inactive_state;
static bool image_present = true, has_state, writing, fails_validation, fails_confirmation;
static bool wrong_project;
static unsigned erased, chosen, confirmation_attempts;
static const char data[IMAGE_SIZE] = {0};

const char *tr(const char *english) { return english; }
const char *esp_err_to_name(esp_err_t code) { (void)code; return "test error"; }
const esp_app_desc_t *esp_app_get_description(void) { return &image; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &running; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return boot; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p)
{ assert(p == NULL); return next_slot; }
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
    if (p == &inactive && wrong_project) strcpy(out->project_name, "daylight");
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

#ifdef CONFIG_DAYLIGHT_EMODOT
static void swap_slots(void)
{
    esp_partition_t tmp = running;
    running = inactive;
    inactive = tmp;
}

static void refuse_layout(void)
{
    char reason[160];
    assert(!update_slots_ready());
    assert(!update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(!update_back(reason, sizeof(reason)));
    assert(!writing && !erased && !chosen && boot == &running);
}

static void check_layout(void)
{
    char reason[160];
    has_state = true;
    inactive_state = ESP_OTA_IMG_VALID;
    next_slot = NULL; // legacy factory-only table
    refuse_layout();
    next_slot = &running;
    refuse_layout();
    next_slot = &inactive;
    missing_otadata = true;
    refuse_layout();
    missing_otadata = false;
    otadata.address = 0x600000; // overlaps settings
    refuse_layout();
    otadata.address = 0x611000;
    otadata.size = 4096;
    refuse_layout();
    otadata.size = 8192;
    const esp_partition_t original = inactive;
    inactive.address = running.address;
    refuse_layout();
    inactive = original;
    inactive.size += 4096; // reaches NVS or notes
    refuse_layout();
    inactive = original;
    assert(update_slots_ready());
    update_report(reason, sizeof(reason));
    assert(strstr(reason, "room=2686976") && strstr(reason, "board=emodot"));
    // An image that only fits the larger slot would break the next update.
    assert(!update_begin(0x290001, reason, sizeof(reason)));
    assert(!writing && !erased && !chosen);
    wrong_project = true;
    assert(!update_back(reason, sizeof(reason)) && !chosen);
    wrong_project = false;
    has_state = false;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    if (!strcmp(argv[1], "ota_1")) swap_slots();
    assert(!strcmp(argv[1], running.label));
    check_layout();
#else
int main(void)
{
#endif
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
#ifdef CONFIG_DAYLIGHT_EMODOT
    wrong_project = true;
    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE));
    assert(!update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 4 && !image_present && chosen == 1 && boot == &running);
    wrong_project = false;
    assert(update_begin(0x290000, reason, sizeof(reason)));
    for (int i = 0; i < 41; ++i) assert(update_write(data, IMAGE_SIZE));
    assert(!update_write(data, 1));
    assert(update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 4 && chosen == 2 && boot == &inactive);
    assert(strstr(reason, inactive.label));
    // Model the states supplied by the ROM/IDF boot process on each path.
    // A reset before confirmation leaves the previous copy running.
    has_state = true;
    if (!strcmp(argv[2], "rollback")) {
        boot = &running;
        inactive_state = ESP_OTA_IMG_ABORTED;
        assert(!update_on_trial() && !update_beat(UPDATE_TRIAL_S));
        assert(!update_back(reason, sizeof(reason)) && chosen == 2);
        assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
        update_abort();
        assert(boot == &running && !writing && !image_present && !confirmation_attempts);
        return 0;
    }
    swap_slots();
    inactive_state = ESP_OTA_IMG_VALID;
#else
    assert(update_begin(IMAGE_SIZE, reason, sizeof(reason)));
    assert(update_write(data, IMAGE_SIZE));
    assert(update_finish(reason, sizeof(reason)));
    assert(!writing && erased == 3 && chosen == 2 && boot == &inactive);
#endif

    boot = &running;
    active_state = ESP_OTA_IMG_PENDING_VERIFY;
    fails_confirmation = true;
    assert(!update_beat(UPDATE_TRIAL_S - 1) && confirmation_attempts == 0);
    assert(!update_beat(UPDATE_TRIAL_S) && confirmation_attempts == 1);
    assert(!update_beat(UPDATE_TRIAL_S + 1) && confirmation_attempts == 1);
    fails_confirmation = false;
    assert(update_beat(UPDATE_TRIAL_S + 5));
    assert(!update_on_trial() && active_state == ESP_OTA_IMG_VALID);
#ifdef CONFIG_DAYLIGHT_EMODOT
    assert(update_back(reason, sizeof(reason)) && chosen == 3 && boot == &inactive);
    assert(!strcmp(boot->label, argv[1]));
#endif
    return 0;
}
"""


class UpdatePolicy(unittest.TestCase):
    def test_only_confirmed_slots_and_discard_failed_receives(self):
        self.exercise()

    def test_emodot_both_directions_and_trial_outcomes(self):
        self.exercise(emodot=True)

    def exercise(self, emodot=False):
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp)
            for header in ("esp_app_desc.h", "esp_ota_ops.h", "esp_partition.h"):
                (stage / header).write_text('#include "ota_api.h"\n')
            (stage / "ota_api.h").write_text(OTA_API)
            (stage / "scenario.c").write_text(SCENARIO)
            executable = stage / "scenario"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DESP_PLATFORM",
                 *(["-DCONFIG_DAYLIGHT_EMODOT=1"] if emodot else []),
                 "-I", str(stage), "-I", str(ROOT / "main"),
                 str(stage / "scenario.c"), str(ROOT / "main/update.c"),
                 "-o", str(executable)], check=True,
            )
            if emodot:
                for slot in ("ota_0", "ota_1"):
                    for outcome in ("rollback", "confirm"):
                        with self.subTest(running=slot, outcome=outcome):
                            subprocess.run([str(executable), slot, outcome], check=True)
            else:
                subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
