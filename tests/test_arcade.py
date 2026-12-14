"""Exercise both boards’ games and fidgets without a panel or an ESP toolchain."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class GameRules(unittest.TestCase):
    def test_arcade(self):
        with tempfile.TemporaryDirectory() as tmp:
            for suite in ("bounce", "bubbles", "cats", "face", "logic", "magnet", "smart", "races", "volley", "versus", "visits",
                          "strings", "planet", "zip", "ball", "wrap", "maze", "sound", "motion",
                          "rect_strings", "rect_zip", "rect_wrap"):
                with self.subTest(suite=suite):
                    exe = Path(tmp) / suite
                    board = [] if suite.startswith("rect_") else ["-DCONFIG_DAYLIGHT_EMODOT=1"]
                    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                                    "-Wextra", "-Werror", *board, "-Imain",
                                    f"tests/arcade_{suite}.c", "-o", exe, "-lm"],
                                   check=True, cwd=ROOT)
                    subprocess.run([exe], check=True, timeout=60, cwd=ROOT)
