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
            suites = ("bounce", "bubbles", "cats", "face", "logic", "magnet", "smart", "races", "volley", "versus", "visits",
                      "strings", "planet", "zip", "ball", "wrap", "maze", "sound", "motion",
                      "rect_strings", "rect_zip", "rect_wrap")
            cases = [(name, not name.startswith("rect_")) for name in suites]
            for toy in ("spin", "cradle", "pool", "glass", "spark", "flip", "hatch"):
                cases.extend([(toy, True), (toy, False)])
            cases.append(("planet", False))  # Shared world, different playfield corners.
            for suite, emodot in cases:
                with self.subTest(suite=suite, emodot=emodot):
                    exe = Path(tmp) / suite
                    board = ["-DCONFIG_DAYLIGHT_EMODOT=1"] if emodot else []
                    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                                    "-Wextra", "-Werror", *board, "-Imain",
                                    f"tests/arcade_{suite}.c", "-o", exe, "-lm"],
                                   check=True, cwd=ROOT)
                    subprocess.run([exe], check=True, timeout=60, cwd=ROOT)
