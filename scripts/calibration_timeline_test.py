#!/usr/bin/env python3
import unittest

import calibration_timeline as timeline

UI_LOG = """\
23:59:50.000 stitching calibration clean command /opt/hstream/bin/hstream-cli -g game --clean
23:59:53.000 pipeline command /opt/hstream/bin/hstream-cli -g game
00:00:03.000 HSTREAM_CALIBRATION stage=input status=complete message=Captured synchronized frames from both cameras
00:00:04.000 HSTREAM_TIMING scope=calibration step=frame-write ms=1000.0 detail=left.png
00:00:05.500 HSTREAM_TIMING scope=calibration step=frame-write ms=1500.0 detail=right.png
00:00:10.000 HSTREAM_CALIBRATION stage=features status=started message=Looking for control points
00:00:12.000 HSTREAM_CALIBRATION stage=features status=complete message=Control points found
00:00:12.250 HSTREAM_TIMING scope=calibration step=tool ms=250.0 detail=autooptimiser
00:00:13.000 HSTREAM_CALIBRATION stage=optimizer status=complete message=Panorama alignment optimized
00:00:13.480 HSTREAM_CALIBRATION stage=projection status=complete message=Projection-aware canvas and crop are ready
00:00:13.500 HSTREAM_RINK_LEVELING status=ready directory-hex=2f
00:00:43.500 HSTREAM_RINK_LEVELING status=selected yaw=0 pitch=-30 roll=1
00:00:44.000 HSTREAM_PROJECTION_CROP status=ready directory-hex=2f
00:01:04.000 HSTREAM_PROJECTION_CROP status=selected auto=0 0.1 0.9 0.4 0.8
00:01:04.500 HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps and panorama preview
00:01:24.500 HSTREAM_CALIBRATION stage=canvas status=complete message=Stitch maps and panorama preview are ready
00:01:30.500 HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration is complete
00:01:33.500 HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted
00:01:34.000 GPU preview ready channel=stitched generation=2
00:01:40.000 GPU preview ready channel=stitched generation=3
"""


class TimelineTest(unittest.TestCase):
    def test_line_formats(self):
        self.assertEqual(timeline.parse_line("12:09:21.057 HSTREAM_X a=1"), (12 * 3600 + 9 * 60 + 21.057, "HSTREAM_X a=1"))
        # The desktop's diagnostics log: a runner line keeps the run log's own stamp in front of the text.
        self.assertEqual(
            timeline.parse_line(
                "1797091644392 tid=877077 runner-output 08:35:59.026 HSTREAM_CALIBRATION stage=input status=started"
            ),
            (1797091644.392, "08:35:59.026 HSTREAM_CALIBRATION stage=input status=started"),
        )
        # A capture of a desktop log keeps only the text behind the UI's own stamp.
        self.assertEqual(
            timeline.parse_line("1797093359.026 +   12.559 08:35:59.026 HSTREAM_CALIBRATION stage=input status=complete"),
            (1797093359.026, "HSTREAM_CALIBRATION stage=input status=complete"),
        )
        self.assertEqual(timeline.parse_line("1797092175.469 +   46.150 plain text"), (1797092175.469, "plain text"))
        self.assertIsNone(timeline.parse_line("no timestamp here"))
        # Whole epoch seconds are not a capture stamp: ten digits also begin other lines.
        self.assertIsNone(timeline.parse_line("1797092175 plain text"))

    def test_phases_cross_midnight_and_separate_dialogs(self):
        events = timeline.read_events(UI_LOG.splitlines())
        phases = timeline.build_phases(events)
        by_name = {phase["name"]: phase for phase in phases}
        self.assertAlmostEqual(by_name["clean helper process"]["seconds"], 3.0)
        self.assertAlmostEqual(by_name["start to captured or retained frames"]["seconds"], 10.0)
        self.assertAlmostEqual(by_name["write and tag calibration stills"]["seconds"], 7.0)
        self.assertAlmostEqual(by_name["projection"]["seconds"], 0.48)
        self.assertAlmostEqual(by_name["before the leveling dialog"]["seconds"], 0.02)
        self.assertAlmostEqual(by_name["leveling dialog"]["seconds"], 30.0)
        self.assertTrue(by_name["leveling dialog"]["wait"])
        self.assertAlmostEqual(by_name["crop dialog"]["seconds"], 20.0)
        self.assertAlmostEqual(by_name["maps, seam, panorama, publication"]["seconds"], 20.0)
        self.assertAlmostEqual(by_name["first stitched frame"]["seconds"], 0.5)
        # The second "preview ready" belongs to a later pipeline and bounds nothing.
        self.assertEqual(sum(1 for phase in phases if phase["name"] == "first stitched frame"), 1)
        machine = sum(phase["seconds"] for phase in phases if not phase["wait"])
        waited = sum(phase["seconds"] for phase in phases if phase["wait"])
        self.assertAlmostEqual(waited, 50.0)
        self.assertAlmostEqual(machine + waited, 104.0)
        self.assertAlmostEqual(phases[-1]["end"], 104.0)

    def test_steps(self):
        events = timeline.read_events(UI_LOG.splitlines())
        steps = timeline.collect_steps(events)
        self.assertEqual([step["step"] for step in steps], ["frame-write", "frame-write", "tool"])
        self.assertAlmostEqual(steps[0]["start"], 13.0)  # ends 14 s after the first record, took 1 s
        self.assertEqual(steps[2]["detail"], "autooptimiser")
        totals = timeline.summarize_steps(steps)
        self.assertEqual(totals[("calibration", "frame-write")]["count"], 2)
        self.assertAlmostEqual(totals[("calibration", "frame-write")]["seconds"], 2.5)
        self.assertAlmostEqual(totals[("calibration", "frame-write")]["longest"], 1.5)
        text = timeline.render(timeline.build_phases(events), steps, True)
        self.assertIn("machine time 54.0 s, dialogs 50.0 s, total 104.0 s", text)
        self.assertIn("calibration/frame-write left.png", text)
        self.assertNotIn(" \n", text)
        # Bookkeeping between two records is counted but not listed.
        self.assertNotIn("before the leveling dialog", text)
        self.assertIn("  projection", text)

    def test_runs_without_dialogs_name_the_projection_step(self):
        lines = [
            "1797095129.000 HSTREAM_CALIBRATION stage=input status=complete message=Captured",
            "1797095170.000 HSTREAM_CALIBRATION stage=features status=started message=Looking",
            "1797095176.000 HSTREAM_CALIBRATION stage=features status=complete message=Found",
            "1797095177.000 HSTREAM_CALIBRATION stage=optimizer status=complete message=Optimized",
            "1797095177.250 HSTREAM_CALIBRATION stage=projection status=complete message=Ready",
            "1797095177.250 HSTREAM_CALIBRATION stage=canvas status=started message=Building",
            "1797095230.250 HSTREAM_CALIBRATION stage=canvas status=complete message=Ready",
        ]
        events = timeline.read_events(lines)
        phases = timeline.build_phases(events)
        self.assertEqual(
            [phase["name"] for phase in phases if phase["seconds"] >= timeline.MINIMUM_PHASE_SECONDS],
            [
                "write and tag calibration stills",
                "load stills and match features",
                "Hugin project and optimizer",
                "projection",
                "maps, seam, panorama, publication",
            ],
        )
        self.assertFalse(timeline.incomplete(events))

    def test_cli_diagnostics_log_is_called_out(self):
        # hstream-cli's own events.log: the stitcher's records, none of the library's.
        lines = [
            "1797091644392 tid=877077 stdout HSTREAM_CALIBRATION stage=input status=complete message=Captured",
            "1797091757000 tid=877077 stdout HSTREAM_CALIBRATION stage=calibration status=complete message=Done",
            "1797091757600 tid=876804 stdout HSTREAM_CALIBRATION stage=playback-restart status=complete message=Restarted",
        ]
        events = timeline.read_events(lines)
        self.assertTrue(timeline.incomplete(events))
        text = timeline.render(timeline.build_phases(events), timeline.collect_steps(events), False, True)
        self.assertTrue(text.startswith("This log reports a finished calibration but none of its feature or canvas"))

    def test_empty_log(self):
        self.assertEqual(timeline.render([], [], False), "No calibration records found.")


if __name__ == "__main__":
    unittest.main()
