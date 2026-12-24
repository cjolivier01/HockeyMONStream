"""Read calibrated, illuminated seven-segment displays from a rectified BGR image."""

if __package__:
    from .scoreboard_layout_catalog import NUMERAL_SEGMENTS, SEGMENTS, Display, Layout, size_pair
    from .scoreboard_registration import clock_offset, field_offsets
else:
    from scoreboard_layout_catalog import NUMERAL_SEGMENTS, SEGMENTS, Display, Layout, size_pair
    from scoreboard_registration import clock_offset, field_offsets

import itertools

import cv2
import numpy as np

# Each numeral's strokes, 0 to 9. Segment order is top, upper right, lower
# right, bottom, lower left, upper left, middle. A legal mask must match exactly.
GLYPHS = [np.array([segment in lit for segment in SEGMENTS]) for lit in NUMERAL_SEGMENTS]
# A digit with dead segments can leave one read of a field between several
# values. Up to this many are kept; a read with more is no read.
MAXIMUM_ALTERNATIVES = 8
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


def crop(image, rect):
    x, y, w, h = rect
    return image[y : y + h, x : x + w]


def working(dead):
    # Which of the seven segments work. A cell's dead segments take no part in
    # what is measured of it.
    return np.array([segment not in dead for segment in SEGMENTS])


def numeral_class(glyph, dead):
    """The numerals a digit with these dead segments shows like this one, lowest first: those whose
    working strokes are the same. With no dead segment that is the numeral alone."""
    live = working(dead)
    shown = GLYPHS[int(glyph)] & live
    return "".join(str(digit) for digit, strokes in enumerate(GLYPHS) if np.array_equal(strokes & live, shown))


def classify_cell(cell, dead=""):
    # LED bloom can saturate a color channel even in the gaps of an 8.
    # Emphasize channels that still distinguish the strokes from both holes.
    cell = cell.astype(np.float32)
    holes = np.concatenate((cell[10:18, 13:19], cell[30:38, 13:19])).reshape(-1, 3)
    floor = np.median(holes, axis=0)
    light = np.mean(np.square(cell), axis=2) / 255
    light -= np.median(np.concatenate((light[10:18, 13:19], light[30:38, 13:19])))
    gap, glyph = classify_strokes(light, dead)
    if glyph and floor.max() > 215:
        contrast = np.maximum(0, np.percentile(cell, 94, axis=(0, 1)) - floor)
        weights = contrast / max(1, contrast.sum())
        color_gap, color_glyph = classify_strokes((cell - floor) @ weights, dead)
        if color_glyph != glyph:
            return 0, None
        gap = min(gap, color_gap)
    return gap, glyph


def segment_levels(light):
    levels = []
    for i, (x, y, r, t) in enumerate(WINDOWS):
        lines = light[y:t, x:r].mean(axis=1 if i in (0, 3, 6) else 0)
        levels.append(np.convolve(lines, [0.25, 0.5, 0.25], mode="valid").max())
    return np.array(levels)


def cell_strength(cell, dead=""):
    # How bright the cell's strongest working segment is, 0..255, before the
    # holes' median is taken off: an unlit digit beside a lit one is not dark,
    # but it is far dimmer than its neighbour.
    light = np.mean(np.square(cell.astype(np.float32)), axis=2) / 255
    return min(255, int(np.floor(segment_levels(light)[working(dead)].max() + 0.5)))


def classify_strokes(light, dead=""):
    levels = segment_levels(light)
    live = working(dead)
    peak = levels[live].max()
    if peak < 14:
        return (1, "") if np.percentile(light, 94) < 14 else (0, None)
    levels /= peak
    # One measurement for each working segment, including the absent strokes.
    # A weak or intermediate stroke makes the whole digit indeterminate.
    mask = (levels >= 0.50) & live
    # Numerals that the working segments show alike are one class. The glyph
    # is the lowest of them: with no dead segment, the numeral itself.
    glyph = next((str(digit) for digit, strokes in enumerate(GLYPHS) if np.array_equal(strokes & live, mask)), None)
    if glyph is None:
        return 0, None
    weakest_on = levels[mask].min()
    strongest_off = max(0, levels[~mask & live].max(initial=0))
    gap = weakest_on - strongest_off
    if weakest_on < 0.50 or strongest_off > 0.44 or gap < 0.22:
        return 0, None
    return gap, glyph


def digit(image, rect, original=None, dead=""):
    """Read one cell: its numeral ("" when blank, None when unknown) and its two strengths.

    The first strength is in the light the cell is read by, the second in the
    camera's. A board of red LEDs gives `original`, the board before only its
    red light was kept, for the second. On any other board the two are equal.
    `dead` names the cell's dead segments. The numeral then stands for its
    class, the lowest of the numerals that the working segments show alike.
    """
    # Sample slightly either side of the calibrated center. Two plausible
    # digits at nearly the same contrast are less useful than an unknown.
    x, y, w, h = rect
    candidates = {}
    for dx, dy in ((0, 0), (-0.09, 0), (0.09, 0), (0, -0.05), (0, 0.05)):
        center = (x + (w - 1) / 2 + dx * w, y + (h - 1) / 2 + dy * h)
        cell = cv2.resize(cv2.getRectSubPix(image, (w, h), center), (32, 48))
        if dx == dy == 0:
            strength = seen = cell_strength(cell, dead)
            if original is not None:
                seen = cell_strength(cv2.resize(cv2.getRectSubPix(original, (w, h), center), (32, 48)), dead)
            strengths = strength, seen
        gap, glyph = classify_cell(cell, dead)
        if glyph == "":
            if dx == dy == 0:
                return "", strengths
        elif glyph is not None:
            candidates[glyph] = max(candidates.get(glyph, 0), gap)
    ranked = sorted(candidates, key=candidates.get, reverse=True)
    if not ranked or (len(ranked) > 1 and candidates[ranked[0]] - candidates[ranked[1]] < 0.16):
        return None, strengths
    # A neighbour's glow lights the two strokes of a 1. The class that holds 1
    # shows those strokes and no other, so the glow is taken for any of it.
    if "1" in numeral_class(ranked[0], dead) and right_edge_glow(image, rect):
        return "", strengths
    return ranked[0], strengths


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


def blank_dim_digits(digits, blank_digits, cells):
    # An unlit digit left of a lit one is not dark: the lit one's glow and
    # things in front of the board reach it, and it reads unknown or, now and
    # then, as a numeral. Under half the brightness of the next numeral it is blank.
    #
    # A cell has two strengths, in the light it is read by and in the camera's.
    # They are one number except on a board of red LEDs. There a white
    # reflection takes most of a lit digit's red light and adds to the
    # camera's, so under one a lit digit is dim by its red light, and a clear
    # lit digit is dim in the camera's light beside a cell under one. A cell is
    # blank only when both strengths put it under half. When they disagree it
    # is unknown.
    for position, box in enumerate(digits[:-1]):
        glyph, strengths = cells[box]
        if glyph == "":
            continue
        lit = next((cells[other][1] for other in digits[position + 1 :] if cells[other][0]), None)
        if lit is None:
            break
        dim = [2 * strength < other for strength, other in zip(strengths, lit)]
        if dim[0] != dim[1]:
            cells[box] = None, strengths
        if not all(dim):
            break
        cells[box] = "", strengths
    # An unused digit has no fixed neighbour: it is blank under half of the
    # dimmest numeral, in both lights.
    lit = [strengths for glyph, strengths in map(cells.get, digits) if glyph]
    for box in blank_digits:
        strengths = cells[box][1]
        if lit and all(2 * strength < min(others) for strength, others in zip(strengths, zip(*lit))):
            cells[box] = "", strengths


def display_value(pattern, digits):
    """What a format shows when its digits are these numerals, "" for a blank one, or None when the
    format rules that out."""
    if pattern == "number":
        text = "".join(d if d else " " for d in digits).lstrip()
        return int(text) if text.isdigit() else None
    delimiter = ":" if ":" in pattern else "."
    prefix_length = pattern.index(delimiter)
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


def read_display(image, display, original=None):
    """What one format reads: no value, one, or the several that digits with dead segments leave it
    between. A glyph stands for its class, and every choice of one numeral of each class is a value
    unless the format rules it out. More than MAXIMUM_ALTERNATIVES values are no read."""
    if not all(lit_dot(image, box) for box in display.dots) or any(lit_dot(image, box) for box in display.dark_dots):
        return []
    # A cell is a box read with its dead segments: a blank digit has none.
    digits = list(zip(display.digits, display.dead_segments or [""] * len(display.digits)))
    blank_digits = [(box, "") for box in display.blank_digits]
    cells = {cell: digit(image, cell[0], original, cell[1]) for cell in digits + blank_digits}
    blank_dim_digits(digits, blank_digits, cells)
    if any(cells[cell][0] != "" for cell in blank_digits):
        return []
    glyphs = [cells[cell][0] for cell in digits]
    if None in glyphs:
        return []
    # The numerals each position can hold, lowest first, and the last position turning fastest.
    choices = [numeral_class(glyph, dead) if glyph else [""] for glyph, (_, dead) in zip(glyphs, digits)]
    values = []
    for chosen in itertools.product(*choices):
        value = display_value(display.pattern, chosen)
        if value is not None:
            if len(values) == MAXIMUM_ALTERNATIVES:
                return []
            values.append(value)
    return values


def shifted_display(display, offset, size):
    dx, dy = offset
    groups = []
    for rects in (display.digits, display.dots, display.dark_dots, display.blank_digits):
        result = []
        for x, y, w, h in rects:
            x, y = x + dx, y + dy
            if x < 0 or y < 0 or x + w > size[0] or y + h > size[1]:
                return None
            result.append((x, y, w, h))
        groups.append(tuple(result))
    return Display(display.pattern, *groups, display.dead_segments)


def read_candidates(image, layout, *, offset=None):
    """What each field can be showing: an empty list when it does not read, one value when it reads,
    and two to MAXIMUM_ALTERNATIVES where digits with dead segments leave it between them."""
    if offset is None:
        offset = clock_offset(image, layout)
    # Like the game clock's lamps, a field's own are found before the red isolation.
    offsets = field_offsets(image, layout, offset)
    original = None
    if layout.red_only:
        # The rink glass reflects white light across this board's red segments.
        # How bright a cell is in the camera's light comes from the board as it is.
        original = image
        blue, green, red = cv2.split(image)
        excess = cv2.subtract(red, cv2.max(blue, green))
        # Keep the LED brightness once red clearly dominates the other channels.
        signal = cv2.min(red, cv2.addWeighted(excess, 4, excess, 0, 0))
        image = cv2.cvtColor(signal, cv2.COLOR_GRAY2BGR)
    fields = {}
    for name, formats in layout.fields.items():
        shift = offsets.get(name, offset)
        if shift != (0, 0):
            formats = filter(None, (shifted_display(fmt, shift, layout.size) for fmt in formats))
        # Two formats that read are competing interpretations.
        readings = [values for fmt in formats if (values := read_display(image, fmt, original))]
        fields[name] = readings[0] if len(readings) == 1 else []
    return fields


def read_fields(image, layout, *, offset=None):
    """Each field's value, None where it does not read or is left between several."""
    candidates = read_candidates(image, layout, offset=offset)
    return {name: values[0] if len(values) == 1 else None for name, values in candidates.items()}
