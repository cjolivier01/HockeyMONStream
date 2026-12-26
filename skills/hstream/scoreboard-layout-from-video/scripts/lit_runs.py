#!/usr/bin/env python3
"""Measure where the light is in a part of a rectified board.

Prints, for a rectangle of the picture, the runs of columns and of rows that hold lit pixels, with
their first and last coordinate, and draws a rectangle of up to 100 pixels across as text, one
character a pixel (--art draws a wider one, --no-art none). On the brightest-value picture of
sample_boards.py (max.png) a digit position shows every segment it ever lit, so the runs give a
display's digit cells: a cell goes from the left edge of its left strokes to the right edge of its
right strokes, and from the top of its top bar to the bottom of its bottom bar. Light is the mean
square of the three channels on a scale of 255, the reader's own measure: a saturated red LED is 85.

The level that counts as lit decides how wide a stroke comes out, because a stroke fades into its
glow. --threshold takes several levels at once: where the glow of bright digits merges their runs,
raise it until neighbouring strokes come apart, and take a cell's edges where one more step of the
level moves them by a pixel, not by several. Where a reflection or a cable joins in, name a tighter
rectangle. Coordinates are the picture's own pixels, whatever the rectangle.

    lit_runs.py boards-1/max.png --rect 140,170,220,100 --threshold 56,80,104
"""

import argparse
import sys
from pathlib import Path

try:
    import cv2
    import numpy as np
except ImportError as exc:
    raise SystemExit(f"lit_runs needs NumPy and OpenCV in this python3: {exc}") from exc

SHADES = " .:-=+*#%@"


def runs(lit):
    """(first, last) of each run of true values."""
    edges = np.flatnonzero(np.diff(np.concatenate(([0], lit.astype(np.int8), [0]))))
    return [(int(a), int(b) - 1) for a, b in zip(edges[::2], edges[1::2])]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("image", type=Path, help="a rectified board, usually max.png")
    parser.add_argument("--rect", metavar="X,Y,W,H", help="the part to measure (default: the whole picture)")
    parser.add_argument(
        "--threshold",
        metavar="LEVEL[,LEVEL...]",
        help="light from 0 to 255 that counts as lit; several levels print the runs at each (default: Otsu's)",
    )
    art = parser.add_mutually_exclusive_group()
    art.add_argument("--art", action="store_true", help="draw the rectangle as text however wide it is")
    art.add_argument("--no-art", action="store_true", help="print the runs alone")
    args = parser.parse_args()
    try:
        levels = [float(level) for level in args.threshold.split(",")] if args.threshold else []
    except ValueError:
        parser.error("--threshold is one or more numbers from 0 to 255, separated by commas")

    image = cv2.imread(str(args.image), cv2.IMREAD_COLOR)
    if image is None:
        parser.exit(1, f"lit_runs: cannot decode {args.image}\n")
    x, y, w, h = 0, 0, image.shape[1], image.shape[0]
    if args.rect:
        try:
            x, y, w, h = (int(n) for n in args.rect.split(","))
        except ValueError:
            parser.error("--rect is X,Y,W,H in whole pixels")
        if min(x, y) < 0 or min(w, h) < 1 or x + w > image.shape[1] or y + h > image.shape[0]:
            parser.exit(1, f"lit_runs: the rectangle leaves the {image.shape[1]} x {image.shape[0]} picture\n")
    # The reader's measure of light: the mean square of the three channels, 0 to 255.
    light = np.mean(np.square(image[y : y + h, x : x + w].astype(np.float32)), axis=2) / 255
    low, high = np.percentile(light, 10), np.percentile(light, 99.5)
    # Without a threshold, the level that best parts the rectangle's dark pixels from its lit ones.
    # Half way to the brightest fails on a red display beside anything white: a red LED is 85 at most.
    split = cv2.threshold(np.clip(light, 0, 255).astype(np.uint8), 0, 255, cv2.THRESH_BINARY + cv2.THRESH_OTSU)[0]
    chosen = "as asked" if levels else "chosen by the picture; --threshold sets others"
    print(f"rect {x},{y},{w},{h}  light: dark {low:.0f}, bright {high:.0f}")
    for threshold in levels or [float(split)]:
        lit = light >= threshold
        print(f"lit at {threshold:.0f} or more ({chosen}):")
        for name, along, origin in (("columns", lit.any(axis=0), x), ("rows", lit.any(axis=1), y)):
            found = runs(along)
            print(
                f"  lit {name} ({len(found)} runs): "
                + "  ".join(f"{a + origin}-{b + origin} ({b - a + 1})" for a, b in found)
            )

    if args.no_art:
        return
    if w > 100 and not args.art:
        print("(no drawing of a rectangle more than 100 pixels across: name one digit or lamp, or pass --art)")
        return
    step = max(1, -(-w // 200))
    if step > 1:
        print(f"(text below shows every {step}th pixel)")
    span = max(1.0, high - low)
    ruler = "".join(str((x + i * step) // 10 % 10) if (x + i * step) % 10 < step else " " for i in range(-(-w // step)))
    print("     " + ruler + "   <- tens digit of x at each x that is a multiple of 10")
    for row in range(0, h, step):
        levels = np.clip((light[row, ::step] - low) / span, 0, 0.999)
        print(f"{y + row:4d} " + "".join(SHADES[int(v * len(SHADES))] for v in levels))


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
