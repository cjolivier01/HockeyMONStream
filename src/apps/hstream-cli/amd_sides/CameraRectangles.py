#!/usr/bin/env python3
"""Two recordings of one game, compared by their camera rectangles.

    CameraRectangles.py [--role ROLE] [--show N] ONE.db OTHER.db

A recording is a telemetry database the play tracker writes (src/libs/recording/schema.sql): one row of
`frames` for each stitched frame it stepped, and for each of those where the camera had a rectangle one
row of `cameras` for each role: `program`, the rectangle Program is cropped to, is the one compared.
The one application for AMD is held to the AMD launcher by this: the same game, played by each from the
same place for the same length, has to leave the same rectangles
(docs/gpu-backend-one-application-plan.md, unit 25).

Equal is equal to the bit: the two recordings are complete, hold the same samples at the same times, and
every rectangle of the role has the same four numbers in both. Nothing is rounded and no tolerance is
taken. Where they differ, the first samples that do are printed with both rectangles, and the largest
difference of each of the four numbers; the detections, the tracks and the other roles are compared the
same way and printed as where a difference begins, without a say in the answer.

Two recordings are two runs. One file given twice, under one name or under two, and two files that hold
one run (a copy of a recording keeps its run's identifier) are refused: such a comparison says equal of
anything, and an equal answer has to mean that two programs agreed.

Exit status: 0 the role's rectangles are equal; 1 they are not; 2 a recording cannot be read as one, or
the two are one recording.
"""
import argparse
import os
import pathlib
import sqlite3
import struct
import sys

# What is compared besides the role: where a difference begins. Each is a table, the columns that make
# a row's place, and the columns compared.
OTHERS = (
    ("detections", ("sample_id", "ordinal"), ("left", "top", "width", "height", "score", "class_id")),
    ("tracks", ("sample_id", "ordinal"), ("tracking_id", "left", "top", "width", "height", "score", "class_id")),
)
BOX = ("left", "top", "width", "height")


class Unreadable(Exception):
    """What is not compared: a file that is not one recording's database, and one recording given twice."""


def bits(value):
    """A number as it is stored: two reals are equal only where their bits are."""
    return struct.pack("<d", value) if isinstance(value, float) else value


class Recording:
    """One run of a telemetry database, read and not written."""

    def __init__(self, path):
        self.path = str(path)
        try:
            self.database = sqlite3.connect(pathlib.Path(path).resolve().as_uri() + "?mode=ro", uri=True)
        except sqlite3.Error as error:
            raise Unreadable(f"{self.path}: {error}") from None
        runs = self.query("SELECT run_id, game_id, producer, completed, outcome FROM runs")
        if len(runs) != 1:
            raise Unreadable(f"{self.path}: holds {len(runs)} runs, not one")
        self.run, self.game, self.producer, self.completed, self.outcome = runs[0]

    def query(self, text, *values):
        try:
            return self.database.execute(text, values).fetchall()
        except sqlite3.Error as error:
            raise Unreadable(f"{self.path}: {error}") from None

    def rows(self, table, place, columns):
        """The rows of a table by their place, each as its columns."""
        found = self.query(f"SELECT {', '.join(place + columns)} FROM {table} WHERE run_id = ?", self.run)
        return {row[:len(place)]: row[len(place):] for row in found}

    def frames(self):
        return self.rows("frames", ("sample_id",), ("pts_ns", "source_frame", "seek_epoch", "reset_epoch"))

    def rectangles(self, role):
        found = self.query(
            "SELECT sample_id, left, top, width, height FROM cameras WHERE run_id = ? AND role = ?", self.run, role)
        return {(sample,): tuple(box) for sample, *box in found}

    def roles(self):
        return dict(self.query(
            "SELECT role, count(*) FROM cameras WHERE run_id = ? GROUP BY role ORDER BY role", self.run))

    def told(self):
        roles = " ".join(f"{role}={count}" for role, count in self.roles().items()) or "none"
        return (f"{self.path}: run {self.run} of game {self.game} by {self.producer}: "
                f"completed {self.completed}, outcome {self.outcome}, {len(self.frames())} frames, cameras {roles}")


class Difference:
    """Two tables' rows side by side: which places only one has, and which rows differ."""

    def __init__(self, one, other):
        self.one, self.other = one, other
        self.both = sorted(set(one) & set(other))
        self.only_one = sorted(set(one) - set(other))
        self.only_other = sorted(set(other) - set(one))
        self.differ = [place for place in self.both
                       if tuple(map(bits, one[place])) != tuple(map(bits, other[place]))]

    def equal(self):
        return not (self.only_one or self.only_other or self.differ)

    def first(self):
        """The first place at which the two are not the same; None where they are."""
        places = self.only_one[:1] + self.only_other[:1] + self.differ[:1]
        return min(places) if places else None

    def told(self, what):
        if self.equal():
            return f"{len(self.both)} {what} in both, equal to the bit"
        parts = [f"{len(self.one)} and {len(self.other)} {what}",
                 f"{len(self.both) - len(self.differ)} equal to the bit", f"{len(self.differ)} differ"]
        if self.only_one:
            parts.append(f"{len(self.only_one)} only in the first (from sample {self.only_one[0][0]})")
        if self.only_other:
            parts.append(f"{len(self.only_other)} only in the second (from sample {self.only_other[0][0]})")
        return "; ".join(parts) + f"; the first difference is at sample {self.first()[0]}"


def largest(difference):
    """The largest difference of each of a rectangle's four numbers, over the rows that differ."""
    return [max((abs(difference.one[place][index] - difference.other[place][index]) for place in difference.differ),
                default=0.0) for index in range(len(BOX))]


def two_recordings(one, other):
    """Refuses two arguments that are one recording: one file, or two files of one run."""
    try:
        same = os.path.samefile(one.path, other.path)
    except OSError:
        same = False
    if same:
        raise Unreadable(f"{one.path} and {other.path} are one file: a recording is not compared with itself")
    if one.run == other.run:
        raise Unreadable(f"{one.path} and {other.path} hold one run, {one.run}: "
                         "a recording is not compared with a copy of itself")


def compare(one, other, role, show, out):
    """Prints the comparison of two recordings; whether the role's rectangles are equal."""
    two_recordings(one, other)
    print(f"first:  {one.told()}", file=out)
    print(f"second: {other.told()}", file=out)
    complete = True
    for name, recording in (("first", one), ("second", other)):
        if recording.completed != 1:
            complete = False
            print(f"the {name} recording is not complete: completed {recording.completed}, "
                  f"outcome {recording.outcome}", file=out)
    frames = Difference(one.frames(), other.frames())
    print(f"frames: {frames.told('samples')}", file=out)
    rectangles = Difference(one.rectangles(role), other.rectangles(role))
    print(f"{role}: {rectangles.told('rectangles')}", file=out)
    if rectangles.differ:
        for place in rectangles.differ[:show]:
            print(f"  sample {place[0]}: {rectangles.one[place]} and {rectangles.other[place]}", file=out)
        if len(rectangles.differ) > show:
            print(f"  and {len(rectangles.differ) - show} more", file=out)
        print("  largest difference: " + ", ".join(
            f"{name} {value!r}" for name, value in zip(BOX, largest(rectangles))), file=out)
    nothing = not one.rectangles(role) and not other.rectangles(role)
    if nothing:
        print(f"neither recording has a rectangle of the role {role}", file=out)
    # Where a difference begins, for whoever looks for its cause.
    for other_role in sorted(set(one.roles()) | set(other.roles())):
        if other_role != role:
            told = Difference(one.rectangles(other_role), other.rectangles(other_role)).told("rectangles")
            print(f"{other_role}: {told}", file=out)
    for table, place, columns in OTHERS:
        print(f"{table}: {Difference(one.rows(table, place, columns), other.rows(table, place, columns)).told('rows')}",
              file=out)
    equal = complete and frames.equal() and rectangles.equal() and not nothing
    print(f"the {role} rectangles of the two recordings are {'EQUAL to the bit' if equal else 'NOT equal'}", file=out)
    return equal


def main(arguments=None, out=sys.stdout):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("one", help="the first recording's database")
    parser.add_argument("other", help="the second recording's database")
    parser.add_argument("--role", default="program", help="the camera role compared (program)")
    parser.add_argument("--show", type=int, default=5, help="how many differing rectangles are printed (5)")
    options = parser.parse_args(arguments)
    try:
        return 0 if compare(Recording(options.one), Recording(options.other), options.role, options.show, out) else 1
    except Unreadable as error:
        print(f"CameraRectangles: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
