"""Run browser storage checks against a temporary desktop card."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class BrowserStore(unittest.TestCase):
    def test_bookmarks_offline_round_trip_and_preservation(self):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            card = scratch / "card"
            card.mkdir()
            (scratch / "lvgl.h").write_text("typedef struct lv_obj_t lv_obj_t;\n")
            executable = scratch / "check"
            sources = [
                "tests/browser_store_test.c", "main/browser_store.c", "main/browser_net.c",
                "main/browser_page.c", "main/files_store.c", "main/settings.c",
            ]
            subprocess.run(
                ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread",
                 "-I", str(scratch), "-I", str(ROOT / "main"),
                 *(str(ROOT / source) for source in sources), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable), str(card)], check=True)


if __name__ == "__main__":
    unittest.main()
