#!/usr/bin/env python3
"""What the configurator comparison keeps of a launch's records, on made-up output: no launch and no GPU."""
import pathlib
import tempfile
import unittest

import configurator_guard as guard

# What one launch prints, with the lines between its records.
LAUNCH = b"""\
HStream diagnostics: /state/hstream/diagnostics/run-1-hstream-cli-a

HSTREAM_TIMING scope=startup step=process ms=304.3

HSTREAM_TIMING scope=startup step=runtime-init ms=277.9

HSTREAM_STARTUP stage=assets message=Checking pretrained assets

HSTREAM_TIMING scope=startup step=assets ms=131.0

HSTREAM_STARTUP stage=configuration message=Loading game configuration and saved Left/Right video assignments

HSTREAM_TIMING scope=startup step=configuration ms=96.2

HSTREAM_STARTUP stage=stitching message=Discovering source chapters and validating saved stitching artifacts

HSTREAM_TIMING scope=startup step=optics ms=12.5

HSTREAM_TIMING scope=startup step=roles ms=20.4 detail=explicit

HSTREAM_TIMING scope=startup step=sync ms=0.1 detail=reused
Using 2 synchronized cameras
"""


def another(launch, changes):
    for old, new in changes:
        assert launch.count(old) == 1, old
        launch = launch.replace(old, new)
    return launch


def swapped(launch, first, second):
    lines = launch.split(b"\n")
    at, other = lines.index(first), lines.index(second)
    lines[at], lines[other] = lines[other], lines[at]
    return b"\n".join(lines)


# The same launch again: other times, another diagnostics directory.
REPEAT = another(
    LAUNCH,
    [
        (b"run-1-hstream-cli-a", b"run-2-hstream-cli-b"),
        (b"step=process ms=304.3", b"step=process ms=1220.5"),
        (b"step=runtime-init ms=277.9", b"step=runtime-init ms=3318.1"),
        (b"step=assets ms=131.0", b"step=assets ms=9.9"),
        (b"step=configuration ms=96.2", b"step=configuration ms=117.4"),
        (b"step=optics ms=12.5", b"step=optics ms=0.0"),
        (b"step=roles ms=20.4", b"step=roles ms=2831.7"),
        (b"step=sync ms=0.1", b"step=sync ms=331.0"),
    ],
)


class ProtocolTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def report(self, name, output):
        """What capture() keeps of a launch's output: its full log and its records."""
        report = self.directory / name
        report.mkdir()
        (report / "cli.log").write_bytes(output)
        guard.keep_protocol(report, output)
        return guard.compared(report)

    def test_records_keep_their_order_and_lose_only_a_time(self):
        self.assertEqual(
            guard.protocol_records(LAUNCH),
            [
                b"HSTREAM_TIMING scope=startup step=process\n",
                b"HSTREAM_TIMING scope=startup step=runtime-init\n",
                b"HSTREAM_STARTUP stage=assets message=Checking pretrained assets\n",
                b"HSTREAM_TIMING scope=startup step=assets\n",
                b"HSTREAM_STARTUP stage=configuration message=Loading game configuration and saved Left/Right video "
                b"assignments\n",
                b"HSTREAM_TIMING scope=startup step=configuration\n",
                b"HSTREAM_STARTUP stage=stitching message=Discovering source chapters and validating saved stitching "
                b"artifacts\n",
                b"HSTREAM_TIMING scope=startup step=optics\n",
                b"HSTREAM_TIMING scope=startup step=roles detail=explicit\n",
                b"HSTREAM_TIMING scope=startup step=sync detail=reused\n",
            ],
        )
        # Only a timing record's own milliseconds: the same text elsewhere is another record's bytes.
        other = b"HSTREAM_STARTUP stage=models message=step=tool ms=12.0\nHSTREAM_PROGRESS processed_ns=5 ms=7.5\n"
        self.assertEqual(b"".join(guard.protocol_records(other)), other)
        # A record at the end of the output without a line ending, and output with no record at all.
        self.assertEqual(
            guard.protocol_records(b"text\nHSTREAM_TIMING scope=calibration step=tool ms=32160.4 detail=nona"),
            [b"HSTREAM_TIMING scope=calibration step=tool detail=nona"],
        )
        self.assertEqual(guard.protocol_records(b"no record\n HSTREAM_TIMING scope=a step=b ms=1.0\n"), [])

    def test_two_launches_that_differ_in_their_times_agree(self):
        first = self.report("first", LAUNCH)
        again = self.report("again", REPEAT)
        self.assertEqual(sorted(first), ["protocol"])  # the full log, which keeps the times, is not compared
        self.assertEqual(guard.differences(first, again), [])
        self.assertNotIn(b" ms=", (self.directory / "again" / "protocol").read_bytes())
        self.assertIn(b"step=roles ms=2831.7 detail=explicit", (self.directory / "again" / "cli.log").read_bytes())

    def test_a_different_record_is_a_difference(self):
        first = self.report("first", LAUNCH)
        changed = {
            # A step the other launch did not time.
            "missing": another(REPEAT, [(b"HSTREAM_TIMING scope=startup step=optics ms=0.0\n", b"")]),
            # One more.
            "added": REPEAT + b"\nHSTREAM_TIMING scope=startup step=source-format ms=40.0\n",
            # The same steps in another order.
            "order": swapped(
                REPEAT,
                b"HSTREAM_TIMING scope=startup step=roles ms=2831.7 detail=explicit",
                b"HSTREAM_TIMING scope=startup step=sync ms=331.0 detail=reused",
            ),
            # Another answer to the same step: the cameras were synchronized again.
            "detail": another(REPEAT, [(b"detail=reused", b"detail=audio")]),
            "scope": another(REPEAT, [(b"scope=startup step=optics", b"scope=calibration step=optics")]),
            # A record that is not a timing record keeps every byte.
            "stage": another(REPEAT, [(b"stage=assets message=Checking", b"stage=assets message=Fetching")]),
        }
        for name, output in changed.items():
            with self.subTest(name):
                self.assertEqual(guard.differences(first, self.report(name, output)), ["protocol"])
        # Something one report holds and the other does not.
        extra = self.report("extra", REPEAT)
        (self.directory / "extra" / "exit").write_text("0\n")
        self.assertEqual(guard.differences(first, guard.compared(self.directory / "extra")), ["exit"])
        self.assertEqual(guard.differences(first, extra), [])


if __name__ == "__main__":
    unittest.main()
