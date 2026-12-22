"""Read calibrated, illuminated seven-segment displays from a rectified BGR image."""

import re
from dataclasses import dataclass
from itertools import pairwise

import cv2
import numpy as np

# Segment order is top, upper right, lower right, bottom, lower left,
# upper left, middle. A legal mask must match exactly.
GLYPHS = {
    mask: str(digit)
    for digit, mask in enumerate(
        (
            "1111110",
            "0110000",
            "1101101",
            "1111001",
            "0110011",
            "1011011",
            "1011111",
            "1110000",
            "1111111",
            "1111011",
        )
    )
}
FIELD = re.compile(r"(?:game_clock|period|(?:home|away)_(?:score|shots|penalty_[1-9][0-9]?_(?:player|clock)))")
# Fixed sample windows in a 32 x 48 cell, centered along each bar and
# separated from joints where light from the adjacent segment can bleed in.
WINDOWS = (
    (10, 0, 22, 10),
    (19, 11, 32, 18),
    (19, 30, 32, 38),
    (10, 38, 22, 48),
    (0, 30, 13, 38),
    (0, 11, 13, 18),
    (10, 18, 22, 30),
)


def size_pair(value):
    if not isinstance(value, list) or len(value) != 2 or any(type(n) is not int or n < 2 for n in value):
        raise ValueError("size must be [width, height] in pixels (both at least 2)")
    return tuple(value)


def rectangle(value, size):
    if not isinstance(value, list) or len(value) != 4 or any(type(n) is not int for n in value):
        raise ValueError("cell must be [x, y, width, height] in layout pixels")
    x, y, w, h = value
    if min(x, y) < 0 or min(w, h) < 1 or x + w > size[0] or y + h > size[1]:
        raise ValueError(f"cell outside layout: {value}")
    return tuple(value)


@dataclass(frozen=True)
class Display:
    pattern: str
    digits: tuple
    dots: tuple
    dark_dots: tuple
    blank_digits: tuple


CLOCK_CELLS = {"m:ss": (3, 2), "mm:ss": (4, 2), "s.t": (2, 1), "ss.t": (3, 1)}


def parse_display(field, pattern, spec, size):
    clock = field.endswith("_clock")
    allowed = {"digits", "dots", "dark_dots", "blank_digits"} if clock else {"digits"}
    if not isinstance(spec, dict) or "digits" not in spec or set(spec) - allowed:
        raise ValueError(f"invalid cells for {field} format {pattern}")
    boxes = spec["digits"]
    if not isinstance(boxes, list) or not 1 <= len(boxes) <= (4 if clock else 3):
        raise ValueError(f"invalid digit count for {field}")
    digits = tuple(rectangle(c, size) for c in boxes)
    if any(w < 3 or h < 5 for _, _, w, h in digits):
        raise ValueError(f"digit cells too small for {field}")
    if any(a[0] + a[2] / 2 >= b[0] + b[2] / 2 for a, b in pairwise(digits)):
        raise ValueError(f"digits must run left to right for {field}")
    dots, dark = spec.get("dots", []), spec.get("dark_dots", [])
    if not isinstance(dots, list) or not isinstance(dark, list) or len(dark) > 2:
        raise ValueError(f"invalid separator dots for {field}")
    if clock and CLOCK_CELLS.get(pattern) != (len(digits), len(dots)):
        raise ValueError(f"invalid clock cells for {field} format {pattern}")
    if not clock and pattern != "number":
        raise ValueError(f"expected number format for {field}")
    dots = tuple(rectangle(c, size) for c in dots)
    dark = tuple(rectangle(c, size) for c in dark)
    if len(set(dots + dark)) != len(dots) + len(dark):
        raise ValueError(f"duplicate separator cells for {field}")
    blank = spec.get("blank_digits", [])
    if not isinstance(blank, list) or len(blank) > 4:
        raise ValueError(f"invalid blank cells for {field}")
    return Display(pattern, digits, dots, dark, tuple(rectangle(c, size) for c in blank))


@dataclass(frozen=True)
class Layout:
    name: str
    size: tuple
    fields: dict

    @classmethod
    def parse(cls, data):
        if not isinstance(data, dict) or set(data) != {"schema", "name", "size", "fields"}:
            raise ValueError("expected layout schema, name, size and fields")
        if data["schema"] != "hstream-scoreboard-layout-v1" or not isinstance(data["name"], str) or not data["name"]:
            raise ValueError("unsupported or unnamed scoreboard layout")
        size = size_pair(data["size"])
        if max(size) > 4096 or not isinstance(data["fields"], dict) or not 1 <= len(data["fields"]) <= 64:
            raise ValueError("layout exceeds image or field limits")
        fields = {}
        for name, formats in data["fields"].items():
            if not FIELD.fullmatch(name) or not isinstance(formats, dict) or not formats:
                raise ValueError(f"unexpected field or missing formats: {name}")
            fields[name] = [parse_display(name, pattern, spec, size) for pattern, spec in formats.items()]
        return cls(data["name"], size, fields)


def crop(image, rect):
    x, y, w, h = rect
    return image[y : y + h, x : x + w]


def classify_cell(cell):
    # LED bloom can saturate a color channel even in the gaps of an 8.
    # Emphasize channels that still distinguish the strokes from both holes.
    cell = cell.astype(np.float32)
    holes = np.concatenate((cell[10:18, 13:19], cell[30:38, 13:19])).reshape(-1, 3)
    floor = np.median(holes, axis=0)
    light = np.mean(np.square(cell), axis=2) / 255
    light -= np.median(np.concatenate((light[10:18, 13:19], light[30:38, 13:19])))
    gap, glyph = classify_strokes(light)
    if glyph and floor.max() > 215:
        contrast = np.maximum(0, np.percentile(cell, 94, axis=(0, 1)) - floor)
        weights = contrast / max(1, contrast.sum())
        color_gap, color_glyph = classify_strokes((cell - floor) @ weights)
        if color_glyph != glyph:
            return 0, None
        gap = min(gap, color_gap)
    return gap, glyph


def classify_strokes(light):
    levels = []
    for i, (x, y, r, t) in enumerate(WINDOWS):
        lines = light[y:t, x:r].mean(axis=1 if i in (0, 3, 6) else 0)
        levels.append(np.convolve(lines, [0.25, 0.5, 0.25], mode="valid").max())
    levels = np.array(levels)
    peak = levels.max()
    if peak < 14:
        return (1, "") if np.percentile(light, 94) < 14 else (0, None)
    levels /= peak
    # Exactly seven measurements, including the absent strokes. A weak or
    # intermediate stroke makes the whole digit indeterminate.
    mask = levels >= 0.50
    glyph = GLYPHS.get("".join("1" if on else "0" for on in mask))
    if glyph is None:
        return 0, None
    weakest_on = levels[mask].min()
    strongest_off = max(0, levels[~mask].max(initial=0))
    gap = weakest_on - strongest_off
    if weakest_on < 0.50 or strongest_off > 0.44 or gap < 0.22:
        return 0, None
    return gap, glyph


def digit(image, rect):
    # Sample slightly either side of the calibrated center. Two plausible
    # digits at nearly the same contrast are less useful than an unknown.
    x, y, w, h = rect
    candidates = {}
    for dx, dy in ((0, 0), (-0.09, 0), (0.09, 0), (0, -0.05), (0, 0.05)):
        center = (x + (w - 1) / 2 + dx * w, y + (h - 1) / 2 + dy * h)
        cell = cv2.getRectSubPix(image, (w, h), center)
        gap, glyph = classify_cell(cv2.resize(cell, (32, 48)))
        if glyph == "":
            if dx == dy == 0:
                return ""
        elif glyph is not None:
            candidates[glyph] = max(candidates.get(glyph, 0), gap)
    ranked = sorted(candidates, key=candidates.get, reverse=True)
    if not ranked or (len(ranked) > 1 and candidates[ranked[0]] - candidates[ranked[1]] < 0.16):
        return None
    if ranked[0] == "1" and right_edge_glow(image, rect):
        return ""
    return ranked[0]


def right_edge_glow(image, rect):
    # An adjacent lit digit can spill into both right-hand windows of an
    # empty tens position. A real 1 has a peak within each vertical bar.
    x, y, w, h = rect
    if x + 1.2 * w >= image.shape[1]:
        return False
    for start in (0.20, 0.62):
        band = image[
            y + int(h * start) : y + max(int(h * start) + 1, int(h * (start + 0.16))),
            x + int(w * 0.50) : x + int(w * 1.20) + 1,
        ].astype(np.float32)
        profile = np.mean(np.square(band), axis=(0, 2)) / 255
        interior = profile[: max(1, int(w * 0.46))]
        if profile[-1] < interior.max() + 12 or np.max(np.maximum.accumulate(interior) - interior) > 8:
            return False
    return True


def lit_dot(image, rect):
    x, y, w, h = rect
    # Compare to pixels immediately above and below the dot, away from digits.
    around = image[max(0, y - h) : min(image.shape[0], y + 2 * h), x : x + w]
    background = np.percentile(around.reshape(-1, 3), 20, axis=0)
    contrast = (crop(image, rect).astype(np.float32) - background).max(axis=2)
    return np.percentile(contrast, 65) >= 28


def read_display(image, display):
    if not all(lit_dot(image, box) for box in display.dots) or any(lit_dot(image, box) for box in display.dark_dots):
        return None
    if any(digit(image, box) != "" for box in display.blank_digits):
        return None
    digits = [digit(image, box) for box in display.digits]
    if None in digits:
        return None
    if display.pattern == "number":
        text = "".join(d if d else " " for d in digits).lstrip()
        return int(text) if text.isdigit() else None
    delimiter = ":" if ":" in display.pattern else "."
    prefix_length = display.pattern.index(delimiter)
    prefix = "".join(d if d else " " for d in digits[:prefix_length]).lstrip()
    suffix = "".join(digits[prefix_length:])
    if not prefix.isdigit() or len(suffix) != len(digits) - prefix_length:
        return None
    first, last = int(prefix), int(suffix)
    if delimiter == ":":
        if last >= 60:
            return None
        milliseconds = (first * 60 + last) * 1000
    else:
        if first >= 60:
            return None
        milliseconds = first * 1000 + last * 100
    return {"display": prefix + delimiter + suffix, "milliseconds": milliseconds}


def read_fields(image, layout):
    fields = {}
    for name, formats in layout.fields.items():
        readings = [reading for fmt in formats if (reading := read_display(image, fmt)) is not None]
        fields[name] = readings[0] if len(readings) == 1 else None
    return fields
