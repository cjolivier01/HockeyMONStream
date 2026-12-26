#!/usr/bin/env python3
"""Check a layout file as the readers take it, and say whether each of its displays is one lattice.

The file is parsed as scripts/read_scoreboard.py and the package's installer parse it. Then, for
each display (the digits of one number or of one clock format), the digit boxes' size, top edge and
steps are printed, and these are faults:

- digit boxes of one display that differ in width, height or top edge;
- steps that differ inside a group of digits no separator divides (the minutes, the seconds, a
  number), or a number whose tens box is not the ones box moved one step left;
- a format of a field whose digit or blank-digit boxes are not boxes of that field's longest format.

Differences between like displays (the two scores, the penalty rows, lamp boxes of one display) are
printed as notes: a board's two sides are built alike, and a difference there wants a reason.
The exit status is 1 when a fault was found.

    check_layout.py draft.json
"""

import argparse
import re
import sys
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts"))

from read_scoreboard import load_json
from scoreboard_layout_catalog import INSTALLED_ID, validate_profile

# Digits before the separator, for each clock format.
BEFORE_SEPARATOR = {"m:ss": 1, "mm:ss": 2, "s.t": 1, "ss.t": 2}


def like(field):
    """The name a field shares with the displays built like it."""
    return re.sub(r"^(home|away)_", "", re.sub(r"penalty_\d+_", "penalty_N_", field))


def check(path):
    spec = load_json(path)
    layout = validate_profile(spec)
    faults, notes = [], []
    if path.parent.name == "scoreboard-layouts" and (
        not INSTALLED_ID.fullmatch(path.stem) or path.stem in ("custom", "managed")
    ):
        faults.append(f"the file name {path.name} is no installed layout's identifier (letters, digits, - and _)")
    print(
        f'{path.name}: "{layout.name}", {layout.size[0]} x {layout.size[1]}'
        + (", red" if layout.red_only else "")
        + f", clock_registration_radius {layout.clock_registration_radius}"
    )
    print(f"  {'display':34s} {'box':>8s} {'top':>5s}  steps (x to x); the one in brackets crosses the separator")
    alike = {}
    for field, formats in spec["fields"].items():
        longest = max(formats.values(), key=lambda fmt: len(fmt["digits"]))["digits"]
        for pattern, fmt in formats.items():
            digits = fmt["digits"]
            name = f"{field} {pattern}"
            sizes = sorted({(w, h) for _, _, w, h in digits})
            tops = sorted({y for _, y, _, _ in digits})
            steps = [b[0] - a[0] for a, b in zip(digits, digits[1:])]
            across = BEFORE_SEPARATOR[pattern] - 1 if pattern != "number" else None
            inside = [step for index, step in enumerate(steps) if index != across]
            shown = " ".join(f"[{step}]" if index == across else str(step) for index, step in enumerate(steps)) or "-"
            print(f"  {name:34s} {'/'.join(f'{w}x{h}' for w, h in sizes):>8s} {'/'.join(map(str, tops)):>5s}  {shown}")
            if len(sizes) > 1:
                faults.append(
                    f"{name}: digit boxes of {', '.join(f'{w}x{h}' for w, h in sizes)}; one display has one size"
                )
            if len(tops) > 1:
                faults.append(
                    f"{name}: digit boxes begin at y {', '.join(map(str, tops))}; one display has one top edge"
                )
            if len(set(inside)) > 1:
                faults.append(
                    f"{name}: steps of {', '.join(map(str, inside))} inside a group of digits; "
                    "one display has one pitch"
                )
            for kind in ("digits", "blank_digits"):
                for box in fmt.get(kind, []):
                    if box not in longest:
                        faults.append(f"{name}: the {kind} box {box} is not one of the field's digit boxes {longest}")
            lamps = sorted({(w, h) for _, _, w, h in fmt.get("dots", []) + fmt.get("dark_dots", [])})
            if len(lamps) > 1:
                notes.append(f"{name}: separator boxes of {', '.join(f'{w}x{h}' for w, h in lamps)}")
            dots = fmt.get("dots", [])
            if len(dots) == 2 and dots[0][0] != dots[1][0]:
                notes.append(f"{name}: the colon's two boxes begin at x {dots[0][0]} and {dots[1][0]}")
            # Where the lamps stand from the display's first digit, to compare displays built alike.
            placed = tuple((x - digits[0][0], y - digits[0][1]) for x, y, _, _ in dots)
            alike.setdefault((like(field), pattern), []).append((field, tuple(sizes), tuple(steps), placed))
    for (name, pattern), members in alike.items():
        if len({(sizes, steps) for _, sizes, steps, _ in members}) > 1:
            notes.append(
                f"{name} {pattern} differs between like displays: "
                + "; ".join(
                    f"{field} {'/'.join(f'{w}x{h}' for w, h in sizes)} steps {list(steps)}"
                    for field, sizes, steps, _ in members
                )
            )
        if len({placed for _, _, _, placed in members}) > 1:
            notes.append(
                f"{name} {pattern}: the lamps stand differently from the first digit in like displays: "
                + "; ".join(f"{field} {list(map(list, placed))}" for field, _, _, placed in members)
            )
    for note in notes:
        print(f"  note: {note}")
    for fault in faults:
        print(f"  FAULT: {fault}")
    return len(faults)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("layout", type=Path, nargs="+", help="layout JSON")
    args = parser.parse_args()
    total = 0
    for path in args.layout:
        try:
            total += check(path)
        except (OSError, ValueError) as exc:
            print(f"{path.name}: FAULT: not a layout the readers take: {exc}")
            total += 1
    print(f"{total} faults")
    sys.exit(1 if total else 0)


if __name__ == "__main__":
    main()
