#!/usr/bin/env python3
"""Say how far the boards of one directory stand from the boards of another taken at the same times.

game_boards.py takes each part of the board from one camera. Program reads the stitched picture,
which blends the two cameras where they overlap, and there the two can stand several pixels apart:
a layout measured on the first then misses in Program. This pairs boards by the time in their names (program_window.py
--boards and game_boards.py both write tSECONDS.png) and measures, for the whole board and for each
ninth of it, how far the second directory's picture stands from the first's.

    game_boards.py ~/Videos/GAME --out /tmp/GAME-same --like /tmp/GAME-work/runs/TAG/boards
    compare_boards.py /tmp/GAME-work/runs/TAG/boards /tmp/GAME-same/boards

Within a pixel everywhere, the second directory's boards can be measured and counted like the
first's, and the exit status is 0. Further off in any part they are for looking at only, and the
exit status is 2: where the cameras overlap on the board that is the expected answer, not a failure.
A part whose two pictures have no clear common place (a dark board) is printed without numbers and
decides nothing; when most parts are like that the answer is that the boards cannot be compared,
with exit status 1. A part whose pairs put it at places more than two pixels apart (a blend of two
pictures has two places) is printed with that range, and counts as apart.
"""

import argparse
import re
import sys
from pathlib import Path

try:
    import cv2
    import numpy as np
except ImportError as exc:
    raise SystemExit(f"compare_boards needs NumPy and OpenCV in this python3: {exc}") from exc

NAME = re.compile(r"t(\d+\.\d+)\.png$")
# The share of the correlation's energy at its peak, under which two pictures have no one place
# against each other. Boards that stand a few pixels apart give 0.4 to 0.95; a board whose halves
# moved differently gives 0.05 as a whole, and noise gives less.
CLEAR = 0.15
# Pixels by which the pairs of one part may differ and still give it one place.
STEADY = 2.0


def timed(directory):
    found = {}
    for path in sorted(directory.glob("*.png")):
        match = NAME.search(path.name)
        if match:
            found[float(match.group(1))] = path
    return found


def light(path):
    image = cv2.imread(str(path), cv2.IMREAD_COLOR)
    if image is None:
        raise ValueError(f"cannot decode {path}")
    return image.astype(np.float32).mean(axis=2)


def side(length):
    """The longest even side up to this one that OpenCV's transform takes as it is. It pads any other
    to the next length it likes, and along a side padded to an odd length its answer is half a pixel
    off."""
    while length > 2 and (length % 2 or cv2.getOptimalDFTSize(length) != length):
        length -= 1
    return length


def shift(first, second):
    """How far the second picture's content stands from the first's, in pixels, and how sure."""
    height, width = side(first.shape[0]), side(first.shape[1])
    first, second = np.ascontiguousarray(first[:height, :width]), np.ascontiguousarray(second[:height, :width])
    window = cv2.createHanningWindow((width, height), cv2.CV_32F)
    (dx, dy), response = cv2.phaseCorrelate(first, second, window)
    return dx, dy, response


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("first", type=Path, help="boards to compare with, usually Program's")
    parser.add_argument("second", type=Path, help="boards of the same times from another source")
    parser.add_argument("--within", type=float, default=0.05, help="seconds two boards may differ to be a pair")
    args = parser.parse_args()
    try:
        first, second = timed(args.first), timed(args.second)
        if not first or not second:
            raise ValueError("a directory holds no board named tSECONDS.png")
        pairs = []
        for seconds, path in second.items():
            nearest = min(first, key=lambda other: abs(other - seconds))
            if abs(nearest - seconds) <= args.within:
                pairs.append((first[nearest], path))
        if not pairs:
            raise ValueError(f"no two boards within {args.within} s of each other: sample the second with --like")
        whole, tiles = [], {}
        for a, b in pairs:
            one, two = light(a), light(b)
            if one.shape != two.shape:
                raise ValueError(f"{a.name} and {b.name} differ in size: {one.shape[::-1]} and {two.shape[::-1]}")
            # A picture with nothing on it has no place to measure, as a ninth of one has none.
            whole.append(shift(one, two) if one.std() >= 8 else (0.0, 0.0, 0.0))
            height, width = one.shape
            for row in range(3):
                for column in range(3):
                    ys = slice(row * height // 3, (row + 1) * height // 3)
                    xs = slice(column * width // 3, (column + 1) * width // 3)
                    # A ninth with nothing in it gives no place to measure.
                    if one[ys, xs].std() >= 8:
                        tiles.setdefault((row, column), []).append(shift(one[ys, xs], two[ys, xs]))
    except (OSError, ValueError, cv2.error) as exc:
        parser.exit(1, f"compare_boards: {exc}\n")

    def placed(values):
        """Where the pairs that have a clear place put a part: the median, how far the nearest pair
        stands, and whether the pairs agree. None when fewer than half the pairs have a place."""
        clear = [value for value in values if value[2] >= CLEAR]
        if not clear or 2 * len(clear) < len(values):
            return None
        xs, ys = [value[0] for value in clear], [value[1] for value in clear]
        steady = max(xs) - min(xs) <= STEADY and max(ys) - min(ys) <= STEADY
        nearest = min(max(abs(dx), abs(dy)) for dx, dy in zip(xs, ys))
        return {
            "at": (float(np.median(xs)), float(np.median(ys))),
            "x": (min(xs), max(xs)),
            "y": (min(ys), max(ys)),
        } | {
            "steady": steady,
            "far": max(abs(float(np.median(xs))), abs(float(np.median(ys)))) if steady else nearest,
        }

    print(
        f"{len(pairs)} pairs of boards. The second directory's picture stands, "
        "in pixels (right, down), from the first's:"
    )
    names = ("top", "middle", "bottom"), ("left", "centre", "right")
    parts = [("whole board  ", placed(whole))]
    parts += [
        (f"{names[0][row]:6s} {names[1][column]:6s}", placed(values)) for (row, column), values in sorted(tiles.items())
    ]
    for name, part in parts:
        if not part:
            print(f"  {name}   no clear place")
        elif part["steady"]:
            print(f"  {name} " + "{:+6.1f} {:+6.1f}".format(*part["at"]))
        else:
            # Two pictures blended into one have two places: the pairs fall on either.
            print(
                f"  {name}   no one place: its pairs stand from {part['x'][0]:+.1f} to {part['x'][1]:+.1f} right "
                f"and from {part['y'][0]:+.1f} to {part['y'][1]:+.1f} down"
            )
    # The whole board has no clear place when its parts moved differently: the ninths decide.
    found = [part for _, part in parts[1:] if part] or [part for _, part in parts[:1] if part]
    if not found or 2 * len(found) < len(parts) - 1:
        print("the two directories' boards cannot be compared: too few parts have a clear place against each other")
        sys.exit(1)
    found += [part for _, part in parts[:1] if part]
    worst = max(part["far"] for part in found)
    if worst <= 1.0 and all(part["steady"] for part in found):
        print("within a pixel everywhere: the second directory's boards stand where the first's do")
        sys.exit(0)
    if worst <= 1.0:
        print("a part has no one place: do not measure or count a layout on the second directory's boards")
    else:
        print(f"up to {worst:.1f} pixels apart: do not measure or count a layout on the second directory's boards")
    sys.exit(2)


if __name__ == "__main__":
    main()
