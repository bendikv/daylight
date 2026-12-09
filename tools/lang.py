#!/usr/bin/env python3
"""The Russian of the screen (main/lang.h), and the tool that writes it into the firmware.

tools/lang/ru.po holds one entry for every English text the firmware passes through tr(), tr_n(),
tr_at() or N_(): the usual gettext file, so any PO editor opens it. A text said another way in one
place, tr_at("place", "English"), is an entry with msgctxt "place".

    python3 tools/lang.py            checks the file against the sources and writes main/lang_ru.c
    python3 tools/lang.py --update   first adds the texts the file lacks (empty, to be filled in) and
                                     drops the ones no source asks for
    python3 tools/lang.py --missing  lists the entries still empty

The check fails, and nothing is written, when a text has no Russian, when the Russian asks for
other values than the English (%u, %s ...) or in another order, when it begins or ends with other
space, or when the pixel fonts cannot draw a character of it.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PO = ROOT / "tools" / "lang" / "ru.po"
OUT = ROOT / "main" / "lang_ru.c"
SKIP = {"lang.h", "lang.c", "lang_ru.c", "cat_sounds.c", "cat_art.c"}

HEADER = '''# Daylight in Russian. tools/lang.py reads this file; see main/lang.h.
msgid ""
msgstr ""
"Language: ru\\n"
"Content-Type: text/plain; charset=UTF-8\\n"
"Plural-Forms: nplurals=3; plural=(n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<12 || n%100>14) ? 1 : 2);\\n"
'''

ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'", "?": "?", "0": "\0", "r": "\r"}


def unescape(body):
    """The bytes a C string literal stands for, as text."""
    out = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != "\\":
            out += c.encode()
            i += 1
        elif body[i + 1] == "x":
            j = i + 2
            while j < len(body) and body[j] in "0123456789abcdefABCDEF": j += 1
            out.append(int(body[i + 2:j], 16) & 0xFF)
            i = j
        elif body[i + 1] in "01234567":
            j = i + 1
            while j < len(body) and j < i + 4 and body[j] in "01234567": j += 1
            out.append(int(body[i + 1:j], 8))
            i = j
        else:
            out += ESCAPES[body[i + 1]].encode()
            i += 2
    return out.decode()


def escape(text):
    return text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t")


LITERAL = r'"((?:[^"\\\n]|\\.)*)"'
AT = "\x04"  # between a place and its English, in a key


def literals(text):
    """One or more string literals side by side, as one text; None when there is anything else."""
    parts, rest = [], text.strip()
    while rest:
        m = re.match(LITERAL, rest)
        if not m: return None
        parts.append(unescape(m.group(1)))
        rest = rest[m.end():].lstrip()
    return "".join(parts) if parts else None


def arguments(source, start):
    """The arguments of the call whose '(' is at start, split at its own commas."""
    depth, i, piece, out, quote = 0, start, [], [], None
    while i < len(source):
        c = source[i]
        if quote:
            piece.append(c)
            if c == "\\":
                piece.append(source[i + 1])
                i += 1
            elif c == quote: quote = None
        elif c in "\"'":
            quote = c
            piece.append(c)
        elif c in "([{":
            depth += 1
            if depth > 1: piece.append(c)
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                out.append("".join(piece))
                return out
            piece.append(c)
        elif c == "," and depth == 1:
            out.append("".join(piece))
            piece = []
        else: piece.append(c)
        i += 1
    raise ValueError("a call that does not end")


def wanted():
    """What the sources ask for: {english: [where...]} and {one: (many, [where...])}."""
    lines, counts = {}, {}
    for path in sorted((ROOT / "main").glob("*.[ch]")) + sorted((ROOT / "main").glob("*.inc")):
        if path.name in SKIP: continue
        source = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), path.read_text(), flags=re.S)
        for m in re.finditer(r"\b(tr_n|tr_at|tr|N_)\s*\(", source):
            where = f"main/{path.name}:{source.count(chr(10), 0, m.start()) + 1}"
            args = arguments(source, m.end() - 1)
            if m.group(1) == "tr_n":
                one, many = (literals(a) for a in args[-2:]) if len(args) == 3 else (None, None)
                if one is None or many is None: sys.exit(f"{where}: tr_n(count, \"one\", \"many\") takes its two texts as they are")
                if counts.setdefault(one, (many, []))[0] != many: sys.exit(f"{where}: \"{one}\" has two different plurals")
                counts[one][1].append(where)
            elif m.group(1) == "tr_at":
                place, text = (literals(a) for a in args) if len(args) == 2 else (None, None)
                if not place or not text: sys.exit(f"{where}: tr_at(\"place\", \"text\") takes both as they are")
                lines.setdefault(place + AT + text, []).append(where)
                lines.setdefault(text, []).append(where)  # what it says where the place has no Russian of its own
            else:
                text = literals(args[0]) if len(args) == 1 else None
                if text is None:
                    if m.group(1) == "N_": sys.exit(f"{where}: N_() takes a text as it is")
                    continue  # tr(variable): its texts are marked with N_() where they are written
                if text: lines.setdefault(text, []).append(where)
    # main/lang.c tests itself with these two.
    lines.setdefault("Settings", []).append("main/lang.c:1")
    counts.setdefault("%u file", ("%u files", []))[1].append("main/lang.c:1")
    return lines, counts


def read_po():
    """[(english, plural or None, [russian...], [comment lines])] in the order of the file."""
    entries, comments, current, field = [], [], None, None
    if not PO.exists(): return entries
    for raw in PO.read_text().split("\n") + [""]:
        line = raw.strip()
        if not line:
            if current and current.get("msgid", "") != "":
                forms = [current[k] for k in sorted(k for k in current if k.startswith("msgstr"))]
                place = current.get("msgctxt")
                entries.append(((place + AT if place else "") + current["msgid"], current.get("msgid_plural"), forms, current["#"]))
            current, field, comments = None, None, []
        elif line.startswith("#"):
            comments.append(line)
        else:
            m = re.match(r"(msgctxt|msgid_plural|msgid|msgstr(?:\[\d\])?)\s+" + LITERAL + "$", line)
            if m:
                if current is None: current = {"#": comments}
                field = m.group(1)
                current[field] = unescape(m.group(2))
            elif re.match(LITERAL + "$", line) and current is not None:
                current[field] += unescape(line[1:-1])
            else: sys.exit(f"{PO.name}: cannot read: {raw}")
    return entries


def write_po(lines, counts, have):
    """Every text the sources ask for, under the first file that asks, in the order it is met there."""
    def place(where):
        name, number = where[0].rsplit(":", 1)
        return name, int(number)
    out = [HEADER]
    items = [(place(w), e, None, w) for e, w in lines.items()] + [(place(w), one, many, w) for one, (many, w) in counts.items()]
    last = None
    for (name, _), english, many, where in sorted(items, key=lambda i: (i[0], i[1])):
        if name != last:
            out.append(f"# ---- {name} ----\n")
            last = name
        forms, notes = have.get((english, many), ([""] * (3 if many else 1), []))
        block = [n for n in notes if not n.startswith("#:") and not n.startswith("# ----")]
        block.append("#: " + " ".join(sorted({w.rsplit(":", 1)[0] for w in where})))
        if AT in english: block.append(f'msgctxt "{escape(english.split(AT)[0])}"')
        block.append(f'msgid "{escape(english.split(AT)[-1])}"')
        if many:
            block.append(f'msgid_plural "{escape(many)}"')
            block += [f'msgstr[{n}] "{escape(f)}"' for n, f in enumerate(forms)]
        else: block.append(f'msgstr "{escape(forms[0])}"')
        out.append("\n".join(block) + "\n")
    PO.write_text("\n".join(out))


def font_has():
    """The characters the pixel fonts draw (main/pixel_font.c)."""
    extras = {int(m, 16) for m in re.findall(r"^\s*\{(0x[0-9a-fA-F]+), \{", (ROOT / "main" / "pixel_glyphs.inc").read_text(), flags=re.M)}
    return lambda c: 32 <= c <= 126 or 0xA0 <= c <= 0xFF or 0x400 <= c <= 0x45F or c in extras or c == 10


VALUE = re.compile(r"%(?:%|[-+ 0#]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|z|j|t)?[diouxXcsfgeEGp])")


def faults(english, russian, drawn):
    asked = lambda t: [v for v in VALUE.findall(t) if v != "%%"]
    if not russian: return "has no Russian"
    if asked(english) != asked(russian): return f"asks for {asked(russian)}, the English for {asked(english)}"
    edge = lambda t: (len(t) - len(t.lstrip(" \n")), len(t) - len(t.rstrip(" \n")))
    if edge(english) != edge(russian): return "begins or ends with other space than the English"
    bad = sorted({c for c in russian if not drawn(ord(c))})
    if bad: return "has characters the fonts cannot draw: " + " ".join(f"{c} (U+{ord(c):04X})" for c in bad)
    return None


def c_text(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t").replace("??", "?\\?").replace(AT, '\\004" "') + '"'


def main():
    lines, counts = wanted()
    have = {(e, p): (forms, notes) for e, p, forms, notes in read_po()}
    option = sys.argv[1] if len(sys.argv) > 1 else ""
    if option == "--update":
        write_po(lines, counts, have)
        have = {(e, p): (forms, notes) for e, p, forms, notes in read_po()}
    elif option == "--missing":
        for (english, many), (forms, _) in have.items():
            if not all(forms): print(repr(english))
        return
    elif option: sys.exit(__doc__)

    drawn, wrong = font_has(), []
    asked = {(e, None) for e in lines} | {(one, many) for one, (many, _) in counts.items()}
    for key in sorted(asked - set(have), key=str): wrong.append(f"{key[0]!r}: not in {PO.name} (run with --update)")
    for key in sorted(set(have) - asked, key=str): wrong.append(f"{key[0]!r}: no source asks for it (run with --update)")
    for (english, many), (forms, _) in have.items():
        if (english, many) not in asked: continue
        for n, form in enumerate(forms):
            fault = faults(many if many and n else english.split(AT)[-1], form, drawn)
            if many and len(forms) != 3: fault = "needs three forms"
            if fault: wrong.append(f"{english!r}: {fault}")
    if wrong:
        print("\n".join(wrong[:60]))
        sys.exit(f"{len(wrong)} faults; main/lang_ru.c was not written")

    order = lambda text: text.encode()
    out = ["/* Written by tools/lang.py from tools/lang/ru.po. Do not edit. */", '#include "lang.h"', "",
           "const lang_line_t lang_ru_lines[] = {"]
    out += [f"    {{{c_text(e)}, {c_text(have[(e, None)][0][0])}}}," for e in sorted(lines, key=order)]
    out += ["};", "const unsigned lang_ru_line_count = sizeof(lang_ru_lines) / sizeof(lang_ru_lines[0]);", "",
            "const lang_count_t lang_ru_counts[] = {"]
    out += [f"    {{{c_text(one)}, {{{', '.join(c_text(f) for f in have[(one, counts[one][0])][0])}}}}}," for one in sorted(counts, key=order)]
    out += ["};", "const unsigned lang_ru_count_count = sizeof(lang_ru_counts) / sizeof(lang_ru_counts[0]);", ""]
    OUT.write_text("\n".join(out))
    print(f"{len(lines)} texts and {len(counts)} counts in main/{OUT.name}")


if __name__ == "__main__":
    main()
