#!/usr/bin/env python3
"""Write play_stretches_cases.inc: what the measured play detector makes of a made-up game.

src/libs/shifts/PlayStretches.cpp is a port of a detector that was written and measured in Python with numpy.
That program is not part of the repository. This script makes a game of tracked boxes by formula, hands it to
that program as the telemetry tables it reads, and writes down what it answered, so that play_stretches_test
can hold the port to it: the same rows in, the same stretches and periods out, and the same numbers in between.

The game is made up from first to last: twelve bodies on a canvas of 9600 by 2000 pixels. In play they skate
up and down the ice together, slow, middling and fast ones; a whistle walks each to its place at the next
faceoff in time; a set-up stands still for three seconds; then the puck drops. Three periods of five plays
each, two breaks that end with a faceoff at centre ice, and one stoppage inside the second period that is
longer than the first break and ends at a faceoff dot. The tracker gives a body a new id now and then and
misses it for a sample now and then. Five oddities are put in on purpose, each a path of the port that the
game would not take otherwise: the first sample has no box; the next three have five; one box is given twice
under one id; one body is a pixel high for a second; and for twelve samples of the second break 140 people
stand in a row. PlayStretchesCases.h repeats the formula in C++ with the same integers and has to arrive at
the same rows, which the table's first line holds by a digest.

usage:
  python3 play_stretches_cases.py rows RUN.db
      the game as the tables the detector reads (runs, geometries, frames, tracks, cameras), every sixth
      sample of a run at 59.94 frames a second: sample 1 + 6 k at k * 100,100,000 ns
  python3 play_stretches_cases.py table FEATURES.npz RESULT.json INPUTS.npy > play_stretches_cases.inc
      FEATURES.npz  what the detector's feature pass wrote for RUN.db
      RESULT.json   what the detector wrote for FEATURES.npz: `play` and `periods`
      INPUTS.npy    the 48 inputs its feature builder returned for the four groups its model reads,
                    one row a sample, float64
  python3 play_stretches_cases.py check play_stretches_cases.inc
      whether the game this script makes is the game the table was written from: the test
      //src/libs/shifts:play_stretches_cases_test

`rows` and `check` need nothing beyond Python; `table` needs numpy. A digest is FNV-1a's step taken a 64-bit word at a
time: for each word, xor it in and multiply by 0x100000001b3, from 0xcbf29ce484222325. A number that is not
a number counts as the word 0x7ff8000000000000.
"""
import json
import os
import sqlite3
import struct
import sys

MASK = (1 << 64) - 1
NAN_WORD = 0x7FF8000000000000

WIDTH, HEIGHT = 9600, 2000  # the canvas, pixels
# The ice and the three faceoff spots, in eighths of a pixel: a body's feet are whole eighths, so every
# box is a number that Python and C++ write alike.
X0, X1, Y0, Y1 = 6400, 70400, 5600, 13600
CENTRE = (38400, 9600)
LEFT_DOT = (26400, 8000)
RIGHT_DOT = (50400, 11200)
BODIES = 12
BOX_WIDTH = 48
SEED = 20261229
PERIOD_NS = 100100000

# The oddities, by sample.
FEW_UNTIL = 4  # samples 1 to 3 hold the first five bodies only
TWICE_AT = 777  # body 3's box is given twice
SHORT_FROM, SHORT_UNTIL, SHORT_BODY = 1000, 1010, 5  # a body one pixel high
CROWD = 140  # people in a row, for CROWD_SAMPLES samples from the 100th sample of the second break's drift
CROWD_SAMPLES = 12
CROWD_ID = 100000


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


def schedule():
    """[(phase, samples, spot)]. P: play. W: walk to the spot. D: drift. S: stand at the spot."""
    out = [("S", 40, CENTRE)]

    def period(plays, walks, spots):
        for i, play in enumerate(plays):
            out.append(("P", play, None))
            if i < len(walks):
                out.append(("W", walks[i], spots[i]))
                out.append(("S", 30, spots[i]))

    def interval(first, drift, last, spot):
        out.append(("W", first, CENTRE))
        out.append(("D", drift, None))
        out.append(("W", last, spot))
        out.append(("S", 30, spot))

    period([420, 610, 380, 720, 540], [200, 190, 230, 180], [LEFT_DOT, RIGHT_DOT, LEFT_DOT, CENTRE])
    interval(150, 350, 220, CENTRE)
    period([500, 330], [210], [RIGHT_DOT])
    interval(300, 400, 250, LEFT_DOT)  # the long stoppage inside the second period
    period([650, 470, 720], [220, 200], [LEFT_DOT, RIGHT_DOT])
    interval(160, 380, 210, CENTRE)
    period([560, 450, 700, 390, 570], [190, 240, 200, 210], [RIGHT_DOT, LEFT_DOT, CENTRE, LEFT_DOT])
    out.append(("W", 120, CENTRE))
    out.append(("S", 60, CENTRE))
    return out


def designed_play():
    """[(first sample, one past the last)] of each play of the schedule."""
    out, k = [], 0
    for phase, samples, _ in schedule():
        if phase == "P":
            out.append((k, k + samples))
        k += samples
    return out


def game():
    """[[(id, left, top, width, height)]]: the boxes of each sample, in the order the tracker gives them."""
    rng = Rng(SEED)
    x = [CENTRE[0] + ((i % 4) - 2) * 480 + 240 for i in range(BODIES)]
    y = [CENTRE[1] + ((i // 4) - 1) * 640 for i in range(BODIES)]
    height = [110 + 4 * i for i in range(BODIES)]
    ident = [i + 1 for i in range(BODIES)]
    next_id = BODIES + 1
    direction = [0] * BODIES  # 0: +x, 1: -x, 2: +y, 3: -y
    speed = [0] * BODIES  # eighths of a pixel a sample
    until = [0] * BODIES
    flow, flow_until = 0, 0
    samples = []
    k = 0
    drifts = 0
    for phase, length, spot in schedule():
        drifts += phase == "D"
        for left in range(length, 0, -1):
            if phase == "P":  # the play turns round before it reaches an end, and likes the middle
                middle = sum(x) // BODIES
                if middle > 54400:
                    flow = 1
                elif middle < 22400:
                    flow = 0
                elif k >= flow_until:
                    flow = (0 if middle < CENTRE[0] else 1) if rng.below(3) else rng.below(2)
                    flow_until = k + 60 + rng.below(60)
            row = []
            for i in range(BODIES):
                if phase == "P" or (phase == "D" and i % 2 == 0):
                    if k >= until[i]:
                        if phase == "P":
                            direction[i] = flow if rng.below(4) else 2 + rng.below(2)
                            pace = rng.below(3)  # slow, middling, fast
                            speed[i] = (32 + rng.below(32), 72 + rng.below(48), 128 + rng.below(104))[pace]
                            if direction[i] >= 2:
                                speed[i] //= 2
                        else:
                            direction[i] = rng.below(4)
                            speed[i] = 8 + rng.below(24)
                        until[i] = k + 8 + rng.below(16)
                    for _ in range(2):  # a body that would leave the ice turns round
                        nx = x[i] + (speed[i] if direction[i] == 0 else -speed[i] if direction[i] == 1 else 0)
                        ny = y[i] + (speed[i] if direction[i] == 2 else -speed[i] if direction[i] == 3 else 0)
                        if X0 <= nx <= X1 and Y0 <= ny <= Y1:
                            x[i], y[i] = nx, ny
                            break
                        direction[i] ^= 1
                elif phase == "W":  # along the ice first, then across, fast enough to be there in time
                    until[i] = 0
                    tx = spot[0] + ((i % 4) - 2) * 480 + 240
                    ty = spot[1] + ((i // 4) - 1) * 640
                    away = abs(tx - x[i]) + abs(ty - y[i])
                    step = min(120, max(16 + (i * 7) % 32, away * 13 // (10 * left)))
                    if x[i] != tx:
                        x[i] = tx if abs(tx - x[i]) <= step else x[i] + (step if tx > x[i] else -step)
                    elif y[i] != ty:
                        y[i] = ty if abs(ty - y[i]) <= step else y[i] + (step if ty > y[i] else -step)
                else:
                    until[i] = 0
                if rng.below(400) == 0:  # the tracker gives the body a new id
                    ident[i] = next_id
                    next_id += 1
                if rng.below(50) == 0:  # and misses it for a sample
                    continue
                if k == 0 or (k < FEW_UNTIL and i >= 5):
                    continue
                tall = 1 if i == SHORT_BODY and SHORT_FROM <= k < SHORT_UNTIL else height[i]
                box = (ident[i], (x[i] - 4 * BOX_WIDTH) / 8.0, y[i] / 8.0 - tall, float(BOX_WIDTH), float(tall))
                row.append(box)
                if k == TWICE_AT and i == 3:
                    row.append((box[0], box[1] + 16.0, box[2], box[3], box[4]))
            if phase == "D" and drifts == 3 and 100 <= length - left < 100 + CROWD_SAMPLES:
                for j in range(CROWD):
                    row.append((CROWD_ID + j, 1000.0 + 50 * j, 580.0, 40.0, 120.0))
            samples.append(row)
            k += 1
    return samples


def digest_words(words, seed=0xCBF29CE484222325):
    value = seed
    for word in words:
        value = ((value ^ word) * 0x100000001B3) & MASK
    return value


def word(number):
    if number != number:
        return NAN_WORD
    return struct.unpack("<Q", struct.pack("<d", number))[0]


def rows_digest(samples):
    def words():
        for k, row in enumerate(samples):
            for ident, left, top, width, height in row:
                yield k
                yield ident
                yield word(left)
                yield word(top)
                yield word(width)
                yield word(height)

    return digest_words(words())


def write_rows(path):
    samples = game()
    if os.path.exists(path):
        os.remove(path)
    con = sqlite3.connect(path)
    con.executescript(
        """
        CREATE TABLE runs (run_id TEXT PRIMARY KEY, game_id TEXT NOT NULL, sample_count INTEGER NOT NULL);
        CREATE TABLE geometries (run_id TEXT NOT NULL, geometry_id INTEGER NOT NULL, width INTEGER NOT NULL,
                                 height INTEGER NOT NULL, PRIMARY KEY(run_id, geometry_id));
        CREATE TABLE frames (run_id TEXT NOT NULL, sample_id INTEGER NOT NULL, pts_ns INTEGER,
                             detection_count INTEGER NOT NULL, track_count INTEGER NOT NULL,
                             seek_epoch INTEGER NOT NULL, PRIMARY KEY(run_id, sample_id));
        CREATE TABLE tracks (run_id TEXT NOT NULL, sample_id INTEGER NOT NULL, ordinal INTEGER NOT NULL,
                             tracking_id TEXT NOT NULL, left REAL NOT NULL, top REAL NOT NULL,
                             width REAL NOT NULL, height REAL NOT NULL, class_id INTEGER NOT NULL,
                             PRIMARY KEY(run_id, sample_id, ordinal));
        CREATE TABLE cameras (run_id TEXT NOT NULL, sample_id INTEGER NOT NULL, role TEXT NOT NULL,
                              left REAL NOT NULL, width REAL NOT NULL, PRIMARY KEY(run_id, sample_id, role));
        """
    )
    con.execute("INSERT INTO runs VALUES ('made-up', 'game-a', ?)", (6 * (len(samples) - 1) + 1,))
    con.execute("INSERT INTO geometries VALUES ('made-up', 1, ?, ?)", (WIDTH, HEIGHT))
    for k, row in enumerate(samples):
        sample = 6 * k + 1
        con.execute("INSERT INTO frames VALUES ('made-up', ?, ?, ?, ?, 0)", (sample, k * PERIOD_NS, len(row), len(row)))
        con.executemany(
            "INSERT INTO tracks VALUES ('made-up', ?, ?, ?, ?, ?, ?, ?, 0)",
            [(sample, ordinal, str(box[0])) + box[1:] for ordinal, box in enumerate(row)],
        )
    con.commit()
    con.close()
    boxes = sum(len(row) for row in samples)
    print("%s: %d samples, %d boxes, digest 0x%016x" % (path, len(samples), boxes, rows_digest(samples)))


def write_table(features_path, result_path, inputs_path):
    import numpy as np

    samples = game()
    features = np.load(features_path)
    names = [str(name) for name in features["names"]]
    feat = features["feat"]
    times = features["pts_s"]
    if len(times) != len(samples) or not np.array_equal(features["sample_id"], np.arange(len(samples)) * 6 + 1):
        sys.exit("the feature file is not of this game")
    # The signals the port keeps, in the order PlayStretchesCases.h hashes them.
    signals = ["n", "v_q25", "v_q50", "v_q90", "f_still35", "f_fast100", "pol", "x_mean"]
    columns = [times.astype(np.float64)] + [feat[:, names.index(name)].astype(np.float64) for name in signals]
    table = np.stack(columns, axis=1)
    inputs = np.load(inputs_path)
    if inputs.shape != (len(samples), 48) or inputs.dtype != np.float64:
        sys.exit("the inputs are not 48 float64 numbers a sample of this game")
    result = json.load(open(result_path))

    def words_of(array):
        flat = np.ascontiguousarray(array, dtype="<f8").reshape(-1)
        raw = flat.view("<u8").copy()
        raw[np.isnan(flat)] = NAN_WORD
        return (int(value) for value in raw)

    def hundredths(seconds):
        value = round(seconds * 100)
        if abs(seconds * 100 - value) > 1e-6:
            sys.exit("the detector's result is not in hundredths of a second")
        return value

    out = []
    out.append("// Made by play_stretches_cases.py from what the measured detector answered: do not edit.")
    out.append("// PLAY_CASE_GAME(samples, boxes, digest of the rows, play pieces the schedule holds)")
    out.append("// PLAY_CASE_SIGNALS(digest of the time and the eight signals of every sample)")
    out.append("// PLAY_CASE_INPUTS(digest of the 48 inputs of every sample)")
    out.append("// PLAY_CASE_STRETCH(start, end) and PLAY_CASE_PERIOD(number, start, end), hundredths of a second")
    boxes = sum(len(row) for row in samples)
    out.append(
        "PLAY_CASE_GAME(%d, %d, 0x%016xull, %d)" % (len(samples), boxes, rows_digest(samples), len(designed_play()))
    )
    out.append("PLAY_CASE_SIGNALS(0x%016xull)" % digest_words(words_of(table)))
    out.append("PLAY_CASE_INPUTS(0x%016xull)" % digest_words(words_of(inputs)))
    for start, end in result["play"]:
        out.append("PLAY_CASE_STRETCH(%d, %d)" % (hundredths(start), hundredths(end)))
    for start, end, number in result["periods"]:
        out.append("PLAY_CASE_PERIOD(%d, %d, %d)" % (number, hundredths(start), hundredths(end)))
    print("\n".join(out))


def check(table_path):
    samples = game()
    made = "PLAY_CASE_GAME(%d, %d, 0x%016xull, %d)" % (
        len(samples),
        sum(len(row) for row in samples),
        rows_digest(samples),
        len(designed_play()),
    )
    held = [line.strip() for line in open(table_path) if line.startswith("PLAY_CASE_GAME(")]
    if held != [made]:
        sys.exit("The table was written from another game: it holds %s and this script makes %s" % (held, made))
    print("The table is of the game this script makes: " + made)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "rows":
        write_rows(sys.argv[2])
    elif len(sys.argv) == 3 and sys.argv[1] == "check":
        check(sys.argv[2])
    elif len(sys.argv) == 5 and sys.argv[1] == "table":
        write_table(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
