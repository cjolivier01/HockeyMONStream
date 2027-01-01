#!/usr/bin/env python3
"""Make the four tables the shift number reader's tests are held to, under src/libs/shifts/testdata.

The reader (src/libs/shifts/NumberReader.cpp, docs/shift-detection.md) cuts a band of a picture, resizes it
to 128 x 32 as Pillow 13 does, scales it, runs a text recogniser and decodes its answer. This file is that
arithmetic written out in Python, which is the reference, and the makers of the tables:

  shift_reader_resize.inc   pictures made from a formula and the hash of what Pillow made of each, in the
                            pass order of Pillow 13 and with the horizontal pass first, as Pillow 10.2.0
                            runs it; hashes of the coefficients; the hash of the 256 scaled values
  shift_reader_decode.inc   made-up answers of the recogniser and what the decode makes of them
  shift_reader_smoke.inc    numbers drawn in a block font and what the released model reads in them
  shift_reader_stand_in.inc graphs of three nodes with the recogniser's tensors, or nearly: what a test opens
                            a session on where it has no model

No table holds a picture: a picture is a formula's, and the table holds its hash.

What it needs
  Python 3 and NumPy for everything.
  resize-run: Pillow. It is run twice, under Pillow 13 or later and under a Pillow before 13; a run stops
              where its Pillow's bytes are not those of the order written out here for it.
  smoke: onnxruntime and the model file (docs/shift-number-reader.json says which).
  decode and stand-in need neither, and no NumPy.

Usage
  shift_reader_fixtures.py resize-run RUN.json               (under each of the two Pillows)
  shift_reader_fixtures.py resize NEWER.json OLDER.json OUT.inc
  shift_reader_fixtures.py decode OUT.inc
  shift_reader_fixtures.py smoke MODEL.onnx OUT.inc
  shift_reader_fixtures.py stand-in OUT.inc

scripts/shift_reader_fixtures_test.py holds the four tables in the repository to this file.
"""
import decimal
import functools
import hashlib
import json
import math
import os
import struct
import sys

# ONNX Runtime's package sends what a process runs to Microsoft unless this is set before it is imported
# (docs/user-storage.md).
os.environ["ORT_DISABLE_TELEMETRY"] = "1"

OUT_W, OUT_H = 128, 32
PRECISION_BITS = 22  # Pillow's fixed point for eight-bit pictures
ORDER_PILLOW, ORDER_HORIZONTAL, ORDER_VERTICAL = "pillow", "horizontal", "vertical"

POSITIONS, TOKENS = 3, 95
END = 0
CHARSET = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"

GENERATOR = "scripts/shift_reader_fixtures.py"


# ---- The resize: Image.resize((128, 32), Image.BICUBIC) of an eight-bit RGB picture, written out.

def cubic(x):
    """Pillow's bicubic_filter with a = -0.5, in double precision, each operation rounded by itself."""
    if x < 0.0:
        x = -x
    if x < 1.0:
        return ((1.5 * x - 2.5) * x) * x + 1.0
    if x < 2.0:
        return (((x - 5.0) * x + 8.0) * x - 4.0) * -0.5
    return 0.0


def axis_coefficients(in_size, out_size):
    """Per output position: the first input position, the number of taps, and the taps as integers.

    Pillow's precompute_coeffs and normalize_coeffs_8bpc for the whole axis."""
    scale = float(in_size) / out_size
    filterscale = scale if scale >= 1.0 else 1.0
    support = 2.0 * filterscale
    inverse = 1.0 / filterscale
    first, count, taps = [], [], []
    for xx in range(out_size):
        center = (xx + 0.5) * scale
        xmin = int(center - support + 0.5)  # toward zero, as the C cast
        if xmin < 0:
            xmin = 0
        xmax = int(center + support + 0.5)
        if xmax > in_size:
            xmax = in_size
        n = xmax - xmin
        weights = [cubic((x + xmin - center + 0.5) * inverse) for x in range(n)]
        total = 0.0
        for w in weights:  # in this order, from 0.0
            total += w
        if total != 0.0:
            weights = [w / total for w in weights]
        fixed = [int(-0.5 + w * (1 << PRECISION_BITS)) if w < 0 else int(0.5 + w * (1 << PRECISION_BITS))
                 for w in weights]
        first.append(xmin)
        count.append(n)
        taps.append(fixed)
    return first, count, taps


def clip8(value):
    """Pillow's clip8: a shift that rounds down, then 0..255."""
    import numpy as np
    return np.clip(value >> PRECISION_BITS, 0, 255).astype(np.uint8)


def pass_horizontal(image, out_w):
    import numpy as np
    h, w, c = image.shape
    first, count, taps = axis_coefficients(w, out_w)
    out = np.empty((h, out_w, c), np.uint8)
    wide = image.astype(np.int64)
    for xx in range(out_w):
        k = np.asarray(taps[xx], np.int64)
        window = wide[:, first[xx]:first[xx] + count[xx], :]
        out[:, xx, :] = clip8((1 << (PRECISION_BITS - 1)) + np.tensordot(window, k, axes=([1], [0])))
    return out


def pass_vertical(image, out_h):
    import numpy as np
    h, w, c = image.shape
    first, count, taps = axis_coefficients(h, out_h)
    out = np.empty((out_h, w, c), np.uint8)
    wide = image.astype(np.int64)
    for yy in range(out_h):
        k = np.asarray(taps[yy], np.int64)
        window = wide[first[yy]:first[yy] + count[yy], :, :]
        out[yy, :, :] = clip8((1 << (PRECISION_BITS - 1)) + np.tensordot(window, k, axes=([0], [0])))
    return out


def vertical_first(in_w, in_h):
    """Pillow 13's choice: the vertical pass first where the height shrinks by more than twice the width."""
    return (in_h - OUT_H) > 0 and (in_h - OUT_H) > (in_w - OUT_W) * 2


def resize(image, order=ORDER_PILLOW):
    """uint8 [H, W, 3] to uint8 [32, 128, 3]. A pass whose axis already has its size is left out.

    ORDER_PILLOW is Pillow 13's order, ORDER_HORIZONTAL the horizontal pass first always, which Pillow
    10.2.0 runs. Each pass rounds to eight bits, so the two give other bytes."""
    import numpy as np
    image = np.ascontiguousarray(image, np.uint8)
    h, w, _ = image.shape
    if order == ORDER_PILLOW:
        order = ORDER_VERTICAL if vertical_first(w, h) else ORDER_HORIZONTAL
    if order == ORDER_HORIZONTAL:
        if w != OUT_W:
            image = pass_horizontal(image, OUT_W)
        if h != OUT_H:
            image = pass_vertical(image, OUT_H)
    else:
        if h != OUT_H:
            image = pass_vertical(image, OUT_H)
        if w != OUT_W:
            image = pass_horizontal(image, OUT_W)
    return image


def scale(pixels):
    """uint8 to float32: pixel / 127.5 - 1, both operations in single precision."""
    import numpy as np
    return pixels.astype(np.float32) / np.float32(127.5) - np.float32(1.0)


def formula_image(kind, width, height, seed=0):
    """A picture from a formula, uint8 [height, width, 3]; x is the column, y the row, c the channel, s the
    seed, all arithmetic modulo 2^32.

      0  (3x + 5y + 64c + 37s) & 255
      1  255 where ((x >> 2) + (y >> 2) + c + s) is odd, else 0
      2  v = x*73856093 ^ y*19349663 ^ c*83492791 ^ s*2654435761; v ^= v >> 13; v *= 0x5bd1e995;
         v ^= v >> 15; v & 255
      3  255 where (x + 2y + c + s) % 3 == 0, else 0
    """
    import numpy as np
    y = np.arange(height, dtype=np.uint32)[:, None, None]
    x = np.arange(width, dtype=np.uint32)[None, :, None]
    c = np.arange(3, dtype=np.uint32)[None, None, :]
    s = np.full((1, 1, 1), seed & 0xFFFFFFFF, dtype=np.uint32)  # an array, so that products wrap silently
    if kind == 0:
        v = (np.uint32(3) * x + np.uint32(5) * y + np.uint32(64) * c + np.uint32(37) * s) & np.uint32(255)
    elif kind == 1:
        v = (((x >> np.uint32(2)) + (y >> np.uint32(2)) + c + s) & np.uint32(1)) * np.uint32(255)
    elif kind == 2:
        v = ((x * np.uint32(73856093)) ^ (y * np.uint32(19349663)) ^ (c * np.uint32(83492791))
             ^ (s * np.uint32(2654435761)))
        v = v ^ (v >> np.uint32(13))
        v = v * np.uint32(0x5BD1E995)
        v = v ^ (v >> np.uint32(15))
        v = v & np.uint32(255)
    elif kind == 3:
        v = (((x + np.uint32(2) * y + c + s) % np.uint32(3)) == 0) * np.uint32(255)
    else:
        raise ValueError(kind)
    return np.broadcast_to(v, (height, width, 3)).astype(np.uint8)


def fnv1a64(data, value=0xCBF29CE484222325):
    for byte in bytes(data):
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


# (width, height) of the pictures; each formula is resized at each size.
SIZES = [
    # what a scan meets most: narrower than 128, higher than 32
    (70, 57), (70, 88), (95, 154), (111, 215), (46, 30), (52, 37), (38, 27), (63, 33),
    # wider than 128
    (293, 269), (300, 150), (200, 180), (500, 40), (640, 129),
    # one pass or none
    (128, 32), (128, 90), (128, 33), (128, 31), (60, 32), (333, 32),
    # either side of Pillow 13's rule
    (140, 56), (140, 57), (129, 33), (129, 35), (127, 34), (127, 33), (112, 33), (144, 64), (144, 65),
    # small
    (1, 1), (2, 2), (1, 40), (40, 1), (3, 700), (5, 3), (127, 31),
    # large: the band of a box as large as a 4K picture, and as an 8K one
    (1700, 900), (2688, 756), (5376, 1512),
]
KINDS = (0, 1, 2, 3)
PREFIX = 12  # the first output bytes kept in clear, for a port that looks for its first wrong pixel
TAP_RANGES = [  # out_size, first, last, step
    (128, 1, 640, 1), (128, 641, 8192, 151), (32, 1, 640, 1), (32, 641, 8192, 151),
]


def seed_of(width, height, kind):
    return (width * 31 + height * 17 + kind) & 0xFFFF


def taps_digest(out_size, sizes):
    """One hash over the coefficient tables of many input sizes: per size and output position the first
    input position, the tap count and the taps, each as a little-endian int32."""
    value = 0xCBF29CE484222325
    for in_size in sizes:
        first, count, taps = axis_coefficients(in_size, out_size)
        for xx in range(out_size):
            value = fnv1a64(struct.pack(f"<{2 + count[xx]}i", first[xx], count[xx], *taps[xx]), value)
    return value


@functools.lru_cache(maxsize=None)
def taps_rows():
    return [{"out": out, "first": first, "last": last, "step": step,
             "fnv1a64": f"0x{taps_digest(out, range(first, last + 1, step)):016x}"}
            for out, first, last, step in TAP_RANGES]


def scaled_digest():
    import numpy as np
    return fnv1a64(scale(np.arange(256, dtype=np.uint8)).astype("<f4").tobytes())


def resize_cases(order, resized=None):
    """Every case in one order of the passes. `resized` is what gives a picture's 128 x 32 bytes; without
    one it is the written-out resize."""
    cases = []
    for width, height in SIZES:
        for kind in KINDS:
            seed = seed_of(width, height, kind)
            picture = formula_image(kind, width, height, seed)
            written = resize(picture, order)
            if resized is not None:
                made = resized(picture)
                if made.shape != (OUT_H, OUT_W, 3) or not (made == written).all():
                    sys.exit(f"Pillow and the written-out resize ({order}) differ at {width}x{height} kind {kind}")
            cases.append({"kind": kind, "seed": seed, "width": width, "height": height,
                          "vertical_first": vertical_first(width, height),
                          "input_fnv1a64": f"0x{fnv1a64(picture.tobytes()):016x}",
                          "fnv1a64": f"0x{fnv1a64(written.tobytes()):016x}",
                          "prefix": written.tobytes()[:PREFIX].hex()})
    return cases


def order_of(pillow_version):
    """The pass order a Pillow of that version runs."""
    return ORDER_PILLOW if int(pillow_version.split(".")[0]) >= 13 else ORDER_HORIZONTAL


def resize_document(pillow_version, resized=None):
    """What a run under one Pillow records."""
    order = order_of(pillow_version)
    return {"pillow": pillow_version, "order": order, "cases": resize_cases(order, resized),
            "scaled_fnv1a64": f"0x{scaled_digest():016x}", "taps": taps_rows()}


def resize_run(out_path):
    """Every case under the installed Pillow: the hash of what Pillow gives, which has to be what resize()
    gives in that Pillow's order."""
    import numpy as np
    import PIL
    from PIL import Image
    document = resize_document(
        PIL.__version__,
        lambda picture: np.asarray(Image.fromarray(picture).resize((OUT_W, OUT_H), Image.BICUBIC)))
    with open(out_path, "w") as out:
        json.dump(document, out, indent=1)
    print(f"Pillow {PIL.__version__}: {len(document['cases'])} cases in the order '{document['order']}', each "
          "equal to the written-out resize")


def resize_table(new, old):
    """The table's text from a run under Pillow 13 or later and one under a Pillow before 13."""
    if order_of(new["pillow"]) != ORDER_PILLOW or order_of(old["pillow"]) != ORDER_HORIZONTAL:
        sys.exit("resize wants a run under Pillow 13 or later first, then one under an older Pillow")
    if new["taps"] != old["taps"] or new["scaled_fnv1a64"] != old["scaled_fnv1a64"]:
        sys.exit("the two runs disagree about the coefficients or the scaling")
    lines = [
        f"// Made by {GENERATOR}: do not edit. The reader's resize to 128 x 32, as Pillow does it.",
        f"// Pillow {new['pillow']} made the first hash of each case, Pillow {old['pillow']} the second.",
        "//",
        "// SHIFT_READER_RESIZE_CASE(kind, seed, width, height, vertical_first, pillow_13, horizontal_first, prefix)",
        "//   The picture is width x height RGB bytes from formula `kind` with `seed`; x is the column, y the",
        "//   row, c the channel, s the seed, all arithmetic modulo 2^32:",
        "//     0  (3x + 5y + 64c + 37s) & 255",
        "//     1  255 where ((x >> 2) + (y >> 2) + c + s) is odd, else 0",
        "//     2  v = x*73856093 ^ y*19349663 ^ c*83492791 ^ s*2654435761; v ^= v >> 13; v *= 0x5bd1e995;",
        "//        v ^= v >> 15; v & 255",
        "//     3  255 where (x + 2y + c + s) % 3 == 0, else 0",
        "//   Each hash is 64-bit FNV-1a over the 12,288 output bytes, rows top to bottom, R G B per pixel.",
        "//   pillow_13 is Image.resize((128, 32), Image.BICUBIC) of Pillow 13: the vertical pass first when",
        "//   (height - 32) > 0 and (height - 32) > 2 * (width - 128), which vertical_first says, else the",
        f"//   horizontal pass first. horizontal_first is the same call in Pillow {old['pillow']}, which runs the",
        "//   horizontal pass first always. The two are equal where vertical_first is 0 or a pass is left out.",
        f"//   prefix is the first {PREFIX} bytes of the pillow_13 output, in hex.",
        "// SHIFT_READER_RESIZE_TAPS(out, first, last, step, hash)",
        "//   One FNV-1a hash over the coefficients of the input sizes first, first + step, .. up to last for",
        "//   an output of `out`: per size and output position the first input position, the tap count and",
        "//   the taps, each as a little-endian int32.",
        "// SHIFT_READER_RESIZE_SCALED(hash)",
        "//   FNV-1a over the 256 float32 values v / 127.5f - 1.0f, v = 0..255, little-endian.",
    ]
    if len(new["cases"]) != len(old["cases"]):
        sys.exit("the two runs hold different cases")
    for a, b in zip(new["cases"], old["cases"]):
        if any(a[key] != b[key] for key in ("kind", "seed", "width", "height", "input_fnv1a64")):
            sys.exit("the two runs hold different cases")
        one_pass = a["width"] == OUT_W or a["height"] == OUT_H
        if (not a["vertical_first"] or one_pass) and a["fnv1a64"] != b["fnv1a64"]:
            sys.exit(f"the two Pillows differ where the order of the passes is the same: {a}")
        lines.append(f"SHIFT_READER_RESIZE_CASE({a['kind']}, {a['seed']}, {a['width']}, {a['height']}, "
                     f"{int(a['vertical_first'])}, {a['fnv1a64']}u, {b['fnv1a64']}u, \"{a['prefix']}\")")
    for t in new["taps"]:
        lines.append(f"SHIFT_READER_RESIZE_TAPS({t['out']}, {t['first']}, {t['last']}, {t['step']}, {t['fnv1a64']}u)")
    lines.append(f"SHIFT_READER_RESIZE_SCALED({new['scaled_fnv1a64']}u)")
    return "\n".join(lines) + "\n"


# ---- The decode: three positions of 95 values to a number and a confidence.

def to_float32(value):
    """A double rounded to the nearest float32, as a C++ static_cast<float> does."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


def bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def top(row):
    """One position: (token, probability, logit). The token is the index of the largest value, the lowest
    where several are equal; its probability is 1 / sum of exp(value - largest) in double."""
    token = 0
    for t in range(1, TOKENS):
        if row[t] > row[token]:
            token = t
    largest = float(row[token])
    total = 0.0
    for t in range(TOKENS):
        total += math.exp(float(row[t]) - largest)
    return token, 1.0 / total, row[token]


def decode(logits):
    """float32 [3][95] to (text, confidence as float32, (largest value of position 0, of position 1)).

    Token 0 ends the text, tokens 1 to 10 are the digits. A digit and the end is one digit with the product
    of two probabilities; two digits and the end are two digits with the product of three; anything else is
    no text with confidence 0. A value that is not finite: no text, and both kept values are NaN."""
    if any(not math.isfinite(float(v)) for row in logits for v in row):
        return "", 0.0, (math.nan, math.nan)
    k, p, kept = [], [], []
    for position in range(POSITIONS):
        token, probability, logit = top(logits[position])
        k.append(token)
        p.append(probability)
        kept.append(logit)
    digit = [1 <= token <= 10 for token in k]
    if digit[0] and k[1] == END:
        return CHARSET[k[0] - 1], to_float32(p[0] * p[1]), (kept[0], kept[1])
    if digit[0] and digit[1] and k[2] == END:
        return CHARSET[k[0] - 1] + CHARSET[k[1] - 1], to_float32(p[0] * p[1] * p[2]), (kept[0], kept[1])
    return "", 0.0, (kept[0], kept[1])


LOW = -1000.0  # exp(LOW - anything here) is exactly 0 in double: such a token takes no probability

# name, fill, entries [(position, token, value)], what it shows
DECODE_CASES = [
    ("one_digit", LOW, [(0, 8, 9.5), (0, 2, 3.25), (1, 0, 7.0), (1, 8, 1.5), (2, 0, 4.0)],
     "a digit, then the end: one digit; position 2 is not looked at"),
    ("two_digits", LOW, [(0, 2, 8.0), (0, 8, 2.0), (1, 8, 6.5), (1, 0, 1.0), (2, 0, 5.0), (2, 3, 0.5)],
     "digit, digit, end: two digits, three probabilities"),
    ("leading_zero", LOW, [(0, 1, 6.0), (0, 9, 1.0), (1, 8, 6.0), (1, 0, 2.0), (2, 0, 6.0), (2, 1, 3.0)],
     "the digit 0 first is kept: 07"),
    ("double_zero", LOW, [(0, 1, 5.0), (1, 1, 5.0), (2, 0, 5.0)], "00"),
    ("zero_alone", LOW, [(0, 1, 4.0), (0, 11, 1.0), (1, 0, 3.0), (1, 1, 1.0)], "0"),
    ("end_first", LOW, [(0, 0, 5.0), (0, 2, 4.0), (1, 2, 9.0), (2, 0, 9.0)], "the end token first: no text"),
    ("letter_first", LOW, [(0, 11, 5.0), (0, 2, 4.5), (1, 0, 9.0)], "a letter first: no text, whatever follows"),
    ("capital_first", LOW, [(0, 37, 5.0), (0, 2, 4.5), (1, 2, 9.0), (2, 0, 9.0)], "a capital first: no text"),
    ("digit_then_letter", LOW, [(0, 2, 7.0), (1, 12, 5.0), (1, 0, 4.0), (2, 0, 9.0)],
     "a digit and then a letter: no text"),
    ("digit_then_punctuation", LOW, [(0, 2, 7.0), (1, 76, 5.0), (1, 3, 4.0), (2, 0, 9.0)],
     "a digit and then a punctuation mark: no text"),
    ("three_digits", LOW, [(0, 2, 7.0), (1, 3, 7.0), (2, 4, 7.0), (2, 0, 6.0)],
     "three digits: no end within three positions, no text"),
    ("two_digits_then_letter", LOW, [(0, 2, 7.0), (1, 3, 7.0), (2, 30, 7.0), (2, 0, 6.5)],
     "two digits and a letter: no text"),
    ("one_digit_position_2_ignored", LOW, [(0, 10, 3.0), (1, 0, 2.0), (2, 5, 50.0)],
     "after digit and end, position 2 may hold anything: one digit, two probabilities"),
    ("tie_digit_letter", LOW, [(0, 3, 2.0), (0, 40, 2.0), (1, 0, 0.0)],
     "equal logits: the lower token wins, here the digit; its probability is exactly 1/2"),
    ("tie_end_digit_first", LOW, [(0, 0, 2.0), (0, 5, 2.0), (1, 0, 0.0)],
     "equal logits of the end token and a digit at position 0: the end token is lower, no text"),
    ("tie_end_digit_second", LOW, [(0, 6, 1.0), (1, 0, -3.0), (1, 5, -3.0), (1, 94, -3.0)],
     "three equal logits at position 1, the end token among them: one digit, probability exactly 1/3 there"),
    ("uniform_everywhere", 0.0, [], "all 285 logits equal: token 0 everywhere, the end first, no text"),
    ("uniform_after_digit", 0.25, [(0, 7, 0.5)],
     "position 0 leans to a digit, positions 1 and 2 are flat: one digit; 1/95 at position 1"),
    ("large_logits", LOW, [(0, 9, 3.0e38), (0, 2, 2.9e38), (1, 0, 3.0e38), (1, 9, -3.0e38)],
     "logits near the largest float32: the largest is subtracted first, nothing overflows"),
    ("all_negative", -40.0, [(0, 4, -30.0), (1, 6, -31.0), (2, 0, -32.0)],
     "every logit negative: only differences count"),
    ("close_call_above", LOW, [(0, 2, 1.0), (0, 30, 0.0), (1, 0, 2.0), (1, 2, -0.5)],
     "an unsure one-digit read: 0.6756, above the read floor of 0.65 a solver may use"),
    ("close_call_below", LOW, [(0, 2, 1.0), (0, 30, 0.0), (1, 0, 2.0), (1, 2, 0.0)],
     "the same with a little less: 0.6439, below that floor; the decode itself has no floor"),
    ("spread_two_digits", -6.0, [(0, 2, 6.0), (0, 8, 3.0), (1, 3, 5.5), (1, 9, 2.0), (2, 0, 7.0), (2, 2, 1.0)],
     "every token holds a little probability: two digits"),
    ("not_a_number", LOW, [(0, 2, 7.0), (1, 0, float("nan")), (2, 0, 1.0)],
     "a logit that is not finite: no read, both kept logits NaN"),
]
# How far a confidence has to lie from the nearest point where rounding to float32 turns, in rounding steps
# of a double: far enough that no exp() and no order of summing moves the float32.
DECODE_MARGIN = 1e4


def decode_logits(fill, entries):
    logits = [[to_float32(fill)] * TOKENS for _ in range(POSITIONS)]
    for position, token, value in entries:
        logits[position][token] = to_float32(value)
    return logits


def float32_neighbour(value, side):
    """The float32 next to a positive float32: below it (side -1) or above it (side 1)."""
    return struct.unpack("<f", struct.pack("<I", bits(value) + side))[0]


def decode_margin(logits, text):
    """How far the exact confidence, taken in 60 decimal digits, lies from the nearest point where rounding
    to float32 turns, in units of a double's rounding step."""
    with decimal.localcontext() as context:
        context.prec = 60
        exact = decimal.Decimal(1)
        for position in range(len(text) + 1):
            row = [decimal.Decimal(v) for v in logits[position]]
            largest = max(row)
            exact /= sum((v - largest).exp() for v in row)
        nearest = to_float32(float(exact))
        edges = [(decimal.Decimal(nearest) + decimal.Decimal(float32_neighbour(nearest, side))) / 2
                 for side in (-1, 1)]
        return float(min(abs(exact - edge) for edge in edges) / (exact * decimal.Decimal(2) ** -53))


def float_literal(value):
    """A float32 as the digits of a C++ literal: the shortest that read back to the same float32."""
    for digits in range(1, 10):
        shortest = float(f"{value:.{digits}g}")
        if to_float32(shortest) == value:
            return repr(shortest)
    raise ValueError(value)


def decode_table():
    """The decode table's text."""
    lines = [
        f"// Made by {GENERATOR}: do not edit. Made-up answers of the recogniser and what the decode makes",
        "// of them.",
        "// SHIFT_READER_DECODE_CASE(name, fill, entries, text, confidence bits, logit 0 bits, logit 1 bits)",
        "//   The 3 x 95 logits are `fill` everywhere but at the entries, each \"position:token=value\".",
        "//   text is the expected digit string, \"\" for no read. The confidence and the two kept logits are",
        "//   float32 bit patterns. Every confidence lies at least 10,000 double rounding steps away from",
        "//   where it would round to another float32, so it does not depend on exp() or on summing order.",
    ]
    for name, fill, entries, note in DECODE_CASES:
        logits = decode_logits(fill, entries)
        text, confidence, kept = decode(logits)
        if text and decode_margin(logits, text) < DECODE_MARGIN:
            sys.exit(f"{name}: the confidence lies too near a float32 rounding edge; change the case")
        spec = " ".join(f"{position}:{token}={'nan' if math.isnan(value) else float_literal(to_float32(value))}"
                        for position, token, value in entries)
        lines.append(f"// {note}")
        lines.append(f"SHIFT_READER_DECODE_CASE(\"{name}\", {float_literal(to_float32(fill))}f, \"{spec}\", "
                     f"\"{text}\", 0x{bits(confidence):08x}u, 0x{bits(kept[0]):08x}u, 0x{bits(kept[1]):08x}u)"
                     f"  // {confidence:.9g}")
    return "\n".join(lines) + "\n"


# ---- Numbers drawn by formula, for a test that has the model.

# 5 x 7 dots a digit, rows top to bottom; the highest of five bits is the left dot.
FONT = {
    "0": (0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E), "1": (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),
    "2": (0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F), "3": (0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E),
    "4": (0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02), "5": (0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
    "6": (0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E), "7": (0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),
    "8": (0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E), "9": (0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C),
}
# text, dot, margin, foreground RGB, background RGB
SMOKE_PICTURES = [
    ("17", 6, 9, (240, 240, 240), (20, 40, 120)),
    ("8", 6, 9, (240, 240, 240), (20, 40, 120)),
    ("42", 5, 7, (30, 30, 30), (230, 200, 40)),
    ("96", 7, 10, (250, 250, 250), (180, 20, 30)),
    ("05", 6, 9, (20, 20, 20), (235, 235, 235)),
    ("3", 9, 12, (255, 220, 0), (10, 10, 10)),
    ("70", 4, 6, (240, 240, 240), (0, 90, 50)),
    ("21", 12, 16, (10, 10, 60), (200, 200, 210)),
]
SMOKE_THREADS = 4


def draw(text, dot, margin, foreground, background):
    """A number in the block font: each font dot a square of `dot` pixels, digits one dot column apart, a
    margin of `margin` pixels around."""
    import numpy as np
    width = 2 * margin + dot * (5 * len(text) + (len(text) - 1))
    height = 2 * margin + dot * 7
    picture = np.empty((height, width, 3), np.uint8)
    picture[:] = background
    for index, digit in enumerate(text):
        left = margin + index * 6 * dot
        for row, dots in enumerate(FONT[digit]):
            for column in range(5):
                if dots & (0x10 >> column):
                    y, x = margin + row * dot, left + column * dot
                    picture[y:y + dot, x:x + dot] = foreground
    return picture


def smoke_table(reads, runtime):
    """The smoke table's text; `reads` is a (text, confidence) for each picture, from `runtime`."""
    lines = [
        f"// Made by {GENERATOR}: do not edit. Numbers drawn in a 5 x 7 block font and what the released",
        "// reader reads in them, for a test that is given the model file.",
        "// SHIFT_READER_SMOKE(text, dot, margin, fr, fg, fb, br, bg, bb, width, height, picture hash,",
        "//                    resized hash, read, confidence)",
        "//   Each font dot is a dot x dot square, digits one dot column apart, margin pixels around;",
        "//   hashes are FNV-1a 64 over the RGB bytes of the drawn picture and of its 128 x 32 resize.",
        f"//   The confidence is what {runtime} gave on {SMOKE_THREADS} threads; other thread counts move it",
        "//   in the sixth decimal.",
    ]
    for (text, dot, margin, foreground, background), (read, confidence) in zip(SMOKE_PICTURES, reads):
        picture = draw(text, dot, margin, foreground, background)
        lines.append(f"SHIFT_READER_SMOKE(\"{text}\", {dot}, {margin}, "
                     f"{', '.join(map(str, foreground + background))}, {picture.shape[1]}, {picture.shape[0]}, "
                     f"0x{fnv1a64(picture.tobytes()):016x}u, 0x{fnv1a64(resize(picture).tobytes()):016x}u, "
                     f"\"{read}\", {confidence:.6f}f)")
    return "\n".join(lines) + "\n"


def smoke_reads(model):
    """What the model reads in the pictures, through ONNX Runtime's CPU provider with the options the
    product's session has."""
    import numpy as np
    import onnxruntime as ort
    batch = np.ascontiguousarray(np.stack([scale(resize(draw(*picture))).transpose(2, 0, 1)
                                           for picture in SMOKE_PICTURES]))
    options = ort.SessionOptions()
    options.use_deterministic_compute = True
    options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
    options.intra_op_num_threads = SMOKE_THREADS
    options.inter_op_num_threads = 1
    session = ort.InferenceSession(model, options, providers=["CPUExecutionProvider"])
    logits = session.run(None, {"image": batch})[0]
    reads = [decode(row.tolist())[:2] for row in logits]
    return reads, f"ONNX Runtime {ort.__version__}"


# ---- Graphs that stand in for the model: an ONNX file written field by field.

def _varint(value):
    out = bytearray()
    while True:
        low = value & 0x7F
        value >>= 7
        out.append(low | (0x80 if value else 0))
        if not value:
            return bytes(out)


def _number(field, value):
    return _varint(field << 3) + _varint(value)


def _bytes(field, data):
    return _varint((field << 3) | 2) + _varint(len(data)) + data


def _text(field, text):
    return _bytes(field, text.encode())


def _tensor(name, data_type, dims, raw):
    """TensorProto: dims 1, data_type 2 (1 is float32, 7 is int64), name 8, raw_data 9."""
    return b"".join(_number(1, dim) for dim in dims) + _number(2, data_type) + _text(8, name) + _bytes(9, raw)


def _node(op_type, inputs, outputs):
    """NodeProto: input 1, output 2, name 3, op_type 4."""
    return (b"".join(_text(1, name) for name in inputs) + b"".join(_text(2, name) for name in outputs)
            + _text(3, outputs[0]) + _text(4, op_type))


def _float_value(name, dims):
    """ValueInfoProto of a float32 tensor: name 1, type 2 { tensor_type 1 { elem_type 1, shape 2 { dim 1 } } };
    a dimension is a size (dim_value 1) or a name (dim_param 2)."""
    shape = b"".join(_bytes(1, _text(2, dim) if isinstance(dim, str) else _number(1, dim)) for dim in dims)
    return _text(1, name) + _bytes(2, _bytes(1, _number(1, 1) + _bytes(2, shape)))


def stand_in_model(input_name="image", output_name="logits", tokens=TOKENS, answers=None, row=0):
    """A graph with the recogniser's tensors and three nodes: the first `tokens` values of one row of each
    plane, times 16. So a picture says by that row what the answer is: the red plane is position 0, the green
    position 1, the blue position 2, and a column is a token. The row is the top one unless `row` names another.

        image float32 [batch, 3, 32, 128]  ->  Slice the row, columns 0..tokens  ->  Squeeze the row
                                            ->  Mul by 16  ->  logits float32 [batch, 3, tokens]

    With `answers` the graph answers for the first that many pictures only, however many it is given.
    """
    int64s = lambda *values: struct.pack(f"<{len(values)}q", *values)  # noqa: E731
    starts, ends, axes = [row, 0], [row + 1, tokens], [2, 3]
    if answers is not None:
        starts, ends, axes = [0] + starts, [answers] + ends, [0] + axes
    graph = b"".join([
        _bytes(1, _node("Slice", [input_name, "starts", "ends", "axes"], ["top_row"])),
        _bytes(1, _node("Squeeze", ["top_row", "row"], ["tokens"])),
        _bytes(1, _node("Mul", ["tokens", "gain"], [output_name])),
        _text(2, "shift_reader_stand_in"),
        _bytes(5, _tensor("starts", 7, [len(starts)], int64s(*starts))),
        _bytes(5, _tensor("ends", 7, [len(ends)], int64s(*ends))),
        _bytes(5, _tensor("axes", 7, [len(axes)], int64s(*axes))),
        _bytes(5, _tensor("row", 7, [1], int64s(2))),
        _bytes(5, _tensor("gain", 1, [1], struct.pack("<f", STAND_IN_GAIN))),
        _bytes(11, _float_value(input_name, ["batch", 3, OUT_H, OUT_W])),
        _bytes(12, _float_value(output_name, ["batch" if answers is None else answers, POSITIONS, tokens])),
    ])
    # ModelProto: ir_version 1, producer_name 2, graph 7, opset_import 8 { version 2 }.
    return _number(1, 8) + _text(2, "hstream") + _bytes(7, graph) + _bytes(8, _number(2, 17))


STAND_IN_GAIN = 16.0
# name, what differs from the recogniser's tensors
STAND_INS = [
    ("reader", {}, "the recogniser's tensors"),
    ("other_output_name", {"output_name": "answers"}, "the output under another name"),
    ("other_input_name", {"input_name": "picture"}, "the input under another name"),
    ("fewer_tokens", {"tokens": TOKENS - 1}, "94 tokens a position"),
    ("one_answer", {"answers": 1}, "an answer for the first picture of a batch and for no other"),
    ("bottom_row", {"row": OUT_H - 1}, "the recogniser's tensors, read from each plane's bottom row"),
]


def stand_in_table():
    """The stand-in graphs as a table of bytes."""
    lines = [
        f"// Made by {GENERATOR}: do not edit. ONNX graphs of three nodes that stand in for the reader's",
        "// model in a test: the first values of one row of each plane, the top one or the bottom one, times 16.",
        "// SHIFT_READER_STAND_IN(name, sha256, size, bytes)",
        "//   name says how the graph's tensors differ from the recogniser's, sha256 and size are the file's,",
        "//   bytes is the file as string literals in octal.",
    ]
    for name, changes, note in STAND_INS:
        model = stand_in_model(**changes)
        lines.append(f"// {note}")
        lines.append(f"SHIFT_READER_STAND_IN(\"{name}\", \"{hashlib.sha256(model).hexdigest()}\", {len(model)},")
        rows = [model[at:at + 24] for at in range(0, len(model), 24)]
        for index, row in enumerate(rows):
            literal = "".join(f"\\{byte:03o}" for byte in row)
            lines.append(f"    \"{literal}\"{')' if index + 1 == len(rows) else ''}")
    return "\n".join(lines) + "\n"


def main(arguments):
    if len(arguments) == 2 and arguments[0] == "resize-run":
        resize_run(arguments[1])
    elif len(arguments) == 4 and arguments[0] == "resize":
        with open(arguments[1]) as new, open(arguments[2]) as old:
            text = resize_table(json.load(new), json.load(old))
        with open(arguments[3], "w") as out:
            out.write(text)
    elif len(arguments) == 2 and arguments[0] == "decode":
        text = decode_table()
        with open(arguments[1], "w") as out:
            out.write(text)
    elif len(arguments) == 3 and arguments[0] == "smoke":
        reads, runtime = smoke_reads(arguments[1])
        for (drawn, *_), (read, confidence) in zip(SMOKE_PICTURES, reads):
            print(f"drew {drawn!r:5s} read {read!r:5s} confidence {confidence:.6f}")
        with open(arguments[2], "w") as out:
            out.write(smoke_table(reads, runtime))
    elif len(arguments) == 2 and arguments[0] == "stand-in":
        with open(arguments[1], "w") as out:
            out.write(stand_in_table())
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
