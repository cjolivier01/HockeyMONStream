#!/usr/bin/env python3
"""Write play_arithmetic_cases.inc: numbers with the answer numpy or Python gives for them. On all rows but
four a simpler arithmetic gives another answer.

src/libs/shifts/PlayStretches.cpp is a port of a detector that was written with numpy, and it keeps numpy's
and Python's arithmetic where that program used it: numpy's pairwise sum for a mean, its two-sided
interpolation for a quantile, Python's compensated sum of floats for the total length of the play. On
ordinary numbers a simpler arithmetic gives the same answer nearly always: the detector's per-sample
signals are rounded to single precision, and a total is compared with numbers it is nowhere near. So a test
of ordinary numbers cannot tell whether the port still has that arithmetic. This script looks for numbers
that can. Each row is an input together with the answer numpy or Python gives for it; play_stretches_test
hands the same input to the library and has to get that answer. On a row of eight numbers or more, of two
speeds, of a run or of a gap, at least one other way named below gives another answer, and each way named
below gives another answer on at least one row. The four sums of fewer than eight numbers tell none of the
ways apart: every way named here adds so few one after the other.

  PLAY_SUM_CASE(n, seed, bits)
      The single-precision mean of the n numbers Sum(n, seed) makes, which PlayArithmeticCases.h makes
      again: multiples of 1/1024 between -1 and 1 and, from three numbers on, +2^60 and -2^60 among them,
      so that the order of the additions decides which of the small numbers are lost. `bits` is
      float32(numpy.mean(values)). numpy adds fewer than eight numbers one after the other, up to 128 in
      eight running sums that it adds in pairs, and more by halves, the first half a multiple of eight.
      The other ways are in SUMS below.
  PLAY_QUANTILE_CASE(a, b, bits25, bits50, bits90)
      The quartile, the median and the ninth decile of the two numbers a and b, as
      float32(numpy.percentile([a, b], [25, 50, 90])). numpy interpolates from the lower number where the
      weight is below one half and back from the upper number otherwise. Each of the first six rows has a
      quantile that comes out as another single-precision number when that choice is made the other way.
      In the last two rows the ninth decile comes out as another single-precision number when the product
      of its interpolation is fused into the difference after it, which is what a processor with a fused
      multiply-add computes where the compiler lets it. Of two numbers the quartile's and the median's
      products are by a quarter and by a half, which are exact: fusing them changes nothing.
  PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods)
      A run on the ten-a-second grid whose first sample is the grid's sample `origin`, so that its clock
      starts at `origin` periods: `lead` samples of stoppage, p0 of play, `gap` of stoppage, then p1 to p4
      of play with g1 to g3 of stoppage between them. Only `gap` is long enough for a break, and it is one
      when the share of the play before it lies within 0.22 to 0.45. The share is the first stretch's
      length over the total, and the total is Python's sum() of the five lengths, which from Python 3.12 on
      is Neumaier's compensated sum. The first stretch is 9/20 or 11/50 of the play, so the share lies on
      the window's edge give or take its last bit. `periods` is 2 where the gap is a break and 1 where it
      is not; each of the other ways in TOTALS below gets it wrong for a row.
  PLAY_GAP_CASE(a, b, length, at, answer)
      A signal that holds a at one sample and b `length` samples later and nothing between: `answer` is what
      the sample `at` after the first holds once the gap is filled, as numpy.interp(at, [0, length], [a, b])
      computes it: the slope, then the slope times the place, then the first value added, each rounded by
      itself. a and b are single-precision numbers, as a signal's are; the answer is a double. The other
      ways are in GAPS below, a product fused into the sum among them, and each gives another answer on
      two rows.

usage: python3 play_arithmetic_cases.py > play_arithmetic_cases.inc
       numpy and Python 3.12 or later. The script stops where numpy or Python does not compute as it
       describes them, and where a way named below is told from theirs by no row.
"""
import fractions
import math
import struct
import sys

import numpy as np

MASK = (1 << 64) - 1
DT = 0.1001
PERIOD_NS = 100100000
MINIMUM_GAP = 45.0
WINDOW = (0.22, 0.45)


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


def bits32(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


# ---- Sums.

BIG = float(1 << 60)
SUM_SIZES = (1, 2, 5, 7, 8, 9, 15, 16, 17, 31, 127, 128, 129, 130, 136, 137, 255, 256, 257, 300, 1000)


def Sum(n, seed):
    rng = Rng(seed)
    values = [(rng.below(2048) - 1024) / 1024.0 for _ in range(n)]
    if n >= 3:
        first = rng.below(n)
        second = (first + 1 + rng.below(n - 1)) % n
        values[first] = BIG
        values[second] = -BIG
    return values


def one_after_the_other(values):
    total = 0.0
    for value in values:
        total += value
    return total


def block(values):
    """Eight running sums, added in pairs, then what is left over one after the other."""
    n = len(values)
    r = list(values[:8])
    i = 8
    while i < n - n % 8:
        for j in range(8):
            r[j] += values[i + j]
        i += 8
    total = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]))
    while i < n:
        total += values[i]
        i += 1
    return total


def pairwise(values, small=8, largest_block=128, parts=2, multiple=8):
    """numpy's sum with its four numbers: fewer than `small` values one after the other, up to
    `largest_block` as one block, more in two parts of which the first is a `parts`th, a multiple of
    `multiple` (0: whatever it is)."""
    n = len(values)
    if n < small:
        return one_after_the_other(values)
    if n <= largest_block:
        return block(values)
    half = n // parts
    if multiple:
        half -= half % multiple
    return (pairwise(values[:half], small, largest_block, parts, multiple) +
            pairwise(values[half:], small, largest_block, parts, multiple))


# The other ways to add: each differs from numpy's in one of its numbers.
SUMS = (
    ("one after the other", lambda v: one_after_the_other(v)),
    ("eight numbers one after the other", lambda v: pairwise(v, small=9)),
    ("one block however many", lambda v: block(v) if len(v) >= 8 else one_after_the_other(v)),
    ("a block of 129", lambda v: pairwise(v, largest_block=129)),
    ("no block of 128", lambda v: pairwise(v, largest_block=127)),
    ("a third and the rest", lambda v: pairwise(v, parts=3)),
    ("halves of any size", lambda v: pairwise(v, multiple=0)),
    ("halves in multiples of nine", lambda v: pairwise(v, multiple=9)),
)
SEEDS = 4000


def sum_rows():
    rows = []
    told = set()
    for n in SUM_SIZES:
        # Which ways differ from numpy's at this size, seed by seed.
        differs = {}
        for seed in range(1, SEEDS):
            values = Sum(n, seed)
            array = np.array(values, dtype=np.float64)
            if float(np.sum(array)) != pairwise(values):
                sys.exit("numpy does not add %d numbers as this script describes it" % n)
            answer = np.float32(np.mean(array))
            differs[seed] = (answer, {name for name, way in SUMS if np.float32(way(values) / n) != answer})
        # The fewest seeds, taken greedily, that between them tell every way apart that this size can.
        left = set().union(*(names for _, names in differs.values()))
        if n >= 8 and not left:
            sys.exit("no other way adds %d numbers otherwise than numpy" % n)
        told |= left
        while True:
            seed = max(range(1, SEEDS), key=lambda seed: (len(differs[seed][1] & left), -seed))
            rows.append("PLAY_SUM_CASE(%d, %d, 0x%08xu)" % (n, seed, bits32(differs[seed][0])))
            left -= differs[seed][1]
            if not left:
                break
    untold = [name for name, _ in SUMS if name not in told]
    if untold:
        sys.exit("no row tells numpy's sum from: " + ", ".join(untold))
    return rows


# ---- Quantiles of two numbers.


def from_below(a, b, weight):
    return a + (b - a) * weight


def from_above(a, b, weight):
    return b - (b - a) * (1 - weight)


def quantile_rows():
    rows = []
    rng = Rng(20261229)
    for index, percent in enumerate((25, 50, 90)):
        weight = float(np.true_divide(percent, 100))
        found = 0
        for _ in range(100000):
            # The quantile is to lie on the boundary between two single-precision numbers: half way between
            # two of them between 1 and 2. A lower number of its own, and upper numbers around the one that
            # puts the quantile there, one double after the other.
            boundary = 1.0 + (rng.below(1 << 23) + 0.5) / float(1 << 23)
            a = (rng.below(1 << 52) + 1) / float(1 << 53)
            b = a + (boundary - a) / weight
            for _ in range(64):
                b = math.nextafter(b, 0.0)
            for _ in range(128):
                answer = np.percentile(np.array([a, b]), [25, 50, 90])
                numpys = from_above(a, b, weight) if weight >= 0.5 else from_below(a, b, weight)
                other = from_below(a, b, weight) if weight >= 0.5 else from_above(a, b, weight)
                if float(answer[index]) != numpys:
                    sys.exit("numpy does not interpolate as this script describes it")
                if np.float32(numpys) != np.float32(other):
                    break
                b = math.nextafter(b, 16.0)
            else:
                continue
            rows.append("PLAY_QUANTILE_CASE(%s, %s, 0x%08xu, 0x%08xu, 0x%08xu)" % (
                a.hex(), b.hex(), bits32(np.float32(answer[0])), bits32(np.float32(answer[1])),
                bits32(np.float32(answer[2]))))
            found += 1
            if found == 2:
                break
        if found < 2:
            sys.exit("no two numbers tell the two interpolations apart at %d %%" % percent)
    return rows + fused_decile_rows()


def fused(x, y, z):
    """x * y + z rounded once, which is what a fused multiply-add computes."""
    return float(fractions.Fraction(x) * fractions.Fraction(y) + fractions.Fraction(z))


def fused_decile_rows():
    """Two pairs of numbers whose ninth decile is another single-precision number when the product of its
    interpolation is fused into the difference."""
    rows = []
    rng = Rng(20261230)
    weight = float(np.true_divide(90, 100))
    for _ in range(100000):
        # As above: the decile is to lie half way between two single-precision numbers.
        boundary = 1.0 + (rng.below(1 << 23) + 0.5) / float(1 << 23)
        a = (rng.below(1 << 52) + 1) / float(1 << 53)
        b = a + (boundary - a) / weight
        for _ in range(64):
            b = math.nextafter(b, 0.0)
        for _ in range(128):
            answer = np.percentile(np.array([a, b]), [25, 50, 90])
            numpys = from_above(a, b, weight)
            if float(answer[2]) != numpys:
                sys.exit("numpy does not interpolate as this script describes it")
            if np.float32(numpys) != np.float32(fused(-(b - a), 1 - weight, b)):
                break
            b = math.nextafter(b, 16.0)
        else:
            continue
        rows.append("PLAY_QUANTILE_CASE(%s, %s, 0x%08xu, 0x%08xu, 0x%08xu)" % (
            a.hex(), b.hex(), bits32(np.float32(answer[0])), bits32(np.float32(answer[1])),
            bits32(np.float32(answer[2]))))
        if len(rows) == 2:
            return rows
    sys.exit("no two numbers tell a fused ninth decile from numpy's")


# ---- The total length of the play.


def compensated(values, larger=lambda total, x: abs(total) >= abs(x)):
    """Python's sum of floats: `lost` gathers what each addition rounds away, from the larger of the two
    numbers added."""
    total, lost = values[0], 0.0
    for x in values[1:]:
        after = total + x
        lost += (total - after) + x if larger(total, x) else (x - after) + total
        total = after
    return total + lost if lost and math.isfinite(lost) else total


# The other ways to add the lengths.
TOTALS = (
    ("one after the other", one_after_the_other),
    ("the first number taken for the larger", lambda v: compensated(v, lambda total, x: True)),
    ("the second number taken for the larger", lambda v: compensated(v, lambda total, x: False)),
    ("the smaller number taken for the larger", lambda v: compensated(v, lambda total, x: abs(total) < abs(x))),
)


def periods_of(origin, lead, pieces, add):
    """1 or 2: whether the gap after the first stretch is a break. `pieces` is play and stoppage in turn."""
    stretches = []
    at = origin + lead
    for i, samples in enumerate(pieces):
        if i % 2 == 0:
            stretches.append((at * PERIOD_NS / 1e9, (at + samples - 1) * PERIOD_NS / 1e9 + DT))
        at += samples
    lengths = [end - start for start, end in stretches]
    before = 0.0 + lengths[0]
    gap = stretches[1][0] - stretches[0][1]
    share = before / add(lengths)
    return 2 if gap >= MINIMUM_GAP and WINDOW[0] <= share <= WINDOW[1] else 1


def total_rows():
    if sys.version_info < (3, 12):
        sys.exit("Python's sum() of floats is compensated from 3.12 on: this script needs it")
    rows = []
    told = set()
    rng = Rng(7)
    # A run whose clock starts at zero, then runs that end where the clock is zero. In the first kind a
    # stretch begins after all the play before it, so its length is no finer than the last place of the sum
    # it is added to, and the two subtractions of a compensated sum are exact in either order. In the second
    # kind the times get finer as the sum grows, and the order shows.
    for ends_at_zero in (False, True):
        for _ in range(400000):
            if len(told) == len(TOTALS):
                break
            edge = (9, 20) if rng.below(2) else (11, 50)
            unit = 20 + rng.below(40)
            first = edge[0] * unit
            rest = (edge[1] - edge[0]) * unit
            # Every other time the second stretch is longer than the first, so that a sum has to tell which
            # of two numbers is the larger.
            if rng.below(2) and rest - first > 4:
                second = first + 1 + rng.below(rest - first - 3)
            else:
                second = 1 + rng.below(rest - 3)
            cuts = sorted(1 + rng.below(rest - second - 1) for _ in range(2))
            parts = [second, cuts[0], cuts[1] - cuts[0], rest - second - cuts[1]]
            if min(parts) < 1:
                continue
            lead = rng.below(500)
            pieces = [first, 500 + rng.below(100)]
            for part in parts[:3]:
                pieces += [part, 100 + rng.below(100)]
            pieces.append(parts[3])
            origin = -(lead + sum(pieces)) if ends_at_zero else 0
            answer = periods_of(origin, lead, pieces, sum)
            if answer != periods_of(origin, lead, pieces, compensated):
                sys.exit("Python does not add floats as this script describes it")
            news = {name for name, way in TOTALS if periods_of(origin, lead, pieces, way) != answer} - told
            if news:
                told |= news
                rows.append("PLAY_TOTAL_CASE(%d, %d, %s, %d)" % (
                    origin, lead, ", ".join(str(piece) for piece in pieces), answer))
    untold = [name for name, _ in TOTALS if name not in told]
    if untold:
        sys.exit("no row tells Python's sum from: " + ", ".join(untold))
    return rows


# ---- Gaps: the samples a signal lacks, filled along a straight line.


def numpys_gap(a, b, length, at):
    """numpy.interp at the sample `at` between a at sample 0 and b at sample `length`."""
    slope = (b - a) / length
    return slope * at + a


# The other ways to fill a gap.
GAPS = (
    ("the difference times the share of the way", lambda a, b, n, i: a + (b - a) * (i / n)),
    ("the difference times the place, then over the length", lambda a, b, n, i: (b - a) * i / n + a),
    ("the slope from the right-hand value", lambda a, b, n, i: (b - a) / n * (i - n) + b),
    ("the two values by their weights", lambda a, b, n, i: a * (1 - i / n) + b * (i / n)),
    ("the product fused into the sum", lambda a, b, n, i: fused((b - a) / n, i, a)),
)
GAP_ROWS_A_WAY = 2


def gap_rows():
    rng = Rng(20261230)
    candidates = []
    for _ in range(4000):
        # Two single-precision numbers between 0 and 2, as a signal's are, and a gap of up to six seconds on
        # the ten-a-second grid.
        a = float(np.float32((rng.below(1 << 24) + 1) / float(1 << 23)))
        b = float(np.float32((rng.below(1 << 24) + 1) / float(1 << 23)))
        length = 2 + rng.below(59)
        at = 1 + rng.below(length - 1)
        answer = float(np.interp(float(at), [0.0, float(length)], [a, b]))
        if answer != numpys_gap(a, b, float(length), float(at)):
            sys.exit("numpy does not fill a gap as this script describes it")
        tells = {name for name, way in GAPS if way(a, b, float(length), float(at)) != answer}
        candidates.append((a, b, length, at, answer, tells))
    # The fewest rows, taken greedily, on which each way gives another answer GAP_ROWS_A_WAY times.
    need = {name: GAP_ROWS_A_WAY for name, _ in GAPS}
    rows = []
    while any(need.values()):
        best = max(range(len(candidates)),
                   key=lambda i: (sum(1 for name in candidates[i][5] if need[name]), -i))
        a, b, length, at, answer, tells = candidates.pop(best)
        if not any(need[name] for name in tells):
            sys.exit("no row tells numpy's filling of a gap from: " +
                     ", ".join(name for name in need if need[name]))
        for name in tells:
            need[name] = max(0, need[name] - 1)
        rows.append("PLAY_GAP_CASE(%s, %s, %d, %d, %s)" % (a.hex(), b.hex(), length, at, answer.hex()))
    return rows


def main():
    out = [
        "// Made by play_arithmetic_cases.py with numpy %s and Python %d.%d: do not edit." % (
            np.__version__, sys.version_info[0], sys.version_info[1]),
        "// PLAY_SUM_CASE(n, seed, the bits of the single-precision mean)",
        "// PLAY_QUANTILE_CASE(a, b, the bits of the quartile, of the median and of the ninth decile)",
        "// PLAY_TOTAL_CASE(origin, lead, p0, gap, p1, g1, p2, g2, p3, g3, p4, periods)",
        "// PLAY_GAP_CASE(a, b, length, at, the filled sample)",
    ]
    print("\n".join(out + sum_rows() + quantile_rows() + total_rows() + gap_rows()))


if __name__ == "__main__":
    main()
