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

# The dialog rows of a desktop run log: each dialog's own steps and calibration applying each answer.
DIALOG_LOG = """\
10:00:00.000 pipeline command /opt/hstream/bin/hstream-cli -g game
10:00:10.000 HSTREAM_CALIBRATION stage=projection status=complete message=Projection-aware canvas and crop are ready
10:00:10.000 HSTREAM_TIMING scope=calibration step=tool ms=210.0 detail=pano_modify
10:00:10.000 HSTREAM_RINK_LEVELING status=ready directory-hex=2f
10:00:10.400 HSTREAM_TIMING scope=dialog step=leveling-open ms=400.0
10:00:15.000 HSTREAM_TIMING scope=dialog step=leveling-preview ms=2500.0 detail=hard
10:00:20.100 HSTREAM_TIMING scope=dialog step=leveling-accept ms=100.0
10:00:20.300 HSTREAM_TIMING scope=calibration step=prompt-apply ms=150.0 detail=leveling
10:00:20.300 HSTREAM_RINK_LEVELING status=selected yaw=0 pitch=-30 roll=1
10:00:20.800 HSTREAM_TIMING scope=calibration step=tool ms=450.0 detail=pano_modify
10:00:20.800 HSTREAM_PROJECTION_CROP status=ready directory-hex=2f
10:00:21.100 HSTREAM_TIMING scope=dialog step=crop-open ms=300.0
10:00:21.200 HSTREAM_TIMING scope=dialog step=crop-accept ms=80.0
10:00:21.350 HSTREAM_TIMING scope=calibration step=prompt-apply ms=120.0 detail=crop
10:00:21.350 HSTREAM_PROJECTION_CROP status=selected auto=0 0.1 0.9 0.4 0.8
10:00:21.400 HSTREAM_TIMING scope=dialog step=crop-preview ms=590.0 detail=hard
10:00:21.800 HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps and panorama preview
10:01:00.000 scoreboard selector opened
10:01:30.000 scoreboard selection complete
"""

# A desktop run log of a Program run whose calibration only lacked its rink mask.
MASK_ONLY_RUN_LOG = """\
07:30:46.000 archive job log: /output/game/runs/1/telemetry.hstream-run-ui-1.log
07:30:48.000 pipeline command /opt/hstream/bin/hstream-cli -g game
07:31:04.000 HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing the rink mask from 00:59:59
07:31:14.000 HSTREAM_CALIBRATION stage=rink-mask status=started message=Looking for the ice surface
07:31:52.000 HSTREAM_CALIBRATION stage=rink-mask status=complete message=Rink mask is ready
07:31:54.000 HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration is complete
07:32:05.000 HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted
07:32:06.000 GPU preview ready channel=program generation=2
"""

# The desktop's diagnostics log of one session: ten idle minutes, a calibration
# that is stopped before its first frame, then a second Play.
SESSION_LOG = """\
1797100000000 tid=10 qt HStream diagnostics: /state/hstream/diagnostics/run-1-hstream-ui-a
1797100001000 tid=10 ui-log 10:00:01.000 game selected game
1797100600000 tid=10 ui-log 10:10:00.000 cleaning stitching calibration artifacts in /games/game
1797100600100 tid=10 ui-log 10:10:00.100 stitching calibration clean command /opt/hstream/bin/hstream-cli -g game --clean
1797100602100 tid=10 ui-log 10:10:02.100 stitching calibration clean complete; removed 9 calibration state key(s)
1797100602600 tid=10 ui-log 10:10:02.600 stitching calibration clean command /opt/hstream/bin/hstream-cli -g game --clean-from-control-points
1797100603600 tid=10 ui-log 10:10:03.600 pipeline command /opt/hstream/bin/hstream-cli -g game
1797100611600 tid=10 runner-output 10:10:11.600 HSTREAM_CALIBRATION stage=input status=complete message=Retained
1797100612000 tid=10 runner-output 10:10:12.000 HSTREAM_CALIBRATION stage=features status=started message=Looking
1797100614000 tid=10 runner-output 10:10:14.000 HSTREAM_TIMING scope=calibration step=feature-load ms=1500.0 detail=pair 0
1797100622000 tid=10 runner-output 10:10:22.000 HSTREAM_CALIBRATION stage=features status=complete message=Found
1797100630000 tid=10 ui-log 10:10:30.000 playback seek failed because the pipeline command could not be written
1797100631000 tid=10 ui-log 10:10:31.000 pipeline finished exit=0 status=normal
1797100700000 tid=10 ui-log 10:11:40.000 archive job log: /output/game/runs/2/telemetry.hstream-run-ui-2.log
1797100701000 tid=10 ui-log 10:11:41.000 pipeline command /opt/hstream/bin/hstream-cli -g game
1797100710000 tid=10 runner-output 10:11:50.000 HSTREAM_TIMING scope=stitcher step=load-snapshot ms=7000.0
1797100711000 tid=10 runner-output 10:11:51.000 HSTREAM_CALIBRATION stage=calibration status=complete message=Complete
1797100712000 tid=10 ui-log 10:11:52.000 GPU preview ready channel=stitched generation=2
"""


# A desktop that invalidates in process: Clean, then Play, then the CLI's
# startup and restart records. The CLI prints its process record once its
# options have parsed, with the record of the stage that follows it.
IN_PROCESS_LOG = """\
10:00:00.000 cleaning stitching calibration artifacts in /games/game
10:00:00.010 stitching calibration invalidation manual
10:00:00.250 HSTREAM_TIMING scope=calibration step=invalidate ms=240.0 detail=manual 14 files
10:00:00.290 stitching calibration clean complete; removed 9 calibration state key(s)
10:00:00.480 loaded 1 saved camera controls
10:00:00.700 stitching calibration required: saved calibration status=missing
10:00:00.900 rebuilding stitching from the retained frame selection and synchronization
10:00:00.910 stitching calibration invalidation control-points owner=83407d25
10:00:00.960 HSTREAM_TIMING scope=calibration step=invalidate ms=50.0 detail=control-points 0 files
10:00:01.010 pipeline command /opt/hstream/bin/hstream-cli -g game
10:00:01.450 HSTREAM_TIMING scope=startup step=process ms=250.0
10:00:01.450 HSTREAM_TIMING scope=startup step=runtime-init ms=150.0
10:00:01.550 HSTREAM_TIMING scope=startup step=assets ms=100.0
10:00:01.650 HSTREAM_TIMING scope=startup step=configuration ms=100.0
10:00:01.700 HSTREAM_TIMING scope=startup step=roles ms=20.0 detail=reused
10:00:01.900 HSTREAM_TIMING scope=startup step=sync ms=200.0 detail=audio
10:00:02.000 HSTREAM_TIMING scope=startup step=stitching ms=350.0
10:00:02.100 HSTREAM_TIMING scope=startup step=pipeline ms=100.0
10:00:02.600 HSTREAM_TIMING scope=startup step=video ms=500.0
10:00:02.610 HSTREAM_TIMING scope=startup step=decoding ms=10.0
10:00:03.010 HSTREAM_TIMING scope=startup step=first-batch ms=400.0
10:00:03.010 HSTREAM_CALIBRATION stage=input status=complete message=Retained calibration frames are ready
10:00:20.010 HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration is complete
10:00:20.300 HSTREAM_TIMING scope=calibration step=completion ms=290.0
10:00:20.310 HSTREAM_TIMING scope=calibration step=restart-pause ms=10.0
10:00:21.350 HSTREAM_TIMING scope=calibration step=restart-destroy ms=1040.0
10:00:23.150 HSTREAM_TIMING scope=calibration step=restart-create ms=1800.0
10:00:23.320 HSTREAM_TIMING scope=calibration step=restart-preroll ms=170.0
10:00:23.320 HSTREAM_TIMING scope=calibration step=restart ms=3310.0 detail=rebuild
10:00:23.320 HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted
10:00:23.730 GPU preview ready channel=stitched generation=2
10:05:00.000 stitching calibration invalidation manual
10:05:00.200 HSTREAM_TIMING scope=calibration step=invalidate ms=200.0 detail=manual 14 files
"""


class TimelineTest(unittest.TestCase):
    def test_line_formats(self):
        self.assertEqual(timeline.parse_line("12:09:21.057 HSTREAM_X a=1"), (12 * 3600 + 9 * 60 + 21.057, "HSTREAM_X a=1"))
        # The desktop's diagnostics log and a capture of a desktop log: the UI's own stamp is not the message.
        self.assertEqual(
            timeline.parse_line(
                "1797091644392 tid=877077 runner-output 08:35:59.026 HSTREAM_CALIBRATION stage=input status=started"
            ),
            (1797091644.392, "HSTREAM_CALIBRATION stage=input status=started"),
        )
        self.assertEqual(
            timeline.parse_line("1797093359.026 +   12.559 08:35:59.026 HSTREAM_CALIBRATION stage=input status=complete"),
            (1797093359.026, "HSTREAM_CALIBRATION stage=input status=complete"),
        )
        # hstream-cli's own diagnostics log has no such stamp.
        self.assertEqual(
            timeline.parse_line("1797091644392 tid=877077 stdout HSTREAM_CALIBRATION stage=input status=started"),
            (1797091644.392, "HSTREAM_CALIBRATION stage=input status=started"),
        )
        self.assertEqual(timeline.parse_line("1797092175.469 +   46.150 plain text"), (1797092175.469, "plain text"))
        self.assertIsNone(timeline.parse_line("no timestamp here"))
        # Whole epoch seconds are not a capture stamp: ten digits also begin other lines.
        self.assertIsNone(timeline.parse_line("1797092175 plain text"))

    def test_phases_cross_midnight_and_separate_dialogs(self):
        events, notes = timeline.read_log(UI_LOG.splitlines())
        self.assertEqual(notes, [])
        phases = timeline.build_phases(events)
        by_name = {phase["name"]: phase for phase in phases}
        # This Play's first line is its cleanup's: the helper's command line.
        self.assertAlmostEqual(by_name["Play's cleanup and launch"]["seconds"], 3.0)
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
        self.assertIn("machine time 54.0 s, operator 50.0 s, total 104.0 s", text)
        self.assertIn("calibration/frame-write left.png", text)
        self.assertNotIn(" \n", text)
        # Bookkeeping between two records is counted but not listed.
        self.assertNotIn("before the leveling dialog", text)
        self.assertIn("  projection", text)

    def test_dialog_rows_show_what_was_timed_inside_them(self):
        events, _ = timeline.read_log(DIALOG_LOG.splitlines())
        phases = timeline.build_phases(events)
        steps = timeline.collect_steps(events)
        rows = {phase["name"]: phase for phase in phases}
        # The dialog's own steps and the answer being applied. Not the tool that ended as the dialog opened, and not
        # a render that only ended after the answer.
        self.assertEqual(
            [step["step"] for step in timeline.timed_in_dialog(rows["leveling dialog"], steps)],
            ["leveling-open", "leveling-preview", "leveling-accept", "prompt-apply"],
        )
        self.assertEqual(
            [(step["step"], step["detail"]) for step in timeline.timed_in_dialog(rows["crop dialog"], steps)],
            [("crop-open", ""), ("crop-accept", ""), ("prompt-apply", "crop")],
        )
        self.assertEqual(timeline.timed_in_dialog(rows["scoreboard dialog"], steps), [])
        text = timeline.render(phases, steps, False).splitlines()
        leveling = next(index for index, line in enumerate(text) if "leveling dialog" in line)
        self.assertEqual(text[leveling], "    10.0      10.3  leveling dialog                 (operator)")
        self.assertEqual(
            text[leveling + 1],
            "               3.1    timed: leveling-open 0.40, leveling-preview 2.50, leveling-accept 0.10, "
            "prompt-apply 0.15",
        )
        crop = next(index for index, line in enumerate(text) if "crop dialog" in line)
        self.assertEqual(text[crop + 1], "               0.5    timed: crop-open 0.30, crop-accept 0.08, prompt-apply 0.12")
        # A dialog without records, and every row that is not a dialog, gets no such line.
        self.assertEqual(sum(1 for line in text if "timed:" in line), 2)
        # The totals do not change: the rows stay the operator's, as the last line says.
        self.assertIn("machine time 49.2 s, operator 40.8 s, total 90.0 s", text)
        self.assertFalse(any(line != line.rstrip() for line in text))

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
        # A capture of the CLI has no line that opens a run: it is one, from its first line.
        events, notes = timeline.read_log(lines)
        self.assertEqual(notes, [])
        self.assertEqual(len(events), len(lines))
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

    def test_cli_diagnostics_log_is_called_out(self):
        # hstream-cli's own events.log: the stitcher's and the application's records, none of the library's.
        # A Program run's has the mask records too, so only the layout of its lines tells it apart.
        lines = [
            "1797091644392 tid=877077 stdout HSTREAM_CALIBRATION stage=input status=complete message=Captured",
            "1797091700000 tid=876804 stdout HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing",
            "1797091750000 tid=876804 stdout HSTREAM_CALIBRATION stage=rink-mask status=complete message=Ready",
            "1797091757000 tid=877077 stdout HSTREAM_CALIBRATION stage=calibration status=complete message=Done",
            "1797091757600 tid=876804 stdout HSTREAM_CALIBRATION stage=playback-restart status=complete message=Restarted",
        ]
        events, notes = timeline.read_log(lines)
        self.assertEqual(notes, [timeline.CLI_EVENTS_NOTE])
        text = timeline.render(timeline.build_phases(events), timeline.collect_steps(events), False, notes)
        self.assertTrue(text.startswith("This is hstream-cli's own diagnostics events.log"))
        self.assertIn("up to calibration complete", text)
        # One line of that layout is enough: the clean helper's log is a single stderr line.
        _, notes = timeline.read_log(["1797099951767 tid=1166240 stderr HStream diagnostics: /var/tmp/run-1"])
        self.assertEqual(notes, [timeline.CLI_EVENTS_NOTE])

    def test_mask_only_run_is_not_called_out(self):
        # A finished calibration without a feature or canvas record is what a mask-only Program run prints.
        events, notes = timeline.read_log(MASK_ONLY_RUN_LOG.splitlines())
        self.assertEqual(notes, [])
        phases = timeline.build_phases(events)
        self.assertEqual(
            [phase["name"] for phase in phases],
            [
                "Play up to the pipeline launch",  # nothing was invalidated
                "load stitcher, tear down, configure mask pass",
                "mask graph to its frame",
                "mask input capture, rink model, publication",
                "up to calibration complete",
                "tear down and rebuild for playback",
                "first Program frame",
            ],
        )
        # The run log opens at Play, so what the UI does before it starts the pipeline is counted.
        self.assertAlmostEqual(phases[0]["seconds"], 2.0)
        self.assertAlmostEqual(phases[-1]["end"], 80.0)
        # The same records in a capture of the CLI and in the desktop's own diagnostics log are not called out either.
        capture = [f"1797100000.000 {line[13:]}" for line in MASK_ONLY_RUN_LOG.splitlines()[2:]]
        self.assertEqual(timeline.read_log(capture)[1], [])
        session = [f"1797100000000 tid=10 runner-output {line}" for line in MASK_ONLY_RUN_LOG.splitlines()]
        self.assertEqual(timeline.read_log(session)[1], [])

    def test_session_log_starts_at_its_run_and_reports_the_others(self):
        events, notes = timeline.read_log(SESSION_LOG.splitlines())
        # Where each run opens, by line and by the desktop's own clock.
        self.assertEqual(
            notes,
            [
                "This log holds 2 runs and run 1 is shown. Read another with --run N:",
                "  run 1: line 4, 10:10:00.100",
                "  run 2: line 14, 10:11:40.000",
            ],
        )
        # The clock starts at the first clean command, not at the session's first line ten minutes earlier.
        self.assertTrue(events[0][1].startswith("stitching calibration clean command "))
        phases = timeline.build_phases(events)
        self.assertEqual(
            [(phase["name"], round(phase["seconds"], 3), phase["wait"]) for phase in phases],
            [
                ("Clean Stitching", 2.0, False),  # the Clean click, up to its last line
                ("between Clean and Play", 0.5, True),  # the operator's
                ("Play's cleanup and launch", 1.0, False),
                ("start to captured or retained frames", 8.0, False),
                ("write and tag calibration stills", 0.4, False),
                ("load stills and match features", 10.0, False),
            ],
        )
        self.assertAlmostEqual(phases[-1]["end"], 21.9, places=3)
        # Nothing of the second run is joined to the first: neither its boundaries nor its timed steps.
        steps = timeline.collect_steps(events)
        self.assertEqual([step["step"] for step in steps], ["feature-load"])
        self.assertAlmostEqual(steps[0]["start"], 12.4, places=3)
        text = timeline.render(phases, steps, False, notes)
        # The pause between Clean and Play is not machine time.
        self.assertIn("machine time 21.4 s, operator 0.5 s, total 21.9 s", text)
        self.assertRegex(text, r"0\.5  between Clean and Play\s+\(operator\)")
        self.assertNotIn("first stitched frame", text)
        self.assertNotIn("up to calibration complete", text)
        # The second run, by number.
        events, notes = timeline.read_log(SESSION_LOG.splitlines(), run=2)
        self.assertEqual(notes[0], "This log holds 2 runs and run 2 is shown. Read another with --run N:")
        self.assertTrue(events[0][1].startswith("archive job log: "))
        self.assertEqual(
            [(phase["name"], round(phase["seconds"], 3)) for phase in timeline.build_phases(events)],
            [
                ("Play up to the pipeline launch", 1.0),
                ("up to calibration complete", 10.0),
                ("first stitched frame", 1.0),
            ],
        )
        self.assertEqual([step["step"] for step in timeline.collect_steps(events)], ["load-snapshot"])
        with self.assertRaisesRegex(ValueError, "holds 2 runs; there is no run 3"):
            timeline.read_log(SESSION_LOG.splitlines(), run=3)
        with self.assertRaisesRegex(ValueError, "holds 1 run; there is no run 0"):
            timeline.read_log(UI_LOG.splitlines(), run=0)

    def test_in_process_invalidation_bounds_a_run_and_startup_steps_are_listed(self):
        events, notes = timeline.read_log(IN_PROCESS_LOG.splitlines())
        # The Clean five minutes later is another run.
        self.assertEqual(notes[0], timeline.SEVERAL_RUNS_NOTE.format(count=2, shown=1))
        self.assertEqual(notes[1:], ["  run 1: line 2, 10:00:00.010", "  run 2: line 32, 10:05:00.000"])
        # The clock starts where the desktop begins to invalidate, as it did at the helper's command line.
        self.assertEqual(events[0][1], "stitching calibration invalidation manual")
        phases = timeline.build_phases(events)
        self.assertEqual(
            [(phase["name"], round(phase["seconds"], 3), phase["wait"]) for phase in phases],
            [
                ("Clean Stitching", 0.28, False),
                # Up to the first line Play logs, which here is not one that opens a run.
                ("between Clean and Play", 0.41, True),
                ("Play before its cleanup", 0.21, False),
                ("Play's cleanup and launch", 0.1, False),
                ("start to captured or retained frames", 2.0, False),
                ("up to calibration complete", 17.0, False),
                ("tear down and rebuild for playback", 3.31, False),
                ("first stitched frame", 0.41, False),
            ],
        )
        steps = timeline.collect_steps(events)
        totals = timeline.summarize_steps(steps)
        self.assertEqual(totals[("calibration", "invalidate")]["count"], 2)
        self.assertAlmostEqual(totals[("calibration", "invalidate")]["seconds"], 0.29)
        self.assertAlmostEqual(totals[("startup", "first-batch")]["seconds"], 0.4)
        self.assertAlmostEqual(totals[("calibration", "restart")]["seconds"], 3.31)
        # A record's time in the log is its end, but for the process record: it ended where runtime-init began,
        # 0.15 s before the line the two share. The process began 0.04 s after the launch.
        process = next(step for step in steps if step["step"] == "process")
        self.assertAlmostEqual(process["start"], 1.04, places=3)
        self.assertAlmostEqual(process["end"], 1.29, places=3)
        self.assertEqual(
            [step["step"] for step in sorted(steps, key=lambda step: step["start"])][2:5],
            ["process", "runtime-init", "assets"],
        )
        text = timeline.render(phases, steps, True, notes)
        for line in (
            "startup/process",
            "startup/runtime-init",
            "startup/roles reused",
            "startup/sync audio",
            "startup/first-batch",
            "calibration/invalidate manual 14 files",
            "calibration/invalidate control-points 0 files",
            "calibration/restart-destroy",
            "calibration/restart rebuild",
        ):
            self.assertIn(line, text)
        self.assertIn("machine time 23.3 s, operator 0.4 s, total 23.7 s", text)
        self.assertIn("    0.00      0.24  calibration/invalidate manual 14 files", text)

    def test_the_process_record_ends_where_runtime_init_begins(self):
        launch = "10:00:00.000 pipeline command /opt/hstream/bin/hstream-cli -g game"
        runtime_init = "10:00:01.500 HSTREAM_TIMING scope=startup step=runtime-init ms=1000.0"
        # Printed with runtime-init's record, a second after the time it measures ended.
        held = [launch, "10:00:01.500 HSTREAM_TIMING scope=startup step=process ms=400.0", runtime_init]
        # A CLI that printed it where that time ended: the same placement, from either line.
        at_once = [launch, "10:00:00.500 HSTREAM_TIMING scope=startup step=process ms=400.0", runtime_init]
        for lines in (held, at_once):
            process, stage = timeline.collect_steps(timeline.read_log(lines)[0])
            self.assertEqual((process["step"], stage["step"]), ("process", "runtime-init"))
            self.assertAlmostEqual(process["start"], 0.1, places=3)
            self.assertAlmostEqual(process["end"], 0.5, places=3)
            self.assertAlmostEqual(stage["start"], 0.5, places=3)
            self.assertAlmostEqual(process["seconds"], 0.4, places=3)
        self.assertIn(
            "    0.10      0.40  startup/process\n    0.50      1.00  startup/runtime-init",
            timeline.render([], timeline.collect_steps(timeline.read_log(held)[0]), True),
        )
        # A process record with no runtime-init after it is placed by its own line: a CLI that printed the record
        # at once left one when a launch ended early. The next launch's record is placed by its own runtime-init.
        twice = [
            launch,
            "10:00:00.500 HSTREAM_TIMING scope=startup step=process ms=400.0",
            "10:00:10.000 pipeline command /opt/hstream/bin/hstream-cli -g game",
            "10:00:12.000 HSTREAM_TIMING scope=startup step=process ms=300.0",
            "10:00:12.000 HSTREAM_TIMING scope=startup step=runtime-init ms=1500.0",
        ]
        steps = timeline.collect_steps(timeline.read_events(twice))
        self.assertEqual(
            [(step["step"], round(step["start"], 3), round(step["end"], 3)) for step in steps],
            [("process", 0.1, 0.5), ("process", 10.2, 10.5), ("runtime-init", 10.5, 12.0)],
        )

    def test_a_helper_log_reads_like_an_in_process_one(self):
        # A desktop that ran `hstream-cli --clean` printed the helper's command line where the invalidation line is.
        helper = [
            "10:00:00.000 archive job log: /output/game/runs/1/telemetry.hstream-run-ui-1.log",
            "10:00:00.200 stitching calibration clean command /opt/hstream/bin/hstream-cli -g game --clean",
            "10:00:03.400 pipeline command /opt/hstream/bin/hstream-cli -g game",
        ]
        in_process = [
            "10:00:00.000 archive job log: /output/game/runs/1/telemetry.hstream-run-ui-1.log",
            "10:00:00.200 stitching calibration invalidation all owner=83407d25",
            "10:00:00.250 HSTREAM_TIMING scope=calibration step=invalidate ms=50.0 detail=all 14 files",
            "10:00:00.300 pipeline command /opt/hstream/bin/hstream-cli -g game",
        ]
        for lines, cleanup in ((helper, 3.2), (in_process, 0.1)):
            phases = timeline.build_phases(timeline.read_log(lines)[0])
            self.assertEqual(
                [(phase["name"], round(phase["seconds"], 3)) for phase in phases],
                [("Play before its cleanup", 0.2), ("Play's cleanup and launch", cleanup)],
            )
        # A Clean with no Play after it, and two Cleans before one Play.
        clean = [
            "10:00:00.000 stitching calibration invalidation manual",
            "10:00:00.300 stitching calibration clean complete; removed 9 calibration state key(s)",
        ]
        phases = timeline.build_phases(timeline.read_log(clean)[0])
        self.assertEqual([(phase["name"], round(phase["seconds"], 3)) for phase in phases], [("Clean Stitching", 0.3)])
        twice = clean + [
            "10:00:10.000 stitching calibration invalidation manual",
            "10:00:10.200 stitching calibration clean complete; removed 0 calibration state key(s)",
            "10:00:15.200 pipeline command /opt/hstream/bin/hstream-cli -g game",
        ]
        phases = timeline.build_phases(timeline.read_log(twice)[0])
        self.assertEqual(
            [(phase["name"], round(phase["seconds"], 3), phase["wait"]) for phase in phases],
            [
                ("Clean Stitching", 0.3, False),
                ("between Clean and Play", 9.7, True),  # the second Clean opens what could be a Play
                ("Clean Stitching", 0.2, False),
                ("between Clean and Play", 5.0, True),  # a Play that logged nothing before its pipeline command
            ],
        )

    def test_runs_are_split_at_the_lines_that_open_them(self):
        events = timeline.read_events(SESSION_LOG.splitlines())
        runs = timeline.split_runs(events)
        self.assertEqual(len(runs), 2)
        # A message that only mentions the pipeline command opens nothing.
        self.assertEqual(runs[0][-1][1], "pipeline finished exit=0 status=normal")
        self.assertTrue(runs[1][0][1].startswith("archive job log: "))
        self.assertEqual(len(runs[0]) + len(runs[1]), len(events) - 3)  # the session's lines before its first run
        # A second Play without a run log of its own starts at its pipeline command.
        again = events + [(events[-1][0] + 60.0, "pipeline command /opt/hstream/bin/hstream-cli -g game")]
        self.assertEqual([len(run) for run in timeline.split_runs(again)], [len(runs[0]), len(runs[1]), 1])
        # A Clean after a run belongs to the next one.
        cleaned = events + [(events[-1][0] + 60.0, "stitching calibration clean command /opt/hstream/bin/hstream-cli")]
        self.assertEqual(len(timeline.split_runs(cleaned)), 3)
        invalidated = events + [(events[-1][0] + 60.0, "stitching calibration invalidation manual")]
        self.assertEqual(len(timeline.split_runs(invalidated)), 3)
        # The desktop's report of a failed invalidation opens nothing.
        failed = events + [(events[-1][0] + 60.0, "stitching calibration could not be invalidated: INTERNAL: no")]
        self.assertEqual(len(timeline.split_runs(failed)), 2)
        self.assertEqual(timeline.split_runs([]), [[]])

    def test_stills_written_after_matching_are_their_own_phase(self):
        log = """\
10:00:00.000 HSTREAM_CALIBRATION stage=input status=complete message=Captured synchronized frames from both cameras
10:00:00.100 HSTREAM_CALIBRATION stage=features status=started message=Looking for control points
10:00:01.100 HSTREAM_CALIBRATION stage=features status=complete message=Control points found
10:00:01.100 HSTREAM_CALIBRATION stage=optimizer status=started message=Saving the camera frames and capture metadata the panorama optimizer reads
10:00:02.300 HSTREAM_TIMING scope=calibration step=frame-encode ms=1200.0 detail=left_0001.png
10:00:03.000 HSTREAM_TIMING scope=calibration step=frame-exif-write ms=700.0 detail=left_0001.png
10:00:03.100 HSTREAM_CALIBRATION stage=optimizer status=started message=Preparing and running panorama optimizer (autooptimiser)
10:00:04.000 HSTREAM_CALIBRATION stage=optimizer status=complete message=Panorama alignment optimized
"""
        phases = timeline.build_phases(timeline.read_events(log.splitlines()))
        by_name = {phase["name"]: phase for phase in phases}
        self.assertAlmostEqual(by_name["write and tag calibration stills"]["seconds"], 0.1)
        self.assertAlmostEqual(by_name["load stills and match features"]["seconds"], 1.0)
        self.assertAlmostEqual(by_name["write and tag the solve's stills"]["seconds"], 2.0)
        self.assertAlmostEqual(by_name["Hugin project and optimizer"]["seconds"], 0.9)

    def test_empty_log(self):
        self.assertEqual(timeline.render([], [], False), "No calibration records found.")
        self.assertEqual(timeline.read_log([]), ([], []))


if __name__ == "__main__":
    unittest.main()
