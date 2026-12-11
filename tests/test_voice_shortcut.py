"""Exercise phone-free and microphone-free shortcut recognition and session privacy."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parent.parent


class VoiceShortcut(unittest.TestCase):
    def verify(self, fixture, *sources):
        with tempfile.TemporaryDirectory() as name:
            executable = Path(name) / "voice-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "main"),
                 str(ROOT / "tests" / fixture), str(ROOT / "main/voice_shortcut.c"),
                 *(str(ROOT / "main" / source) for source in sources), "-lm", "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)

    def test_recognition(self):
        self.verify("voice_shortcut_test.c")

    def test_session_and_persistence(self):
        self.verify("voice_shortcut_session_test.c", "voice_shortcut_capture.c", "voice_shortcut_profiles.c")
