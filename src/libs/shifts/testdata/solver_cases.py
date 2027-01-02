#!/usr/bin/env python3
"""Write solver_cases.inc: what the measured shift solver's front end and first decoder make of made-up games.

src/libs/shifts/SolverFront.cpp and SolverPaths.cpp are a port of a solver that was written and measured in
Python with numpy. That program is not part of the repository. This script makes small games by formula, one
for each thing the solver has to get right, and writes down what that program answered for each, so that
solver_paths_test can hold the port to it: the same evidence in, the same segments, read counts, numbers
discovered and replaced and shifts out, and the same posteriors and colours to nine digits.

A made-up game: two teams of ten skaters in two lines of five that take turns, play stretch by play stretch
(fifty seconds of play, twenty of stoppage); team A in a dark sweater, team B in a light one; every skater on
the ice is one tracked body a stay, boxed ten times a second and looked at twice a second. As in a real game
a number is readable in bursts, a back turned to the camera: about every fifteen seconds a burst of two
seconds, in which a look reads the number 85 times in 100; between bursts nothing is read. A read's
confidence lies anywhere from 0.47 to 1, one in four under 0.8, and one read in four has a second text from
the other band. Now and then two bodies of neighbouring lanes meet, and their tracker ids are cut. Options
make the cases: a number worn by both teams, a change on the fly, a roster line nobody wears, a number the
roster lacks, a player who is never read, a goalie who stands in his crease, a standing body that reads a
skater's number, a team-mate who is misread, a one-digit number and a 10, few reads, two teams with the same
numbers, nothing to solve, a short bench, a second reader that reads nothing, a second reader that reads,
sweaters that are nearly alike, two numbers the roster lacks, a listed number that is read now and then and
never worn. Nothing is of a real game, and every number here
is whole: a box is whole quarters of a pixel, a confidence whole 1024ths, a colour whole thousandths, a time
whole nanoseconds, so that Python and C++ write the same evidence. SolverCases.h repeats the formula in C++
and has to arrive at the same evidence, which each game's first line of the table holds by a digest.

usage:
  python3 solver_cases.py games
      the names of the runs, their games and their rosters, as JSON: what a tool needs to hand the games to
      the measured program
  python3 solver_cases.py table RESULTS.json > solver_cases.inc
      RESULTS.json  what the measured program answered for each run, as the tool beside the program writes it
  python3 solver_cases.py check solver_cases.inc
      whether the games this script makes are the games the table was written from: the test
      //src/libs/shifts:solver_cases_test

A digest is FNV-1a's step taken a 64-bit word at a time: for each word, xor it in and multiply by
0x100000001b3, from 0xcbf29ce484222325. A double counts as its 64 bits, a float as its 32.
"""
import json
import struct
import sys

MASK = (1 << 64) - 1
STEP_NS = 100100000  # the ten-a-second grid
STRETCH_MS, STOP_MS, FIRST_MS = 50000, 20000, 10000
COLOURS = 69

# Two lines a team.
LINES = {"A": [[11, 12, 13, 14, 15], [16, 17, 18, 19, 21]], "B": [[31, 32, 33, 34, 35], [36, 37, 38, 39, 41]]}


class Rng:
    """splitmix64."""

    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def below(self, n):
        return self.next() % n


def ceil_div(a, b):
    return (a + b - 1) // b


def wave(p, period, amplitude):
    """A triangle wave: from -amplitude up to +amplitude and back, once every `period` steps."""
    q = p % period
    v = q if 2 * q < period else period - q
    return (4 * amplitude * v) // period - amplitude


def sweater(team, near=False):
    """The 69 colour numbers of a dark (A) or a light (B) sweater, in thousandths: two regions of 34 numbers
    (lightness and its median, two colour axes, red, green and blue, the shares of black, grey and white,
    twelve dark hues, twelve bright hues) and the share of the chest inside the picture. With `near`, team
    B wears team A's sweater with a little more grey and a little less black."""
    v = [0] * COLOURS
    if near and team == "B":
        v = sweater("A")
        for c in (8, 18, 42, 52):
            v[c] += 12
        for c in (7, 41):
            v[c] -= 12
        return v
    for off in (0, 34):
        if team == "A":
            v[off:off + 7] = [22000, 20000, 2000, -8000, 40000, 45000, 70000]
            v[off + 7], v[off + 8], v[off + 9] = 550, 150, 50
            v[off + 10 + 8] = 250  # dark blue
        else:
            v[off:off + 7] = [82000, 85000, 0, 2000, 215000, 215000, 210000]
            v[off + 7], v[off + 8], v[off + 9] = 30, 120, 800
            v[off + 22 + 0] = 50  # a little bright red
    v[68] = 1000
    return v


def make_game(seed, minutes, burst_every_ms=15000, lines=None, swaps=(), unread=(), ghosts=(), misread=None,
              no_play=False, second=False, near=False):
    """One made-up game.

    lines: {"A": [[5 numbers], [5 numbers]], "B": [...]}; stretch i is played by line i % 2 of each team.
    swaps: [(stretch index, team, number off, number on, milliseconds into the stretch)]: a change on the
    fly; the one who leaves is last tracked two seconds before the one who comes on is first tracked.
    unread: [(team, number)] whose number is never read. ghosts: [(team, number, x, y)] people who stand
    still all game and read that number. misread: {(team, number): (number read instead, times in 1000)}.
    no_play: the game's evidence holds no play and no period. second: the second reader reads too.
    near: the two sweaters are nearly alike.

    -> {"instants": [ns], "looks": [(k, ordinal, track, left, top, [69 colours], band, torso, pinned)],
        "tracks": [(sample, ordinal, ns, track, left, top)], "play": [(ns, ns)], "end_ms": ms,
        "truth": {(team, number): [(ms, ms)]}}
    with a box's left and top in quarter pixels (every box is 60 by 150 pixels) and a colour in thousandths.
    `band` and `torso` are what the stock reader read in each band, `pinned` what the second reader read in
    the band: each (text, confidence in 1024ths), ("", 0) for nothing."""
    rng = Rng(seed)
    lines = lines or LINES
    misread = misread or {}
    play, t = [], FIRST_MS
    while t + STRETCH_MS <= minutes * 60000 - 10000:
        play.append((t, t + STRETCH_MS))
        t += STRETCH_MS + STOP_MS
    end = play[-1][1] + 5000
    # Who is on when: a stay runs from 8 s before its faceoff to 4 s after its whistle.
    stays = []
    for i, (s, e) in enumerate(play):
        for team in ("A", "B"):
            on = list(lines[team][i % 2])
            for (si, tm, off, new, into) in swaps:
                if si == i and tm == team:
                    stays.append((team, off, s - 8000, s + into - 2000))
                    stays.append((team, new, s + into, e + 4000))
                    on = [n for n in on if n != off]
            for n in on:
                stays.append((team, n, s - 8000, e + 4000))
    truth = {}
    for team, n, a, b in stays:
        truth.setdefault((team, n), []).append((max(a, 0), b))
    last_sample = end * 1000000 // STEP_NS
    instants = list(range(250, end, 500))  # milliseconds
    bodies = [(team, n, a, b, None) for team, n, a, b in stays]
    for team, n, x, y in ghosts:
        bodies.append((team, n, 0, end, (x, y)))
    rows, looks = [], []
    for index, (team, n, a, b, fixed) in enumerate(bodies):
        track = index + 1
        a0 = max(a, 0)
        j0 = ceil_div(a0 * 1000000, STEP_NS)
        j1 = min(ceil_div(b * 1000000, STEP_NS), last_sample + 1)
        xs, ys = [], []  # the body's centre and feet, quarter pixels
        for j in range(j0, j1):
            if fixed:
                x = 4 * fixed[0] + rng.below(9) - 4
                y = 4 * fixed[1] + rng.below(9) - 4
            else:
                # A lane of its own keeps most bodies apart; now and then two of neighbouring lanes meet.
                x = 4 * (200 + 225 * ((track * 37) % 16)) + wave(j + 40 * track, 157, 1040) + rng.below(17) - 8
                y = 4 * (300 + 25 * ((track * 11) % 24)) + wave(j + 52 * track + 52, 209, 320) + rng.below(17) - 8
            xs.append(x)
            ys.append(y)
            rows.append((j * 6 + 1, j * STEP_NS, track, x - 120, y - 600))
        base = sweater(team, near)
        for c in range(COLOURS):
            spread = max(abs(base[c]), 50)
            base[c] += (rng.below(81) * spread) // 1000 - (40 * spread) // 1000
        bursts, tb = [], a0 + 1000 + rng.below(burst_every_ms - 1000)
        while tb < b:
            bursts.append(tb)
            tb += burst_every_ms * (600 + rng.below(801)) // 1000
        for k, ti in enumerate(instants):
            if not (a0 <= ti < b) or j1 <= j0:
                continue
            # The body's box at the first sample at or after the instant.
            j = min(max(ceil_div(ti * 1000000, STEP_NS), j0), j1 - 1)
            band, torso, pinned = ("", 0), ("", 0), ("", 0)
            in_burst = any(tb <= ti < tb + 2000 for tb in bursts)
            readable = (team, n) not in unread and in_burst
            if readable and rng.below(100) < 85:
                text = str(n)
                # One read in four is unsure: from 0.47 up to 0.8. The others lie from 0.8 up to 1.
                c = rng.below(1000)
                confidence = 480 + (c * 340) // 250 if c < 250 else 820 + ((c - 250) * 200) // 750
                if (team, n) in misread and rng.below(1000) < misread[(team, n)][1]:
                    text = str(misread[(team, n)][0])
                band = (text, confidence)
                # One read in four has a text from the other band too: the same, or its first digit alone.
                if rng.below(4) == 0:
                    torso = (text if rng.below(3) else text[:1], 300 + rng.below(720))
            if second:
                # The second reader: mostly what the stock reader read; at times the first digit alone, another
                # last digit, or a zero before the last digit; at times a read where the stock reader has none.
                r = rng.below(1000)
                other = ""
                if band[0]:
                    if r < 600:
                        other = band[0]
                    elif r < 650:
                        other = str(n)[:1]
                    elif r < 700:
                        other = str((n // 10) * 10 + (n + 3) % 10)
                    elif r < 720:
                        other = "0" + str(n % 10)
                elif readable:
                    if r < 300:
                        other = str(n)
                elif r < 20:
                    other = str(n)[:1]
                if other:
                    pinned = (other, 700 + rng.below(320))
            r = rng.next()
            colour = []
            for c in range(COLOURS):
                r = (r * 6364136223846793005 + 1442695040888963407) & MASK
                colour.append(base[c] + (r >> 33) % 41 - 20)
            looks.append((k, track, xs[j - j0] - 120, ys[j - j0] - 600, colour, band, torso, pinned))
    rows.sort(key=lambda r: (r[0], r[2]))
    looks.sort(key=lambda r: (r[0], r[1]))
    game = {"instants": [ti * 1000000 for ti in instants], "looks": [], "tracks": [], "end_ms": end, "truth": truth,
            "play": [] if no_play else [(s * 1000000, e * 1000000) for s, e in play]}
    ordinal, before = 0, None
    for k, track, left, top, colour, band, torso, pinned in looks:
        ordinal = ordinal + 1 if k == before else 0
        before = k
        game["looks"].append((k, ordinal, track, left, top, colour, band, torso, pinned))
    ordinal, before = 0, None
    for sample, ns, track, left, top in rows:
        ordinal = ordinal + 1 if sample == before else 0
        before = sample
        game["tracks"].append((sample, ordinal, ns, track, left, top))
    return game


def roster_of(truth, goalies=(), replace=None, extra=()):
    """A roster from the truth's players, each team's by the length and then the value of the number; replace:
    {(team, number): printed number}; extra: [(team, number)]; goalies: [(team, number)].
    -> {"A": {"skaters": [...], "goalies": [...]}, "B": {...}}"""
    teams = {"A": {"skaters": [], "goalies": []}, "B": {"skaters": [], "goalies": []}}
    for team, n in sorted(truth, key=lambda k: (k[0], len(str(k[1])), str(k[1]))):
        teams[team]["skaters"].append((replace or {}).get((team, n), n))
    for team, n in extra:
        teams[team]["skaters"].append(n)
    for team, n in goalies:
        teams[team]["goalies"].append(n)
    return teams


SAME = [[11, 12, 13, 14, 15], [16, 17, 18, 19, 21]]

# The games, by name.
GAMES = {
    "two_lines": dict(seed=1, minutes=6),
    "same_twice": dict(seed=2, minutes=4),
    "number_on_both_teams": dict(seed=3, minutes=6, lines={"A": LINES["A"],
                                                           "B": [[17, 32, 33, 34, 35], [36, 37, 38, 39, 41]]}),
    "change_on_the_fly": dict(seed=4, minutes=6, swaps=[(2, "A", 13, 21, 25000)]),
    "roster_line_nobody_wears": dict(seed=5, minutes=6),
    "number_the_roster_lacks": dict(seed=6, minutes=10),
    "player_never_read": dict(seed=7, minutes=6, unread=[("A", 15)]),
    "goalie_stands": dict(seed=8, minutes=6, ghosts=[("A", 1, 300, 500)]),
    "standing_body": dict(seed=9, minutes=6, ghosts=[("A", 12, 300, 500)]),
    "misread_team_mate": dict(seed=10, minutes=6, misread={("A", 18): (13, 200)}),
    "one_digit_number": dict(seed=11, minutes=6, lines={"A": [[11, 12, 13, 7, 15], [16, 17, 18, 19, 21]],
                                                       "B": [[31, 32, 33, 34, 35], [36, 37, 38, 39, 10]]}),
    "few_reads": dict(seed=12, minutes=6, burst_every_ms=45000),
    "no_colour_labels": dict(seed=13, minutes=4, lines={"A": SAME, "B": SAME}),
    "nothing_to_solve": dict(seed=14, minutes=3),
    "no_play": dict(seed=14, minutes=3, no_play=True),
    "short_bench": dict(seed=15, minutes=4, lines={"A": LINES["A"], "B": [[31, 32, 33, 34], [31, 32, 33, 34]]}),
    "both_readers": dict(seed=16, minutes=4),
    "second_reader": dict(seed=17, minutes=6, second=True,
                          lines={"A": [[11, 12, 13, 7, 15], [16, 17, 18, 19, 21]],
                                 "B": [[31, 32, 33, 34, 35], [36, 37, 38, 39, 10]]}),
    "near_colours": dict(seed=18, minutes=6, near=True),
    "lacks_misread": dict(seed=19, minutes=10, misread={("A", 18): (22, 60)}),
}

# The runs: a name, its game, how its roster differs from the players of the game, and whether the second
# reader is in use beside the stock one.
RUNS = [
    dict(name="two_lines", game="two_lines"),
    dict(name="same_twice", game="same_twice"),
    dict(name="number_on_both_teams", game="number_on_both_teams"),
    dict(name="change_on_the_fly", game="change_on_the_fly"),
    dict(name="roster_line_nobody_wears", game="roster_line_nobody_wears", extra=[("A", 99)]),
    dict(name="number_the_roster_lacks", game="number_the_roster_lacks", replace={("A", 21): 75}),
    dict(name="player_never_read", game="player_never_read"),
    dict(name="goalie_stands", game="goalie_stands", goalies=[("A", 1)]),
    dict(name="standing_body", game="standing_body"),
    dict(name="misread_team_mate", game="misread_team_mate"),
    dict(name="one_digit_number", game="one_digit_number"),
    dict(name="few_reads", game="few_reads"),
    dict(name="no_colour_labels", game="no_colour_labels"),
    dict(name="empty_roster", game="nothing_to_solve", empty=True),
    dict(name="no_play", game="no_play"),
    dict(name="short_bench", game="short_bench"),
    dict(name="one_reader", game="both_readers"),
    dict(name="both_readers", game="both_readers", both=True),
    dict(name="second_reader", game="second_reader", both=True),
    dict(name="near_colours", game="near_colours"),
    dict(name="two_numbers_lacking", game="number_the_roster_lacks", replace={("A", 21): 75, ("A", 19): 76}),
    dict(name="replaced_by_reads", game="lacks_misread", replace={("A", 21): 75}, extra=[("A", 22)]),
]


def roster_for(run, game):
    if run.get("empty"):
        return {"A": {"skaters": [], "goalies": []}, "B": {"skaters": [], "goalies": []}}
    return roster_of(game["truth"], run.get("goalies", ()), run.get("replace"), run.get("extra", ()))


def digest_words(words, seed=0xCBF29CE484222325):
    h = seed
    for w in words:
        h = ((h ^ (w & MASK)) * 0x100000001B3) & MASK
    return h


def double_word(value):
    return struct.unpack("<Q", struct.pack("<d", value))[0]


def float_word(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def text_word(text):
    """A read's text as a number: its length times 100, plus its value."""
    return len(text) * 100 + int(text) if text else 0


def game_digest(game):
    """The evidence a game is, value for value as the evidence file's tables hold it."""
    def words():
        for k, ns in enumerate(game["instants"]):
            yield k
            yield ns
        for k, ordinal, track, left, top, colour, band, torso, pinned in game["looks"]:
            yield k
            yield ordinal
            yield track
            yield double_word(left / 4.0)
            yield double_word(top / 4.0)
            for text, confidence in (band, torso, pinned):
                yield text_word(text)
                yield double_word(confidence / 1024.0)
            for c in colour:
                yield float_word(c / 1000.0)
        for sample, ordinal, ns, track, left, top in game["tracks"]:
            yield sample
            yield ordinal
            yield ns
            yield track
            yield double_word(left / 4.0)
            yield double_word(top / 4.0)
        for start, end in game["play"]:
            yield start
            yield end
    return digest_words(words())


def games_json():
    """Every run with its game and its roster, for the tool that hands them to the measured program."""
    made = {name: make_game(**options) for name, options in GAMES.items()}
    out = {"step_ns": STEP_NS, "games": {}, "runs": []}
    for name, game in made.items():
        out["games"][name] = {"instants": game["instants"], "looks": game["looks"], "tracks": game["tracks"],
                              "play": game["play"], "digest": game_digest(game)}
    for run in RUNS:
        out["runs"].append({"name": run["name"], "game": run["game"], "both": bool(run.get("both")),
                            "roster": roster_for(run, made[run["game"]])})
    return out


def number(value):
    """A double as C++ reads it back to the same bits."""
    return repr(float(value))


def write_table(results_path):
    with open(results_path) as f:
        results = json.load(f)
    made = {name: make_game(**options) for name, options in GAMES.items()}
    print("// Made by solver_cases.py from what the measured solver answered: do not edit.")
    print("// SOLVER_CASE_GAME(game, digest of its evidence, instants, looks, rows of the tracks, play stretches)")
    print("// SOLVER_CASE_COLOUR(run, labelled A, labelled B, fitted, agreement, sum of z, sum of |z|,")
    print("//                    the chest's lightness and two colour axes of team A's labelled looks, and of B's)")
    print("// SOLVER_CASE_SEGMENTS(run, segments, digest of them, digest of the looks' segments, sum of their colour)")
    print("// SOLVER_CASE_BELIEFS(run, columns, digest of the read counts, weighted sum of the posteriors)")
    print("// SOLVER_CASE_DISCOVERED(run, team, number, looks, segments with two looks, share explained)")
    print("// SOLVER_CASE_REPLACED(run, team, number)")
    print("// SOLVER_CASE_SKATER(run, team, number, instants that read him, shifts, digest of them, sum of their p)")
    for name, game in made.items():
        print("SOLVER_CASE_GAME(%s, 0x%016xull, %d, %d, %d, %d)" % (
            name, game_digest(game), len(game["instants"]), len(game["looks"]), len(game["tracks"]), len(game["play"])))
    for run in RUNS:
        r = results[run["name"]]
        name = run["name"]
        c = r["colour"]
        lab = c.get("chest_Lab_A", [0.0, 0.0, 0.0]) + c.get("chest_Lab_B", [0.0, 0.0, 0.0])
        print("SOLVER_CASE_COLOUR(%s, %d, %d, %s, %s, %s, %s, %s)" % (
            name, c["labelled_A"], c["labelled_B"], "true" if c["fitted"] else "false",
            number(c.get("agreement_with_labels", 0.0)), number(r["z_sum"]), number(r["z_abs"]),
            ", ".join(number(x) for x in lab)))
        if r["ran"]:
            segments = r["segments"]
            words = []
            for i in range(len(segments["id"])):
                words += [segments["id"][i], segments["rows"][i], 1 if segments["contact"][i] else 0,
                          segments["parent"][i], double_word(segments["t0"][i]), double_word(segments["t1"][i]),
                          double_word(segments["parked"][i]), double_word(segments["stay"][i])]
            print("SOLVER_CASE_SEGMENTS(%s, %d, 0x%016xull, 0x%016xull, %s)" % (
                name, len(segments["id"]), digest_words(words), digest_words(r["look_segment"]), number(r["colour_sum"])))
            weighted = 0.0
            for i, p in enumerate(r["posterior"]):
                weighted += p * float(i % 97 + 1)
            print("SOLVER_CASE_BELIEFS(%s, %d, 0x%016xull, %s)" % (
                name, r["columns"], digest_words(r["reads"]), number(weighted)))
        for team, n, looks, segments, explained in r["discovered"]:
            print("SOLVER_CASE_DISCOVERED(%s, '%s', %d, %d, %d, %s)" % (name, team, n, looks, segments, number(explained)))
        for team in ("A", "B"):
            for n in r["replaced"][team]:
                print("SOLVER_CASE_REPLACED(%s, '%s', %d)" % (name, team, n))
        for team, n, instants, shifts in r["skaters"]:
            words, total = [], 0.0
            for start, end, p, reads in shifts:
                words += [double_word(start), double_word(end), reads]
                total += p
            print("SOLVER_CASE_SKATER(%s, '%s', %d, %d, %d, 0x%016xull, %s)" % (
                name, team, n, instants, len(shifts), digest_words(words), number(total)))


def check(table_path):
    """0 when every game the table names is the game this script makes."""
    listed = {}
    with open(table_path) as f:
        for line in f:
            if line.startswith("SOLVER_CASE_GAME("):
                fields = [x.strip() for x in line[len("SOLVER_CASE_GAME("):line.rindex(")")].split(",")]
                listed[fields[0]] = (int(fields[1].rstrip("ul"), 16), int(fields[2]), int(fields[3]), int(fields[4]),
                                     int(fields[5]))
    status = 0
    if sorted(listed) != sorted(GAMES):
        print("the table's games are not this script's: %s against %s" % (sorted(listed), sorted(GAMES)))
        status = 1
    for name, options in GAMES.items():
        if name not in listed:
            continue
        game = make_game(**options)
        have = (game_digest(game), len(game["instants"]), len(game["looks"]), len(game["tracks"]), len(game["play"]))
        if have != listed[name]:
            print("game %s: the script makes %r, the table is of %r" % (name, have, listed[name]))
            status = 1
    if status == 0:
        print("solver_cases.inc is of the %d games this script makes" % len(GAMES))
    return status


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "games":
        json.dump(games_json(), sys.stdout)
        return 0
    if len(sys.argv) == 3 and sys.argv[1] == "table":
        write_table(sys.argv[2])
        return 0
    if len(sys.argv) == 3 and sys.argv[1] == "check":
        return check(sys.argv[2])
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
