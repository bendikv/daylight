#!/usr/bin/env python3
"""The cat's sounds (main/cat_voice.h): recordings of cats, and the tool that writes them into the firmware.

Each sound is one or more takes cut from a recording that its maker gave to the public domain
(LICENSES/cat-sounds.md says who and where). The cuts are the WAV files in tools/cat_sounds:
22.05 kHz, mono, 16 bits. This tool takes out what the small speaker cannot play and would only
use up its range (the lowest notes), fades the ends, brings each take to full scale and writes it
eight bits a sample (mu-law, as a telephone line does) into main/cat_sounds.c.

Two things are done to a take so that it can be heard at the low level the cat plays at. A purr
is far louder breathing in than out: "even" brings the two halfway together. The claws, the
kibble and the purr are a few sharp clicks over much quieter sound: "press" rounds the clicks
off, which lets everything under them be played louder. The calls are left as they were recorded.

Change a cut or the list here, then run:  python3 tools/cat_sounds.py
                                          python3 tools/cat_sounds.py --wav DIR   (each take as the device plays it)
"""
import math
import struct
import sys
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CUTS = ROOT / "tools" / "cat_sounds"
RATE = 22050
FULL = 30000  # of 32767: the loudest sample of a take

# The order of cat_says_t in main/cat.h.
SOUNDS = ["meow", "trill", "purr", "sneeze", "crunch", "scratch"]
# (sound, file, nothing under this many Hz, fade in ms, fade out ms, even, press)
# even: 0 leaves the loud and quiet parts as they are, 1 would make them equally loud.
# press: 1 leaves the peaks alone; 2 lets the rest be about twice as loud under the same peak.
TAKES = [
    ("meow", "meow.wav", 200, 8, 90, 0, 1),
    ("trill", "trill-1.wav", 200, 20, 40, 0, 1),
    ("trill", "trill-2.wav", 200, 20, 40, 0, 1),
    ("purr", "purr.wav", 260, 150, 350, 0.5, 1.6),
    ("sneeze", "sneeze-1.wav", 200, 4, 40, 0, 1),
    ("sneeze", "sneeze-2.wav", 200, 4, 40, 0, 1),
    ("crunch", "crunch-1.wav", 300, 6, 40, 0, 2),
    ("crunch", "crunch-2.wav", 300, 6, 40, 0, 2),
    ("scratch", "scratch-1.wav", 300, 6, 60, 0, 2.4),
    ("scratch", "scratch-2.wav", 300, 6, 60, 0, 2.4),
]

def read(path):
    with wave.open(str(path)) as w:
        assert (w.getnchannels(), w.getsampwidth(), w.getframerate()) == (1, 2, RATE), f"{path.name}: 22.05 kHz, mono, 16 bits"
        return [v / 32768 for (v,) in struct.iter_unpack("<h", w.readframes(w.getnframes()))]


def without_low(x, hz):
    """Two passes of a second-order high-pass, forward then backward, so nothing is moved in time."""
    w = 2 * math.pi * hz / RATE
    alpha = math.sin(w) / (2 * 0.7071)
    a0 = 1 + alpha
    b0, b1, a1, a2 = (1 + math.cos(w)) / 2 / a0, -(1 + math.cos(w)) / a0, -2 * math.cos(w) / a0, (1 - alpha) / a0

    def once(v):
        out, x1, x2, y1, y2 = [], 0.0, 0.0, 0.0, 0.0
        for s in v:
            y = b0 * s + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2
            x2, x1, y2, y1 = x1, s, y1, y
            out.append(y)
        return out

    return once(once(x)[::-1])[::-1]


def faded(x, in_ms, out_ms):
    a, b = int(RATE * in_ms / 1000), int(RATE * out_ms / 1000)
    x = list(x)
    for i in range(a):
        x[i] *= (1 - math.cos(math.pi * i / a)) / 2
    for i in range(b):
        x[-1 - i] *= (1 - math.cos(math.pi * i / b)) / 2
    return x


def evened(x, much):
    """Turns the quiet stretches up: by `much` of the way to the loudest one, and never over four times."""
    if not much: return x
    half = int(RATE * 0.06)
    squares = [0.0]
    for v in x: squares.append(squares[-1] + v * v)
    level = [math.sqrt((squares[min(len(x), i + half)] - squares[max(0, i - half)]) / (min(len(x), i + half) - max(0, i - half)))
             for i in range(len(x))]
    for _ in range(2):  # twice a moving average of 60 ms: no step in the gain
        sums = [0.0]
        for v in level: sums.append(sums[-1] + v)
        level = [(sums[min(len(x), i + half)] - sums[max(0, i - half)]) / (min(len(x), i + half) - max(0, i - half)) for i in range(len(x))]
    top = max(level)
    return [v * min(4.0, (top / max(l, 1e-9)) ** much) for v, l in zip(x, level)]


def pressed(x, drive):
    if drive <= 1: return x
    top = max(abs(v) for v in x)
    return [math.tanh(drive * v / top) for v in x]


def pack(sample):
    """One sample as G.711 mu-law."""
    sign = 0x80 if sample < 0 else 0
    value = min(abs(sample), 32635) + 0x84
    exponent = value.bit_length() - 8
    return ~(sign | exponent << 4 | (value >> (exponent + 3)) & 0x0F) & 0xFF


def unpack(byte):
    byte = ~byte & 0xFF
    value = (((byte & 0x0F) << 3) + 0x84 << ((byte & 0x70) >> 4)) - 0x84
    return -value if byte & 0x80 else value


def encode(samples):
    packed = bytes(pack(s) for s in samples)
    return packed, [unpack(b) for b in packed]


def take(file, cut_hz, fade_in, fade_out, even, press):
    x = faded(pressed(evened(without_low(read(CUTS / file), cut_hz), even), press), fade_in, fade_out)
    top = max(abs(v) for v in x)
    wanted = [round(v / top * FULL) for v in x]
    packed, heard = encode(wanted)
    noise = sum((a - b) ** 2 for a, b in zip(wanted, heard)) or 1
    return {
        "file": file, "packed": packed, "heard": heard, "samples": len(wanted), "peak": max(abs(v) for v in heard),
        "rms": math.sqrt(sum(v * v for v in heard) / len(heard)),
        "kept": 10 * math.log10(sum(v * v for v in wanted) / noise),
    }


def main():
    takes = [(sound, take(*rest)) for sound, *rest in TAKES]
    assert [s for s in SOUNDS if any(t[0] == s for t in takes)] == SOUNDS and [t[0] for t in takes] == sorted(
        (t[0] for t in takes), key=SOUNDS.index), "takes of one sound together, in the order of SOUNDS"
    if len(sys.argv) == 3 and sys.argv[1] == "--wav":
        out = Path(sys.argv[2])
        out.mkdir(parents=True, exist_ok=True)
        for _, t in takes:
            with wave.open(str(out / t["file"]), "wb") as w:
                w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
                w.writeframes(struct.pack(f"<{t['samples']}h", *t["heard"]))
        print(f"{len(takes)} takes in {out}")
        return
    assert len(sys.argv) == 1, __doc__

    lines = ['/* Written by tools/cat_sounds.py from the recordings in tools/cat_sounds. Do not edit. */',
             '#include "cat_sounds.h"', '']
    total = 0
    for n, (sound, t) in enumerate(takes):
        lines.append(f"/* {sound}: {t['file']}, {t['samples'] / RATE:.2f} s */")
        lines.append(f"static const uint8_t take_{n}[] = {{")
        data = t["packed"]
        lines += ["    " + ",".join(str(b) for b in data[i:i + 32]) + "," for i in range(0, len(data), 32)]
        lines.append("};")
        total += len(data)
    lines += ["", "const cat_take_t cat_takes[CAT_TAKES] = {"]
    lines += [f"    {{take_{n}, {t['samples']}, {t['peak']}}}, /* {sound} */" for n, (sound, t) in enumerate(takes)]
    lines += ["};", "const uint8_t cat_take_first[CAT_SOUNDS + 1] = {" +
              ", ".join(str(next((n for n, t in enumerate(takes) if t[0] == s), len(takes))) for s in SOUNDS + [None]) + "};", ""]
    (ROOT / "main" / "cat_sounds.c").write_text("\n".join(lines))
    (ROOT / "main" / "cat_sounds.h").write_text(f"""/* Written by tools/cat_sounds.py. Do not edit. */
#pragma once
#include "cat.h"

#ifdef __cplusplus
extern "C" {{
#endif

/* The cat's sounds as recorded: {RATE} Hz, mono, eight bits a sample (G.711
   mu-law). */
enum {{ CAT_TAKES = {len(takes)}, CAT_TAKE_LONGEST = {max(t['samples'] for _, t in takes)} }};
typedef struct {{
    const uint8_t *data;
    uint32_t samples;
    int16_t peak; /* its loudest sample once unpacked */
}} cat_take_t;
extern const cat_take_t cat_takes[CAT_TAKES];
/* The takes of sound s are cat_take_first[s] up to cat_take_first[s + 1]. */
extern const uint8_t cat_take_first[CAT_SOUNDS + 1];

#ifdef __cplusplus
}}
#endif
""")
    for sound, t in takes:
        print(f"{sound:8s} {t['file']:14s} {t['samples'] / RATE:5.2f} s  {len(t['packed']):6d} bytes  peak {t['peak']:5d}  "
              f"rms {t['rms']:5.0f}  crest {20 * math.log10(t['peak'] / t['rms']):4.1f} dB  kept {t['kept']:4.1f} dB")
    print(f"{len(takes)} takes, {total} bytes in main/cat_sounds.c")


if __name__ == "__main__":
    main()
