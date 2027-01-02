#!/usr/bin/env python3
"""Makes shift_scan_cases.inc: what the scanner that was measured computes for made-up looks and pictures.

The scan (src/libs/shifts/ShiftLooks, ShiftColour, ShiftGate; docs/shift-detection.md) is a port of a Python
program that was written with numpy and OpenCV and whose evidence a solver was fitted and measured on. The
functions below are that program's, copied as they stood: the mapping of a tracked box into the Program picture,
the share of a box inside the picture, the colour descriptor and the gate's ten numbers. The velocity is that
program's expressions over a whole game's arrays, written here for one look. This script runs them, and numpy's
sum and quantile, on boxes and pictures made by formula and writes the results as bit patterns;
shift_looks_test, shift_colour_test and shift_gate_test make the same pictures and hold the port to them.

Three kinds of rows are looked for and not made up: boxes whose share inside the picture, boxes whose place
in a turned picture, and scores whose quantile, come out as another double when a product is fused into the
sum after it, which is what a processor with a fused multiply-add computes where the compiler lets it. Whole
eighths and the first numbers of a sequence do not tell the two apart: a product of eighths is exact. The
script computes the fused answer with fractions, which are exact, and stops where a row it writes does not
tell them apart. The turned boxes come without an answer: the port turns a box as the mapping Highlights
uses does, which rounds otherwise than the measured scanner, and shift_looks_test holds it to that mapping.

Needs numpy 2 and OpenCV (cv2); the table was made with numpy 2.5.1 and OpenCV 4.14.0. No test runs this
script: the table is what is used.

usage: python shift_scan_cases.py > shift_scan_cases.inc
"""
import fractions
import hashlib
import json
import math
import os
import struct
import sys

import cv2
import numpy as np

GENERATOR = "src/libs/shifts/testdata/shift_scan_cases.py"

# ---- The measured scanner's functions, as they stood. --------------------------------------------------------

RULES = (
    ("torso", 0.15, 0.85, 0.15, 0.50),
    ("band", 0.20, 0.80, 0.17, 0.42),
)


def program_angle_deg(cam, canvas_w, rot_left, rot_right):
    cx = cam[0] + cam[2] / 2
    half = canvas_w / 2
    return rot_left * (1 - cx / half) if cx < half else rot_right * ((half - cx) / half)


def canvas_to_program(box, cam, picture, angle_deg=0.0):
    cl, ct, cw, ch = cam
    sx, sy = picture[0] / cw, picture[1] / ch
    l, t, w, h = box
    if angle_deg == 0.0:
        return ((l - cl) * sx, (t - ct) * sy, w * sx, h * sy)
    a = math.radians(angle_deg)
    ccx, ccy = cl + cw / 2, ct + ch / 2
    bx, by = l + w / 2, t + h / 2
    rx = ccx + (bx - ccx) * math.cos(a) - (by - ccy) * math.sin(a)
    ry = ccy + (bx - ccx) * math.sin(a) + (by - ccy) * math.cos(a)
    return ((rx - w / 2 - cl) * sx, (ry - h / 2 - ct) * sy, w * sx, h * sy)


def inside_fraction(sbox, size, fx0=0.0, fx1=1.0, fy0=0.0, fy1=1.0):
    x, y, w, h = sbox
    ax0, ax1 = x + fx0 * w, x + fx1 * w
    ay0, ay1 = y + fy0 * h, y + fy1 * h
    iw = max(0.0, min(ax1, size[0]) - max(ax0, 0.0))
    ih = max(0.0, min(ay1, size[1]) - max(ay0, 0.0))
    area = (ax1 - ax0) * (ay1 - ay0)
    return (iw * ih / area) if area > 0 else 0.0


def fused(a, b, c):
    """a * b + c rounded once, as a fused multiply-add gives it. Not the scanner's arithmetic: what the rows
    that are looked for have to tell from it."""
    return float(fractions.Fraction(a) * fractions.Fraction(b) + fractions.Fraction(c))


SIDES = ("left", "right", "top", "bottom")


def inside_fraction_fused(sbox, size, fx0, fx1, fy0, fy1, sides):
    """inside_fraction with the product of each side named fused into the sum after it."""
    x, y, w, h = sbox
    ax0 = fused(fx0, w, x) if "left" in sides else x + fx0 * w
    ax1 = fused(fx1, w, x) if "right" in sides else x + fx1 * w
    ay0 = fused(fy0, h, y) if "top" in sides else y + fy0 * h
    ay1 = fused(fy1, h, y) if "bottom" in sides else y + fy1 * h
    iw = max(0.0, min(ax1, size[0]) - max(ax0, 0.0))
    ih = max(0.0, min(ay1, size[1]) - max(ay0, 0.0))
    area = (ax1 - ax0) * (ay1 - ay0)
    return (iw * ih / area) if area > 0 else 0.0


def quantile_both(scores, share):
    """numpy's quantile at 1 - share of the scores, computed step by step as numpy does, and the same with the
    product of the interpolation fused into the sum after it; and whether it interpolates from the upper
    score. None where the quantile is one of the scores."""
    ordered = sorted(scores)
    count = float(len(ordered))
    place = (count - 1) * (1.0 - share)
    if place >= count - 1 or place < 0:
        return None
    below = math.floor(place)
    weight = place - below
    a, b = ordered[int(below)], ordered[int(below) + 1]
    step = b - a
    if weight >= 0.5:
        return b - step * (1 - weight), fused(-step, 1 - weight, b), True
    return a + step * weight, fused(step, weight, a), False


TURNED_PRODUCTS = ("across by the cosine", "down by the sine", "across by the sine", "down by the cosine",
                   "the place across by the width", "the place down by the height")


def turned_place(box, cam, size, canvas_w, rot_left, rot_right, products=()):
    """Where the port puts a box of a turned picture, its left and its top: the box's centre turned about the
    camera's centre as recording::ProgramFraction turns a point, less half the box's size. This is the port's
    order of operations, not the measured scanner's (canvas_to_program above), and it is here only to find
    boxes: with the product of each name in `products` fused into the sum after it."""
    l, t, w, h = box
    cl, ct, cw, ch = cam
    mw, mh = w * (size[0] / cw), h * (size[1] / ch)
    cx, cy = cl + cw / 2, ct + ch / 2
    half = canvas_w / 2
    angle = (rot_left * (1 - cx / half) if cx < half else rot_right * ((half - cx) / half)) * math.pi / 180
    cos, sin = math.cos(angle), math.sin(angle)
    dx, dy = (l + w / 2) - cx, (t + h / 2) - cy
    rx = fused(dx, cos, cx) if TURNED_PRODUCTS[0] in products else cx + dx * cos
    rx = fused(-dy, sin, rx) if TURNED_PRODUCTS[1] in products else rx - dy * sin
    ry = fused(dx, sin, cy) if TURNED_PRODUCTS[2] in products else cy + dx * sin
    ry = fused(dy, cos, ry) if TURNED_PRODUCTS[3] in products else ry + dy * cos
    fx, fy = (rx - cl) / cw, (ry - ct) / ch
    left = fused(fx, size[0], -(mw / 2)) if TURNED_PRODUCTS[4] in products else fx * size[0] - mw / 2
    top = fused(fy, size[1], -(mh / 2)) if TURNED_PRODUCTS[5] in products else fy * size[1] - mh / 2
    return left, top


COLOUR_REGIONS = (
    ("chest", 0.32, 0.68, 0.20, 0.45),
    ("upper", 0.10, 0.90, 0.10, 0.55),
)
HUE_BINS = 12
SAT_MIN = 60
V_DARK_COLOURED = 140
V_BLACK, V_WHITE = 90, 150
COLOUR_MAX_SIDE = 64


def colour_names():
    names = []
    for region, *_ in COLOUR_REGIONS:
        names += [f"{region}_L_mean", f"{region}_L_median", f"{region}_a_mean", f"{region}_b_mean",
                  f"{region}_R_mean", f"{region}_G_mean", f"{region}_B_mean",
                  f"{region}_black", f"{region}_grey", f"{region}_white"]
        names += [f"{region}_dark_hue{15 * i}" for i in range(HUE_BINS)]
        names += [f"{region}_bright_hue{15 * i}" for i in range(HUE_BINS)]
    names.append("chest_inside")
    return names


COLOUR_DIM = len(colour_names())


def _region_pixels(frame, sbox, fx0, fx1, fy0, fy1):
    H, W = frame.shape[:2]
    x, y, w, h = sbox
    x0 = max(0, int(math.floor(x + fx0 * w)))
    x1 = min(W, int(math.ceil(x + fx1 * w)))
    y0 = max(0, int(math.floor(y + fy0 * h)))
    y1 = min(H, int(math.ceil(y + fy1 * h)))
    if x1 - x0 < 2 or y1 - y0 < 2:
        return None
    sx = max(1, -(-(x1 - x0) // COLOUR_MAX_SIDE))
    sy = max(1, -(-(y1 - y0) // COLOUR_MAX_SIDE))
    return frame[y0 + sy // 2:y1:sy, x0 + sx // 2:x1:sx]


def colour_descriptor(frame, sbox, cv2):
    out = np.full(COLOUR_DIM, np.nan, np.float32)
    per = 10 + 2 * HUE_BINS
    for r, (_, fx0, fx1, fy0, fy1) in enumerate(COLOUR_REGIONS):
        px = _region_pixels(frame, sbox, fx0, fx1, fy0, fy1)
        if px is None or px.size == 0:
            continue
        px = np.ascontiguousarray(px)
        lab = cv2.cvtColor(px, cv2.COLOR_RGB2LAB).reshape(-1, 3)
        hsv = cv2.cvtColor(px, cv2.COLOR_RGB2HSV).reshape(-1, 3)
        L = lab[:, 0].astype(np.float32) * (100.0 / 255.0)
        Hh, S, V = hsv[:, 0], hsv[:, 1], hsv[:, 2]
        n = float(len(L))
        o = r * per
        out[o + 0] = L.mean()
        out[o + 1] = np.median(L)
        out[o + 2] = lab[:, 1].astype(np.float32).mean() - 128.0
        out[o + 3] = lab[:, 2].astype(np.float32).mean() - 128.0
        out[o + 4:o + 7] = px.reshape(-1, 3).mean(axis=0)
        coloured = S >= SAT_MIN
        plain = ~coloured
        out[o + 7] = np.count_nonzero(plain & (V < V_BLACK)) / n
        out[o + 9] = np.count_nonzero(plain & (V > V_WHITE)) / n
        out[o + 8] = np.count_nonzero(plain) / n - out[o + 7] - out[o + 9]
        hb = np.minimum(Hh // (180 // HUE_BINS), HUE_BINS - 1)
        dark = coloured & (V < V_DARK_COLOURED)
        out[o + 10:o + 10 + HUE_BINS] = np.bincount(hb[dark], minlength=HUE_BINS)[:HUE_BINS] / n
        out[o + 10 + HUE_BINS:o + 10 + 2 * HUE_BINS] = (
            np.bincount(hb[coloured & ~dark], minlength=HUE_BINS)[:HUE_BINS] / n)
    c = COLOUR_REGIONS[0]
    out[-1] = inside_fraction(sbox, (frame.shape[1], frame.shape[0]), c[1], c[2], c[3], c[4])
    return out


def velocity(box_a, t_a_ns, box_b, t_b_ns, box):
    """The scanner's velocity of one look: the id's earliest and latest box around the instant."""
    t_of = np.array([t_a_ns, t_b_ns], dtype=np.int64) / 1e9
    dt = np.array([t_of[1] - t_of[0]])
    ba, bb = np.array([box_a], np.float64), np.array([box_b], np.float64)
    with np.errstate(invalid="ignore", divide="ignore"):
        vx = ((bb[:, 0] + bb[:, 2] / 2) - (ba[:, 0] + ba[:, 2] / 2)) / dt
        vy = ((bb[:, 1] + bb[:, 3]) - (ba[:, 1] + ba[:, 3])) / dt
    bad = ~(dt > 0)
    vx[bad] = np.nan
    vy[bad] = np.nan
    vel = np.stack([vx, vy], axis=1).astype(np.float32)
    vel_dt = np.where(bad, 0.0, dt).astype(np.float32)
    with np.errstate(invalid="ignore", divide="ignore"):
        speed_bh = (np.hypot(vx, vy) / np.array([box[3]], np.float64)).astype(np.float32)
    return vel[0, 0], vel[0, 1], vel_dt[0], speed_bh[0]


def gate_features(L):
    """What telemetry knows of a look: [N, F] and the names. No picture is needed for any of them."""
    box = L["box"].astype(np.float64)
    h = np.maximum(box[:, 3], 1.0)
    vel = np.nan_to_num(L["vel"].astype(np.float64), nan=0.0)
    speed = np.clip(np.nan_to_num(L["speed_bh"].astype(np.float64), nan=0.0), 0.0, 6.0)
    vy = np.clip(vel[:, 1] / h, -3.0, 3.0)
    vx = np.clip(np.abs(vel[:, 0]) / h, 0.0, 6.0)
    cover = np.zeros(len(h))
    k = L["k"]
    bounds = np.flatnonzero(np.r_[True, k[1:] != k[:-1], True])
    x0, y0, x1, y1 = box[:, 0], box[:, 1], box[:, 0] + box[:, 2], box[:, 1] + box[:, 3]
    area = np.maximum(box[:, 2] * box[:, 3], 1.0)
    for a, b in zip(bounds[:-1], bounds[1:]):
        if b - a < 2:
            continue
        iw = np.clip(np.minimum(x1[a:b, None], x1[None, a:b]) - np.maximum(x0[a:b, None], x0[None, a:b]), 0, None)
        ih = np.clip(np.minimum(y1[a:b, None], y1[None, a:b]) - np.maximum(y0[a:b, None], y0[None, a:b]), 0, None)
        inter = iw * ih
        np.fill_diagonal(inter, 0.0)
        cover[a:b] = inter.max(axis=1) / area[a:b]
    src_h = np.maximum(L["src_h"].astype(np.float64), 1.0)
    lh = np.log(src_h)
    X = np.stack([lh, lh * lh, speed, speed * speed, vy, np.maximum(vy, 0.0), vx, cover, L["score"].astype(np.float64),
                  L["in_torso"].astype(np.float64)], axis=1)
    names = ["log_h", "log_h2", "speed", "speed2", "vy", "vy_towards", "vx", "cover", "score", "in_torso"]
    return X, names


# ---- Made-up input, by formulas the C++ test repeats. --------------------------------------------------------

MASK = (1 << 64) - 1


class Lcg:
    """A sequence of 24-bit numbers that the test makes again: the usual 64-bit congruence, its upper bits."""

    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state * 6364136223846793005 + 1442695040888963407) & MASK
        return self.state >> 40

    def single(self, scale):
        """A single-precision number from 0 up to `scale`."""
        return np.float32(self.next()) / np.float32(16777216.0) * np.float32(scale)

    def double(self, low, high):
        return low + (high - low) * (self.next() / 16777216.0)

    def eighths(self, low, high):
        """A multiple of an eighth from `low` up to `high`: a number both languages read alike."""
        return low + (self.next() % int((high - low) * 8)) / 8.0


def picture(kind, width, height):
    """Four pictures by formula, as rows of RGB bytes."""
    y, x = np.mgrid[0:height, 0:width].astype(np.int64)
    if kind == 0:  # every colour, pixel by pixel
        channels = []
        for c in range(3):
            v = (x * 73856093) ^ (y * 19349663) ^ ((c + 1) * 83492791)
            channels.append((v >> 8) & 255)
    elif kind == 1:  # slow gradients
        channels = [x * 255 // (width - 1), y * 255 // (height - 1), (x + y) * 255 // (width + height - 2)]
    elif kind == 2:  # greys, every fifth column tinted
        v = ((x // 4 + y // 3) * 37) % 256
        channels = [v, v, np.where(x % 5 == 0, 255 - v, v)]
    else:  # a dark sweater with bright stripes, lighter towards the bottom
        stripe = (x // 6) % 3 == 0
        lift = y * 60 // (height - 1)
        channels = [np.where(stripe, 212, 20 + lift), np.where(stripe, 175, 30 + lift), np.where(stripe, 55, 70 + lift)]
    return np.ascontiguousarray(np.stack(channels, axis=2).astype(np.uint8))


def bits32(value):
    value = np.float32(value)
    if np.isnan(value):
        return "0x7fc00000"
    return "0x%08x" % struct.unpack("<I", struct.pack("<f", float(value)))[0]


def bits64(value):
    value = float(value)
    if value != value:
        return "0x7ff8000000000000"
    return "0x%016x" % struct.unpack("<Q", struct.pack("<d", value))[0]


def exact(value):
    """A double as a literal that reads back to it."""
    return float(value).hex()


def colour_digest():
    """A hash over OpenCV's Lab and HSV of every colour: for each red value the 65,536 colours in order of green
    and then blue, each as its three Lab bytes and its three HSV bytes; then the hash of the 256 hashes' text."""
    g, b = np.meshgrid(np.arange(256, dtype=np.uint8), np.arange(256, dtype=np.uint8), indexing="ij")
    digests = []
    for r in range(256):
        rgb = np.stack([np.full(65536, r, np.uint8), g.ravel(), b.ravel()], axis=1).reshape(256, 256, 3)
        lab = cv2.cvtColor(rgb, cv2.COLOR_RGB2LAB).reshape(-1, 3)
        hsv = cv2.cvtColor(rgb, cv2.COLOR_RGB2HSV).reshape(-1, 3)
        digests.append(hashlib.sha256(np.concatenate([lab, hsv], axis=1).tobytes()).hexdigest())
    return hashlib.sha256("".join(digests).encode()).hexdigest()


LIMIT = 118


def wrapped(row):
    """A row of the table in lines of at most LIMIT columns, broken after a comma; what follows a break is
    indented. A row is one invocation of a macro, which may run over lines."""
    if len(row) <= LIMIT or row.startswith("//"):
        return [row]
    lines, line = [], ""
    for part in row.split(", "):
        if line and len(line) + 2 + len(part) + 1 > LIMIT:
            lines.append(line + ",")
            line = "    " + part.lstrip(" ")
        else:
            line = line + ", " + part if line else part
    lines.append(line)
    return lines


def main():
    out = []
    out.append(f"// Made by {GENERATOR}: do not edit. What the scanner that was measured")
    out.append("// computes for made-up looks and pictures (numpy %s, OpenCV %s). Single-precision results are their"
               % (np.__version__, cv2.__version__))
    out.append("// bit patterns, 0x7fc00000 standing for any NaN; double-precision numbers are hexadecimal literals")
    out.append("// or bit patterns. A row is one invocation of a macro and may run over lines.")
    out.append("")
    out.append(
        "// SHIFT_COLOUR_DIGEST(sha256): OpenCV's eight-bit Lab and HSV of every colour, hashed as the script says.")
    out.append('SHIFT_COLOUR_DIGEST("%s")' % colour_digest())
    out.append("")

    out.append("// SHIFT_SUM_CASE(seed, count, bits): numpy's sum of `count` single-precision numbers of a sequence.")
    counts = [0, 1, 2, 7, 8, 9, 15, 16, 17, 127, 128, 129, 136, 255, 256, 257, 1000, 4095, 4096, 4097]
    for i, count in enumerate(counts):
        rng = Lcg(1000 + i)
        values = np.array([rng.single(100.0) for _ in range(count)], dtype=np.float32)
        total = np.add.reduce(values) if count else np.float32(0)
        out.append("SHIFT_SUM_CASE(%d, %d, %s)" % (1000 + i, count, bits32(total)))
    out.append("")

    out.append("// SHIFT_MAP_CASE(box, camera, picture width, height, canvas width, edge left, edge right, angle bits,")
    out.append("//   mapped box bits, inside the picture: the box, the torso band, the number band (single precision))")
    rng = Lcg(2000)
    for i in range(24):
        canvas_w = 14802.0
        cam = (rng.eighths(0, 9000), rng.eighths(0, 2000), rng.eighths(2000, 6000), 0.0)
        cam = (cam[0], cam[1], cam[2], cam[2] * 9 / 16)
        box = (cam[0] + rng.eighths(-300, int(cam[2]) + 300), cam[1] + rng.eighths(-300, int(cam[3]) + 300),
               rng.eighths(20, 400), rng.eighths(40, 900))
        size = (3840, 2160) if i % 3 else (3838, 2160)
        edge_l, edge_r = (0.0, 0.0) if i < 16 else (rng.eighths(-4, 4), rng.eighths(-4, 4))
        angle = program_angle_deg(cam, canvas_w, edge_l, edge_r) + 0.0
        sbox = canvas_to_program(box, cam, size, angle)
        shares = [np.float32(inside_fraction(sbox, size))] + [
            np.float32(inside_fraction(sbox, size, r[1], r[2], r[3], r[4])) for r in RULES]
        row = "SHIFT_MAP_CASE(%s, %s, %s, %s,  %s, %s, %s, %s,  %d, %d,  %s, %s, %s,  %s,  %s, %s, %s, %s,  %s, %s, %s)"
        out.append(row % (
            *[exact(v) for v in box], *[exact(v) for v in cam], size[0], size[1], exact(canvas_w), exact(edge_l),
            exact(edge_r), bits64(angle), *[bits64(v) for v in sbox], *[bits32(v) for v in shares]))
    out.append("")

    out.append("// SHIFT_SHARE_CASE(box in the picture, picture width, height, part x0, x1, y0, y1, bits): the")
    out.append("//   share of a part of a box inside the picture, as a double. Each box lies over two edges of its")
    out.append("//   picture and is the next of a sequence that tells a side of a part no row before it tells: the")
    out.append("//   share comes out as another double when that side's product is fused into the sum after it, and")
    out.append("//   when all four are. The line before a row names the sides it tells. Every side of the torso and")
    out.append("//   of the number band is told but the torso's bottom, which is half the height: an exact product.")
    rng = Lcg(7000)
    wanted = {(rule[0], side) for rule in RULES for side in SIDES} - {("torso", "bottom")}
    for _ in range(20000):
        if not wanted:
            break
        w, h = rng.double(20.0, 400.0), rng.double(40.0, 900.0)
        size = (3840, 2160) if rng.next() % 2 else (640, 360)
        # Over the left and top edges, the right and top, the left and bottom, or the right and bottom.
        corner = rng.next() % 4
        x = rng.double(-0.8 * w, -0.1 * w) if corner % 2 == 0 else rng.double(size[0] - 0.8 * w, size[0] - 0.2 * w)
        y = rng.double(-0.5 * h, -0.1 * h) if corner < 2 else rng.double(size[1] - 0.45 * h, size[1] - 0.2 * h)
        sbox = (x, y, w, h)
        for rule in RULES:
            share = inside_fraction(sbox, size, *rule[1:])
            if inside_fraction_fused(sbox, size, *rule[1:], SIDES) == share:
                continue
            told = [side for side in SIDES if inside_fraction_fused(sbox, size, *rule[1:], (side,)) != share]
            if not wanted & {(rule[0], side) for side in told}:
                continue
            wanted -= {(rule[0], side) for side in told}
            out.append("// the %s's %s" % (rule[0], " and ".join(told)))
            out.append("SHIFT_SHARE_CASE(%s, %s, %s, %s,  %d, %d,  %s, %s, %s, %s,  %s)" % (
                *[exact(v) for v in sbox], size[0], size[1], *[exact(v) for v in rule[1:]], bits64(share)))
    if wanted:
        sys.exit("no box tells a fused product from a plain one for: %s" % sorted(wanted))
    out.append("")

    out.append("// SHIFT_TURNED_CASE(box, camera, picture width, height, canvas width, edge left, edge right): a")
    out.append("//   box of a turned picture, without an answer: the test holds its place to the shared mapping's.")
    out.append("//   Each is the next of a sequence that tells a product no row before it tells: the place comes out")
    out.append("//   as another double when that product is fused into the sum after it, and when all six are. The")
    out.append("//   line before a row names the products it tells.")
    rng = Lcg(8000)
    wanted = set(TURNED_PRODUCTS)
    for _ in range(20000):
        if not wanted:
            break
        canvas_w = 14802.0
        cam = (rng.eighths(0, 9000), rng.eighths(0, 2000), rng.eighths(2000, 6000))
        cam = (*cam, cam[2] * 9 / 16)
        box = (cam[0] + rng.double(0.0, cam[2]), cam[1] + rng.double(0.0, cam[3]), rng.double(20.0, 400.0),
               rng.double(40.0, 900.0))
        size = (3840, 2160)
        edges = (rng.eighths(-4, 4), rng.eighths(-4, 4))
        if program_angle_deg(cam, canvas_w, *edges) + 0.0 == 0.0:
            continue
        place = turned_place(box, cam, size, canvas_w, *edges)
        if turned_place(box, cam, size, canvas_w, *edges, TURNED_PRODUCTS) == place:
            continue
        told = [name for name in TURNED_PRODUCTS if turned_place(box, cam, size, canvas_w, *edges, (name,)) != place]
        # A row that tells the first product of a line has to tell those two fused together as well: one
        # compiler fuses no other (GCC 13 for x86-64 with -mfma).
        across = (TURNED_PRODUCTS[0], TURNED_PRODUCTS[2])
        if set(told) & set(across) and turned_place(box, cam, size, canvas_w, *edges, across) == place:
            continue
        if not wanted & set(told):
            continue
        wanted -= set(told)
        out.append("// %s" % "; ".join(told))
        out.append("SHIFT_TURNED_CASE(%s, %s, %s, %s,  %s, %s, %s, %s,  %d, %d,  %s, %s, %s)" % (
            *[exact(v) for v in box], *[exact(v) for v in cam], size[0], size[1], exact(canvas_w),
            *[exact(v) for v in edges]))
    if wanted:
        sys.exit("no turned box tells a fused product from a plain one for: %s" % sorted(wanted))
    out.append("")

    out.append("// SHIFT_VELOCITY_CASE(earlier box, its time in ns, later box, its time in ns, the look's box,")
    out.append("//   velocity x, y, seconds between, speed in heights: single-precision bits)")
    rng = Lcg(3000)
    for i in range(16):
        a = (rng.eighths(0, 14000), rng.eighths(0, 4000), rng.eighths(20, 400), rng.eighths(40, 900))
        b = (a[0] + rng.eighths(-200, 200), a[1] + rng.eighths(-100, 100), a[2] + rng.eighths(-10, 10),
             a[3] + rng.eighths(-20, 20))
        box = (a[0] + 1.0, a[1] + 1.0, a[2], a[3] + rng.eighths(-5, 5))
        t_a = 1000000000 + rng.next() * 1000
        t_b = t_a + (0 if i == 3 else -16683333 if i == 7 else 16683333 * (1 + rng.next() % 30) + rng.next() % 3)
        vx, vy, dt, speed = velocity(a, t_a, b, t_b, box)
        out.append("SHIFT_VELOCITY_CASE(%s, %s, %s, %s, %d,  %s, %s, %s, %s, %d,  %s, %s, %s, %s,  %s, %s, %s, %s)" % (
            *[exact(v) for v in a], t_a, *[exact(v) for v in b], t_b, *[exact(v) for v in box],
            bits32(vx), bits32(vy), bits32(dt), bits32(speed)))
    out.append("")

    out.append("// SHIFT_COLOUR_CASE(picture kind, width, height, box in the picture, the 69 numbers as bits)")
    rng = Lcg(4000)
    boxes = [
        (0, 320, 240, (50.25, 40.75, 60.0, 120.0)),      # inside
        (1, 320, 240, (-30.5, -20.25, 100.0, 150.0)),    # over the left and top edges
        (2, 320, 240, (400.0, 300.0, 50.0, 80.0)),       # outside
        (3, 320, 240, (250.0, 150.0, 120.0, 200.0)),     # over the right and bottom edges
        (0, 2000, 1500, (100.5, 50.5, 900.0, 1300.0)),   # regions longer than 64 on both sides
        (1, 2000, 1500, (300.0, 200.0, 177.75, 256.0)),  # the chest exactly 64 wide, the upper body longer
        (3, 2000, 1500, (300.0, 200.0, 181.0, 261.0)),   # the chest 65 and 66 on its sides
        (2, 320, 240, (10.125, 20.0, 1.0, 100.0)),       # one column: no region
        (2, 320, 240, (10.125, 20.0, 2.0, 100.0)),       # two columns of the chest
        (3, 320, 240, (64.0, 32.0, 128.0, 256.0)),       # whole numbers
        (0, 320, 240, (20.0, 10.0, 25.0, 12.0)),         # an odd number of pixels in a region
        (0, 320, 240, (20.0, 10.0, 25.0, 16.0)),         # an even number
        (3, 320, 240, (-200.0, 30.0, 300.0, 100.0)),     # the chest half outside
    ]
    for _ in range(11):
        kind = rng.next() % 4
        large = rng.next() % 2
        w, h = (2000, 1500) if large else (320, 240)
        boxes.append((kind, w, h, (rng.eighths(-60, w), rng.eighths(-60, h), rng.eighths(4, 700 if large else 160),
                                   rng.eighths(8, 1100 if large else 220))))
    for kind, w, h, box in boxes:
        d = colour_descriptor(picture(kind, w, h), box, cv2)
        out.append("SHIFT_COLOUR_CASE(%d, %d, %d,  %s, %s, %s, %s,  {%s})" % (
            kind, w, h, *[exact(v) for v in box], ", ".join(bits32(v) for v in d)))
    out.append("")

    out.append("// SHIFT_GATE_INSTANT(case, looks) then for each look SHIFT_GATE_LOOK(case, box, velocity x, y, speed,")
    out.append("//   height in the picture, score, torso share (single-precision bits), the ten numbers (bits),")
    out.append("//   the look's score under models/gate-v1.json (bits))")
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "models", "gate-v1.json")) as f:
        model = json.load(f)
    rng = Lcg(5000)
    for case, count in enumerate([1, 2, 3, 6, 12, 1, 5]):
        looks = []
        for i in range(count):
            box = (rng.eighths(0, 3000), rng.eighths(0, 1500), rng.eighths(1, 500) if case != 5 else 0.5,
                   rng.eighths(1, 1000) if case != 5 else 0.75)
            if case == 4 and i % 3 == 1:  # the same box twice, and a box inside another
                box = looks[-1][0]
            none = (i % 4 == 2)
            vel = (np.float32(np.nan), np.float32(np.nan)) if none else (
                np.float32(rng.double(-3000, 3000)), np.float32(rng.double(-3000, 3000)))
            speed = np.float32(np.nan) if none else np.float32(rng.double(0, 9))
            src_h = np.float32(0.0) if i % 5 == 4 else np.float32(rng.double(0.5, 900))
            looks.append((box, vel, speed, src_h, np.float32(rng.double(0.2, 1.0)), np.float32(rng.next() % 5 / 4.0)))
        L = {"box": np.array([l[0] for l in looks], np.float64), "vel": np.array([l[1] for l in looks], np.float32),
             "speed_bh": np.array([l[2] for l in looks], np.float32),
             "src_h": np.array([l[3] for l in looks], np.float32),
             "score": np.array([l[4] for l in looks], np.float32),
             "in_torso": np.array([l[5] for l in looks], np.float32),
             "k": np.zeros(count, np.int64)}
        X, _ = gate_features(L)
        # The measured scanner's score of each look, with the model this library embeds.
        fit = model["fit"]
        score = ((X - np.array(fit["mean"])) / np.array(fit["scale"])) @ np.array(fit["coefficient"]) + fit["intercept"]
        out.append("SHIFT_GATE_INSTANT(%d, %d)" % (case, count))
        for i, l in enumerate(looks):
            out.append("SHIFT_GATE_LOOK(%d,  %s, %s, %s, %s,  %s, %s, %s, %s, %s, %s,  {%s},  %s)" % (
                case, *[exact(v) for v in l[0]], bits32(l[1][0]), bits32(l[1][1]), bits32(l[2]), bits32(l[3]),
                bits32(l[4]), bits32(l[5]), ", ".join(bits64(v) for v in X[i]), bits64(score[i])))
    out.append("")

    out.append("// SHIFT_QUANTILE_CASE(seed, count, share, bits): numpy's quantile at 1 - share of `count` doubles")
    out.append("//   of a sequence.")
    case = 0
    for count in (1, 2, 3, 4, 10, 11, 1000, 1001):
        for share in (0.5, 0.3, 0.7, 1.0, 0.05):
            rng = Lcg(6000 + case)
            scores = np.array([rng.double(-10.0, 10.0) for _ in range(count)], dtype=np.float64)
            quantile = np.quantile(scores, 1.0 - share)
            out.append("SHIFT_QUANTILE_CASE(%d, %d, %s, %s)" % (6000 + case, count, exact(share), bits64(quantile)))
            case += 1
    # Six more: for each count and share the first sequence from 6100 on whose quantile comes out as another
    # double when the product of the interpolation is fused into the sum after it. Of 2, 4 and 10 scores a
    # share of 0.3 and one of 0.7 interpolate one from the lower score and one from the upper.
    out.append("// Six that were looked for: the product of the interpolation, fused into the sum after it, gives")
    out.append("//   another double.")
    from_upper = 0
    for count in (2, 4, 10):
        for share in (0.3, 0.7):
            for seed in range(6100, 6600):
                rng = Lcg(seed)
                scores = [rng.double(-10.0, 10.0) for _ in range(count)]
                plain, other, upper = quantile_both(scores, share)
                if plain != other:
                    break
            else:
                sys.exit("no %d scores tell a fused quantile from numpy's at a share of %s" % (count, share))
            quantile = np.quantile(np.array(scores, dtype=np.float64), 1.0 - share)
            if float(quantile) != plain:
                sys.exit("numpy's quantile is not computed as this script describes it")
            from_upper += upper
            out.append("SHIFT_QUANTILE_CASE(%d, %d, %s, %s)" % (seed, count, exact(share), bits64(quantile)))
    if from_upper != 3:
        sys.exit("the six fused quantiles are not three from the lower score and three from the upper")
    sys.stdout.write("\n".join(line for row in out for line in wrapped(row)) + "\n")


if __name__ == "__main__":
    main()
