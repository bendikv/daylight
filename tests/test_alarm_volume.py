"""Exercise the production model and store against legacy and explicit alarm settings."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include "settings.h"
#include "store.h"
#include <assert.h>

static const char area[] = "daylight";
static const char key[] = "alarm_volume_v1";

static model_t load(void)
{
    model_t model;
    model_init(&model);
    assert(model.view.alarm_volume == ALARM_VOLUME_DEFAULT);
    store_load(&model, 0, -1);
    return model;
}

int main(void)
{
    store_init();

    model_t fresh = load();
    assert(fresh.view.volume == 100 && fresh.view.alarm_volume == 80);
    assert(settings_int(area, key, -1) == 80);

    assert(settings_erase(area, key));
    assert(settings_set_int(area, "volume", 40));
    model_t legacy = load();
    assert(legacy.view.volume == 40 && legacy.view.alarm_volume == 80);

    assert(settings_erase(area, key));
    assert(settings_set_int(area, "volume", 0));
    legacy = load();
    assert(legacy.view.volume == 0 && legacy.view.alarm_volume == 0);
    assert(settings_int(area, key, -1) == 0);

    model_action(&legacy, ACT_VOLUME_UP, 0);
    assert(store_save(&legacy, 0, -1));
    model_t restored = load();
    assert(restored.view.volume == 10 && restored.view.alarm_volume == 0);

    model_action(&restored, ACT_ALARM_VOLUME_100, 0);
    model_action(&restored, ACT_ALARM_EDIT, 0);
    model_action(&restored, ACT_ALARM_REPEAT, 0);
    model_action(&restored, ACT_ALARM_SAVE, 0);
    model_action(&restored, ACT_VOLUME_DOWN, 0);
    assert(store_save(&restored, 0, -1));

    restored = load();
    assert(restored.view.volume == 0 && restored.view.alarm_volume == 100);
    assert(restored.view.alarm_enabled && restored.view.alarm_repeat == ALARM_WEEKDAYS);

    assert(settings_set_int(area, key, -50));
    restored = load();
    assert(restored.view.volume == 0 && restored.view.alarm_volume == 0);

    assert(settings_set_int(area, "volume", 40));
    assert(settings_set_int(area, key, -50));
    restored = load();
    assert(restored.view.volume == 40 && restored.view.alarm_volume == 80);
}
"""


class AlarmVolume(unittest.TestCase):
    def test_independent_settings_and_migration(self):
        with tempfile.TemporaryDirectory() as tmp:
            program = Path(tmp) / "alarm-volume"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                 "-I", str(ROOT / "main"), str(ROOT / "main/store.c"),
                 str(ROOT / "main/settings.c"), str(ROOT / "main/model.c"),
                 "-x", "c", "-", "-o", str(program)],
                input=FIXTURE, text=True, check=True,
            )
            subprocess.run([str(program)], check=True)
