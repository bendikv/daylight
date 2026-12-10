"""Portable tests of the streamed browser document parser."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class BrowserPage(unittest.TestCase):
    def test_streamed_reader_documents(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "browser-page-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "main"),
                 str(ROOT / "main/browser_page.c"), str(ROOT / "tests/browser_page_test.c"),
                 "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
