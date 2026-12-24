"""Locate scoreboard drift using the lit punctuation in the mapped game clock, then in each row with a colon."""

import numpy as np


class LightPatch:
    """One anchor's search region in layout pixels, with replicated image edges."""

    def __init__(self, board, x0, y0, x1, y1, radius):
        self.x0, self.y0 = x0 - radius, y0 - radius
        self.size = 2 * radius + 1
        xs = np.arange(self.x0, x1 + radius + 1).clip(0, board.shape[1] - 1)
        ys = np.arange(self.y0, y1 + radius + 1).clip(0, board.shape[0] - 1)
        pixels = board[ys[:, None], xs].astype(np.int32)
        self.light = (np.sum(pixels * pixels, axis=2, dtype=np.int32) + 382) // 765
        self.radius = radius

    def at(self, x, y):
        """Return this point's brightness at every candidate translation."""
        x -= self.radius + self.x0
        y -= self.radius + self.y0
        return self.light[y : y + self.size, x : x + self.size]


def on_board(board, rect, radius):
    """Mark the candidate translations that keep the whole cell on the board."""
    x, y, w, h = rect
    shift = np.arange(-radius, radius + 1)
    across = (x + shift >= 0) & (x + shift + w <= board.shape[1])
    down = (y + shift >= 0) & (y + shift + h <= board.shape[0])
    return down[:, None] & across


def lamp_response(board, rect, radius):
    left, top, w, h = rect
    x, y = left + (w - 1) // 2, top + (h - 1) // 2
    sx, sy = max(1, (w + 2) // 5), max(1, (h + 2) // 5)
    ex, ey = w + 2 * sx, h + 2 * sy
    patch = LightPatch(board, x - ex, y - ey, x + ex, y + ey, radius)
    weights = (1, 4, 6, 4, 1)

    def smooth(cx, cy):
        total = 0
        for j, wy in enumerate(weights, -2):
            for i, wx in enumerate(weights, -2):
                total += wx * wy * patch.at(cx + i * sx, cy + j * sy)
        return (total + 128) // 256

    response = 4 * smooth(x, y) - smooth(x - w, y) - smooth(x + w, y) - smooth(x, y - h) - smooth(x, y + h)
    # Only the surround may leave the board. A clipped lamp anchors nothing.
    return np.where(on_board(board, rect, radius), response, 0)


def spare_digit_is_dark(board, rect, radius):
    x, y, w, h = rect
    patch = LightPatch(board, x, y, x + w - 1, y + h - 1, radius)

    def sample(u, v):
        return patch.at(x + ((w - 1) * u + 8) // 16, y + ((h - 1) * v + 8) // 16)

    holes = (sample(8, 5) + sample(8, 11)) // 2
    strokes = ((8, 2), (3, 5), (13, 5), (8, 8), (3, 11), (13, 11), (8, 14))
    # A clipped spare digit is not known to be blank.
    return on_board(board, rect, radius) & (np.maximum.reduce([sample(u, v) for u, v in strokes]) <= holes + 32)


def colon_score(board, dots, radius):
    """Score every candidate translation of a colon. Both lamps must be on the board and lit."""
    first, second = (lamp_response(board, rect, radius) for rect in dots)
    weakest = np.minimum(first, second)
    return np.where(weakest >= 48, 5 * (first + second) + 2 * weakest, 0)


def nearest_peak(scores, radius):
    """Among equal peaks, the nearest translation, then the first row and column."""
    ys, xs = np.indices(scores.shape)
    distance = (xs - radius) ** 2 + (ys - radius) ** 2
    y, x = np.unravel_index(np.where(scores == scores.max(), distance, distance.max() + 1).argmin(), scores.shape)
    return int(x), int(y)


def clock_registration(board, layout):
    """Return the game clock's offset and whether its lamps were found.

    Without a distinct lit separator the cells stay where the layout has them:
    the offset is (0, 0) and the lamps were not found.
    """
    radius = layout.clock_registration_radius
    clocks = layout.fields.get("game_clock", ())
    if not radius or not clocks:
        return (0, 0), False
    has_colon = any(len(fmt.dots) == 2 for fmt in clocks)
    scores = np.zeros((2 * radius + 1, 2 * radius + 1), dtype=np.int32)
    for fmt in clocks:
        if len(fmt.dots) == 2:
            score = colon_score(board, fmt.dots, radius)
        elif len(fmt.dots) == 1 and (not has_colon or fmt.blank_digits):
            lamp = lamp_response(board, fmt.dots[0], radius)
            valid = lamp >= 48
            for blank in fmt.blank_digits:
                valid &= spare_digit_is_dark(board, blank, radius)
            score = np.where(valid, 9 * lamp, 0)
        else:
            continue
        np.maximum(scores, score, out=scores)
    peak = scores.max()
    if not peak:
        return (0, 0), False
    x, y = nearest_peak(scores, radius)
    ys, xs = np.indices(scores.shape)
    distinct = np.maximum(np.abs(xs - x), np.abs(ys - y)) >= 7
    runner_up = scores[distinct].max(initial=0)
    if (peak - runner_up) * 8 < peak:
        return (0, 0), False
    return (x - radius, y - radius), True


def clock_offset(board, layout):
    return clock_registration(board, layout)[0]


# A field looks for its own colon within LOCAL_RADIUS pixels of the game
# clock's offset. The first LOCAL_ANCHORS such fields of a layout do: the
# reader's kernel has room for no more, and a later one stays with the game clock.
LOCAL_RADIUS = 8
LOCAL_ANCHORS = 8


def field_offsets(board, layout, offset):
    """Find the offset of each field that follows a colon of its own.

    A corner picked a few pixels off moves the small digits at the edge of the
    board out of their cells. Where the game clock registers the board, every
    other field with a colon looks for that colon near the game clock's offset
    and moves all of its cells with it. The search uses the game clock's colon
    score and order, without its runner-up test. With a dark colon every score
    is equal and the nearest translation, none, wins: the field stays at the
    game clock's offset.
    """
    offsets = {}
    if not layout.clock_registration_radius or "game_clock" not in layout.fields:
        return offsets
    gx, gy = offset
    for name, formats in layout.fields.items():
        dots = next((fmt.dots for fmt in formats if len(fmt.dots) == 2), None)
        if name == "game_clock" or dots is None:
            continue
        if len(offsets) == LOCAL_ANCHORS:
            break
        scores = colon_score(board, [(x + gx, y + gy, w, h) for x, y, w, h in dots], LOCAL_RADIUS)
        x, y = nearest_peak(scores, LOCAL_RADIUS)
        offsets[name] = (gx + x - LOCAL_RADIUS, gy + y - LOCAL_RADIUS)
    return offsets
