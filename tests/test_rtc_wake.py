"""Exercise the real BM8563 driver against a register-level fake."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RtcWake(unittest.TestCase):
    def test_alarm_registers(self):
        with tempfile.TemporaryDirectory() as tmp:
            project = Path(tmp)
            driver = project / "driver"
            driver.mkdir()
            (driver / "i2c_master.h").write_text(
                "#include <stdint.h>\n"
                "#include <stddef.h>\n"
                "#define ESP_OK 0\n"
                "typedef struct rtc_test *i2c_master_dev_handle_t;\n"
                "int i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t *, "
                "size_t, uint8_t *, size_t, int);\n"
                "int i2c_master_transmit(i2c_master_dev_handle_t, const uint8_t *, size_t, int);\n"
            )
            binary = project / "rtc-wake-test"
            subprocess.run(
                ["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                 "-I", str(project), "-I", str(ROOT / "main"),
                 str(ROOT / "main/rtc_wake.c"), str(ROOT / "tests/rtc_wake_test.c"), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
