"""Exercise the SE bezel's tap, repeat, voice hold, and contact identity rules."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include "bezel.h"
#include <assert.h>

int main(void)
{
    bezel_t key = {0};
    assert(!bezel_begin(&key, 0, 160, 239, 0));
    assert(!bezel_begin(&key, 0, 160, 251, 0));
    assert(!bezel_begin(&key, 0, 160, 280, 0));
    assert(!bezel_begin(&key, 15, 160, 270, 0));
    assert(!bezel_begin(&key, 0, 320, 270, 0));

    assert(bezel_begin(&key, 3, 55, 267, 10));
    assert(bezel_matches(&key, 3, 60, 272));
    assert(!bezel_matches(&key, 4, 55, 267));
    assert(!bezel_matches(&key, 3, 84, 267));
    assert(!bezel_matches(&key, 3, 55, 239));
    assert(bezel_hold(&key, 559) == BEZEL_NONE);
    assert(bezel_release(&key) == BEZEL_BACK);
    assert(bezel_release(&key) == BEZEL_NONE);

    assert(bezel_begin(&key, 2, 105, 270, UINT32_MAX - 299));
    assert(!bezel_matches(&key, 2, 107, 270));  // slides across a key boundary
    assert(bezel_hold(&key, 249) == BEZEL_NONE);
    assert(bezel_hold(&key, 250) == BEZEL_QUIETER);  // tick counter wraps
    assert(bezel_hold(&key, 419) == BEZEL_NONE);
    assert(bezel_hold(&key, 420) == BEZEL_QUIETER);
    assert(bezel_release(&key) == BEZEL_NONE);

    assert(bezel_begin(&key, 1, 160, 279, 0));
    assert(bezel_hold(&key, 849) == BEZEL_NONE);
    assert(bezel_release(&key) == BEZEL_HOME);
    assert(bezel_begin(&key, 1, 160, 279, UINT32_MAX - 499));
    assert(bezel_hold(&key, 349) == BEZEL_NONE);
    assert(bezel_hold(&key, 350) == BEZEL_VOICE);
    assert(bezel_hold(&key, 5000) == BEZEL_NONE);
    assert(bezel_release(&key) == BEZEL_VOICE_END);
    assert(bezel_release(&key) == BEZEL_NONE);
    assert(bezel_cancel(&key) == BEZEL_NONE);

    assert(bezel_begin(&key, 1, 160, 270, 0));
    assert(bezel_hold(&key, 800) == BEZEL_NONE);
    assert(bezel_cancel(&key) == BEZEL_NONE);
    assert(bezel_release(&key) == BEZEL_NONE);

    assert(bezel_begin(&key, 1, 160, 270, 0));
    assert(bezel_hold(&key, 850) == BEZEL_VOICE);
    assert(!bezel_matches(&key, 1, 160, 239));
    assert(bezel_cancel(&key) == BEZEL_VOICE_CANCEL);
    assert(bezel_cancel(&key) == BEZEL_NONE);
    assert(bezel_release(&key) == BEZEL_NONE);
    assert(bezel_begin(&key, 1, 275, 252, 0));
    assert(bezel_release(&key) == BEZEL_SWITCH);
    assert(bezel_begin(&key, 1, 319, 279, 0));
    assert(bezel_hold(&key, 550) == BEZEL_LOUDER);
    assert(bezel_release(&key) == BEZEL_NONE);
    assert(bezel_begin(&key, 1, 319, 279, 0));
    assert(bezel_hold(&key, 550) == BEZEL_LOUDER);
    assert(bezel_cancel(&key) == BEZEL_NONE);
}
"""


class Bezel(unittest.TestCase):
    def test_zone_and_hold_boundaries(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "bezel-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "main"), str(ROOT / "main/bezel.c"),
                 "-x", "c", "-", "-o", str(binary)],
                input=FIXTURE, text=True, check=True,
            )
            subprocess.run([str(binary)], check=True)
