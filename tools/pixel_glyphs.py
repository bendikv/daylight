#!/usr/bin/env python3
"""The pixel font's letters beyond ASCII, drawn here and written to main/pixel_glyphs.inc.

Every glyph is seven rows of '#' and '.', at most eight columns. The ASCII
letters live in main/pixel_font.c and set the style: capitals five columns by
seven rows, small letters four columns with their bodies in rows 2 to 6.
A glyph marked DROP is drawn one row lower, for a tail below the line.

    python3 tools/pixel_glyphs.py                 write main/pixel_glyphs.inc
    python3 tools/pixel_glyphs.py --sheet out.png also draw every glyph, enlarged
    python3 tools/pixel_glyphs.py --check         fail if the file is out of date
"""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FONT = ROOT / "main" / "pixel_font.c"
OUT = ROOT / "main" / "pixel_glyphs.inc"
DROP = "drop"


def ascii_glyphs():
    found = {}
    for match in re.finditer(r"\['(\\?.)' - ' '\] = \{(\d+), \{([^}]*)\}\}", FONT.read_text()):
        char = match.group(1)[-1]
        width = int(match.group(2))
        rows = [int(value, 16) for value in match.group(3).split(",")]
        found[char] = ["".join("#" if row >> (width - 1 - col) & 1 else "." for col in range(width)) for row in rows]
    return found


BASE = ascii_glyphs()
GLYPHS = {}


def put(code, rows, drop=False):
    if isinstance(code, str):
        code = ord(code)
    rows = rows.split() if isinstance(rows, str) else list(rows)
    assert len(rows) == 7, (hex(code), rows)
    width = len(rows[0])
    assert 1 <= width <= 8 and all(len(row) == width and set(row) <= set("#.") for row in rows), (hex(code), rows)
    assert code not in GLYPHS, hex(code)
    GLYPHS[code] = (rows, drop)


def same(code, char, drop=None):
    """A letter that looks exactly like an ASCII one."""
    put(code, BASE[char], char in "gjpqy" if drop is None else drop)


# ---- accents ----
# Two rows over a letter of five rows. A mark that would run into the letter
# below it (tilde, ring) keeps to the top row.
SMALL_MARKS = {
    "grave": {3: ("#..", ".#."), 4: (".#..", "..#."), 5: (".#...", "..#..")},
    "acute": {3: ("..#", ".#."), 4: ("..#.", ".#.."), 5: ("...#.", "..#..")},
    "circumflex": {3: (".#.", "#.#"), 4: (".#..", "#.#."), 5: ("..#..", ".#.#.")},
    "tilde": {4: ("##.#", "...."), 5: (".##.#", ".....")},
    "diaeresis": {3: ("#.#", "..."), 4: ("#..#", "...."), 5: (".#.#.", ".....")},
    "ring": {4: (".##.", "....")},
    "breve": {4: (".##.", "...."), 5: (".#.#.", "..#..")},
}
# Small letters as five rows, without their two empty rows on top.
SMALL = {char: BASE[char][2:] for char in "aceonu"}
SMALL["i"] = [".#."] * 5
SMALL["y"] = ["#..#", "#..#", ".###", "...#", "###."]  # kept above the line, so a mark fits over it
# Capitals squeezed into five rows, to leave two for a mark.
CAPS = {
    "A": [".###.", "#...#", "#####", "#...#", "#...#"],
    "E": ["####", "#...", "###.", "#...", "####"],
    "I": ["###", ".#.", ".#.", ".#.", "###"],
    "O": [".###.", "#...#", "#...#", "#...#", ".###."],
    "U": ["#...#", "#...#", "#...#", "#...#", ".###."],
    "N": ["#...#", "##..#", "#.#.#", "#..##", "#...#"],
    "Y": ["#...#", ".#.#.", "..#..", "..#..", "..#.."],
}


def marked(code, body, mark):
    width = len(body[0])
    rows = SMALL_MARKS[mark][width]
    if mark == "circumflex" and body[0][0] == "#" and body[0][-1] == "#" and "#" not in body[0][1:-1]:
        # Over an open top (u, U) a peak would close the letter into an o. A flat cap does not.
        rows = ("." + "#" * (width - 2) + ".", "." * width)
    put(code, list(rows) + list(body))


for first, letter in ((0xC0, "A"), (0xC8, "E"), (0xCC, "I"), (0xD2, "O"), (0xD9, "U")):
    marks = ["grave", "acute", "circumflex", "tilde", "diaeresis", "ring"]
    if letter in "EIU":
        marks = ["grave", "acute", "circumflex", "diaeresis"]
    elif letter == "O":
        marks = ["grave", "acute", "circumflex", "tilde", "diaeresis"]
    for offset, mark in enumerate(marks):
        if (letter, mark) == ("A", "ring"):
            put(first + offset, [".###.", ".#.#."] + CAPS["A"])
        else:
            marked(first + offset, CAPS[letter], mark)
marked(0xD1, CAPS["N"], "tilde")
marked(0xDD, CAPS["Y"], "acute")
for first, letter in ((0xE0, "a"), (0xE8, "e"), (0xEC, "i"), (0xF2, "o"), (0xF9, "u")):
    marks = ["grave", "acute", "circumflex", "tilde", "diaeresis", "ring"]
    if letter in "eiu":
        marks = ["grave", "acute", "circumflex", "diaeresis"]
    elif letter == "o":
        marks = ["grave", "acute", "circumflex", "tilde", "diaeresis"]
    for offset, mark in enumerate(marks):
        marked(first + offset, SMALL[letter], mark)
marked(0xF1, SMALL["n"], "tilde")
marked(0xFD, SMALL["y"], "acute")
marked(0xFF, SMALL["y"], "diaeresis")

# ---- the rest of Latin-1 ----
put(0xA0, "... ... ... ... ... ... ...")
put(0xA1, "# . # # # # #")
put(0xA2, "..#.. .#### #.#.. #.#.. #.#.. .#### ..#..")
put(0xA3, "..##. .#..# .#... ###.. .#... .#... #####")
put(0xA4, "..... #...# .###. .#.#. .###. #...# .....")
put(0xA5, "#...# .#.#. ##### ..#.. ##### ..#.. ..#..")
put(0xA6, "# # # . # # #")
put(0xA7, ".### #... .##. #..# .##. ...# ###.")
put(0xA8, "#.# ... ... ... ... ... ...")
put(0xA9, ".#####. #.....# #..##.# #.#...# #..##.# #.....# .#####.")
put(0xAA, ".## #.# .## ... ### ... ...")
put(0xAB, "..... ..#.# .#.#. #.#.. .#.#. ..#.# .....")
put(0xAC, "..... ..... ..... ##### ....# ..... .....")
put(0xAD, ".... .... .... #### .... .... ....")
put(0xAE, ".#####. #.....# #.###.# #.##..# #.#.#.# #.....# .#####.")
put(0xAF, "#### .... .... .... .... .... ....")
put(0xB0, ".#. #.# .#. ... ... ... ...")
put(0xB1, "..#.. ..#.. ##### ..#.. ..#.. ..... #####")
put(0xB2, "##. ..# .#. ### ... ... ...")
put(0xB3, "##. ..# .#. ..# ##. ... ...")
put(0xB4, ".# #. .. .. .. .. ..")
put(0xB5, ".... #..# #..# #..# #.## ##.# #...", DROP)
put(0xB6, ".#### #.#.# #.#.# .##.# ..#.# ..#.# ..#.#")
put(0xB7, ". . . # . . .")
put(0xB8, ".. .. .. .. .. .# #.")
put(0xB9, ".# ## .# .# .. .. ..")
put(0xBA, ".#. #.# .#. ... ### ... ...")
put(0xBB, "..... #.#.. .#.#. ..#.# .#.#. #.#.. .....")
put(0xBC, "#...#.. #..#... #.#.... ..#..#. .#..##. #..#### .....#.")
put(0xBD, "#...#.. #..#... #.#.... ..#.##. .#....# #....#. ....###")
put(0xBE, "##...#. .##.#.. ##.#... ..#..#. .#..##. #..#### .....#.")
put(0xBF, "..#.. ..... ..#.. .#... #.... #...# .###.")
put(0xC6, ".###### #..#... #..#... ######. #..#... #..#... #..####")
put(0xC7, ".#### #.... #.... #.... #.... .#### ..#..")
put(0xD0, ".###.. .#..#. .#...# ###..# .#...# .#..#. .###..")
put(0xD7, "..... #...# .#.#. ..#.. .#.#. #...# .....")
put(0xD8, ".###. #..## #..## #.#.# ##..# ##..# .###.")
put(0xDE, "#... ###. #..# #..# ###. #... #...")
put(0xDF, ".##. #..# #..# #.#. #..# #..# #.#.")
put(0xE6, "....... ....... ###.##. ...#..# .###### #..#... .##.###")
put(0xE7, ".... .### #... #... #... .### .#..", DROP)
put(0xF0, ".#.# ..#. .#.# .### #..# #..# .##.")
put(0xF7, "..... ..#.. ..... ##### ..... ..#.. .....")
put(0xF8, "..... ..... .###. #..## #.#.# ##..# .###.")
put(0xFE, "#... #... ###. #..# #..# ###. #...", DROP)

# ---- Cyrillic: Russian, Ukrainian and Belarusian ----
same("А", "A")
put("Б", "##### #.... #.... ####. #...# #...# ####.")
same("В", "B")
put("Г", "#### #... #... #... #... #... #...")
put("Д", "..###. .#..#. .#..#. .#..#. .#..#. ###### #....#")
same("Е", "E")
put("Ж", "#..#..# #..#..# .#.#.#. ..###.. .#.#.#. #..#..# #..#..#")
put("З", ".###. #...# ....# ..##. ....# #...# .###.")
put("И", "#...# #...# #..## #.#.# ##..# #...# #...#")
put("Й", ".#.#. ..#.. #...# #..## #.#.# ##..# #...#")
same("К", "K")
put("Л", "..### .#..# .#..# .#..# .#..# .#..# #...#")
same("М", "M")
same("Н", "H")
same("О", "O")
put("П", "##### #...# #...# #...# #...# #...# #...#")
same("Р", "P")
same("С", "C")
same("Т", "T")
put("У", "#...# #...# #...# .#### ....# ....# .###.")
put("Ф", "..#.. .###. #.#.# #.#.# #.#.# .###. ..#..")
same("Х", "X")
put("Ц", "#...#. #...#. #...#. #...#. #...#. ###### .....#")
put("Ч", "#...# #...# #...# .#### ....# ....# ....#")
put("Ш", "#.#.# #.#.# #.#.# #.#.# #.#.# #.#.# #####")
put("Щ", "#.#.#. #.#.#. #.#.#. #.#.#. #.#.#. ###### .....#")
put("Ъ", "##... .#... .#... .###. .#..# .#..# .###.")
put("Ы", "#....# #....# #....# ###..# #..#.# #..#.# ###..#")
put("Ь", "#.... #.... #.... ####. #...# #...# ####.")
put("Э", ".###. #...# ....# .#### ....# #...# .###.")
put("Ю", "#..##. #.#..# #.#..# ###..# #.#..# #.#..# #..##.")
put("Я", ".#### #...# #...# .#### ..#.# .#..# #...#")
put("Ё", ["#..#", "...."] + CAPS["E"])
put("Є", ".###. #...# #.... ###.. #.... #...# .###.")
same("І", "I")
put("Ї", ["#.#", "..."] + CAPS["I"])
put("Ґ", "...# #### #... #... #... #... #...")
put("Ў", ".#.#. ..#.. #...# #...# .#### ....# .###.")

same("а", "a")
put("б", ".### #... ###. #..# #..# #..# .##.")
put("в", ".... .... ###. #..# ###. #..# ###.")
put("г", "... ... ### #.. #.. #.. #..")
put("д", "..... ..... .###. .#.#. .#.#. ##### #...#")
same("е", "e")
put("ж", "..... ..... #.#.# #.#.# .###. #.#.# #.#.#")
put("з", ".... .... ###. ...# .##. ...# ###.")
put("и", ".... .... #..# #..# #.## ##.# #..#")
put("й", ".##. .... #..# #..# #.## ##.# #..#")
put("к", ".... .... #..# #.#. ##.. #.#. #..#")
put("л", ".... .... ..## .#.# .#.# .#.# #..#")
put("м", "..... ..... #...# ##.## #.#.# #...# #...#")
put("н", ".... .... #..# #..# #### #..# #..#")
same("о", "o")
put("п", ".... .... #### #..# #..# #..# #..#")
same("р", "p")
same("с", "c")
put("т", "... ... ### .#. .#. .#. .#.")
same("у", "y")
put("ф", "..#.. ..#.. .###. #.#.# #.#.# .###. ..#..", DROP)
same("х", "x")
put("ц", "..... #..#. #..#. #..#. #..#. ##### ....#", DROP)
put("ч", ".... .... #..# #..# .### ...# ...#")
put("ш", "..... ..... #.#.# #.#.# #.#.# #.#.# #####")
put("щ", "...... #.#.#. #.#.#. #.#.#. #.#.#. ###### .....#", DROP)
put("ъ", "..... ..... ##... .#... .###. .#..# .###.")
put("ы", "...... ...... #....# #....# ###..# #..#.# ###..#")
put("ь", ".... .... #... #... ###. #..# ###.")
put("э", ".... .... ###. ...# .### ...# ###.")
put("ю", "...... ...... #..##. #.#..# ###..# #.#..# #..##.")
put("я", ".... .... .### #..# .### .#.# #..#")
put("ё", ["#..#", "...."] + SMALL["e"])
put("є", ".... .... .### #... ###. #... .###")
same("і", "i")
put("ї", "#.# ... .#. .#. .#. .#. .#.")
put("ґ", ".... ...# #### #... #... #... #...")
put("ў", [".##.", "...."] + SMALL["y"])

# ---- punctuation that phones and computers put into names ----
put(0x2013, "..... ..... ..... ##### ..... ..... .....")
put(0x2014, "....... ....... ....... ####### ....... ....... .......")
put(0x2018, "# # . . . . .")
put(0x2019, "# # . . . . .")
put(0x201C, "#.# #.# ... ... ... ... ...")
put(0x201D, "#.# #.# ... ... ... ... ...")
put(0x201E, "... ... ... ... ... #.# #.#")
put(0x2022, ".. .. .. ## ## .. ..")
put(0x2026, "..... ..... ..... ..... ..... ..... #.#.#")
put(0x20AC, "..### .#... ####. .#... ####. .#... ..###")
put(0x2116, "#..#... ##.#.#. ##.##.# #.###.# #.##.#. #..#... #..####")

RANGES = (("latin1", 0xA0, 0xFF), ("cyrillic", 0x400, 0x45F))


def encode(rows, drop):
    width = len(rows[0])
    values = ", ".join("0x%02x" % int(row.replace("#", "1").replace(".", "0"), 2) for row in rows)
    return "{%s, {%s}}" % (("0x80 | %d" % width) if drop else str(width), values)


def render():
    lines = ["/* Written by tools/pixel_glyphs.py, where the glyphs are drawn. Do not edit. */"]
    taken = set()
    for name, first, last in RANGES:
        lines.append("static const glyph_t %s[%d] = {" % (name, last - first + 1))
        for code in range(first, last + 1):
            if code in GLYPHS:
                lines.append("    [0x%02x] = %s, /* U+%04X %s */" % (code - first, encode(*GLYPHS[code]), code, chr(code) if code != 0xA0 and code != 0xAD else ""))
                taken.add(code)
        lines.append("};")
    rest = sorted(code for code in GLYPHS if code not in taken)
    lines.append("static const struct { uint16_t code; glyph_t glyph; } extras[%d] = {" % len(rest))
    for code in rest:
        lines.append("    {0x%04x, %s}, /* %s */" % (code, encode(*GLYPHS[code]), chr(code)))
    lines.append("};")
    return "\n".join(lines) + "\n"


def sheet(path, scale=4):
    from PIL import Image
    codes = sorted(GLYPHS)
    per_row, cell_w, cell_h = 24, 10, 11
    image = Image.new("RGB", (per_row * cell_w * scale, ((len(codes) + per_row - 1) // per_row) * cell_h * scale), (6, 8, 16))
    for index, code in enumerate(codes):
        rows, drop = GLYPHS[code]
        left, top = (index % per_row) * cell_w + 1, (index // per_row) * cell_h + 1 + (1 if drop else 0)
        for y, row in enumerate(rows):
            for x, mark in enumerate(row):
                if mark == "#":
                    image.paste((252, 255, 255), ((left + x) * scale, (top + y) * scale, (left + x + 1) * scale, (top + y + 1) * scale))
        # The line the letters stand on.
        base = (index // per_row) * cell_h + 8
        image.paste((40, 60, 110), ((left - 1) * scale, base * scale, (left + cell_w - 1) * scale, base * scale + 1))
    image.save(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--sheet", help="also write a picture of every glyph")
    parser.add_argument("--check", action="store_true", help="fail when main/pixel_glyphs.inc is out of date")
    args = parser.parse_args()
    text = render()
    if args.check:
        if not OUT.exists() or OUT.read_text() != text:
            sys.exit("main/pixel_glyphs.inc is out of date: run tools/pixel_glyphs.py")
        print("pixel_glyphs.inc is up to date (%d glyphs)" % len(GLYPHS))
    else:
        OUT.write_text(text)
        print("Wrote %s (%d glyphs)" % (OUT.relative_to(ROOT), len(GLYPHS)))
    if args.sheet:
        sheet(args.sheet)


if __name__ == "__main__":
    main()
