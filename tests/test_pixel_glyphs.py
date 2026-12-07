#!/usr/bin/env python3
"""The glyph tables in main/ match the drawings in tools/pixel_glyphs.py."""
import pathlib
import subprocess
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent


class PixelGlyphs(unittest.TestCase):
    def test_tables_are_up_to_date(self):
        done = subprocess.run([sys.executable, str(ROOT / "tools" / "pixel_glyphs.py"), "--check"], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def test_every_drawing_fits(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import pixel_glyphs
        self.assertGreater(len(pixel_glyphs.GLYPHS), 170)
        for code, (rows, _) in pixel_glyphs.GLYPHS.items():
            self.assertEqual(len(rows), 7, hex(code))
            self.assertLessEqual(len(rows[0]), 7, hex(code))
        for letter in "АБВГҐДЕЄЁЖЗИІЇЙКЛМНОПРСТУЎФХЦЧШЩЪЫЬЭЮЯабвгґдеєёжзиіїйклмнопрстуўфхцчшщъыьэюя":
            self.assertIn(ord(letter), pixel_glyphs.GLYPHS, letter)
        for code in range(0xA0, 0x100):
            self.assertIn(code, pixel_glyphs.GLYPHS, hex(code))


if __name__ == "__main__":
    unittest.main()
