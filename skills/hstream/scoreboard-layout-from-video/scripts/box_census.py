#!/usr/bin/env python3
"""Read a directory of rectified boards with a layout and count what every digit box showed.

Each board is read as scripts/read_scoreboard.py reads a still. The report says, for each field, on
how many boards it read and what it read; for each digit box, how often it read each numeral, was
blank or did not read, how often each of its seven segments was lit while it showed something, and
the commonest patterns that are no numeral, named as a numeral without one segment where they are
one; and where the game clock's lamps were found. A segment that never lights while its box often
fails to read is a dead segment; a numeral a box was never seen with has not been checked there.

With --shift R every board is also read moved by R pixels in eight directions: a field may stop
reading, and must never read another value. With --list each board's own readings are printed, to
set beside the contact sheets.

    box_census.py /tmp/GAME-work/runs/*/boards --layout draft.json
    box_census.py /tmp/GAME-work/runs/*/boards --layout draft.json --shift 2 --list
"""

import argparse
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts"))

try:
    import cv2
    import numpy as np
    from read_scoreboard import Board, load_json
    from scoreboard_digits import Layout, blank_dim_digits, digit, field_offsets, read_candidates, segment_levels
    from scoreboard_layout_catalog import NUMERAL_SEGMENTS, SEGMENTS
    from scoreboard_registration import clock_registration
except ImportError as exc:
    raise SystemExit(f"box_census needs NumPy and OpenCV in this python3: {exc}") from exc


def prepared(board, layout):
    """The picture the cells are measured on and, for a board of red LEDs, the camera's own: what
    scoreboard_digits.read_candidates makes of a board before it reads the cells."""
    if not layout.red_only:
        return board, None
    blue, green, red = cv2.split(board)
    excess = cv2.subtract(red, cv2.max(blue, green))
    signal = cv2.min(red, cv2.addWeighted(excess, 4, excess, 0, 0))
    return cv2.cvtColor(signal, cv2.COLOR_GRAY2BGR), board


def lit_segments(image, rect):
    """The segments a cell lights, as letters a to g, by the reader's sample windows at the cell's
    centre; None for a cell with no light. A diagnostic: the reader also samples off-centre and
    compares neighbours."""
    x, y, w, h = rect
    cell = cv2.resize(cv2.getRectSubPix(image, (w, h), (x + (w - 1) / 2, y + (h - 1) / 2)), (32, 48)).astype(np.float32)
    light = np.mean(np.square(cell), axis=2) / 255
    light -= np.median(np.concatenate((light[10:18, 13:19], light[30:38, 13:19])))
    levels = segment_levels(light)
    if levels.max() < 14:
        return None
    return "".join(letter for letter, level in zip(SEGMENTS, levels / levels.max()) if level >= 0.5)


def described(pattern):
    """A pattern the reader took for no numeral: the numeral it has the strokes of, or the numerals it
    is short of by one segment."""
    for numeral, lit in enumerate(NUMERAL_SEGMENTS):
        if set(pattern) == set(lit):
            return f"{pattern} (the strokes of a {numeral}, not taken for one: too faint, or unsure off-centre)"
    short = [
        f"{numeral} without {next(iter(set(lit) - set(pattern)))}"
        for numeral, lit in enumerate(NUMERAL_SEGMENTS)
        if set(pattern) < set(lit) and len(set(lit) - set(pattern)) == 1
    ]
    return f"{pattern or 'none'} ({', '.join(short)})" if short else (pattern or "none")


def shown(values):
    """One read of a field as text: its value, None when it does not read or is between several."""
    if len(values) != 1:
        return None
    return values[0]["display"] if isinstance(values[0], dict) else str(values[0])


def read_board(board, layout):
    offset, registered = clock_registration(board, layout)
    return offset, registered, read_candidates(board, layout, offset=offset)


def census(paths, labels, layout, shift):
    cells = {}
    for name, formats in layout.fields.items():
        for fmt in formats:
            dead = fmt.dead_segments or ("",) * len(fmt.digits)
            for index, (rect, segments) in enumerate(zip(fmt.digits, dead)):
                cell = cells.setdefault(
                    (name, rect, segments),
                    {
                        "uses": [],
                        "glyphs": Counter(),
                        "patterns": Counter(),
                        "short_of": Counter(),
                        "lit": 0,
                        "segments": Counter(),
                    },
                )
                cell["uses"].append(f"{fmt.pattern}[{index}]")
    fields = {name: {"values": Counter(), "between": 0, "unread": 0} for name in layout.fields}
    offsets_found, registered_count = Counter(), 0
    resampled, resamplers, listed = None, {}, []
    moved = {name: Counter() for name in layout.fields}
    examples = defaultdict(list)
    directions = (
        [(dx * shift, dy * shift) for dx in (-1, 0, 1) for dy in (-1, 0, 1) if (dx, dy) != (0, 0)] if shift else []
    )

    for path in paths:
        board = cv2.imread(str(path), cv2.IMREAD_COLOR)
        if board is None:
            raise ValueError(f"cannot decode {path}")
        size = (board.shape[1], board.shape[0])
        if size != layout.size:
            # As read_scoreboard.py --whole-board does: the whole picture onto the layout's size.
            resampled = resampled or size
            if size not in resamplers:
                resamplers[size] = Board(size, None, layout)
            board = resamplers[size].rectify(board)
        offset, registered, candidates = read_board(board, layout)
        if registered:
            registered_count += 1
            offsets_found[tuple(offset)] += 1
        base = {}
        for name, values in candidates.items():
            base[name] = shown(values)
        listed.append((labels[path], dict(base)))
        for name, values in candidates.items():
            if base[name] is not None:
                fields[name]["values"][base[name]] += 1
            else:
                fields[name]["between" if len(values) > 1 else "unread"] += 1

        image, original = prepared(board, layout)
        shifts = field_offsets(board, layout, offset)
        counted = set()
        for name, formats in layout.fields.items():
            dx, dy = shifts.get(name, offset)
            for fmt in formats:
                # The cells of a format as scoreboard_digits.read_display reads them: each digit, then
                # the rule that makes a dim digit beside a lit one blank.
                digits = list(zip(fmt.digits, fmt.dead_segments or ("",) * len(fmt.digits)))
                blanks = [(box, "") for box in fmt.blank_digits]
                placed = {box: (box[0] + dx, box[1] + dy, box[2], box[3]) for box, _ in digits + blanks}
                on_board = all(
                    x >= 0 and y >= 0 and x + w <= layout.size[0] and y + h <= layout.size[1]
                    for x, y, w, h in placed.values()
                )
                read = {}
                if on_board:
                    read = {cell: digit(image, placed[cell[0]], original, cell[1]) for cell in digits + blanks}
                    blank_dim_digits(digits, blanks, read)
                for box, dead in digits:
                    # A box that several formats share is counted once, as the first of them reads it.
                    if (name, box, dead) in counted:
                        continue
                    counted.add((name, box, dead))
                    cell = cells[name, box, dead]
                    if not on_board:
                        cell["glyphs"]["off the board"] += 1
                        continue
                    glyph = read[box, dead][0]
                    cell["glyphs"]["blank" if glyph == "" else "unread" if glyph is None else glyph] += 1
                    pattern = lit_segments(image, placed[box])
                    if glyph == "" or pattern is None:
                        continue
                    cell["lit"] += 1
                    cell["segments"].update(pattern)
                    if glyph is None:
                        cell["patterns"][pattern] += 1
                        # The segments whose absence alone keeps this pattern from being a numeral.
                        cell["short_of"].update(
                            {
                                s
                                for lit in NUMERAL_SEGMENTS
                                for s in set(lit) - set(pattern)
                                if set(pattern) | {s} == set(lit)
                            }
                        )

        for dx, dy in directions:
            matrix = np.float32([[1, 0, dx], [0, 1, dy]])
            other = cv2.warpAffine(board, matrix, layout.size, flags=cv2.INTER_NEAREST, borderMode=cv2.BORDER_REPLICATE)
            for name, values in read_board(other, layout)[2].items():
                value = shown(values)
                kind = (
                    "same"
                    if value == base[name]
                    else "lost" if value is None else "appeared" if base[name] is None else "changed"
                )
                moved[name][kind] += 1
                if kind in ("changed", "appeared") and len(examples[name, kind]) < 5:
                    examples[name, kind].append(f"{labels[path]} moved {dx},{dy}: {base[name]} -> {value}")
    return {
        "boards": len(paths),
        "resampled_from": list(resampled) if resampled else None,
        "readings": [{"file": name, "fields": values} for name, values in listed],
        "registered": registered_count,
        "offsets": {f"{dx},{dy}": count for (dx, dy), count in offsets_found.most_common()},
        "fields": {
            name: {
                "read": sum(f["values"].values()),
                "between": f["between"],
                "unread": f["unread"],
                "values": dict(f["values"]),
            }
            for name, f in fields.items()
        },
        "cells": [
            {
                "field": name,
                "uses": cell["uses"],
                "rect": list(rect),
                "dead_segments": dead,
                "glyphs": dict(cell["glyphs"]),
                "lit": cell["lit"],
                "segments": {letter: cell["segments"][letter] for letter in SEGMENTS},
                "patterns": dict(cell["patterns"].most_common(6)),
                "short_of": dict(cell["short_of"]),
            }
            for (name, rect, dead), cell in cells.items()
        ],
        "shift": (
            {
                "pixels": shift,
                "fields": {name: dict(counts) for name, counts in moved.items()},
                "examples": {f"{name} {kind}": found for (name, kind), found in examples.items()},
            }
            if shift
            else None
        ),
    }


def report(result, layout, each):
    print(
        f"{result['boards']} boards of {layout.size[0]} x {layout.size[1]}, layout \"{layout.name}\", "
        f"clock_registration_radius {layout.clock_registration_radius}"
    )
    if result["resampled_from"]:
        width, height = result["resampled_from"]
        print(f"the boards are {width} x {height}: each was resampled to the layout's size, as --whole-board does")
    if layout.clock_registration_radius:
        print(
            f"game clock lamps found on {result['registered']} of {result['boards']} boards; "
            "on the others every field is read at its saved place"
        )
        if result["offsets"]:
            offsets = [(tuple(int(n) for n in key.split(",")), count) for key, count in result["offsets"].items()]
            (cx, cy), _ = offsets[0]
            near = [(offset, count) for offset, count in offsets if max(abs(offset[0] - cx), abs(offset[1] - cy)) <= 8]
            far = [(offset, count) for offset, count in offsets if (offset, count) not in near]
            print(
                "  where (right,down x boards): "
                + "  ".join(f"{dx},{dy} x{count}" for (dx, dy), count in near[:12])
                + (f"  ... {len(near) - 12} more places" if len(near) > 12 else "")
            )
            xs, ys = [dx for (dx, _), _ in near], [dy for (_, dy), _ in near]
            print(f"  those lie from {min(xs)} to {max(xs)} right and from {min(ys)} to {max(ys)} down")
            if far:
                print(
                    "  ! more than 8 pixels from the commonest place: "
                    + "  ".join(f"{dx},{dy} x{count}" for (dx, dy), count in far[:8])
                    + " (the board jumped, or a digit stroke was taken for a lamp)"
                )
    print("\nfields: boards read, left between several values, not read; then the values, most frequent first")
    for name, field in result["fields"].items():
        values = sorted(field["values"].items(), key=lambda item: -item[1])
        listed = " ".join(f"{value}x{count}" for value, count in values[:8]) + (
            f" ... ({len(values)} values)" if len(values) > 8 else ""
        )
        print(f"  {name:28s} {field['read']:5d} {field['between']:5d} {field['unread']:5d}   {listed}")

    print(
        "\ndigit boxes: numerals read (numeral x boards), blank, unread; "
        "then, of the boards on which the box showed something, the share with each segment lit"
    )
    for cell in result["cells"]:
        glyphs = cell["glyphs"]
        numerals = " ".join(f"{g}x{glyphs[g]}" for g in sorted(g for g in glyphs if g.isdigit()))
        never = " ".join(str(n) for n in range(10) if str(n) not in glyphs)
        dead = f" dead {cell['dead_segments']}" if cell["dead_segments"] else ""
        print(f"  {cell['field']} {' '.join(cell['uses'])} {cell['rect']}{dead}")
        print(
            f"      read: {numerals or 'no numeral'}   blank {glyphs.get('blank', 0)}"
            f"   unread {glyphs.get('unread', 0)}"
            + (f"   off the board {glyphs['off the board']}" if "off the board" in glyphs else "")
            + (f"   never read: {never}" if never else "")
        )
        if cell["lit"]:
            shares = " ".join(
                f"{letter} {round(100 * count / cell['lit'])}" for letter, count in cell["segments"].items()
            )
            print(f"      showing something on {cell['lit']} boards; segments lit %: {shares}")
            never_lit = [
                letter
                for letter, count in cell["segments"].items()
                if not count and letter not in cell["dead_segments"]
            ]
            if never_lit:
                print(f"      never lit: {' '.join(never_lit)}")
            for letter in never_lit:
                if cell["short_of"].get(letter):
                    print(
                        f"      ! {cell['short_of'][letter]} boards did not read and show a numeral without {letter}, "
                        "which never lit: a dead segment, or a misplaced box"
                    )
            for letter in cell["dead_segments"]:
                if cell["segments"][letter]:
                    print(f"      ! segment {letter} is named dead and was lit on {cell['segments'][letter]} boards")
        if cell["patterns"]:
            print(
                "      lit and unread as: "
                + "; ".join(f"{described(pattern)} x{count}" for pattern, count in cell["patterns"].items())
            )

    if result["shift"]:
        print(
            f"\nevery board moved {result['shift']['pixels']} pixels in eight directions: same, lost, changed, appeared"
        )
        for name, counts in result["shift"]["fields"].items():
            flag = "  ! a moved board read another value" if counts.get("changed") else ""
            print(
                f"  {name:28s} {counts.get('same', 0):6d} {counts.get('lost', 0):6d} "
                f"{counts.get('changed', 0):6d} {counts.get('appeared', 0):6d}{flag}"
            )
        for title, found in result["shift"]["examples"].items():
            for line in found:
                print(f"      {title}: {line}")

    if each:
        print("\neach board, as it reads (- where a field does not read):")
        for reading in result["readings"]:
            values = "  ".join(
                f"{name} {value if value is not None else '-'}" for name, value in reading["fields"].items()
            )
            print(f"  {reading['file']}: {values}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("boards", type=Path, nargs="+", help="directories of rectified boards (PNG)")
    parser.add_argument("--layout", type=Path, required=True, help="layout JSON to read them with")
    parser.add_argument("--shift", type=int, default=0, metavar="R", help="also read every board moved by R pixels")
    parser.add_argument("--json", type=Path, metavar="NEW.json", help="also write the counts as JSON")
    parser.add_argument("--list", action="store_true", help="also print what each board reads, to check by eye")
    args = parser.parse_args()
    try:
        layout = Layout.parse(load_json(args.layout))
        paths, labels = [], {}
        for number, directory in enumerate(args.boards, start=1):
            found = sorted(directory.glob("*.png"))
            if not found:
                raise ValueError(f"no PNG in {directory}")
            if len(args.boards) > 1:
                print(f"{number}: {directory} ({len(found)} boards)")
            for path in found:
                labels[path] = f"{number}:{path.name}" if len(args.boards) > 1 else path.name
            paths += found
        if not 0 <= args.shift <= 32:
            raise ValueError("--shift is from 0 to 32 pixels")
        if args.json and args.json.exists():
            raise ValueError(f"--json names a new file, and {args.json} exists")
        result = census(paths, labels, layout, args.shift)
        report(result, layout, args.list)
        if args.json:
            with args.json.open("x") as output:
                json.dump(result, output, indent=1)
    except (OSError, ValueError, cv2.error) as exc:
        parser.exit(1, f"box_census: {exc}\n")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
