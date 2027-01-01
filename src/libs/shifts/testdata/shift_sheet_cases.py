#!/usr/bin/env python3
"""Write shift_sheet_cases.inc: made-up lists, what a person changed in their sheets, and what each list has to
show afterwards.

src/libs/shifts/ShiftSheet.cpp writes a sheet of a list's shifts, reads it back as a spreadsheet saved it, and
turns what differs into statements for the game's corrections. What those statements are for is one sentence:
applied to the list through EffectiveShifts, they make the list show what the sheet shows. This script says
what that is without a line of that code. It makes lists by formula, applies the rules of a person's statements
in an implementation of its own to the statements a game already holds, lays the shifts that stand out as a
sheet's rows, edits the rows as a person would, and writes down the time each player has to have afterwards.
shift_sheet_test makes the same list, writes and edits the same sheet, plans the statements, applies them with
the library's EffectiveShifts and has to arrive at that time, player by player, to the millisecond.

What the script knows of a sheet is the contract of ShiftSheet.h, written out here a second time:

  the rows       the list's players in the list's order, then whoever only statements name, home before away
                 and by number; of each the shifts that stand, in game order; a shift wholly outside the
                 archive has no row; the rows are numbered from 1 in the column `id`.
  the cells      `start` is the whole second of the archive the shift begins in, `end` the whole second that
                 holds its end, neither before the archive's start nor after the second that holds its end.
  untouched      a cell that shows what was written for its row stands for the list's own time, to the
                 millisecond, however it is spelled (754, 12:34, 0:12:34, 754.0); any other cell stands for
                 the whole second it shows. A number is shown without a zero it begins with.
  a row's id     a row without one that shows what a row was written with, which no other row claims, is that
                 row; any other row without one is a new shift.
  the result     each player has the time his rows give him, joined where they overlap or touch, and the
                 shifts of his that have no row.

A table row is one macro call:

  SHEET_CASE_ROW(case, kind, "side", "number", first, second, "text")

  archive      first: the game time of the archive's first picture, second: its length, both in milliseconds
  shift        a shift of the list: first and second are its start and end in milliseconds
  said_on, said_off_span, said_off_shift
               a statement the game's corrections hold before the sheet is written, in the order given
  roster       a number the game's roster holds beside the list's
  remove       the row with the id `first` is taken out of the sheet
  set          a cell of the row with the id `first` gets another text: text is COLUMN=TEXT
  add          a row without an id is put at the sheet's end: text is "START END", the two cells' texts, and
               side and number are the cells' texts too
  same         the sheet says what the list says: no statement may come of it
  want         time the player has to have afterwards: first and second in milliseconds; the rows of one
               player are apart and ascending, and a player without a row has to have none

usage:
  python3 shift_sheet_cases.py > shift_sheet_cases.inc
  python3 shift_sheet_cases.py check shift_sheet_cases.inc
      whether the table is the one this script writes: the test //src/libs/shifts:shift_sheet_cases_test

Nothing beyond Python is needed. Every list, player and number is made up.
"""
import sys

MASK = (1 << 64) - 1
SEED = 20261231
CASES = 150
DROP_SHARE = 0.5  # shifts.correct.drop_share of the baseline, which the test gives the library too
MINIMUM_PIECE_MS = 6000  # shifts.correct.minimum_piece_seconds

HOME = ["4", "8", "17", "22", "71", "09", "u1"]
AWAY = ["9", "12", "27", "35", "06"]


class Random:
    """splitmix64, so that the table is the same wherever the script runs."""

    def __init__(self, seed):
        self.state = seed & MASK

    def word(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        value = self.state
        value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & MASK
        return value ^ (value >> 31)

    def below(self, bound):
        return self.word() % bound

    def between(self, low, high):
        return low + self.below(high - low + 1)

    def chance(self, percent):
        return self.below(100) < percent

    def pick(self, values):
        return values[self.below(len(values))]


# ---- Sets of game time: spans in ascending order that neither touch nor overlap.

def add_span(spans, start, end):
    if start >= end:
        return spans
    joined, placed = [], False
    for low, high in spans:
        if high < start:
            joined.append((low, high))
        elif low > end:
            if not placed:
                joined.append((start, end))
                placed = True
            joined.append((low, high))
        else:
            start, end = min(start, low), max(end, high)
    if not placed:
        joined.append((start, end))
    return joined


def remove_span(spans, start, end):
    if start >= end:
        return spans
    left = []
    for low, high in spans:
        if high <= start or low >= end:
            left.append((low, high))
            continue
        if low < start:
            left.append((low, start))
        if high > end:
            left.append((end, high))
    return left


def covered_of(spans, start, end):
    return sum(max(0, min(high, end) - max(low, start)) for low, high in spans)


# ---- The rules of a person's statements, as docs/shift-videos.md states them.

class Player:
    def __init__(self):
        self.shifts = []  # [start, end, dropped]
        self.said_on = []


def apply_on(player, start, end):
    made = [start, end, False]
    rest = []
    for shift in player.shifts:
        length = shift[1] - shift[0]
        covered = max(0, min(shift[1], end) - max(shift[0], start))
        if shift[2]:
            take = covered > 0 and covered >= DROP_SHARE * length
        else:
            take = shift[0] <= end and start <= shift[1]
        if not take:
            rest.append(shift)
            continue
        made[0] = min(made[0], shift[0])
        made[1] = max(made[1], shift[1])
    rest.append(made)
    player.shifts = rest
    player.said_on = add_span(player.said_on, start, end)


def apply_off(player, whole_shift, start, end):
    left = []
    for shift in player.shifts:
        length = shift[1] - shift[0]
        covered = max(0, min(shift[1], end) - max(shift[0], start))
        if shift[2] or covered == 0:
            left.append(shift)
            continue
        if whole_shift and covered >= DROP_SHARE * length:
            left.append([shift[0], shift[1], True])
            player.said_on = remove_span(player.said_on, shift[0], shift[1])
            continue
        for low, high in ((shift[0], start), (end, shift[1])):
            if low >= high:
                continue
            if high - low >= MINIMUM_PIECE_MS or 2 * covered_of(player.said_on, low, high) >= high - low:
                left.append([low, high, False])
            else:
                player.said_on = remove_span(player.said_on, low, high)
    player.shifts = left
    player.said_on = remove_span(player.said_on, start, end)


def effective(listed, statements):
    """The players in the order a list with its corrections has them, each with the shifts that stand, in game
    order, and the ones that were dropped."""
    players, order = {}, []
    for key, shifts in listed:
        players[key] = Player()
        players[key].shifts = [[start, end, False] for start, end in shifts]
        order.append(key)
    named = []
    for kind, key, start, end in statements:
        if key not in players:
            players[key] = Player()
            named.append(key)
        if kind == "on":
            apply_on(players[key], start, end)
        else:
            apply_off(players[key], kind == "off_shift", start, end)
    order += sorted((key for key in named if players[key].shifts), key=lambda key: (key[0] == "away", key[1]))
    result = []
    for key in order:
        shifts = sorted(players[key].shifts, key=lambda shift: (shift[0], not shift[2], shift[1]))
        result.append((key, [(s, e) for s, e, dropped in shifts if not dropped],
                       [(s, e) for s, e, dropped in shifts if dropped]))
    return result


# ---- A sheet's rows.

def rows_of(origin, length, players):
    """(key, start_ms, end_ms, start cell, end cell) of each shift that has a row, in the rows' order, and the
    shifts that have none."""
    last = (length + 999) // 1000
    shown, hidden = [], []
    for key, stands, _ in players:
        for start, end in stands:
            if end > origin and start < origin + length:
                shown.append((key, start, end, 0 if start <= origin else (start - origin) // 1000,
                              min(last, (end - origin + 999) // 1000)))
            else:
                hidden.append((key, start, end))
    return shown, hidden


def shows(cell, number):
    return cell == number or (len(number) == 2 and number[0] == "0" and number.isdigit() and cell == number[1:])


def spelled(rng, seconds):
    """A whole second as a spreadsheet may give it back."""
    way = rng.below(5)
    if way == 0:
        return "%d:%02d" % (seconds // 60, seconds % 60)
    if way == 1:
        return "%d:%02d:%02d" % (seconds // 3600, seconds // 60 % 60, seconds % 60)
    if way == 2:
        return "%02d:%02d:%02d" % (seconds // 3600, seconds // 60 % 60, seconds % 60)
    if way == 3:
        return "%d.0" % seconds
    return "%d.000" % seconds


def number_cell(rng, number):
    """A number as a spreadsheet may give it back: without the zero it begins with, or with a fraction."""
    if number.isdigit() and number[0] == "0" and len(number) == 2 and rng.chance(60):
        number = number[1:]
    if number.isdigit() and rng.chance(20):
        number += ".0"
    return number


def make_case(rng):
    """One list, its corrections, a sheet's edits and the time each player has to have."""
    rows = []
    origin = rng.between(0, 400) * 1000 + rng.pick([0, 0, 1, 250, 500, 999])
    length = rng.between(600, 1400) * 1000 + rng.pick([0, 0, 1, 400, 999])
    last = (length + 999) // 1000
    rows.append(("archive", "", "", origin, length, ""))

    # The list: up to two players a side, each with shifts in game order, a few of which overlap or touch.
    listed = []
    for side, pool in (("home", HOME), ("away", AWAY)):
        numbers = [number for number in pool if rng.chance(55)]
        for number in numbers[:2]:
            shifts, at = [], rng.between(0, 500000)
            for _ in range(rng.between(1, 3)):
                start = at
                end = start + rng.between(700, 90000)
                shifts.append((start, end))
                gap = rng.pick([0, 1, 300, 999, 1000, 4000, 20000, 60000, 120000, 240000])
                at = end + gap + rng.between(0, 1500)
                if rng.chance(8):
                    at = max(start + 1, end - rng.between(1, 20000))
            listed.append(((side, number), shifts))
    if not listed:
        listed.append((("home", "17"), [(origin + 5000, origin + 65000)]))
    for (side, number), shifts in listed:
        for start, end in shifts:
            rows.append(("shift", side, number, start, end, ""))
    known = {"home": {number for (side, number), _ in listed if side == "home"},
             "away": {number for (side, number), _ in listed if side == "away"}}
    for side, pool in (("home", HOME), ("away", AWAY)):
        for number in pool:
            if number not in known[side] and rng.chance(30):
                known[side].add(number)
                rows.append(("roster", side, number, 0, 0, ""))

    # What the game's corrections hold already.
    statements = []
    everyone = [(side, number) for side in ("home", "away") for number in sorted(known[side])]
    for _ in range(rng.pick([0, 0, 1, 2, 3, 4])):
        key, shifts = rng.pick(listed)
        start, end = rng.pick(shifts)
        way = rng.below(6)
        if way <= 1:
            statement = ("off_shift", key, max(0, start - rng.between(0, 2000)), end + rng.between(0, 2000))
        elif way == 2:
            cut = start + rng.between(1, max(1, end - start - 1))
            statement = ("off_span", key, cut, end + rng.between(0, 3000))
        elif way == 3:
            statement = ("on", key, max(0, start - rng.between(0, 30000)), end - rng.between(0, (end - start) // 2))
        else:
            low = rng.between(0, 1500000)
            statement = ("on", rng.pick(everyone), low, low + rng.between(1000, 60000))
        if statement[2] < statement[3]:
            statements.append(statement)
            rows.append(("said_" + statement[0], statement[1][0], statement[1][1], statement[2], statement[3], ""))

    players = effective(listed, statements)
    shown, hidden = rows_of(origin, length, players)
    dropped = [(key, start, end) for key, _, gone in players for start, end in gone]

    # The sheet as it comes back: each written row with its cells' texts, or gone; and rows that were added.
    cells = [{"side": key[0], "number": key[1], "start": str(start), "end": str(end), "gone": False}
             for key, _, _, start, end in shown]
    added = []  # (side cell, number cell, start cell, end cell)
    changed = False
    touched = set()  # a written row is changed once

    def position(low=0, high=None):
        return rng.between(low, last if high is None else high)

    def fits(row, start_cell, end_cell):
        """Whether a row with these two whole seconds has a length once its untouched cell is the list's own."""
        _, start_ms, end_ms, start_shown, end_shown = shown[row]
        start = start_ms if start_cell == start_shown else origin + start_cell * 1000
        end = end_ms if end_cell == end_shown else origin + end_cell * 1000
        return start < end

    for _ in range(rng.pick([0, 1, 2, 2, 3, 4, 6])):
        way = rng.below(12)
        row = rng.below(len(shown)) if shown else None
        if row in touched:
            row = None
        if row is not None and way not in (8, 9, 10):
            touched.add(row)
        if way == 0 and row is not None:
            # A cell that is spelled another way and says the same.
            column = rng.pick(["start", "end", "number", "side"])
            shown_row = shown[row]
            if column == "start" and cells[row]["start"] == str(shown_row[3]):
                cells[row]["start"] = spelled(rng, shown_row[3])
            elif column == "end" and cells[row]["end"] == str(shown_row[4]):
                cells[row]["end"] = spelled(rng, shown_row[4])
            elif column == "number" and cells[row]["number"] == shown_row[0][1]:
                cells[row]["number"] = number_cell(rng, shown_row[0][1])
            elif column == "side" and cells[row]["side"] == shown_row[0][0]:
                cells[row]["side"] = rng.pick([shown_row[0][0].upper(), shown_row[0][0].capitalize()])
        elif way in (1, 2) and row is not None:
            cells[row]["gone"] = True
            changed = True
        elif way in (3, 4, 5) and row is not None:
            # A start, an end or both moved, by a second to most of a minute either way.
            start_cell, end_cell = shown[row][3], shown[row][4]
            if way in (3, 5):
                start_cell = min(last, max(0, start_cell + rng.pick([-1, 1]) * rng.between(1, 40)))
            if way in (4, 5):
                end_cell = min(last, max(0, end_cell + rng.pick([-1, 1]) * rng.between(1, 40)))
            if fits(row, start_cell, end_cell) and (start_cell, end_cell) != (shown[row][3], shown[row][4]):
                if start_cell != shown[row][3]:
                    cells[row]["start"] = str(start_cell) if rng.chance(70) else spelled(rng, start_cell)
                if end_cell != shown[row][4]:
                    cells[row]["end"] = str(end_cell) if rng.chance(70) else spelled(rng, end_cell)
                changed = True
        elif way in (6, 7) and row is not None:
            # Given to another player: of the same side mostly, now and then of the other.
            side = shown[row][0][0]
            if rng.chance(15):
                side = "away" if side == "home" else "home"
            others = sorted(number for number in known[side] if (side, number) != shown[row][0])
            if others:
                number = rng.pick(others)
                cells[row]["side"] = side
                cells[row]["number"] = number_cell(rng, number)
                changed = True
        elif way in (8, 9, 10) and everyone:
            # A row added: anywhere, over a row of the player, or over a shift of his that was dropped.
            side, number = rng.pick(everyone)
            start_cell = position(0, last - 1)
            end_cell = position(start_cell + 1, min(last, start_cell + rng.between(1, 120)))
            own = [entry for entry in shown if entry[0] == (side, number)]
            gone = [entry for entry in dropped if entry[0] == (side, number)]
            if way == 9 and own:
                _, _, _, low, high = rng.pick(own)
                start_cell = min(last - 1, max(0, low + rng.between(-5, 5)))
                end_cell = min(last, max(start_cell + 1, high + rng.between(-5, 5)))
            elif way == 10 and gone:
                _, low, high = rng.pick(gone)
                low = max(0, (low - origin) // 1000)
                high = max(low + 1, (high - origin + 999) // 1000)
                start_cell = min(last - 1, max(0, low + rng.between(-3, 8)))
                end_cell = min(last, max(start_cell + 1, high + rng.between(-8, 3)))
            added.append((side, number_cell(rng, number), str(start_cell), str(end_cell)))
            changed = True
        elif way == 11 and row is not None:
            # A row taken out and put back without its id, which says the same.
            same_place = (cells[row]["side"], cells[row]["start"], cells[row]["end"]) == (
                shown[row][0][0], str(shown[row][3]), str(shown[row][4]))
            if same_place and cells[row]["number"] == shown[row][0][1]:
                cells[row]["gone"] = True
                added.append((shown[row][0][0], number_cell(rng, shown[row][0][1]), spelled(rng, shown[row][3])
                              if rng.chance(30) else str(shown[row][3]), str(shown[row][4])))

    for row, cell in enumerate(cells):
        if cell["gone"]:
            rows.append(("remove", "", "", row + 1, 0, ""))
            continue
        for column, written in (("side", shown[row][0][0]), ("number", shown[row][0][1]),
                                ("start", str(shown[row][3])), ("end", str(shown[row][4]))):
            if cell[column] != written:
                rows.append(("set", "", "", row + 1, 0, column + "=" + cell[column]))
    for side, number, start_cell, end_cell in added:
        rows.append(("add", side, number, 0, 0, start_cell + " " + end_cell))

    # What the rows give each player.
    def seconds(cell):
        if "." in cell:
            cell = cell[:cell.index(".")]
        value = 0
        for part in cell.split(":"):
            value = value * 60 + int(part)
        return value

    def numbered(side, cell):
        if "." in cell:
            cell = cell[:cell.index(".")]
        if cell in known[side]:
            return cell
        return next(number for number in sorted(known[side]) if shows(cell, number))

    wanted = {}

    def give(key, start, end):
        assert start < end, (key, start, end)
        wanted[key] = add_span(wanted.get(key, []), start, end)

    claimed = set()
    for row, cell in enumerate(cells):
        if cell["gone"]:
            continue
        claimed.add(row)
        key, start_ms, end_ms, start_shown, end_shown = shown[row]
        side = cell["side"].lower()
        stripped = cell["number"][:cell["number"].index(".")] if "." in cell["number"] else cell["number"]
        player = key if side == key[0] and shows(stripped, key[1]) else (side, numbered(side, cell["number"]))
        start_cell, end_cell = seconds(cell["start"]), seconds(cell["end"])
        give(player, start_ms if start_cell == start_shown else origin + start_cell * 1000,
             end_ms if end_cell == end_shown else origin + end_cell * 1000)
    for side, number, start_text, end_text in added:
        start_cell, end_cell = seconds(start_text), seconds(end_text)
        stripped = number[:number.index(".")] if "." in number else number
        match = next((row for row, entry in enumerate(shown) if row not in claimed and entry[0][0] == side
                      and shows(stripped, entry[0][1]) and entry[3] == start_cell and entry[4] == end_cell), None)
        if match is not None:
            claimed.add(match)
            give(shown[match][0], shown[match][1], shown[match][2])
        else:
            give((side, numbered(side, number)), origin + start_cell * 1000, origin + end_cell * 1000)
    for key, start, end in hidden:
        give(key, start, end)

    # Whether the sheet says what the list says: every player's time is what stands already.
    stands = {}
    for key, shifts, _ in players:
        for start, end in shifts:
            stands[key] = add_span(stands.get(key, []), start, end)
    if {key: spans for key, spans in wanted.items() if spans} == {key: spans for key, spans in stands.items() if spans}:
        rows.append(("same", "", "", 0, 0, ""))
    else:
        assert changed
    for key in sorted(wanted, key=lambda key: (key[0] == "away", key[1])):
        for start, end in wanted[key]:
            rows.append(("want", key[0], key[1], start, end, ""))
    return rows


def table():
    rng = Random(SEED)
    lines = [
        "// Made by shift_sheet_cases.py: do not edit.",
        "// SHEET_CASE_ROW(case, kind, side, number, first, second, text): the script's head says what each kind is.",
    ]
    for case in range(1, CASES + 1):
        for kind, side, number, first, second, text in make_case(rng):
            lines.append('SHEET_CASE_ROW(%d, %s, "%s", "%s", %d, %d, "%s")' % (case, kind, side, number, first, second,
                                                                            text))
    return "\n".join(lines) + "\n"


def main():
    if len(sys.argv) == 1:
        sys.stdout.write(table())
    elif len(sys.argv) == 3 and sys.argv[1] == "check":
        with open(sys.argv[2], encoding="utf-8") as file:
            if file.read() != table():
                sys.exit("shift_sheet_cases.inc is not what shift_sheet_cases.py writes: write it again")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
