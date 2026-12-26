#!/usr/bin/env python3
"""Say how far the boards of one directory stand from the boards of another taken at the same times.

game_boards.py cuts the board out of one camera's picture. Program reads the stitched picture, and
where the two cameras overlap on the board the two can stand several pixels apart: a layout measured
on the first then misses in Program. This pairs boards by the time in their names (program_window.py
--boards and game_boards.py both write tSECONDS.png) and measures, for the whole board and for each
ninth of it, how far the second directory's picture stands from the first's.

    game_boards.py ~/Videos/GAME --out /tmp/GAME-same --like /tmp/GAME-work/runs/TAG/boards
    compare_boards.py /tmp/GAME-work/runs/TAG/boards /tmp/GAME-same/boards

Within about a pixel everywhere, the second directory's boards can be measured and counted like the
first's. Further off, they are for looking at only.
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


def shift(first, second):
    """How far the second picture's content stands from the first's, in pixels, and how sure."""
    window = cv2.createHanningWindow((first.shape[1], first.shape[0]), cv2.CV_32F)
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
            whole.append(shift(one, two))
            height, width = one.shape
            for row in range(3):
                for column in range(3):
                    ys = slice(row * height // 3, (row + 1) * height // 3)
                    xs = slice(column * width // 3, (column + 1) * width // 3)
                    # A ninth with nothing in it gives no place to measure.
                    if one[ys, xs].std() >= 8:
                        tiles.setdefault((row, column), []).append(
                            shift(np.ascontiguousarray(one[ys, xs]), np.ascontiguousarray(two[ys, xs]))
                        )
    except (OSError, ValueError, cv2.error) as exc:
        parser.exit(1, f"compare_boards: {exc}\n")

    def middle(values):
        dx, dy = (float(np.median([value[axis] for value in values])) for axis in (0, 1))
        return dx, dy

    dx, dy = middle(whole)
    print(
        f"{len(pairs)} pairs of boards. The second directory's picture stands, "
        "in pixels (right, down), from the first's:"
    )
    print(f"  whole board   {dx:+6.1f} {dy:+6.1f}")
    worst = max(abs(dx), abs(dy))
    names = ("top", "middle", "bottom"), ("left", "centre", "right")
    for (row, column), values in sorted(tiles.items()):
        dx, dy = middle(values)
        worst = max(worst, abs(dx), abs(dy))
        print(f"  {names[0][row]:6s} {names[1][column]:6s} {dx:+6.1f} {dy:+6.1f}")
    if worst <= 1.0:
        print("within a pixel everywhere: the second directory's boards stand where the first's do")
    else:
        print(f"up to {worst:.1f} pixels apart: do not measure or count a layout on the second directory's boards")
    sys.exit(0 if worst <= 1.0 else 2)


if __name__ == "__main__":
    main()
