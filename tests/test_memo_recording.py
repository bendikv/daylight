"""Check Voice Notes capture and its SD archive on a temporary host volume."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class MemoRecording(unittest.TestCase):
    def test_alarm_priority_two_microphones_and_interrupted_sd_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            executable = scratch / "check"
            sources = ["tests/memo_recording_test.c", "main/memo_capture.c", "main/memo_archive.c"]
            subprocess.run(
                ["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "main"), *(str(ROOT / source) for source in sources), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable), str(scratch)], check=True)


if __name__ == "__main__":
    unittest.main()
