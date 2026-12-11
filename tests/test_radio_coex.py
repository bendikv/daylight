"""Run the portable station/BLE ownership and heap admission checks."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RadioCoexistence(unittest.TestCase):
    def test_station_lifecycle_and_memory_floors(self):
        with tempfile.TemporaryDirectory() as tmp:
            program = Path(tmp) / "radio-coex-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "main"), str(ROOT / "tests/radio_coex_test.c"),
                 "-o", str(program)], check=True,
            )
            subprocess.run([str(program)], check=True)
