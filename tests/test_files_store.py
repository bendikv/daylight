"""Verify indexed Files pages against the streaming path on a temporary card."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class FilesStore(unittest.TestCase):
    def test_bounded_index_pages_and_invalidation(self):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            card = scratch / "card"
            card.mkdir()
            executable = scratch / "files_store_test"
            sources = [
                "tests/files_store_test.c", "main/files_store.c", "main/lang.c",
                "main/lang_ru.c", "main/settings.c",
            ]
            subprocess.run(
                ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread",
                 "-I", str(ROOT / "main"), *(str(ROOT / s) for s in sources),
                 "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable), str(card)], check=True)


if __name__ == "__main__":
    unittest.main()
