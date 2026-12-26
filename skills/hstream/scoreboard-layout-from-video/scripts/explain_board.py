#!/usr/bin/env python3
"""Say why each field of one rectified board reads what it reads, box by box.

The board is read as scripts/read_scoreboard.py reads a still. For each field and each of its
formats this prints where the boxes were put (the game clock's lamps, or the field's own colon),
whether each lamp box is lit, what each digit box read (a numeral, blank, or the strokes it showed
when they are no numeral), and what the format made of them. It is the answer to "the stills around
it read, why not this one": a lamp that was not found, a digit caught changing, a box off its digit.

    explain_board.py /tmp/GAME-work/runs/t001860/boards/t001871.05.png --layout draft.json
    explain_board.py BOARD.png --layout draft.json --fields game_clock
"""

import argparse
import sys
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts"))

try:
    import cv2
    from read_scoreboard import Board, load_json
    from scoreboard_digits import Layout, blank_dim_digits, digit, field_offsets, lit_dot, read_candidates, read_display
    from scoreboard_registration import clock_registration
except ImportError as exc:
    raise SystemExit(f"explain_board needs NumPy and OpenCV in this python3: {exc}") from exc

from box_census import described, lit_segments, prepared, shown


def place(rects, offset):
    return [(x + offset[0], y + offset[1], w, h) for x, y, w, h in rects]


def where(offset):
    dx, dy = offset
    if (dx, dy) == (0, 0):
        return "at its saved place"
    across = f"{abs(dx)} {'right' if dx > 0 else 'left'}" if dx else ""
    down = f"{abs(dy)} {'down' if dy > 0 else 'up'}" if dy else ""
    return " and ".join(part for part in (across, down) if part) + " of its saved place"


def explain(board, layout, only):
    offset, registered = clock_registration(board, layout)
    if not layout.clock_registration_radius:
        print("no search radius: every field is read at its saved place")
    elif registered:
        print(f"game clock lamps: found, {where(offset)}")
    else:
        print(
            f"game clock lamps: not found within the radius of {layout.clock_registration_radius}: every field "
            "is read at its saved place, but for one that follows a colon of its own"
        )
    image, original = prepared(board, layout)
    own = field_offsets(board, layout, offset)
    values = read_candidates(board, layout, offset=offset)
    for name, formats in layout.fields.items():
        if only and name not in only:
            continue
        read = values[name]
        if len(read) > 1:
            said = "between " + ", ".join(str(shown([value])) for value in read) + " (dead segments)"
        else:
            said = shown(read) or "no value"
        print(f"{name}: {said}")
        at = own.get(name, offset)
        formats_read = 0
        for fmt in formats:
            head = f"  {fmt.pattern}" + (f" (its own colon, {where(at)})" if name in own else "")
            line = []
            boxes = place(fmt.digits + fmt.dots + fmt.dark_dots + fmt.blank_digits, at)
            if any(x < 0 or y < 0 or x + w > layout.size[0] or y + h > layout.size[1] for x, y, w, h in boxes):
                print(head + ": a box leaves the board at this place: the format is not read")
                continue
            lamps = [("lit" if lit_dot(image, box) else "dark") for box in place(fmt.dots, at)]
            dark = [("lit" if lit_dot(image, box) else "dark") for box in place(fmt.dark_dots, at)]
            if lamps:
                line.append("lamps " + " ".join(lamps))
            if dark:
                line.append("lamps that must be dark " + " ".join(dark))
            digits = list(zip(place(fmt.digits, at), fmt.dead_segments or [""] * len(fmt.digits)))
            blanks = [(box, "") for box in place(fmt.blank_digits, at)]
            cells = {cell: digit(image, cell[0], original, cell[1]) for cell in digits + blanks}
            first = {cell: glyph for cell, (glyph, _) in cells.items()}
            blank_dim_digits(digits, blanks, cells)

            def told(cell):
                glyph = cells[cell][0]
                text = "blank" if glyph == "" else glyph
                if glyph is None:
                    pattern = lit_segments(image, cell[0])
                    text = "unread [" + (described(pattern) if pattern is not None else "no light") + "]"
                if first[cell] != glyph:
                    was = "blank" if first[cell] == "" else "unread" if first[cell] is None else first[cell]
                    text += f" (dim beside a lit digit; alone it read {was})"
                return text + (f" (dead {cell[1]})" if cell[1] else "")

            line.append("digits " + ", ".join(told(cell) for cell in digits))
            if blanks:
                line.append("digits that must be blank " + ", ".join(told(cell) for cell in blanks))
            display = type(fmt)(
                fmt.pattern,
                tuple(place(fmt.digits, at)),
                tuple(place(fmt.dots, at)),
                tuple(place(fmt.dark_dots, at)),
                tuple(place(fmt.blank_digits, at)),
                fmt.dead_segments,
            )
            got = read_display(image, display, original)
            if got:
                formats_read += 1
                verdict = "reads " + ", ".join(str(shown([value])) for value in got)
            elif "dark" in lamps:
                verdict = "not read: a lamp that must be lit is dark"
            elif "lit" in dark:
                verdict = "not read: a lamp that must be dark is lit"
            elif any(cells[cell][0] != "" for cell in blanks):
                verdict = "not read: a digit that must be blank is not"
            elif any(cells[cell][0] is None for cell in digits):
                verdict = "not read: a digit is unread"
            else:
                verdict = "not read: these digits are no value of this format"
            print(f"{head}: " + "; ".join(line) + f" -> {verdict}")
        if formats_read > 1:
            print("  two formats read: the field has no value")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("board", type=Path, help="one rectified board (PNG)")
    parser.add_argument("--layout", type=Path, required=True, help="layout JSON to read it with")
    parser.add_argument("--fields", metavar="NAME[,NAME...]", help="explain these fields only")
    args = parser.parse_args()
    try:
        layout = Layout.parse(load_json(args.layout))
        only = args.fields.split(",") if args.fields else None
        unknown = [name for name in only or [] if name not in layout.fields]
        if unknown:
            raise ValueError(f"the layout has no field {', '.join(unknown)}: it has {', '.join(layout.fields)}")
        board = cv2.imread(str(args.board), cv2.IMREAD_COLOR)
        if board is None:
            raise ValueError(f"cannot decode {args.board}")
        size = (board.shape[1], board.shape[0])
        note = ""
        if size != layout.size:
            board = Board(size, None, layout).rectify(board)
            note = f" (the board is {size[0]} x {size[1]}: resampled, as --whole-board does)"
        print(f'{args.board.name}, read at {layout.size[0]} x {layout.size[1]}{note}, layout "{layout.name}"')
        explain(board, layout, only)
    except (OSError, ValueError, cv2.error) as exc:
        parser.exit(1, f"explain_board: {exc}\n")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
