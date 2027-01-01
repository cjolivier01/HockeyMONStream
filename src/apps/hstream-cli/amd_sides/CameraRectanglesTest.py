#!/usr/bin/env python3
"""The comparison of two recordings' camera rectangles (CameraRectangles.py), on made-up recordings.

Each case writes two telemetry databases with the repository's own schema (src/libs/recording/schema.sql)
and holds the comparison to them: what it calls equal, what it finds and prints of a difference, what
does not count, and what it refuses: a file it cannot read as one recording, and one recording given
twice. No launch and no GPU.
"""
import contextlib
import io
import math
import os
import pathlib
import shutil
import sqlite3
import tempfile
import unittest

import CameraRectangles as rectangles

SCHEMA = pathlib.Path("src/libs/recording/schema.sql")


def box(sample):
    """The rectangle a made-up camera has at a sample: numbers that are no round ones."""
    return (100.25 + sample / 3, 40.5 + sample / 7, 1920.0 - sample / 9, 1080.0 - sample / 16)


class Recordings(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)
        self.made = 0

    def recording(self, frames=6, *, cameras=None, pts=None, completed=1, outcome="end-of-stream", run=None,
                  detections=None, tracks=None, without=None):
        """A recording of `frames` frames. `cameras` is {role: {sample: box}}: by default the roles `fast` and
        `program` have a rectangle at every sample but the first, as a run has whose first frame has no
        players yet."""
        self.made += 1
        path = self.directory / f"recording-{self.made}.db"
        run = run or f"run-{self.made}"
        database = sqlite3.connect(path)
        # A test's recording waits for no disk (AmdRestStandIn.py has the reason).
        database.execute("PRAGMA synchronous = OFF")
        database.executescript(SCHEMA.read_text())
        database.execute("INSERT INTO runs VALUES(?,?,?,?,?,?,?,?,?)",
                         (run, "game", "2026-12-27T00:00:00Z", "test", "{}", "{}", completed, outcome, frames))
        database.execute("INSERT INTO geometries VALUES(?,1,12348,3258,'stitched','revision',NULL,NULL,NULL,'{}')",
                         (run,))
        for sample in range(1, frames + 1):
            time = (pts or {}).get(sample, 60_000_000_000 + (sample - 1) * 16_683_333)
            database.execute("INSERT INTO frames VALUES(?,?,0,?,NULL,NULL,?,NULL,0,0,1,?,?)",
                             (run, sample, 3596 + sample, time, 2, 1))
        if cameras is None:
            cameras = {role: {sample: box(sample) for sample in range(2, frames + 1)} for role in ("fast", "program")}
        for role, boxes in cameras.items():
            for sample, (left, top, width, height) in boxes.items():
                database.execute("INSERT INTO cameras VALUES(?,?,?,?,?,?,?)",
                                 (run, sample, role, left, top, width, height))
        if detections is None:
            detections = {(sample, ordinal): (10.5 * ordinal, 20.0, 30.0, 60.0, 0.9, 0)
                          for sample in range(1, frames + 1) for ordinal in range(2)}
        for (sample, ordinal), row in detections.items():
            database.execute("INSERT INTO detections VALUES(?,?,?,?,?,?,?,?,?)", (run, sample, ordinal, *row))
        if tracks is None:
            tracks = {(sample, 0): ("7", 10.5, 20.0, 30.0, 60.0, 0.9, 0) for sample in range(2, frames + 1)}
        for (sample, ordinal), row in tracks.items():
            database.execute("INSERT INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,'{}')", (run, sample, ordinal, *row))
        database.commit()
        if without:
            database.execute("PRAGMA foreign_keys = OFF")
            database.execute(f"DROP TABLE {without}")
            database.commit()
        database.close()
        return path

    def compare(self, one, other, *options):
        """The comparison's status, what it prints and what it says on stderr."""
        out, said = io.StringIO(), io.StringIO()
        with contextlib.redirect_stderr(said):
            status = rectangles.main([*options, str(one), str(other)], out=out)
        return status, out.getvalue(), said.getvalue()

    def cameras(self, frames=6, **changed):
        """The default cameras with the rectangles of `program` changed at the samples named."""
        cameras = {role: {sample: box(sample) for sample in range(2, frames + 1)} for role in ("fast", "program")}
        for sample, new in changed.get("program", {}).items():
            if new is None:
                del cameras["program"][sample]
            else:
                cameras["program"][sample] = new
        for sample, new in changed.get("fast", {}).items():
            cameras["fast"][sample] = new
        return cameras


class Equal(Recordings):
    def test_two_recordings_of_the_same_rectangles_are_equal(self):
        status, printed, said = self.compare(self.recording(), self.recording())
        self.assertEqual((status, said), (0, ""), printed)
        self.assertIn("frames: 6 samples in both, equal to the bit\n", printed)
        self.assertIn("program: 5 rectangles in both, equal to the bit\n", printed)
        self.assertIn("fast: 5 rectangles in both, equal to the bit\n", printed)
        self.assertIn("detections: 12 rows in both, equal to the bit\n", printed)
        self.assertIn("tracks: 5 rows in both, equal to the bit\n", printed)
        self.assertTrue(printed.endswith("the program rectangles of the two recordings are EQUAL to the bit\n"), printed)

    def test_each_recording_is_told_by_its_run(self):
        one, other = self.recording(run="first-run"), self.recording(run="second-run")
        _, printed, _ = self.compare(one, other)
        lines = printed.splitlines()
        self.assertEqual(lines[0], f"first:  {one}: run first-run of game game by test: completed 1, outcome "
                                   "end-of-stream, 6 frames, cameras fast=5 program=5")
        self.assertEqual(lines[1], f"second: {other}: run second-run of game game by test: completed 1, outcome "
                                   "end-of-stream, 6 frames, cameras fast=5 program=5")

    def test_what_is_not_the_role_does_not_count(self):
        """Another role, the detections and the tracks say where a difference begins and decide nothing."""
        changed = self.cameras(fast={3: (1.0, 2.0, 3.0, 4.0)})
        detections = {(sample, 0): (10.0, 20.0, 30.0, 60.0, 0.9, 0) for sample in range(1, 7)}
        tracks = {(sample, 0): ("8", 10.5, 20.0, 30.0, 60.0, 0.9, 0) for sample in range(4, 7)}
        status, printed, _ = self.compare(
            self.recording(), self.recording(cameras=changed, detections=detections, tracks=tracks))
        self.assertEqual(status, 0, printed)
        self.assertIn("fast: 5 and 5 rectangles; 4 equal to the bit; 1 differ; the first difference is at sample 3\n",
                      printed)
        self.assertIn("detections: 12 and 6 rows; 0 equal to the bit; 6 differ; 6 only in the first (from sample 1); "
                      "the first difference is at sample 1\n", printed)
        self.assertIn("tracks: 5 and 3 rows; 0 equal to the bit; 3 differ; 2 only in the first (from sample 2); "
                      "the first difference is at sample 2\n", printed)
        self.assertIn("EQUAL to the bit", printed)

    def test_the_role_can_be_another(self):
        changed = self.cameras(program={3: (1.0, 2.0, 3.0, 4.0)})
        one, other = self.recording(), self.recording(cameras=changed)
        self.assertEqual(self.compare(one, other)[0], 1)
        status, printed, _ = self.compare(one, other, "--role", "fast")
        self.assertEqual(status, 0, printed)
        self.assertIn("fast: 5 rectangles in both, equal to the bit\n", printed)
        self.assertIn("program: 5 and 5 rectangles; 4 equal to the bit; 1 differ", printed)
        self.assertTrue(printed.endswith("the fast rectangles of the two recordings are EQUAL to the bit\n"), printed)


class Different(Recordings):
    def differs(self, one, other, *options):
        status, printed, said = self.compare(one, other, *options)
        self.assertEqual((status, said), (1, ""), printed)
        self.assertTrue(printed.endswith("the program rectangles of the two recordings are NOT equal\n"), printed)
        return printed

    def test_one_bit_of_one_number_is_a_difference(self):
        """Each of the four numbers, moved to the next number a real can be."""
        for index, name in enumerate(rectangles.BOX):
            with self.subTest(name=name):
                moved = list(box(4))
                moved[index] = math.nextafter(moved[index], math.inf)
                printed = self.differs(self.recording(), self.recording(cameras=self.cameras(program={4: tuple(moved)})))
                self.assertIn("program: 5 and 5 rectangles; 4 equal to the bit; 1 differ; "
                              "the first difference is at sample 4\n", printed)
                self.assertIn(f"  sample 4: {box(4)} and {tuple(moved)}\n", printed)
                differences = [0.0] * 4
                differences[index] = moved[index] - box(4)[index]
                self.assertGreater(differences[index], 0)
                self.assertIn("  largest difference: " + ", ".join(
                    f"{column} {value!r}" for column, value in zip(rectangles.BOX, differences)) + "\n", printed)

    def test_the_largest_difference_is_over_every_rectangle_that_differs(self):
        """Numbers a real holds exactly, so that the differences are the ones written here."""
        one = self.cameras(program={2: (100.0, 40.0, 1920.0, 1080.0), 5: (200.0, 50.0, 1900.0, 1000.0)})
        other = self.cameras(program={2: (100.5, 40.0, 1920.0, 1078.0), 5: (198.5, 50.25, 1900.0, 1001.0)})
        printed = self.differs(self.recording(cameras=one), self.recording(cameras=other))
        self.assertIn("3 equal to the bit; 2 differ; the first difference is at sample 2\n", printed)
        self.assertIn("  sample 2: (100.0, 40.0, 1920.0, 1080.0) and (100.5, 40.0, 1920.0, 1078.0)\n"
                      "  sample 5: (200.0, 50.0, 1900.0, 1000.0) and (198.5, 50.25, 1900.0, 1001.0)\n"
                      "  largest difference: left 1.5, top 0.25, width 0.0, height 2.0\n", printed)

    def test_how_many_are_shown(self):
        changed = {sample: (1.0, 2.0, 3.0, float(sample)) for sample in (2, 3, 5)}
        other = self.recording(cameras=self.cameras(program=changed))
        printed = self.differs(self.recording(), other, "--show", "1")
        self.assertIn(f"  sample 2: {box(2)} and (1.0, 2.0, 3.0, 2.0)\n  and 2 more\n", printed)
        printed = self.differs(self.recording(), other)
        self.assertEqual(printed.count("  sample "), 3)
        self.assertNotIn(" more\n", printed)
        printed = self.differs(self.recording(), other, "--show", "0")
        self.assertEqual(printed.count("  sample "), 0)
        self.assertIn("  and 3 more\n", printed)

    def test_a_rectangle_only_one_has(self):
        fewer = self.recording(cameras=self.cameras(program={5: None}))
        printed = self.differs(self.recording(), fewer)
        self.assertIn("program: 5 and 4 rectangles; 4 equal to the bit; 0 differ; 1 only in the first (from sample 5); "
                      "the first difference is at sample 5\n", printed)
        printed = self.differs(fewer, self.recording())
        self.assertIn("program: 4 and 5 rectangles; 4 equal to the bit; 0 differ; 1 only in the second (from sample 5); "
                      "the first difference is at sample 5\n", printed)

    def test_another_number_of_frames(self):
        """The rectangles both have are equal, and the recordings are not."""
        printed = self.differs(self.recording(6), self.recording(7, cameras=self.cameras(6)))
        self.assertIn("frames: 6 and 7 samples; 6 equal to the bit; 0 differ; 1 only in the second (from sample 7); "
                      "the first difference is at sample 7\n", printed)
        self.assertIn("program: 5 rectangles in both, equal to the bit\n", printed)

    def test_another_time_of_a_frame(self):
        printed = self.differs(self.recording(), self.recording(pts={3: 60_033_366_667}))
        self.assertIn("frames: 6 and 6 samples; 5 equal to the bit; 1 differ; the first difference is at sample 3\n",
                      printed)
        self.assertIn("program: 5 rectangles in both, equal to the bit\n", printed)

    def test_a_recording_that_is_not_complete(self):
        for place, options in ((1, dict(completed=0, outcome="incomplete")), (0, dict(completed=0, outcome="failed"))):
            with self.subTest(place=place):
                pair = [self.recording(), self.recording()]
                pair[place] = self.recording(**options)
                printed = self.differs(*pair)
                name = ("first", "second")[place]
                self.assertIn(f"the {name} recording is not complete: completed 0, outcome {options['outcome']}\n",
                              printed)
                self.assertIn("program: 5 rectangles in both, equal to the bit\n", printed)

    def test_recordings_without_a_rectangle_of_the_role(self):
        none = {"fast": {sample: box(sample) for sample in range(2, 7)}}
        printed = self.differs(self.recording(cameras=none), self.recording(cameras=none))
        self.assertIn("program: 0 rectangles in both, equal to the bit\n", printed)
        self.assertIn("neither recording has a rectangle of the role program\n", printed)
        printed = self.differs(self.recording(), self.recording(cameras=none))
        self.assertNotIn("neither recording", printed)


class Unreadable(Recordings):
    def refused(self, one, other, words):
        status, printed, said = self.compare(one, other)
        self.assertEqual(status, 2, said)
        self.assertEqual(said.count("\n"), 1, said)
        self.assertTrue(said.startswith("CameraRectangles: "), said)
        self.assertIn(words, said)
        self.assertNotIn("rectangles of the two recordings", printed)

    def test_a_file_that_is_not_there(self):
        absent = self.directory / "absent.db"
        self.refused(self.recording(), absent, str(absent))
        self.refused(absent, self.recording(), str(absent))
        self.assertFalse(absent.exists(), "a recording that is not there is not made")

    def test_a_file_that_is_no_database(self):
        text = self.directory / "text.db"
        text.write_text("not a database\n" * 400)
        self.refused(text, self.recording(), str(text))

    def test_a_database_of_two_runs_or_none(self):
        two = self.recording()
        database = sqlite3.connect(two)
        database.execute("INSERT INTO runs VALUES('more','game','now','test','{}','{}',1,'end-of-stream',0)")
        database.commit()
        database.close()
        self.refused(two, self.recording(), "holds 2 runs, not one")
        none = self.recording()
        database = sqlite3.connect(none)
        database.execute("PRAGMA foreign_keys = OFF")
        database.execute("DELETE FROM runs")
        database.commit()
        database.close()
        self.refused(self.recording(), none, "holds 0 runs, not one")

    def test_a_database_without_a_table(self):
        for table in ("cameras", "frames", "detections", "tracks"):
            with self.subTest(table=table):
                self.refused(self.recording(), self.recording(without=table), f"no such table: {table}")

    def test_a_recording_is_not_compared_with_itself(self):
        """One file, under one name, through a link and under a second name of its own."""
        one = self.recording()
        self.refused(one, one, f"{one} and {one} are one file")
        linked = self.directory / "linked.db"
        linked.symlink_to(one)
        self.refused(one, linked, f"{one} and {linked} are one file")
        self.refused(linked, one, f"{linked} and {one} are one file")
        named = self.directory / "named.db"
        os.link(one, named)
        self.refused(named, one, f"{named} and {one} are one file")

    def test_a_copy_of_a_recording_is_not_a_second_recording(self):
        """Two files that hold one run. A copy is equal to the bit to what it was copied from, whatever that
        holds, so it is refused; two runs that hold the same numbers are two recordings."""
        one = self.recording(run="same")
        copy = self.directory / "copy.db"
        shutil.copyfile(one, copy)
        self.refused(one, copy, f"{one} and {copy} hold one run, same")
        again = self.recording(run="same")
        self.refused(again, one, f"{again} and {one} hold one run, same")
        status, printed, said = self.compare(one, self.recording(run="another"))
        self.assertEqual((status, said), (0, ""), printed)

    def test_one_recording_is_refused_before_anything_is_said_of_it(self):
        """Not after the two have been told and compared: nothing is printed."""
        one = self.recording()
        self.assertEqual(self.compare(one, one)[1], "")

    def test_a_recording_is_not_written(self):
        one, other = self.recording(), self.recording()
        before = [(path.read_bytes(), path.stat().st_mtime_ns) for path in (one, other)]
        self.compare(one, other)
        self.assertEqual(before, [(path.read_bytes(), path.stat().st_mtime_ns) for path in (one, other)])
        self.assertEqual(sorted(path.name for path in self.directory.iterdir()), [one.name, other.name])


if __name__ == "__main__":
    unittest.main()
