#!/usr/bin/env python3
"""Check a digit box the footage never lit, by pasting a lit digit of the same display into it.

A score's tens digit may never light in a recording. Its box is placed by the display's pitch, and
this shows whether that box would read: on every board where the field shows one digit, that digit's
own pixels are copied to the box left of it, and the field is read again. The copy is also moved
left and right of the box, because the real digit may not stand exactly one pitch away. The lit
digit itself is put back after each paste, so that a copy that reaches it covers none of it: what
fails to the right is then the box, not a damaged neighbour. For each place the report gives how
many boards read the pasted numeral, another value, or nothing, by numeral. A box is sound when
every numeral reads over a few pixels either side of it and none reads as another value. Boards on
which the field shows 0 are left out: a 0 beside a 0 reads 0 whether or not the copy is seen.

Boards of another size than the layout's are resampled to it, as read_scoreboard.py --whole-board
does, and the report says so: every number is then in the layout's pixels.

    paste_test.py boards-1/boards --layout draft.json --field home_score
    paste_test.py boards-1/boards --layout draft.json --field away_score --span 8
"""

import argparse
import sys
from collections import Counter
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts"))

try:
    import cv2
    from read_scoreboard import Board, load_json
    from scoreboard_digits import Layout, read_candidates
    from scoreboard_registration import clock_registration
except ImportError as exc:
    raise SystemExit(f"paste_test needs NumPy and OpenCV in this python3: {exc}") from exc


def value(candidates, field):
    values = candidates[field]
    return values[0] if len(values) == 1 and not isinstance(values[0], dict) else None


def outcome(read, shown):
    """What a read of the field says of the numeral pasted beside itself. A sound read is the numeral
    twice: 7 pasted beside a 7 is 77."""
    if read is None:
        return "unread"
    if read == int(2 * str(shown)):
        return "right"
    if read == shown:
        return "not seen"
    return "wrong"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("boards", type=Path, help="directory of rectified boards (PNG)")
    parser.add_argument("--layout", type=Path, required=True)
    parser.add_argument("--field", required=True, help="a number field with two or more digit boxes")
    parser.add_argument(
        "--span", type=int, default=6, help="how far left and right of the box to try, in pixels (default 6)"
    )
    args = parser.parse_args()
    try:
        layout = Layout.parse(load_json(args.layout))
        if args.field not in layout.fields or layout.fields[args.field][0].pattern != "number":
            raise ValueError(f"{args.field} is not a number field of the layout")
        digits = layout.fields[args.field][0].digits
        if len(digits) < 2:
            raise ValueError(f"{args.field} has one digit box: there is no box to paste into")
        target, source = digits[-2], digits[-1]
        if target[2:] != source[2:]:
            raise ValueError(
                f"the box {list(target)} and the last digit {list(source)} differ in size: one display has one size"
            )
        paths = sorted(args.boards.glob("*.png"))
        if not paths:
            raise ValueError(f"no PNG in {args.boards}")
        resample = None
        results = {dx: Counter() for dx in range(-args.span, args.span + 1)}
        used, zeros = Counter(), 0
        for path in paths:
            board = cv2.imread(str(path), cv2.IMREAD_COLOR)
            if board is None:
                raise ValueError(f"cannot decode {path}")
            if (board.shape[1], board.shape[0]) != layout.size:
                resample = resample or Board((board.shape[1], board.shape[0]), None, layout)
                board = resample.rectify(board)
            offset, _ = clock_registration(board, layout)
            shown = value(read_candidates(board, layout, offset=offset), args.field)
            # Boards on which the field shows one digit, the last one: the box to paste into is dark.
            if shown is None or not 0 <= shown <= 9:
                continue
            if shown == 0:
                # 0 beside 0 reads 0 whether or not the copy is seen: such a board shows nothing.
                zeros += 1
                continue
            used[shown] += 1
            x, y, w, h = (source[0] + offset[0], source[1] + offset[1], source[2], source[3])
            margin = max(1, w // 8)
            x0, x1 = max(0, x - margin), min(board.shape[1], x + w + margin)
            y0, y1 = max(0, y - margin), min(board.shape[0], y + h + margin)
            patch = board[y0:y1, x0:x1].copy()
            for dx in results:
                left = x0 + (target[0] - source[0]) + dx
                if left < 0 or left + patch.shape[1] > board.shape[1]:
                    results[dx]["off the board"] += 1
                    continue
                pasted = board.copy()
                pasted[y0:y1, left : left + patch.shape[1]] = patch
                # The lit digit as it was: a copy moved towards it must not cover its strokes.
                pasted[y0:y1, x0:x1] = patch
                read = value(read_candidates(pasted, layout, offset=offset), args.field)
                results[dx][f"{shown}:{outcome(read, shown)}"] += 1
        if not used:
            raise ValueError(
                f"{args.field} shows a single digit from 1 to 9 on none of the {len(paths)} boards"
                + (f" ({zeros} show a 0, which tells nothing when pasted beside itself)" if zeros else "")
            )
    except (OSError, ValueError, cv2.error) as exc:
        parser.exit(1, f"paste_test: {exc}\n")

    numerals = sorted(used)
    print(
        f"{args.field}: the last digit {list(source)} pasted into the box left of it {list(target)}, "
        f"on {sum(used.values())} boards"
    )
    if resample:
        print(
            f"the boards were resampled to the layout's {layout.size[0]} x {layout.size[1]}, as --whole-board does: "
            "the places below are in the layout's pixels"
        )
    print(
        "numerals pasted: "
        + " ".join(f"{n}x{used[n]}" for n in numerals)
        + (f"; {zeros} boards that show a 0 are left out" if zeros else "")
    )
    print("moved  right  wrong  unread  not seen   numerals that failed")
    for dx, counts in results.items():
        totals = {
            kind: sum(count for key, count in counts.items() if key.endswith(":" + kind))
            for kind in ("right", "wrong", "unread", "not seen")
        }
        failed = sorted(
            {
                key.split(":")[0] + ("!" if key.endswith(":wrong") else "")
                for key in counts
                if ":" in key and not key.endswith(":right")
            }
        )
        print(
            f"{dx:+5d} {totals['right']:6d} {totals['wrong']:6d} {totals['unread']:7d} {totals['not seen']:9d}"
            f"   {' '.join(failed)}"
        )
    print(
        "right: the field read the pasted numeral and its own; wrong: another value (numeral marked !); "
        "not seen: the field read as if nothing was pasted"
    )


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
