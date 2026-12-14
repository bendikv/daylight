#!/usr/bin/env python3
"""The cat's drawings (main/cat.h), kept as text, and the tool that writes them into the firmware.

One cell is 2x2 device pixels; a pose is 20x16 cells (40x32 pixels), standing on its bottom row.
. clear   # ink (outline)   o coat   - shade   y yellow   s sky   d deep
n nose, t tongue, e inner ear: the one pink that is not in the kit's palette.

Change a drawing here, then run:  python3 tools/cat_art.py   (writes main/cat_art.c and main/cat_art.h)
                                  python3 tools/cat_art.py --sheet FILE.png   (all drawings on one picture)
"""
W, H = 20, 16
F = {}

def frame(name, rows):
    assert len(rows) <= H, (name, len(rows))
    rows = [''] * (H - len(rows)) + list(rows)          # frames stand on the bottom row
    out = []
    for r in rows:
        assert len(r) <= W, (name, r, len(r))
        out.append(r.ljust(W, '.'))
    F[name] = out
    return out

def patch(name, base, changes, dx=0):
    """changes: {row: (col, text)} or {row: [(col, text), ...]} written over a copy of base."""
    rows = [list(r) for r in F[base]]
    for row, items in changes.items():
        if isinstance(items, tuple): items = [items]
        for col, text in items:
            for i, c in enumerate(text):
                if c != ' ': rows[row][col + i + dx] = c
    F[name] = [''.join(r) for r in rows]
    return F[name]

# ---------------------------------------------------------------- sitting, facing you
frame('sit', [
    "...#.......#",
    "..#e#.....#e#",
    "..#oo#####oo#",
    "..#ooooooooo#",
    "..#o#ooooo#o#",
    "..#o#ooooo#o#",
    "..#oooonoooo#",
    "...#ooooooo#",
    "...#ooooooo#",
    "..#ooooooooo#",
    "..#ooooooooo#",
    "..#oo#ooo#oo#",
    "..#oo#ooo#oo#",
    "..#oo#ooo#oo#",
    "..###########",
])
TAIL = {
 'a': {9: (12, "#...##"), 10: (12, "#..#oo#"), 11: (12, "#...#o#"), 12: (12, "#..#oo#"), 13: (12, "###ooo#"), 14: (12, "ooooo#"), 15: (12, "#####")},
 'b': {9: (12, "#....##"), 10: (12, "#...#oo#"), 11: (12, "#...#o#"), 12: (12, "#..#oo#"), 13: (12, "###ooo#"), 14: (12, "ooooo#"), 15: (12, "#####")},
 'c': {11: (12, "#.....##"), 12: (12, "#..##oo#"), 13: (12, "###ooo#"), 14: (12, "ooooo#"), 15: (12, "#####")},
 'd': {13: (12, "########"), 14: (12, "ooooooo#"), 15: (12, "########")},
}
for k, t in TAIL.items(): patch('sit_' + k, 'sit', t)
EYES = {
 'blink': {5: [(4, "o"), (10, "o")], 6: [(4, "#"), (10, "#")]},
 'happy': {5: [(3, "o#o"), (9, "o#o")], 6: [(3, "#o#"), (9, "#o#")]},
 'shut':  {5: [(3, "#oo"), (9, "oo#")], 6: [(3, "o##"), (9, "##o")]},
 'wide':  {5: [(4, "##"), (9, "##")], 6: [(4, "##"), (9, "##")]},
}
for k, e in EYES.items(): patch('sit_' + k, 'sit_a', e)
patch('sit_meow', 'sit_a', {7: (6, "#t#"), 8: (6, "###")})

def shift(name, base, box, dy, dx=0):
    """Moves the cells of box (c0, r0, c1, r1 inclusive) by dy rows and dx columns; what they leave is clear."""
    c0, r0, c1, r1 = box
    src = F[base]
    rows = [list(r) for r in src]
    for r in range(r0, r1 + 1):
        for c in range(c0, c1 + 1): rows[r][c] = '.'
    for r in range(r0, r1 + 1):
        for c in range(c0, c1 + 1):
            if src[r][c] != '.' and 0 <= r + dy < H and 0 <= c + dx < W: rows[r + dy][c + dx] = src[r][c]
    F[name] = [''.join(r) for r in rows]
    return F[name]

# ---------------------------------------------------------------- on four legs, facing right
frame('stand', [
    "............#.....#.",
    "...........#e#...#e#",
    "...........#oo###oo#",
    "..#........#ooooooo#",
    ".#o#.......#oo#oo#o#",
    ".#o#.......#oo#oo#o#",
    ".#o#.......#oooonoo#",
    ".#o#########ooooooo#",
    ".#oooooooooooooooo#.",
    "..#ooooooooooooooo#.",
    "..#oooooooooooooo#..",
    "..#oo#oo####oo#oo#..",
    "..#oo#oo#..#oo#oo#..",
    "..#######..#######..",
])
patch('walk_a', 'stand', {14: (2, "#oo####..####oo#"), 15: (2, "####.........####")})
patch('walk_b', 'stand', {14: (2, "####oo#..#oo####"), 15: (2, "...####..####...")})
# tail held straight up, eyes closed: rubbing its head on something
patch('rub_a', 'stand', {2: (1, "###"), 3: (1, "#o#"), 4: (1, "#o#"), 5: (1, "#o#"), 6: [(14, "o"), (17, "o")], 7: [(13, "##"), (16, "##")]})
shift('rub_b', 'rub_a', (11, 2, 19, 9), 1)
patch('rub_b', 'rub_b', {2: (11, "........."), 10: (19, "#")})
# head down in the bowl
frame('eat_a', [
    "..#",
    ".#o#",
    ".#o#........#.....#.",
    ".#o#.......#e#...#e#",
    ".#o#########oo###oo#",
    ".#ooooooooo#ooooooo#",
    "..#oooooooo#o##o##o#",
    "..#oooooooo#ooooooo#",
    "..#oo#oo####ooonooo#",
    "..#oo#oo#...#ooooo#.",
    "..#######....#####..",
])
shift('eat_b', 'eat_a', (11, 7, 19, 15), -1)
patch('eat_b', 'eat_b', {9: (11, "#"), 14: (11, "##")})
# squatting, tail up
frame('squat', [
    "..#.........#.....#.",
    ".#o#.......#e#...#e#",
    ".#o#.......#oo###oo#",
    ".#o#..####.#ooooooo#",
    ".#o###oooo##o##o##o#",
    ".#ooooooooo#ooooooo#",
    "..#oooooooo#oooonoo#",
    "..#ooooooooooooooo#.",
    "..#oooooooooooooo#..",
    "..#ooo#oooo#oo#oo#..",
    "..#ooo#oooo#oo#oo#..",
    "..################..",
])
patch('squat_b', 'squat', {8: [(12, "#oo"), (15, "oo#")], 9: [(12, "o##"), (15, "##o")]})

# ---------------------------------------------------------------- upright against an edge, sharpening its claws
frame('claws_a', [
    "........#.....#.....",
    ".......#e#...#e#....",
    ".......#oo###oo#.##.",
    ".......#ooooooo##oo#",
    ".......#oo#oo#o#ooo#",
    ".......#oo#oo#ooo##.",
    ".......#oooonoo##...",
    "........#oooooo#.##.",
    ".......#oooooooo#oo#",
    "......#ooooooooooo#.",
    "......#ooooooo####..",
    ".##...#ooooooo#.....",
    "#oo#..#oo#ooo#......",
    ".#oo###oo#ooo#......",
    "..############......",
])
frame('claws_b', [
    "........#.....#.....",
    ".......#e#...#e#....",
    ".......#oo###oo#....",
    ".......#ooooooo#.##.",
    ".......#oo#oo#o##oo#",
    ".......#oo#oo#o#ooo#",
    ".......#oooonooo##..",
    "........#oooooo##...",
    ".......#ooooooo#.##.",
    "......#oooooooo##oo#",
    "......#oooooooooo##.",
    ".##...#ooooooo###...",
    "#oo#..#oo#ooo#......",
    ".#oo###oo#ooo#......",
    "..############......",
])
# ---------------------------------------------------------------- on its rump, one leg up, licking its tummy
frame('tummy_a', [
    "..............##....",
    ".............#oo#...",
    "....#.....#..#oo#...",
    "...#e#...#e#.#oo#...",
    "...#oo###oo##oo#....",
    "...#ooooooo#ooo#....",
    "...#o##o##o#ooo#....",
    "..##ooonooo#ooo#....",
    ".#o#oootooo#ooo#....",
    ".#oo#ooooo#oooo#....",
    ".#ooo#####ooooo#....",
    ".#ooooooooooooo###..",
    ".#oooooooooooooooo#.",
    "..################..",
])
frame('tummy_b', [
    "..............##....",
    ".............#oo#...",
    ".............#oo#...",
    "....#.....#..#oo#...",
    "...#e#...#e##oo#....",
    "...#oo###oo#ooo#....",
    "...#ooooooo#ooo#....",
    "..##o##o##o#ooo#....",
    ".#o#ooonooo#ooo#....",
    ".#oo#ootoo#oooo#....",
    ".#ooo##t##ooooo#....",
    ".#ooooooooooooo###..",
    ".#oooooooooooooooo#.",
    "..################..",
])
# ---------------------------------------------------------------- washing its face with a paw
patch('wash_a', 'sit_d', {5: [(4, "o"), (10, "o")], 6: [(3, "##"), (10, "##")], 7: (1, ".#"), 8: (0, "###oot"), 9: (0, "#oooo#"), 10: (0, ".####o")})
patch('wash_b', 'sit_d', {5: [(4, "o"), (10, "o")], 6: [(3, "oo"), (10, "##")], 4: (0, ".##"), 5: (0, "#oo#"), 6: (0, "#ooo#"), 7: (0, ".#oo#"), 8: (1, "#o#"), 9: (1, "#oo")})
patch('wash_c', 'sit_d', {5: [(4, "o"), (10, "o")], 6: [(3, "oo"), (10, "##")], 2: (0, ".##"), 3: (0, "#oo#"), 4: (0, "#ooo"), 5: (0, ".#oo"), 6: (1, "#oo"), 7: (1, "#oo"), 8: (1, ".#o"), 9: (2, "#o")})
# ---------------------------------------------------------------- asleep, curled up
frame('sleep_a', [
    "...#.......#........",
    "..#e#.....#e#.####..",
    "..#oo#####oo##oooo#.",
    "..#ooooooooo#oooooo#",
    "..#o##ooo##o#oooooo#",
    "..#ooooooooo#oooooo#",
    "..#oooonoooo#oooooo#",
    "..##ooooooo##oooooo#",
    ".#ooooooooooooooooo#",
    "..#################.",
])
frame('sleep_b', [
    "...#.......#..####..",
    "..#e#.....#e##oooo#.",
    "..#oo#####oo#oooooo#",
    "..#ooooooooo#oooooo#",
    "..#o##ooo##o#oooooo#",
    "..#ooooooooo#oooooo#",
    "..#oooonoooo#oooooo#",
    "..##ooooooo##oooooo#",
    ".#ooooooooooooooooo#",
    "..#################.",
])
# ---------------------------------------------------------------- play: bow, leap, bat
frame('bow', [
    "..##................",
    ".#oo#...............",
    "..#oo#####..........",
    "..#ooooooo#.#.....#.",
    "..#oooooooo#e#...#e#",
    "..#oooooooo#oo###oo#",
    "..#oo#ooooo#ooooooo#",
    "..#oo#.#ooo#o#ooo#o#",
    "..#oo#..#oo#o#ooo#o#",
    "..#oo#...###ooonooo#",
    "..####......#######.",
])
frame('leap', [
    "............#.....#.",
    "...........#e#...#e#",
    "##.........#oo###oo#",
    "#o##.......#ooooooo#",
    ".#oo########o#ooo#o#",
    "..#oooooooooo#ooo#o#",
    "..#oooooooooooonoo#.",
    ".#ooooooooooooooo#..",
    "#oo###########ooo##.",
    "#o#...........#ooo#."[:20],
    "##.............###..",
    "",
    "",
])
patch('bow_b', 'bow', {5: (0, ".##."), 6: (0, "#oo#.")})
# ---------------------------------------------------------------- seen from behind, at the sun or the moon
# Its back to you, front paws up either side of its head. The tips of its ears are the top row.
SHOULDERS = [
    "..#oo##oooooo##oo#..",
    "...#oooooooooooo#...",
    "....##oooooooo##....",
    ".....#oooooooo#.....",
    ".....#oooooooo#.....",
]
HIND = [
    ".....#oooooooo#.....",
    "....#oooooooooo#....",
    "....#ooo####ooo#....",
    "....#ooo#oo#ooo#....",
    "....#oo##oo##oo#....",
    "....#####oo#####....",
    ".......#oo#.........",
    ".......###..........",
]
# hanging: both paws level
frame('back_hang', [
    ".......#....#.......",
    "...#..#e#..#e#..#...",
    "..#o#.#oo##oo#.#o#..",
] + SHOULDERS + HIND)
# climbing: one paw reaches up, then the other
frame('back_hang_a', [
    "...#...#....#.......",
    "..#o#.#e#..#e#......",
    "..#o#.#oo##oo#.##...",
] + SHOULDERS + HIND)
frame('back_hang_b', [
    ".......#....#...#...",
    "......#e#..#e#.#o#..",
    "...##.#oo##oo#.#o#..",
] + SHOULDERS + HIND)
# going up: both paws reaching, legs straight behind it, and the air it leaves
frame('back_jump', [
    "...#...#....#...#...",
    "..#o#.#e#..#e#.#o#..",
    "..#o#.#oo##oo#.#o#..",
] + SHOULDERS[:4] + [
    ".....#oo####oo#.....",
    ".....#oo#oo#oo#.....",
    ".....####oo####.....",
    ".........##.........",
    "",
    "",
    "......o..oo..o......",
    ".......o.oo.o.......",
])
# sliding off: paws dragging, hind legs spread
frame('back_slide', [
    ".......#....#.......",
    "...#..#e#..#e#..#...",
    "..#o#.#oo##oo#.#o#..",
] + SHOULDERS + [
    ".....#oooooooo#.....",
    "....#ooo####ooo#....",
    "...#oooo#oo#oooo#...",
    "..#ooo###oo###ooo#..",
    "..#oo#..#oo#..#oo#..",
    "..####..#oo#..####..",
    "........#oo#........",
    ".........##.........",
])
# a front paw swats, seen from the side
patch('pat_a', 'stand', {12: (17, "oo#"), 13: (14, "######"), 14: (14, "#....."), 15: (11, "####.....")})
patch('pat_b', 'stand', {13: (14, "#ooo##"), 14: (14, "##ooo#"), 15: (11, "####.###.")})
patch('caught', 'sit_c', {5: [(3, "o#o"), (9, "o#o")], 6: [(3, "#o#"), (9, "#o#")], 11: (0, "###"), 12: (0, "ooo#"), 13: (0, "###")})
# ---------------------------------------------------------------- sneeze, flat ears
shift('sneeze_a', 'sit_shut', (2, 1, 12, 8), -1)
patch('sneeze_a', 'sneeze_a', {8: (3, "#ooooooo#")})
patch('sneeze_b', 'sit_shut', {7: (6, "###"), 8: (6, "#t#")})
shift('sneeze_b', 'sneeze_b', (2, 1, 12, 8), 1)
patch('flat', 'sit_d', {1: (3, "o.......o".replace('o', '.')), 2: [(1, "##"), (12, "##")], 3: [(0, "#ee##"), (10, "##ee#")], 5: [(3, "#o"), (10, "o#")], 6: [(3, "o#"), (10, "#o")]})
# ---------------------------------------------------------------- things (small frames, placed by the program)
PROPS = {
 'yarn_a': [".####.", "#yyyy#", "#y##y#", "#yy#y#", "#yyyy#", ".####."],
 'yarn_b': [".####.", "#yyyy#", "#yy#y#", "#y##y#", "#yyyy#", ".####."],
 'yarn_c': [".####.", "#yyyy#", "#y#yy#", "#y##y#", "#yyyy#", ".####."],
 'yarn_d': [".####.", "#yyyy#", "#y##y#", "#y#yy#", "#yyyy#", ".####."],
 'bowl_full': ["..yyyy..", ".yyyyyy.", "########", "#ssssss#", ".#ssss#.", "..####.."],
 'bowl_half': ["........", "..yy.y..", "########", "#ssssss#", ".#ssss#.", "..####.."],
 'bowl_empty': ["........", "........", "########", "#ssssss#", ".#ssss#.", "..####.."],
 'pile': ["...-o....", "....-o...", "...y-o#..", "..-ooo#..",
          "..###-o#.", ".y-oooo#.", "-oooo#oo#", ".#######."],
 'heart': [".#.#.", "#y#y#", "#yyy#", ".#y#.", "..#.."],
 'zed': ["###", ".#.", "###"],
 'bang': ["###", "#y#", "#y#", "###", "#y#", "###"],
 'burst': ["#..#.", ".#...", "...##", ".#...", "#..#."],
}


# Home and Cat Orbit use identical chocolate tones, independent of fur.
PILE_INK = [0, 0x723324, 0xbf6131, 0xf79d4f, 0xffda82]
SYMBOLS = ".#o-ysdnte"
ORDER = ['sit', 'sit_a', 'sit_b', 'sit_c', 'sit_d', 'sit_blink', 'sit_happy', 'sit_shut', 'sit_wide', 'sit_meow',
         'stand', 'walk_a', 'walk_b', 'rub_a', 'rub_b', 'eat_a', 'eat_b', 'squat', 'squat_b', 'claws_a', 'claws_b',
         'tummy_a', 'tummy_b', 'wash_a', 'wash_b', 'wash_c', 'sleep_a', 'sleep_b', 'bow', 'bow_b', 'leap',
         'pat_a', 'pat_b', 'caught', 'sneeze_a', 'sneeze_b', 'flat', 'back_jump', 'back_hang', 'back_hang_a', 'back_hang_b', 'back_slide']


def packed(rows):
    cells = [SYMBOLS.index(c) for row in rows for c in row]
    if len(cells) % 2: cells.append(0)
    return [cells[i] | cells[i + 1] << 4 for i in range(0, len(cells), 2)]


def write(folder):
    assert sorted(ORDER) == sorted(F), sorted(set(ORDER) ^ set(F))
    names = lambda prefix, keys: ", ".join(prefix + k.upper() for k in keys)
    h = ["/* Written by tools/cat_art.py from the drawings kept there. Do not edit. */", "#pragma once", "#include <stdint.h>", "",
         "enum { CAT_ART_W = %d, CAT_ART_H = %d };" % (W, H),
         "/* A cell is four bits: 0 clear, 1 ink, 2 coat, 3 shade, 4 yellow, 5 sky, 6 deep, 7 nose, 8 tongue, 9 inner ear. */",
         "typedef enum { %s, CAT_POSES } cat_pose_t;" % names("CAT_", ORDER),
         "typedef enum { %s, CAT_PROPS } cat_prop_t;" % names("CAT_", PROPS),
         "typedef struct { uint8_t w, h; const uint8_t *cells; } cat_prop_art_t;",
         "extern const uint8_t cat_poses[CAT_POSES][CAT_ART_W * CAT_ART_H / 2];",
         "extern const cat_prop_art_t cat_props[CAT_PROPS];",
         "extern const int cat_pile_ink[5];", ""]
    c = ["/* Written by tools/cat_art.py from the drawings kept there. Do not edit. */", '#include "cat_art.h"', "",
         "const uint8_t cat_poses[CAT_POSES][CAT_ART_W * CAT_ART_H / 2] = {"]
    for name in ORDER:
        data = packed(F[name])
        c.append("    /* %s */ {%s}," % (name, ",".join(str(b) for b in data)))
    c.append("};")
    for name, rows in PROPS.items():
        c.append("static const uint8_t prop_%s[] = {%s};" % (name, ",".join(str(b) for b in packed(rows))))
    c.append("const cat_prop_art_t cat_props[CAT_PROPS] = {")
    for name, rows in PROPS.items():
        c.append("    {%d, %d, prop_%s}," % (len(rows[0]), len(rows), name))
    c.append("};")
    c.append("const int cat_pile_ink[5] = {%s};" % ", ".join(hex(c) for c in PILE_INK))
    open(folder + "/cat_art.h", "w").write("\n".join(h))
    open(folder + "/cat_art.c", "w").write("\n".join(c) + "\n")
    print("%d poses, %d things" % (len(ORDER), len(PROPS)))


def sheet(path):
    from PIL import Image
    ink = {'#': (6, 8, 16), 'o': (252, 255, 255), '-': (203, 218, 255), 'y': (255, 235, 88), 's': (148, 176, 255),
           'd': (22, 46, 148), 'n': (255, 143, 168), 't': (255, 143, 168), 'e': (255, 143, 168)}
    items = [(k, F[k]) for k in ORDER] + list(PROPS.items())
    scale, per_row = 4, 8
    picture = Image.new("RGB", (per_row * (W * scale + 8), ((len(items) + per_row - 1) // per_row) * (H * scale + 8)), (40, 72, 245))
    pile = {SYMBOLS[i]: tuple(color.to_bytes(3, 'big')) for i, color in enumerate(PILE_INK)}
    for n, (name, rows) in enumerate(items):
        ox, oy = (n % per_row) * (W * scale + 8) + 4, (n // per_row) * (H * scale + 8) + 4 + (H - len(rows)) * scale
        for r, row in enumerate(rows):
            for col, ch in enumerate(row):
                if ch != '.':
                    picture.paste((pile if name == "pile" else ink)[ch], (ox + col * scale, oy + r * scale, ox + (col + 1) * scale, oy + (r + 1) * scale))
    picture.save(path)


if __name__ == "__main__":
    import os, sys
    if len(sys.argv) == 3 and sys.argv[1] == "--sheet": sheet(sys.argv[2])
    else: write(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "main"))
