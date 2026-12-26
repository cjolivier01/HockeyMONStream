#!/usr/bin/env python3
"""The session comparison on made-up and recorded output and against a stand-in application: no GPU, no hstream-cli.

docs/session-comparison.md describes the tool. The cases here are in five groups: what a session file and the
table may say, what the normal form keeps of a recording, where a comparison says two recordings differ, the
recordings of the real application that are kept beside this test, and the recorder against
session_comparison_testdata/stand_in_cli.py.
"""
import contextlib
import io
import json
import os
import pathlib
import signal
import stat
import sys
import tempfile
import textwrap
import time
import unittest

import yaml

import session_comparison as sessions

HERE = pathlib.Path(__file__).absolute().parent
DATA = HERE / "session_comparison_testdata"
TABLE = sessions.load_table()


def recording(printed="", name="made-up", steps=(("exit within 60 s", "ended"),), end="status 0", **more):
    """A recording as `record` leaves it, from what a case wants to say about it."""
    value = {
        "format": 1,
        "session": {"name": name, "sha256": "0" * 64, "description": ""},
        "lines": [],
        "steps": [{"step": step, "outcome": outcome} for step, outcome in steps],
        "end": end,
        "roots": {},
        "per_run": {},
        "window_ids": {},
        "game": [],
        "output": [],
    }
    value.update(more)
    return value, textwrap.dedent(printed)


def form(printed="", **more):
    return sessions.normal_form(*recording(printed, **more), TABLE)


def lane(printed, name=sessions.MAIN, **more):
    """The lines of one lane of the normal form of what was printed."""
    return form(printed, **more).sections.get("lane " + name, [])


# --- What a session file and the table may say -----------------------------------------------------------------------


class Files(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def session(self, text):
        path = self.directory / "case.yaml"
        path.write_text(textwrap.dedent(text))
        return sessions.load_session(path)

    def refused(self, text, said):
        with self.assertRaises(sessions.Refused) as refusal:
            self.session(text)
        self.assertIn(said, str(refusal.exception))


class SessionFile(Files):
    GOOD = """\
        description: A case.
        launch:
          desktop: true
          arguments: ["-g", "{game}"]
          environment: {NAME: value}
        steps:
          - wait: 'Pipeline running$'
            within: 5
          - send: "p"
          - signal: INT
          - idle: 0.5
          - remove: GX010106.MP4
          - close: stdin
          - exit: 10
        """

    def test_a_session_is_read_with_its_steps_in_order(self):
        session = self.session(self.GOOD)
        self.assertEqual(session["name"], "case")
        self.assertTrue(session["desktop"])
        self.assertEqual(session["arguments"], ["-g", "{game}"])
        self.assertEqual([step["kind"] for step in session["steps"]],
                         ["wait", "send", "signal", "idle", "remove", "close", "exit"])
        self.assertEqual(len(session["sha256"]), 64)

    def test_every_session_in_the_repository_is_read(self):
        found = sorted((HERE / "sessions").glob("*.yaml"))
        self.assertGreaterEqual(len(found), 10)
        for path in found:
            with self.subTest(session=path.name):
                session = sessions.load_session(path)
                self.assertTrue(session["description"], "a session says what it is for")
                # Nothing waits without a deadline, and the application's end is waited for.
                self.assertEqual(session["steps"][-1]["kind"], "exit")
                for step in session["steps"]:
                    if step["kind"] == "wait":
                        self.assertGreater(step["within"], 0)

    def test_a_wait_has_a_deadline(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - wait: 'x'\n  - exit: 1\n", "a deadline")

    def test_a_wait_is_a_pattern_that_compiles(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - wait: '('\n    within: 1\n  - exit: 1\n", "step 1")

    def test_a_session_ends_with_its_one_exit(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - send: q\n", "ends with its one exit")
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\n  - exit: 1\n", "ends with its one exit")

    def test_an_unknown_step_or_key_is_refused(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - sleep: 1\n  - exit: 1\n", "a step is one of")
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\ntimeout: 3\n", "unknown key timeout")
        self.refused("launch: {arguments: [], shell: true}\nsteps:\n  - exit: 1\n", "unknown key shell")
        self.refused("launch: {arguments: []}\nsteps:\n  - send: q\n    within: 3\n  - exit: 1\n", "unknown key within")

    def test_a_signal_is_one_the_desktop_sends(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - signal: KILL\n  - exit: 1\n", "signal is one of")

    def test_remove_names_a_chapter_and_no_path(self):
        self.refused("launch: {arguments: []}\nsteps:\n  - remove: ../state\n  - exit: 1\n", "name of a chapter")

    def test_a_sessions_own_line_rule_is_read_as_the_tables_are(self):
        good = "launch: {arguments: []}\nlines:\n  - {match: '^nvidia$', why: the answer}\nsteps:\n  - exit: 1\n"
        self.assertEqual(self.session(good)["lines"], [{"match": "^nvidia$", "why": "the answer"}])
        self.refused("launch: {arguments: []}\nlines:\n  - {match: '^nvidia$'}\nsteps:\n  - exit: 1\n", "says why")
        self.refused("launch: {arguments: []}\nlines: {match: x}\nsteps:\n  - exit: 1\n", "a list of line rules")

    def test_a_step_is_shown_as_the_session_wrote_it(self):
        shown = [sessions.shown(step) for step in self.session(self.GOOD)["steps"]]
        self.assertEqual(shown, ["wait /Pipeline running$/ within 5 s", 'send "p"', "signal INT", "idle 0.5 s",
                                 "remove GX010106.MP4", "close stdin", "exit within 10 s"])


class TableFile(unittest.TestCase):
    def refused(self, document, said):
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.Table(yaml.safe_load(textwrap.dedent(document)))
        self.assertIn(said, str(refusal.exception))

    def test_a_dropped_record_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: false}\n", "says why")

    def test_a_value_taken_out_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, measured: [ms]}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, per_run: [path]}\n", "says why")

    def test_a_lane_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other}\n", "says why")

    def test_a_kept_line_says_why(self):
        self.refused("lines:\n  - match: '^x'\n", "says why")

    def test_a_rule_says_whether_it_keeps(self):
        self.refused("records:\n  HSTREAM_X: {why: none}\n", "keep: true")

    def test_an_unknown_key_is_refused(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, order: any}\n", "unknown key order")
        self.refused("recordz: {}\n", "unknown key recordz")

    def test_only_a_record_is_named(self):
        self.refused("records:\n  Pipeline: {keep: true}\n", "not a record's name")

    def test_only_the_last_rule_goes_without_a_condition(self):
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true}\n    - {keep: false, why: noise}\n", "only the last rule")

    def test_a_graph_is_a_json_record_and_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, graph: true, why: because}\n", "a graph is a JSON record")
        self.refused("records:\n  HSTREAM_X: {keep: true, json: true, graph: true}\n", "says why")

    def test_a_dropped_record_has_nothing_else_to_say(self):
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, measured: [ms]}\n", "nothing else to say")
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, json: true}\n", "nothing else to say")
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, lane: other}\n", "nothing else to say")


class Restore(Files):
    """A run's game is put back to the fixture's state without copying what did not change."""

    def tree(self, root, files):
        for name, text in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)

    def test_what_changed_is_put_back_and_what_did_not_stays_in_place(self):
        fixture, game = self.directory / "fixture", self.directory / "game"
        self.tree(fixture, {"config.yaml": "settings\n", "maps/x.tif": "map\n", "seam.png": "seam\n"})
        sessions.restore(fixture, game)
        self.assertEqual((game / "maps/x.tif").read_text(), "map\n")
        before = sessions.tree(game)
        # A file that is written again, with the same bytes too, has another change time.
        kept = (game / "maps/x.tif").stat().st_ctime_ns
        time.sleep(0.01)
        # What a run does: saves a file again, removes one, adds one and a directory, leaves a claim.
        (game / "config.yaml").write_text("other settings\n")
        (game / "seam.png").unlink()
        self.tree(game, {"hstream-runtime/tracker.yaml": "t\n", "game-operation.yaml": "pid: 1\n"})
        self.assertEqual(sessions.changes(before, sessions.tree(game)), [
            "changed config.yaml", "added game-operation.yaml", "added hstream-runtime",
            "added hstream-runtime/tracker.yaml", "removed seam.png"])
        sessions.restore(fixture, game)
        self.assertEqual(sessions.changes(before, sessions.tree(game)), [])
        self.assertEqual((game / "config.yaml").read_text(), "settings\n")
        self.assertEqual((game / "maps/x.tif").stat().st_ctime_ns, kept)
        self.assertEqual(sorted(path.name for path in game.iterdir()), ["config.yaml", "maps", "seam.png"])

    def test_a_file_written_again_with_the_same_size_is_put_back(self):
        fixture, game = self.directory / "fixture", self.directory / "game"
        self.tree(fixture, {"config.yaml": "aaaa\n"})
        sessions.restore(fixture, game)
        time.sleep(0.01)
        (game / "config.yaml").write_text("bbbb\n")
        sessions.restore(fixture, game)
        self.assertEqual((game / "config.yaml").read_text(), "aaaa\n")

    def test_a_directory_where_a_file_was_is_replaced(self):
        fixture, game = self.directory / "fixture", self.directory / "game"
        self.tree(fixture, {"seam.png": "seam\n"})
        self.tree(game, {"seam.png/inside": "x\n"})
        sessions.restore(fixture, game)
        self.assertEqual((game / "seam.png").read_text(), "seam\n")

    def test_a_fixture_with_a_link_is_refused(self):
        fixture = self.directory / "fixture"
        self.tree(fixture, {"config.yaml": "settings\n"})
        (fixture / "left.png").symlink_to(fixture / "config.yaml")
        with self.assertRaises(sessions.Refused):
            sessions.restore(fixture, self.directory / "game")

    def test_a_directory_whose_files_came_and_went_did_not_change(self):
        game = self.directory / "game"
        self.tree(game, {"maps/x.tif": "map\n"})
        before = sessions.tree(game)
        time.sleep(0.01)
        (game / "maps/journal").write_text("x\n")
        (game / "maps/journal").unlink()
        self.assertEqual(sessions.changes(before, sessions.tree(game)), [])
        (game / "maps/x.tif").write_text("other\n")
        (game / "link").symlink_to(game / "maps")
        self.assertEqual(sessions.changes(before, sessions.tree(game)), ["added link", "changed maps/x.tif"])


class Values(unittest.TestCase):
    def test_a_field_is_named_whole(self):
        self.assertEqual(sessions.without_values("A ms=1.5 elapsed_ms=7 detail=x ms=2", ["ms"]),
                         "A ms=* elapsed_ms=7 detail=x ms=*")
        self.assertEqual(sessions.without_values("A upload-bytes=10 bytes=3", ["bytes"]), "A upload-bytes=10 bytes=*")
        self.assertEqual(sessions.without_values("A value=", ["value"]), "A value=*")
        self.assertEqual(sessions.without_values("A value=1", ["other"]), "A value=1")

    def test_a_member_of_a_json_value_is_named_by_its_path(self):
        value = {"nodes": [{"name": "a", "state": "PLAYING"}, {"name": "b", "state": "PAUSED"}], "state": "x",
                 "limits": {"maxAgeMs": 3000, "maxFrames": 512}}
        self.assertEqual(sessions.without_members(json.loads(json.dumps(value)), ["nodes.state", "limits.*", "absent.member"]), {
            "nodes": [{"name": "a", "state": "*"}, {"name": "b", "state": "*"}], "state": "x",
            "limits": {"maxAgeMs": "*", "maxFrames": "*"}})


# --- What the normal form keeps --------------------------------------------------------------------------------------

# A start as the application prints it under the desktop's protocol, with what it prints between its records.
START = """\
    HStream diagnostics: /work/run/state/hstream/diagnostics/run-1798218692118477-hstream-cli-dgUu2p

    HSTREAM_TIMING scope=startup step=process ms=253.7

    HSTREAM_STARTUP stage=assets message=Checking pretrained assets

    HSTREAM_TIMING scope=startup step=assets ms=131.0
    Auto: using the saved experiment optics snapshot.

    HSTREAM_TIMING scope=startup step=roles ms=20.4 detail=reused

    HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10
    Bounded run: the cameras deliver 300 pairs

    HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","requestId":0,"status":"ok","stage":0,"generation":1,"toneControlsVersion":1}
    ** INFO: <bus_callback:522>: Pipeline ready
    WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.
    ** INFO: <bus_callback:509>: Pipeline running

    HSTREAM_PROGRESS processed_ns=567233334 total_ns=5000000000 remaining_ns=4432766666 eta_ns=unknown speed_x=0.000000 fps=7.764803 fps_avg=7.661361 fraction=0.113447 stage=0 instance=aggregate instances=1 generation=0 topology=1
    **PERF:  7.76 (7.66)	 | Video 00:00:00/00:00:05 | Left 00:00:04 | ETA --:--:-- | warming up | [===---------------------] 11.3%
    App run successful
    """


class NormalForm(unittest.TestCase):
    def test_records_keep_their_order_and_what_is_between_them_goes(self):
        self.assertEqual(lane(START), [
            "HSTREAM_TIMING scope=startup step=process ms=*",
            "HSTREAM_STARTUP stage=assets message=Checking pretrained assets",
            "HSTREAM_TIMING scope=startup step=assets ms=*",
            "HSTREAM_TIMING scope=startup step=roles ms=* detail=reused",
            "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10",
            "Bounded run: the cameras deliver 300 pairs",
            'HSTREAM_PIPELINE_INSPECTOR {"generation":1,"kind":"session","requestId":0,"stage":0,"status":"ok",'
            '"toneControlsVersion":1,"version":1}',
            "Pipeline ready",
            "Pipeline running",
            "App run successful",
        ])

    def test_a_measured_field_stays_and_its_value_goes(self):
        kept = lane("HSTREAM_SEEK_TIMING generation=3 elapsed_ms=1529 source_pts_ns=0\n")
        self.assertEqual(kept, ["HSTREAM_SEEK_TIMING generation=3 elapsed_ms=* source_pts_ns=0"])
        # A record that loses the field is another record.
        self.assertNotEqual(lane("HSTREAM_SEEK_TIMING generation=3 source_pts_ns=0\n"), kept)

    def test_a_value_is_taken_out_of_its_own_field_only(self):
        self.assertEqual(lane("HSTREAM_TIMING scope=startup step=sync ms=0.1 detail=took ms=5\n"),
                         ["HSTREAM_TIMING scope=startup step=sync ms=* detail=took ms=*"])
        # `elapsed_ms` is not `ms`.
        self.assertEqual(lane("HSTREAM_TIMING scope=startup step=x ms=1 elapsed_ms=7\n"),
                         ["HSTREAM_TIMING scope=startup step=x ms=* elapsed_ms=7"])

    def test_progress_is_dropped_and_a_reset_stays(self):
        output = """\
            HSTREAM_PROGRESS processed_ns=1 total_ns=2 remaining_ns=1 eta_ns=unknown speed_x=0.000000 generation=0
            HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1
            HSTREAM_PROGRESS processed_ns=2 total_ns=2 remaining_ns=0 eta_ns=0 speed_x=1.300000 generation=4
            HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1
            """
        self.assertEqual(lane(output), [
            "HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1",
            "HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1",
        ])

    def test_any_number_of_progress_records_is_the_same_run(self):
        once = START
        more = START.replace("**PERF:", "HSTREAM_PROGRESS processed_ns=9 total_ns=10 generation=0\n    **PERF:")
        self.assertEqual(form(once).text(), form(more).text())

    def test_a_json_record_is_compared_by_value(self):
        one = lane('HSTREAM_PREVIEW_ROUTE {"version":1,"channel":"stitched","status":"activated"}\n')
        other = lane('HSTREAM_PREVIEW_ROUTE {"status":"activated","version":1,"channel":"stitched"}\n')
        self.assertEqual(one, other)
        self.assertNotEqual(one, lane('HSTREAM_PREVIEW_ROUTE {"version":1,"channel":"program","status":"activated"}\n'))

    def test_a_record_that_should_be_json_and_is_not_is_kept_as_it_came(self):
        self.assertEqual(lane("HSTREAM_PREVIEW_ROUTE {broken\n"), ["HSTREAM_PREVIEW_ROUTE (not JSON) {broken"])

    def test_a_state_line_loses_the_place_in_the_source_that_printed_it(self):
        self.assertEqual(lane("** INFO: <bus_callback:509>: Pipeline running\n"),
                         lane("** INFO: <bus_callback:1733>: Pipeline running\n"))
        self.assertEqual(lane("** ERROR: <handle_intr:4850>: User Interrupted.. \n"), ["ERROR: User Interrupted.."])

    def test_a_lane_is_compared_by_itself(self):
        # The two cameras' preview branches report their caps on the threads that feed them.
        early = """\
            HSTREAM_STARTUP stage=video message=Opening video sources and preparing output branches
            HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912
            HSTREAM_PREVIEW_RESOLUTION name=source1_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912
            HSTREAM_TIMING scope=startup step=video ms=1894.4
            HSTREAM_STARTUP stage=decoding message=Starting decoders and waiting for the first frame
            """
        late = """\
            HSTREAM_STARTUP stage=video message=Opening video sources and preparing output branches
            HSTREAM_PREVIEW_RESOLUTION name=source1_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912
            HSTREAM_TIMING scope=startup step=video ms=14.4
            HSTREAM_STARTUP stage=decoding message=Starting decoders and waiting for the first frame
            HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912
            """
        self.assertEqual(form(early).text(), form(late).text())
        self.assertEqual(lane(early, "preview caps source1_gpu_preview_caps"), [
            "HSTREAM_PREVIEW_RESOLUTION name=source1_gpu_preview_caps source=7680x4320 texture=7680x4320 "
            "budget-bytes=536870912"])
        self.assertEqual(len(lane(early)), 3)
        # Inside a lane the order counts: one branch that reports two sizes reports them in that order.
        twice = early + "HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=3840x2160 texture=3840x2160 budget-bytes=1\n"
        other = twice.replace("source=3840x2160 texture=3840x2160 budget-bytes=1", "source=0x0").replace(
            "name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912",
            "name=source0_gpu_preview_caps source=3840x2160 texture=3840x2160 budget-bytes=1").replace(
            "source=0x0", "source=7680x4320 texture=7680x4320 budget-bytes=536870912")
        self.assertEqual(sorted(lane(twice, "preview caps source0_gpu_preview_caps")),
                         sorted(lane(other, "preview caps source0_gpu_preview_caps")))
        self.assertNotEqual(form(twice).text(), form(other).text())

    def test_the_stitchers_records_keep_their_place_among_the_others(self):
        # The stitcher loads inside the main thread's start of the pipeline: no recording has its records
        # anywhere else, so their place is compared.
        early = """\
            HSTREAM_STARTUP stage=video message=Opening video sources and preparing output branches
            HSTREAM_TIMING scope=stitcher step=load-masks ms=326.0
            HSTREAM_STITCHER class=CudaStitchPano cameras=2
            HSTREAM_TIMING scope=startup step=video ms=1894.4
            """
        late = """\
            HSTREAM_STARTUP stage=video message=Opening video sources and preparing output branches
            HSTREAM_TIMING scope=startup step=video ms=14.4
            HSTREAM_TIMING scope=stitcher step=load-masks ms=6.0
            HSTREAM_STITCHER class=CudaStitchPano cameras=2
            """
        self.assertNotEqual(form(early).text(), form(late).text())
        self.assertEqual(list(form(early).sections), list(form("HSTREAM_STARTUP stage=video message=x\n").sections))

    def test_two_records_of_the_main_lane_keep_their_order(self):
        one = "HSTREAM_SEEK_PHASE phase=sources-stop\nHSTREAM_SEEK_PHASE phase=sources-create\n"
        other = "HSTREAM_SEEK_PHASE phase=sources-create\nHSTREAM_SEEK_PHASE phase=sources-stop\n"
        self.assertNotEqual(form(one).text(), form(other).text())

    def test_a_preview_reports_in_its_channels_lane_and_a_command_is_answered_in_the_main_one(self):
        output = """\
            HSTREAM_PREVIEW channel=program status=deactivated generation=3 message=GPU renderer released and quiesced
            HSTREAM_PREVIEW channel=stitched status=activated generation=3 message=GPU preview branch activated
            HSTREAM_PROCESS_PAUSE status=prepared generation=1
            HSTREAM_PREVIEW channel=stitched status=initialized generation=3 message=GPU-resident renderer ready
            HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=/x/rink_mask_0.png status=loaded
            HSTREAM_PREVIEW channel=stitched status=ready generation=3 message=first GPU frame presented resolution=12348x3258
            """
        lines = textwrap.dedent(output).splitlines()
        self.assertEqual(lane(output), lines[:3])
        self.assertEqual(lane(output, "preview stitched"), lines[3:])
        # The renderer's reports may come before the answer to the next command, and keep their own order.
        early = "\n".join(lines[:2] + lines[3:] + lines[2:3]) + "\n"
        self.assertEqual(form(output).text(), form(early).text())
        backwards = "\n".join(lines[:3] + [lines[5], lines[4], lines[3]]) + "\n"
        self.assertNotEqual(form(output).text(), form(backwards).text())

    def test_the_first_batch_may_come_on_either_side_of_the_running_pipeline(self):
        running = "** INFO: <bus_callback:509>: Pipeline running\n"
        batch = "HSTREAM_TIMING scope=startup step=first-batch ms=779.6\n"
        video = "HSTREAM_TIMING scope=startup step=video ms=2159.6\n"
        self.assertEqual(form(video + running + batch).text(), form(video + batch + running).text())
        # Another step of the start keeps its place.
        self.assertNotEqual(form(video + running).text(), form(running + video).text())

    def test_the_directories_of_a_run_are_named(self):
        roots = {"game": "/work/games/session", "work": "/work", "output": "/work/run/output", "home": "/home/someone"}
        kept = lane('Removed 15 control-point-dependent stitch artifact file(s) from "/work/games/session"\n'
                    "runtime preview frame channel=program path=/work/run/output/frame.png width=1920 height=1080\n"
                    "NOT_FOUND: Asset config does not exist: /home/someone/.hstream/models/x.yaml\n", roots=roots)
        self.assertEqual(kept, [
            'Removed 15 control-point-dependent stitch artifact file(s) from "{game}"',
            "runtime preview frame channel=program path={output}/frame.png width=1920 height=1080",
            "NOT_FOUND: Asset config does not exist: {home}/.hstream/models/x.yaml",
        ])

    def test_two_runs_in_two_places_have_one_form(self):
        line = 'Removed 15 control-point-dependent stitch artifact file(s) from "%s/games/session"\n'
        self.assertEqual(form(line % "/var/tmp/a", roots={"game": "/var/tmp/a/games/session"}).text(),
                         form(line % "/scratch/b", roots={"game": "/scratch/b/games/session"}).text())

    def test_a_window_and_a_port_are_named_and_another_number_is_not(self):
        output = ("HSTREAM_PREVIEW channel=source7 status=unavailable generation=1 message=no active camera source "
                  "for XID 39845891\nHSTREAM_SEEK status=ok generation=1 position_ns=398458910\n")
        kept = lane(output, window_ids={"source7": "39845891"}, per_run={"port": "38033"})
        self.assertEqual(kept, [
            "HSTREAM_PREVIEW channel=source7 status=unavailable generation=1 message=no active camera source for XID "
            "{window source7}",
            "HSTREAM_SEEK status=ok generation=1 position_ns=398458910",
        ])

    def test_the_engine_is_named_by_its_file(self):
        hit = ('TensorRT engine cache hit: "/var/tmp/trt/094091b5e6568e39-93ca4bea13c41bf7-NVIDIA_GeForce_RTX_4090/'
               'hm_roles-094091b5e6568e39_NVIDIA_GeForce_RTX_4090.onnx_b2_gpu0_fp32.engine"\n')
        miss = hit.replace("cache hit", "cache miss").replace("93ca4bea13c41bf7", "468cc9a7003a933a")
        self.assertEqual(lane(hit), ["TensorRT engine hm_roles-094091b5e6568e39_NVIDIA_GeForce_RTX_4090.onnx_b2_gpu0_fp32.engine"])
        self.assertEqual(lane(hit), lane(miss))
        self.assertNotEqual(lane(hit), lane(hit.replace("_b2_gpu0_fp32", "_b1_gpu0_fp16")))

    def test_a_record_the_table_does_not_name_is_kept_whole_and_reported(self):
        found = form("HSTREAM_NEW_THING value=1 ms=7\nHSTREAM_NEW_THING value=2 ms=8\n")
        self.assertEqual(found.unclassified, ["HSTREAM_NEW_THING"])
        self.assertEqual(found.sections["lane main"], ["HSTREAM_NEW_THING value=1 ms=7", "HSTREAM_NEW_THING value=2 ms=8"])

    def test_a_form_of_a_record_that_none_of_its_rules_is_for_is_kept_whole_and_reported(self):
        # The table names the overlay record only as a channel's renderer prints it.
        found = form("HSTREAM_PREVIEW_OVERLAY status=snapshot-unavailable\n"
                     "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/rink_mask_0.png status=loaded\n")
        self.assertEqual(found.unclassified, ["HSTREAM_PREVIEW_OVERLAY"])
        self.assertEqual(found.sections["lane main"], ["HSTREAM_PREVIEW_OVERLAY status=snapshot-unavailable"])
        self.assertEqual(found.sections["lane preview program"],
                         ["HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/rink_mask_0.png status=loaded"])

    def test_a_record_is_a_whole_word_at_the_start_of_a_line(self):
        self.assertEqual(lane("see HSTREAM_SEEK status=ok generation=1\n  HSTREAM_SEEK status=ok generation=1\n"), [])
        self.assertEqual(form("HSTREAM_SEEKING generation=1\n").unclassified, ["HSTREAM_SEEKING"])

    def test_a_session_keeps_lines_of_its_own(self):
        own = [{"match": "^(?!HStream diagnostics: ).+$", "why": "the launch's whole answer"}]
        output = "HStream diagnostics: /x/run-1\ndeepstream-app version 7.1.0\nDeepStreamSDK 9.2.0\n"
        self.assertEqual(lane(output, lines=own), ["deepstream-app version 7.1.0", "DeepStreamSDK 9.2.0"])
        self.assertEqual(lane(output), [])

    def test_the_steps_the_end_and_what_the_run_left_are_sections(self):
        found = form(steps=(("wait /Pipeline running$/ within 300 s", "matched"), ('send "q"', "sent"),
                            ("exit within 120 s", "ended")), end="status 0",
                     game=["changed config.yaml", "added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml"],
                     output=["session/program_4k_output-with-audio.mkv"])
        self.assertEqual(found.sections["steps"], ["1 wait /Pipeline running$/ within 300 s: matched", '2 send "q": sent',
                                                   "3 exit within 120 s: ended"])
        self.assertEqual(found.sections["end"], ["status 0"])
        self.assertEqual(found.sections["game"], ["added hstream-runtime/play_tracker_config-*.yaml", "changed config.yaml"])
        self.assertEqual(found.sections["output"], ["session/program_4k_output-with-audio.mkv"])

    def test_a_file_named_by_a_hash_is_the_same_file_under_another_hash(self):
        one = form(game=["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml"])
        other = form(game=["added hstream-runtime/play_tracker_config-807787ec5bc7868.yaml"])
        self.assertEqual(one.text(), other.text())
        self.assertNotEqual(one.text(), form(game=["added hstream-runtime/other-807787ec5bc7868.yaml"]).text())

    def test_a_sessions_own_rule_comes_before_the_tables(self):
        line = 'TensorRT engine cache hit: "/trt/roles.onnx_b2_gpu0_fp32.engine"\n'
        own = [{"match": "^TensorRT engine cache ", "why": "this session wants the whole line"}]
        self.assertEqual(lane(line, lines=own), ['TensorRT engine cache hit: "/trt/roles.onnx_b2_gpu0_fp32.engine"'])
        self.assertEqual(lane(line), ["TensorRT engine roles.onnx_b2_gpu0_fp32.engine"])

    def test_the_first_rule_that_fits_a_line_is_the_one(self):
        # `runtime ...` is kept by its own rule though it could be read as nothing else; a status line is one rule's.
        self.assertEqual(lane("INTERNAL: App run failed\nApp run failed\n"), ["INTERNAL: App run failed", "App run failed"])

    def test_the_main_lane_comes_first(self):
        table = sessions.Table({"records": {"HSTREAM_A": {"keep": True, "lane": "audio", "why": "a thread"},
                                            "HSTREAM_M": {"keep": True}}})
        found = sessions.normal_form(*recording("HSTREAM_A x=1\nHSTREAM_M x=1\n"), table)
        self.assertEqual([name for name in found.sections if name.startswith("lane ")], ["lane main", "lane audio"])

    def test_the_session_is_part_of_the_form(self):
        self.assertNotEqual(form(name="keys").text(), form(name="seek").text())
        # So is its file: a session that was edited between two recordings is not the same session.
        other = recording()[0]
        other["session"]["sha256"] = "1" * 64
        self.assertNotEqual(form().text(), sessions.normal_form(other, "", TABLE).text())


def graph(decoders=("0", "1"), reverse=False, **changes):
    """The inspector's answer for a small pipeline: two cameras' decoders, a stitcher, a link from each camera."""
    nodes = [{"id": "0:8:pipeline", "appIndex": 0, "path": "8:pipeline", "parentId": "", "name": "pipeline",
              "factory": "pipeline", "type": "GstPipeline", "state": "PLAYING", "bin": True},
             {"id": "0:8:pipeline/11:hmstitcher0", "appIndex": 0, "path": "8:pipeline/11:hmstitcher0", "parentId": "0:8:pipeline",
              "name": "hmstitcher0", "factory": "hmstitcher", "type": "GstHmStitcher", "state": "PLAYING", "bin": False}]
    edges = []
    for camera, number in enumerate(decoders):
        source = f"0:8:pipeline/8:src_elem{camera}"
        decoder = f"{source}/{len('nvv4l2decoder' + number)}:nvv4l2decoder{number}"
        nodes.append({"id": source, "appIndex": 0, "path": source[2:], "parentId": "0:8:pipeline", "name": f"src_elem{camera}",
                      "factory": "uridecodebin", "type": "GstURIDecodeBin", "state": "PLAYING", "bin": True})
        nodes.append({"id": decoder, "appIndex": 0, "path": decoder[2:], "parentId": source, "name": f"nvv4l2decoder{number}",
                      "factory": "nvv4l2decoder", "type": "nvv4l2decoder", "state": "PLAYING", "bin": False})
        edges.append({"source": decoder, "sourcePad": "src", "sink": "0:8:pipeline/11:hmstitcher0", "sinkPad": f"sink_{camera}"})
    value = {"version": 1, "kind": "graph", "requestId": 7, "status": "ok", "stage": 0, "generation": 1,
             "nodes": nodes[::-1] if reverse else nodes, "edges": edges[::-1] if reverse else edges}
    value.update(changes)
    return "HSTREAM_PIPELINE_INSPECTOR " + json.dumps(value, separators=(",", ":")) + "\n"


class Graph(unittest.TestCase):
    def test_the_graph_is_compared_element_by_element_and_link_by_link(self):
        self.assertEqual(lane(graph()), [
            'HSTREAM_PIPELINE_INSPECTOR {"elements":6,"generation":1,"kind":"graph","links":2,"requestId":7,"stage":0,'
            '"status":"ok","version":1}',
            "  element pipeline appIndex=0 bin=true factory=pipeline state=PLAYING type=GstPipeline",
            "  element pipeline/hmstitcher0 appIndex=0 bin=false factory=hmstitcher state=PLAYING type=GstHmStitcher",
            "  element pipeline/src_elem0 appIndex=0 bin=true factory=uridecodebin state=PLAYING type=GstURIDecodeBin",
            "  element pipeline/src_elem0/nvv4l2decoder# appIndex=0 bin=false factory=nvv4l2decoder state=PLAYING type=nvv4l2decoder",
            "  element pipeline/src_elem1 appIndex=0 bin=true factory=uridecodebin state=PLAYING type=GstURIDecodeBin",
            "  element pipeline/src_elem1/nvv4l2decoder# appIndex=0 bin=false factory=nvv4l2decoder state=PLAYING type=nvv4l2decoder",
            "  link pipeline/src_elem0/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_0",
            "  link pipeline/src_elem1/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_1",
        ])

    def test_the_number_gstreamer_gives_a_cameras_decoder_is_not_compared(self):
        # The two cameras' threads share the counter: whichever plugs its decoder in first gets 0.
        self.assertEqual(lane(graph(("0", "1"))), lane(graph(("1", "0"))))
        self.assertEqual(lane(graph(("0", "1"))), lane(graph(("2", "13"))))

    def test_the_order_the_answer_lists_its_graph_in_is_not_compared(self):
        self.assertEqual(lane(graph()), lane(graph(reverse=True)))

    def test_an_element_the_application_named_keeps_its_number(self):
        other = graph().replace("hmstitcher0", "hmstitcher1")
        self.assertNotEqual(lane(graph()), lane(other))
        self.assertIn("  element pipeline/hmstitcher1 appIndex=0 bin=false factory=hmstitcher state=PLAYING type=GstHmStitcher",
                      lane(other))

    def test_another_link_is_one_line_of_the_difference(self):
        other = graph().replace('"sinkPad":"sink_1"', '"sinkPad":"sink_2"')
        said = sessions.differences(form(graph()), form(other))
        self.assertEqual(said, [
            "lane main: 9 in base, 9 in head",
            "  after:   link pipeline/src_elem0/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_0",
            f"    only base:   link pipeline/src_elem1/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_1 ({sessions.OUTPUT} line 1)",
            f"    only head:   link pipeline/src_elem1/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_2 ({sessions.OUTPUT} line 1)",
        ])

    def test_an_elements_state_and_kind_are_compared(self):
        self.assertNotEqual(lane(graph()), lane(graph().replace('"state":"PLAYING","bin":false}', '"state":"PAUSED","bin":false}', 1)))
        self.assertNotEqual(lane(graph()), lane(graph().replace('"factory":"hmstitcher"', '"factory":"hmstitcher2"')))

    def test_an_answer_without_a_graph_is_one_line(self):
        self.assertEqual(lane('HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"error","requestId":3,"message":"stale"}\n'),
                         ['HSTREAM_PIPELINE_INSPECTOR {"kind":"error","message":"stale","requestId":3,"version":1}'])


# --- Each rule of the table, with the line it is for ----------------------------------------------------------------

# rule: (what the application prints, the lane it is kept in or None when it is dropped, what is kept).
# A rule's name is the record's, with its condition where it has one, or `line` and its pattern.
HELD = {}


def held(rule, printed, lane_name, kept):
    HELD.setdefault(rule, []).append((printed, lane_name, kept))


held("HSTREAM_STARTUP", "HSTREAM_STARTUP stage=models message=Preparing TensorRT models and engine caches", "main",
     "HSTREAM_STARTUP stage=models message=Preparing TensorRT models and engine caches")
held("HSTREAM_TIMING when  scope=startup step=first-batch ", "HSTREAM_TIMING scope=startup step=first-batch ms=779.6",
     "first batch", "HSTREAM_TIMING scope=startup step=first-batch ms=*")
held("HSTREAM_TIMING", "HSTREAM_TIMING scope=startup step=bit-depth ms=4450.6 detail=probed 14", "main",
     "HSTREAM_TIMING scope=startup step=bit-depth ms=* detail=probed 14")
held("HSTREAM_TIMING", "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=4.5 detail=pinned files", "main",
     "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=* detail=pinned files")
held("HSTREAM_HIGH_BIT_DEPTH", "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10",
     "main", "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10")
held("HSTREAM_STITCHER", "HSTREAM_STITCHER class=CudaStitchPano cameras=2", "main",
     "HSTREAM_STITCHER class=CudaStitchPano cameras=2")
held("HSTREAM_PIPELINE_INSPECTOR", 'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":2}', "main",
     'HSTREAM_PIPELINE_INSPECTOR {"generation":2,"kind":"session","version":1}')
held("HSTREAM_TENSORRT_RUNTIME", "HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid=0123 gpu_name=NVIDIA_GeForce_RTX_4090",
     "main", "HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid=0123 gpu_name=NVIDIA_GeForce_RTX_4090")
held("HSTREAM_PROGRESS when ^HSTREAM_PROGRESS status=",
     "HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1", "main",
     "HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1")
held("HSTREAM_PROGRESS", "HSTREAM_PROGRESS processed_ns=1 total_ns=2 speed_x=1.0 generation=0 topology=1", None, None)
held("HSTREAM_PLAYER_OVERLAY",
     "HSTREAM_PLAYER_OVERLAY renders=300 launches=299 upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0",
     "main", "HSTREAM_PLAYER_OVERLAY renders=* launches=* upload-bytes=* device-bytes=6586368 suppressed=0 rejected-commands=0")
held("HSTREAM_PROCESS_PAUSE", "HSTREAM_PROCESS_PAUSE status=prepared generation=1", "main",
     "HSTREAM_PROCESS_PAUSE status=prepared generation=1")
held("HSTREAM_RENDER_AUDIO", "HSTREAM_RENDER_AUDIO muted=1 branches=1", "main", "HSTREAM_RENDER_AUDIO muted=1 branches=1")
held("HSTREAM_SEEK", "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", "main",
     "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000")
held("HSTREAM_SEEK_PHASE", "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271", "main",
     "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*")
held("HSTREAM_SEEK_TRACKER", "HSTREAM_SEEK_TRACKER source=recording database=/x.db origin=1 elapsed_ms=12", "main",
     "HSTREAM_SEEK_TRACKER source=recording database=/x.db origin=1 elapsed_ms=*")
held("HSTREAM_SEEK_RECREATION", "HSTREAM_SEEK_RECREATION status=published generation=1", "main",
     "HSTREAM_SEEK_RECREATION status=published generation=1")
held("HSTREAM_SEEK_INFERENCE", "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok", None, None)
held("HSTREAM_SEEK_TIMING", "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0", "main",
     "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0")
held("HSTREAM_PREVIEW_RUNTIME", "HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=2", "main",
     "HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=2")
held("HSTREAM_PREVIEW when  status=(initialized|ready|failed) ",
     "HSTREAM_PREVIEW channel=program status=ready generation=2 message=first GPU frame presented resolution=5792x3258",
     "preview program",
     "HSTREAM_PREVIEW channel=program status=ready generation=2 message=first GPU frame presented resolution=5792x3258")
held("HSTREAM_PREVIEW", "HSTREAM_PREVIEW channel=none status=deactivated generation=5 message=all GPU preview branches are inactive",
     "main", "HSTREAM_PREVIEW channel=none status=deactivated generation=5 message=all GPU preview branches are inactive")
held("HSTREAM_PREVIEW_MEMORY", "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4", "main",
     "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4")
held("HSTREAM_PREVIEW_RESOLUTION",
     "HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912",
     "preview caps source0_gpu_preview_caps",
     "HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912")
held("HSTREAM_PREVIEW_OVERLAYS", "HSTREAM_PREVIEW_OVERLAYS status=applied generation=1 players=1 play=1 rink=1", "main",
     "HSTREAM_PREVIEW_OVERLAYS status=applied generation=1 players=1 play=1 rink=1")
held("HSTREAM_PREVIEW_OVERLAY when  channel=", "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/_hockeymon/rink_mask_0.png status=loaded",
     "preview program", "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/_hockeymon/rink_mask_0.png status=loaded")
held("HSTREAM_PLAYER_DRAWING", "HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=0", "main",
     "HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=0")
held('HSTREAM_PREVIEW_SEEK when "status":"accepted"',
     'HSTREAM_PREVIEW_SEEK {"version":1,"requestId":"7","status":"accepted","reason":"","positionNs":null}',
     "preview seek accepted", 'HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","status":"accepted","version":1}')
for _record in ("HSTREAM_PREVIEW_PRESENTATION", "HSTREAM_PREVIEW_ROUTE", "HSTREAM_PREVIEW_OVERLAY_STATE",
                "HSTREAM_PREVIEW_SEEK", "HSTREAM_WEB_ROTATION_CONTROLS", "HSTREAM_WEB_PLAYER_DRAWING",
                "HSTREAM_WEB_CAMERA_CONTROLS", "HSTREAM_WEB_SCOREBOARD"):
    held(_record, _record + ' {"version":1,"run":"5d0f","status":"state"}', "main",
         _record + ' {"run":"5d0f","status":"state","version":1}')
held("HSTREAM_PREVIEW_OVERLAY_ARTIFACT", 'HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"version":1,"artifact":"rink-mini-map","status":"unavailable"}',
     "overlay artifact", 'HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"artifact":"rink-mini-map","status":"unavailable","version":1}')
held("HSTREAM_ARCHIVE_BITRATE_REFERENCE",
     "HSTREAM_ARCHIVE_BITRATE_REFERENCE route=program bitrate=118022000 width=7680 height=4320 ratio=295055/82944 source=/x/GX030107.MP4",
     "main",
     "HSTREAM_ARCHIVE_BITRATE_REFERENCE route=program bitrate=118022000 width=7680 height=4320 ratio=295055/82944 source=/x/GX030107.MP4")
held("HSTREAM_ARCHIVE_BITRATE", "HSTREAM_ARCHIVE_BITRATE bitrate=29505500 width=3840 height=2160", "main",
     "HSTREAM_ARCHIVE_BITRATE bitrate=29505500 width=3840 height=2160")
held("HSTREAM_OUTPUT", "HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/x/program_4k.mkv",
     "main", "HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/x/program_4k.mkv")
held("HSTREAM_URI_PLAYLIST_HANDOFF", "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=24", "main",
     "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=*")
held("HSTREAM_PLAYER_PREVIEW", "HSTREAM_PLAYER_PREVIEW draws=46 uploads=45 upload-bytes=187680 suppressed=0", "main",
     "HSTREAM_PLAYER_PREVIEW draws=* uploads=* upload-bytes=* suppressed=0")
held("HSTREAM_PREVIEW_TRANSPORT",
     "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=62 encoded=59 packetized=59 presented=0 rejected-presented=0 probe-failures=0",
     "main",
     "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=* encoded=* packetized=* presented=0 rejected-presented=0 probe-failures=0")

# The lines the application prints outside a record. A line rule is named by its pattern.
LINES = [
    (r"^\*\* INFO: <bus_callback:\d+>: (Pipeline (?:ready|running|paused|stopped))$",
     "** INFO: <bus_callback:515>: Pipeline paused", "main", "Pipeline paused"),
    (r"^\*\* ERROR: <\w+:\d+>: (.*?)\s*$", "** ERROR: <handle_intr:4850>: User Interrupted.. ", "main",
     "ERROR: User Interrupted.."),
    (r"^ERROR from ", "ERROR from src_elem: Resource not found.", "main", "ERROR from src_elem: Resource not found."),
    (r"^Source file error: ", "Source file error: source=1 path=/x/GX020106.MP4 gst-domain=gst-resource-error-quark gst-code=3",
     "main", "Source file error: source=1 path=/x/GX020106.MP4 gst-domain=gst-resource-error-quark gst-code=3"),
    (r"^runtime ", "runtime command failed: set-render-audio-muted requires 0 or 1", "main",
     "runtime command failed: set-render-audio-muted requires 0 or 1"),
    (r"^Bounded run: the cameras deliver \d+ pairs$", "Bounded run: the cameras deliver 300 pairs", "main",
     "Bounded run: the cameras deliver 300 pairs"),
    (r"^App run (successful|failed)$", "App run failed", "main", "App run failed"),
    (r"^(CANCELLED|UNKNOWN|INVALID_ARGUMENT|DEADLINE_EXCEEDED|NOT_FOUND|ALREADY_EXISTS|PERMISSION_DENIED|"
     r"RESOURCE_EXHAUSTED|FAILED_PRECONDITION|ABORTED|OUT_OF_RANGE|UNIMPLEMENTED|INTERNAL|UNAVAILABLE|DATA_LOSS|"
     r"UNAUTHENTICATED): ", "CANCELLED: Stitching artifacts cleaned", "main", "CANCELLED: Stitching artifacts cleaned"),
    (r"^Timed run saw no video-time progress for \d+ wall-clock seconds; stopping$",
     "Timed run saw no video-time progress for 60 wall-clock seconds; stopping", "main",
     "Timed run saw no video-time progress for 60 wall-clock seconds; stopping"),
    (r"^Removed \d+ .*stitch artifact file\(s\) from ",
     'Removed 15 control-point-dependent stitch artifact file(s) from "/x/games/session"', "main",
     'Removed 15 control-point-dependent stitch artifact file(s) from "/x/games/session"'),
    (r"^GPU memory profile: ", "GPU memory profile: low (GPU 0, 24082 MiB)", "main", "GPU memory profile: low (GPU 0, 24082 MiB)"),
    (r'^TensorRT engine cache (?:hit|miss): ".*/([^/"]+\.engine)"$',
     'TensorRT engine cache miss: "/trt/0940-4d97-RTX_4090/roles.onnx_b1_gpu0_fp16.engine"', "main",
     "TensorRT engine roles.onnx_b1_gpu0_fp16.engine"),
    (r"^Enabled bins: $", "Enabled bins: ", "main", "Enabled bins: "),
    (r"^  ([a-z][a-z0-9-]*)$", "  primary-gie", "main", "bin primary-gie"),
    (r"^Lowest common ancestor is: ", "Lowest common ancestor is: pipeline", "main", "Lowest common ancestor is: pipeline"),
    (r"^Successfully linked pad ", 'Successfully linked pad "hmaudio_uri_src_sub_bin1_0" to pad "hmaudio_uri_src_sub_bin1_0_peer_sink".',
     "main", 'Successfully linked pad "hmaudio_uri_src_sub_bin1_0" to pad "hmaudio_uri_src_sub_bin1_0_peer_sink".'),
    (r"^hmstitcher: using ", "hmstitcher: using RGB10A2 input with fp16 stitch compute (fused unpack/remap)", "main",
     "hmstitcher: using RGB10A2 input with fp16 stitch compute (fused unpack/remap)"),
    (r"^Stitched canvas size: \d+ x \d+$", "Stitched canvas size: 12348 x 3258", "main", "Stitched canvas size: 12348 x 3258"),
    (r"^URI-playlist source \d+ ", "URI-playlist source 1 selected chapter 0 at local position 0:01:20.000000000",
     "main", "URI-playlist source 1 selected chapter 0 at local position 0:01:20.000000000"),
    (r"^gstnvtracker: Successfully removed stream", "gstnvtracker: Successfully removed stream 1.", "main",
     "gstnvtracker: Successfully removed stream 1."),
    (r"^nvstreammux: Successfully handled EOS for source_id=(?P<source>\d+)$", "nvstreammux: Successfully handled EOS for source_id=1",
     "mux 1", "nvstreammux: Successfully handled EOS for source_id=1"),
    (r"^ \*\*\* HStream: WebRTC preview signaling on http://[^/]+/ \*\*\*$",
     " *** HStream: WebRTC preview signaling on http://0.0.0.0:38033/ ***", "main", "WebRTC preview signaling is up"),
]
for _pattern, _printed, _lane, _kept in LINES:
    held("line " + _pattern, _printed, _lane, _kept)


def exactly(printed):
    """The normal form of one line as the application printed it, its leading blanks included."""
    return sessions.normal_form(recording()[0], printed + "\n", TABLE)


class EveryRule(unittest.TestCase):
    """Each rule of the table has a line of the application's here, and keeps of it what this says."""

    def rules(self):
        names = [rule["id"] for rules in TABLE.records.values() for rule in rules]
        names += [rule["id"] for rule in TABLE.lines]
        return names

    def test_every_rule_has_a_case_and_every_case_a_rule(self):
        self.assertEqual(sorted(self.rules()), sorted(HELD))

    def test_a_rule_keeps_what_its_case_says(self):
        for rule, cases in HELD.items():
            for printed, lane_name, kept in cases:
                with self.subTest(rule=rule, printed=printed):
                    found = exactly(printed)
                    self.assertEqual(found.unclassified, [])
                    self.assertIn(rule, found.used, "another rule took the line")
                    lanes = {name: lines for name, lines in found.sections.items() if name.startswith("lane ")}
                    self.assertEqual(lanes, {} if kept is None else {"lane " + lane_name: [kept]})

    def test_every_field_a_rule_takes_out_is_in_its_case(self):
        for rules in list(TABLE.records.values()) + [TABLE.lines]:
            for rule in rules:
                for kind in ("measured", "per_run"):
                    for field in rule[kind]:
                        with self.subTest(rule=rule["id"], field=field):
                            used = set()
                            for printed, _, _ in HELD[rule["id"]]:
                                used |= exactly(printed).used
                            self.assertIn(f"{rule['id']} {kind} {field}", used)
                            self.assertTrue(any(f"{field}=*" in (kept or "") for _, _, kept in HELD[rule["id"]]),
                                            "the case does not show the field")

    def test_a_kept_record_differs_when_any_other_field_does(self):
        # What a rule does not take out is compared: a case's line with one more character in a kept value is
        # another line. The value changed is the last one that is not `*` in what is kept.
        for rule, cases in HELD.items():
            for printed, _, kept in cases:
                if kept is None or kept.endswith("*") or kept.endswith("}"):
                    continue
                with self.subTest(rule=rule):
                    self.assertNotEqual(exactly(printed).text(), exactly(printed + "x").text())


# --- Where a comparison says two recordings differ -------------------------------------------------------------------

SEEK = """\
    ** INFO: <bus_callback:509>: Pipeline running

    HSTREAM_SEEK_PHASE phase=sources-stop

    HSTREAM_SEEK_PHASE phase=sources-create

    HSTREAM_SEEK_TRACKER source=last-position

    HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271

    HSTREAM_SEEK_RECREATION status=published generation=1
    ** INFO: <bus_callback:509>: Pipeline running

    HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0

    HSTREAM_SEEK status=ok generation=1 position_ns=20000000000
    App run successful
    """


class Comparison(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def write(self, where, printed=SEEK, **more):
        value, text = recording(printed, **more)
        target = self.directory / where
        target.mkdir(parents=True)
        (target / sessions.RECORDING).write_text(json.dumps(value))
        (target / sessions.OUTPUT).write_text(text)
        return target

    def compare(self, *directories):
        said = []
        status = sessions.compare([self.directory / name for name in directories], TABLE, said.append)
        return status, "\n".join(said)

    def test_the_same_run_again_is_equal(self):
        self.write("base/made-up/1")
        self.write("base/made-up/2", SEEK.replace("elapsed_ms=271", "elapsed_ms=305").replace("elapsed_ms=1529", "elapsed_ms=887"))
        self.write("base/made-up/10")
        status, said = self.compare("base")
        self.assertEqual(status, 0)
        self.assertEqual(said, "session made-up: 3 recordings equal (3 first)")

    def test_a_head_like_its_base_is_equal(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1")
        self.write("head/made-up/2")
        status, said = self.compare("base", "head")
        self.assertEqual((status, said), (0, "session made-up: 3 recordings equal (1 base, 2 head)"))

    def test_two_acknowledgements_in_the_other_order_are_named(self):
        self.write("base/made-up/1")
        timing = "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0"
        answer = "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000"
        self.write("head/made-up/1", SEEK.replace(timing, "@").replace(answer, timing).replace("@", answer))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("session made-up: 1 of 2 recordings differ", said)
        self.assertIn("lane main: 10 in base, 10 in head", said)
        self.assertIn("after: Pipeline running", said)
        self.assertIn("these two come in the other order:", said)
        self.assertIn(f"base: {timing.replace('1529', '*')} ({sessions.OUTPUT} line 14)", said)
        self.assertIn(f"base: {answer} ({sessions.OUTPUT} line 16)", said)

    def test_two_pairs_in_the_other_order_are_each_named(self):
        first = ("HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-create")
        second = ("HSTREAM_SEEK_TRACKER source=last-position", "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271")
        self.write("base/made-up/1")
        head = SEEK
        for one, other in (first, second):
            head = head.replace(one, "@").replace(other, one).replace("@", other)
        self.write("head/made-up/1", head)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[2:], [
            "    lane main: 10 in base, 10 in head",
            "      after: Pipeline running",
            "        these two come in the other order:",
            f"        base: {first[0]} ({sessions.OUTPUT} line 3)",
            f"        base: {first[1]} ({sessions.OUTPUT} line 5)",
            f"      after: {first[1]}",
            "        these two come in the other order:",
            f"        base: {second[0]} ({sessions.OUTPUT} line 7)",
            f"        base: {second[1].replace('271', '*')} ({sessions.OUTPUT} line 9)",
        ])

    def test_a_dropped_acknowledgement_is_named(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1", SEEK.replace("    HSTREAM_SEEK_RECREATION status=published generation=1\n", ""))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("lane main: 10 in base, 9 in head", said)
        self.assertIn("after: HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*", said)
        self.assertIn(f"only base: HSTREAM_SEEK_RECREATION status=published generation=1 ({sessions.OUTPUT} line 11)", said)

    def test_a_changed_answer_is_named_with_both_answers(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1", SEEK.replace("position_ns=20000000000", "position_ns=19983316667"))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("only base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", said)
        self.assertIn("only head: HSTREAM_SEEK status=ok generation=1 position_ns=19983316667", said)

    def test_an_added_record_is_named(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1", SEEK.replace("    App run successful\n", "    HSTREAM_SEEK_RECOVERY status=ready generation=1\n    App run successful\n"))
        status, said = self.compare("base", "head")
        # The record is one the table has no rule for as well.
        self.assertEqual(status, 2)
        self.assertIn("the table does not classify HSTREAM_SEEK_RECOVERY", said)
        self.assertIn("only head: HSTREAM_SEEK_RECOVERY status=ready generation=1", said)

    def test_a_step_that_came_out_otherwise_is_named(self):
        steps = (("wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s", "matched"), ('send "q"', "sent"),
                 ("exit within 120 s", "ended"))
        late = ((steps[0][0], "timed out"), (steps[1][0], "not reached"), (steps[2][0], "not reached"))
        self.write("base/made-up/1", steps=steps)
        self.write("head/made-up/1", steps=late, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[2:], [
            "    steps:",
            "      1 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s: matched in base, timed out in head",
            "      and 2 of the steps after it not reached on one side",
            "    end: status 0 in base, stopped by the recorder in head",
        ])

    def test_a_session_cut_short_names_its_other_lanes_and_does_not_list_them(self):
        whole = "".join(f"nvstreammux: Successfully handled EOS for source_id={n % 2}\n"
                        f"HSTREAM_SEEK status=ok generation={n} position_ns=1\n" for n in range(1, 9))
        steps = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        short = ((steps[0][0], "timed out"), (steps[1][0], "not reached"))
        self.write("base/made-up/1", whole, steps=steps)
        self.write("head/made-up/1", "", steps=short, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[2:], [
            "    steps:",
            "      1 wait /x/ within 1 s: matched in base, timed out in head",
            "      and 1 of the steps after it not reached on one side",
            "    end: status 0 in base, stopped by the recorder in head",
            "    lane main: 8 in base, 0 in head",
            "      at the start",
            "        only base: HSTREAM_SEEK status=ok generation=1 position_ns=1 (output.log line 2)",
            "        only base: HSTREAM_SEEK status=ok generation=2 position_ns=1 (output.log line 4)",
            "        only base: HSTREAM_SEEK status=ok generation=3 position_ns=1 (output.log line 6)",
            "        only base: HSTREAM_SEEK status=ok generation=4 position_ns=1 (output.log line 8)",
            "        only base: HSTREAM_SEEK status=ok generation=5 position_ns=1 (output.log line 10)",
            "        only base: HSTREAM_SEEK status=ok generation=6 position_ns=1 (output.log line 12)",
            "        and 2 more only base",
            "    and from there on: lane mux 0, lane mux 1",
        ])

    def test_another_end_is_a_difference(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1", end="status 1")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("end: status 0 in base, status 1 in head", said)

    def test_what_a_run_did_to_the_game_is_compared(self):
        self.write("base/made-up/1", game=["removed seam_file.png", "removed panorama.tif"])
        self.write("head/made-up/1", game=["removed seam_file.png"])
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("only base: removed panorama.tif", said)

    def test_what_a_run_wrote_is_compared(self):
        self.write("base/made-up/1", output=["session/program_4k_output-with-audio.mkv"])
        self.write("head/made-up/1")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("only base: session/program_4k_output-with-audio.mkv", said)

    def test_a_record_in_another_lane_may_come_anywhere(self):
        ended = "nvstreammux: Successfully handled EOS for source_id=1\n"
        self.write("base/made-up/1", ended + textwrap.dedent(SEEK))
        self.write("base/made-up/2", textwrap.dedent(SEEK) + ended)
        self.assertEqual(self.compare("base")[0], 0)
        # A record that is in no lane of its own may not.
        self.write("head/made-up/1", "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n" + textwrap.dedent(SEEK))
        self.write("head/made-up/2", textwrap.dedent(SEEK) + "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n")
        self.assertEqual(self.compare("head")[0], 1)

    def test_recordings_that_differ_alike_are_shown_once(self):
        self.write("base/made-up/1")
        changed = SEEK.replace("position_ns=20000000000", "position_ns=1")
        self.write("head/made-up/1", changed)
        self.write("head/made-up/2", changed)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("2 of 3 recordings differ", said)
        self.assertEqual(said.count("only head: HSTREAM_SEEK status=ok generation=1 position_ns=1"), 1)
        self.assertIn("as the one before", said)

    def test_a_long_list_of_differences_is_cut(self):
        self.write("base/made-up/1", "".join(f"HSTREAM_SEEK status=ok generation={n} position_ns=1\nApp run successful\n"
                                              for n in range(1, 10)))
        self.write("head/made-up/1", "".join(f"HSTREAM_SEEK status=ok generation={n} position_ns=2\nApp run successful\n"
                                              for n in range(1, 10)))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.count("only head: HSTREAM_SEEK"), 6)
        self.assertIn("and more", said)

    def test_a_session_recorded_on_one_side_only_is_a_difference(self):
        self.write("base/made-up/1")
        self.write("base/other/1", name="other")
        self.write("head/made-up/1")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("session other: recorded on one side only (1 base)", said)

    def test_a_session_that_did_not_run_to_its_end_is_said_so(self):
        steps = (("wait /x/ within 1 s", "timed out"), ("exit within 1 s", "not reached"))
        self.write("base/made-up/1", steps=steps, end="stopped by the recorder")
        self.write("base/made-up/2", steps=steps, end="stopped by the recorder")
        status, said = self.compare("base")
        self.assertEqual(status, 0)
        self.assertIn("2 did not run to the session's end", said)

    def test_recordings_are_read_in_the_order_of_their_numbers(self):
        for number in (10, 9, 2, 1):
            self.write(f"base/made-up/{number}")
        found = [path.name for path in sessions.recordings_under(self.directory / "base")]
        self.assertEqual(found, ["1", "2", "9", "10"])

    def test_what_is_not_a_recording_is_refused(self):
        (self.directory / "empty").mkdir()
        with self.assertRaises(sessions.Refused):
            self.compare("empty")
        self.write("old/made-up/1", format=0)
        with self.assertRaises(sessions.Refused):
            self.compare("old")


# --- Recordings of the application itself ----------------------------------------------------------------------------

RECORDINGS = DATA / "recordings"
BASE = RECORDINGS / "rtx-4090"


def kept(directory, table=TABLE):
    """The normal form of a recording kept under the test's data."""
    return sessions.normal_form(*sessions.read_recording(directory), table)


def table_without(change):
    """The repository's table after `change` has edited its document."""
    document = yaml.safe_load(sessions.TABLE.read_text())
    change(document)
    return sessions.Table(document)


def rules_of(document, record):
    entry = document["records"][record]
    return entry if isinstance(entry, list) else [entry]


def no_lane(record, when=None):
    def change(document):
        for rule in rules_of(document, record):
            if rule.get("when") == when:
                del rule["lane"]
    return change


def no_line_lane(lane_name):
    def change(document):
        for rule in document["lines"]:
            if rule.get("lane") == lane_name:
                del rule["lane"]
    return change


def no_graph(document):
    del document["records"]["HSTREAM_PIPELINE_INSPECTOR"]["graph"]


def keep_whole(record):
    def change(document):
        document["records"][record] = {"keep": True}
    return change


class Canned(unittest.TestCase):
    """Recordings the recorder made of master `de0d25c2f` on an RTX 4090 and on a Jetson Orin, and of four scratch
    builds with one edit each. They are kept as they were made, but for the account's name and the scratch
    directory, and are not made again when a session file changes: a recording names the session it is of by
    that file's hash.
    """

    maxDiff = None

    # (the rule, the session's recordings, the two of one build, the table without the rule)
    ORDER = [
        ("the mux's end of stream, by camera", "rtx-4090/source-error", (1, 9), no_line_lane("mux {source}")),
        ("the first batch", "rtx-4090/source-error", (1, 12), no_lane("HSTREAM_TIMING", " scope=startup step=first-batch ")),
        ("each preview branch's size", "rtx-4090/desktop-stitched", (1, 7), no_lane("HSTREAM_PREVIEW_RESOLUTION")),
        ("the pipeline's graph", "rtx-4090/desktop-stitched", (1, 7), no_graph),
        ("the detector's recovery after a seek", "rtx-4090/seek", (1, 2), keep_whole("HSTREAM_SEEK_INFERENCE")),
        # The browser session of the first recordings, which sought on the Stitched route with its layers on.
        ("the answer that a browser's seek is accepted", "rtx-4090-first-proof/browser-preview", (1, 2),
         no_lane("HSTREAM_PREVIEW_SEEK", '"status":"accepted"')),
    ]
    # (the edit, the session, what the comparison of the base with the edited build says)
    EDITS = [
        # The seek prints its answer before its timing record.
        ("a-swap", "seek", """
            session seek: 1 of 3 recordings differ from rtx-4090/seek/1 (2 base, 1 head)
              rtx-4090-a-swap/seek/1:
                lane main: 123 in base, 123 in head
                  after: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0 (output.log line 201)
                    base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000 (output.log line 203)
                  after: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=2 elapsed_ms=* source_pts_ns=0 (output.log line 245)
                    base: HSTREAM_SEEK status=ok generation=2 position_ns=0 (output.log line 247)
                  after: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=3 elapsed_ms=* source_pts_ns=0 (output.log line 289)
                    base: HSTREAM_SEEK status=ok generation=3 position_ns=30000000000 (output.log line 291)
                  after: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=4 elapsed_ms=* source_pts_ns=0 (output.log line 333)
                    base: HSTREAM_SEEK status=ok generation=4 position_ns=720000000000 (output.log line 335)
            """),
        # A progress reset is not acknowledged.
        ("b-drop", "desktop-play", """
            session desktop-play: 1 of 2 recordings differ from rtx-4090/desktop-play/1 (1 base, 1 head)
              rtx-4090-b-drop/desktop-play/1:
                steps:
                  11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: matched in base, timed out in head
                  and 24 of the steps after it not reached on one side
                end: status 0 in base, stopped by the recorder in head
                lane main: 292 in base, 63 in head
                  after: HSTREAM_PROCESS_PAUSE status=resumed generation=1
                    only base: HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1 (output.log line 181)
                    only base: HSTREAM_SEEK_PHASE phase=sources-stop (output.log line 184)
                    only base: HSTREAM_SEEK_PHASE phase=sources-create (output.log line 186)
                    only base: gstnvtracker: Successfully removed stream from low level tracker with Id 0. (output.log line 188)
                    only base: gstnvtracker: Successfully removed stream 0. (output.log line 189)
                    only base: gstnvtracker: Successfully removed stream 1. (output.log line 190)
                    and 224 more only base
                    only head: ERROR: User Interrupted.. (output.log line 200)
                and from there on: lane preview caps source0_gpu_preview_caps, lane preview caps source1_gpu_preview_caps, lane preview program, lane preview source0, lane preview stitched
            """),
        # The seek a discard sink refuses gives another reason.
        ("c-answer", "keys", """
            session keys: 1 of 2 recordings differ from rtx-4090/keys/1 (1 base, 1 head)
              rtx-4090-c-answer/keys/1:
                lane main: 214 in base, 214 in head
                  after: Pipeline running
                    only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active (output.log line 168)
                    only head: HSTREAM_SEEK status=rejected generation=1 reason=local-render-required (output.log line 168)
            """),
        # `p` acts only when a line end follows it.
        ("d-key", "keys", """
            session keys: 1 of 2 recordings differ from rtx-4090/keys/1 (1 base, 1 head)
              rtx-4090-d-key/keys/1:
                steps:
                  4 wait /Pipeline paused$/ within 30 s: matched in base, timed out in head
                  and 8 of the steps after it not reached on one side
                end: status 0 in base, stopped by the recorder in head
                lane main: 214 in base, 57 in head
                  after: Pipeline running
                    only base: Pipeline paused (output.log line 161)
                    only base: Pipeline running (output.log line 164)
                    only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active (output.log line 168)
                    only base: HSTREAM_PIPELINE_INSPECTOR {"elements":86,"generation":1,"kind":"graph","links":68,"requestId":9,"stage":0,"status":"ok","version":1} (output.log line 171)
                    only base:   element pipeline appIndex=0 bin=true factory=pipeline state=PLAYING type=GstPipeline (output.log line 171)
                    only base:   element pipeline/common_analytics_tee appIndex=0 bin=false factory=tee state=PLAYING type=GstTee (output.log line 171)
                    and 152 more only base
                    only head: ERROR: User Interrupted.. (output.log line 179)
            """),
    ]

    def test_every_session_has_a_recording(self):
        recorded = sorted(path.name for path in BASE.iterdir())
        self.assertEqual(recorded, sorted(path.stem for path in (HERE / "sessions").glob("*.yaml")))

    def test_a_recording_has_the_normal_form_kept_beside_it(self):
        found = sorted(RECORDINGS.rglob("normal.txt"))
        self.assertGreaterEqual(len(found), 16)
        for path in found:
            with self.subTest(recording=str(path.parent.relative_to(RECORDINGS))):
                form = kept(path.parent)
                self.assertEqual(form.unclassified, [])
                self.assertEqual(form.text(), path.read_text())

    def test_every_rule_but_a_few_is_used_by_a_recording(self):
        # What the table says of a record no recording holds rests on the made-up line of `EveryRule` alone.
        used = set()
        for path in RECORDINGS.rglob(sessions.RECORDING):
            used |= kept(path.parent).used
        rules = {rule["id"] for rules in TABLE.records.values() for rule in rules} | {rule["id"] for rule in TABLE.lines}
        self.assertEqual(sorted(rules - used), sorted(self.UNSEEN))

    # The watchdog's line: a run that stalls is not one of the sessions.
    UNSEEN = [r"line ^Timed run saw no video-time progress for \d+ wall-clock seconds; stopping$"]

    def test_two_recordings_of_one_build_are_equal_by_the_rule_that_says_they_may_differ(self):
        self.assertTrue(self.ORDER)
        for rule, session, (first, second), change in self.ORDER:
            with self.subTest(rule=rule):
                one, other = RECORDINGS / session / str(first), RECORDINGS / session / str(second)
                self.assertEqual(kept(one).text(), kept(other).text())
                without = table_without(change)
                self.assertNotEqual(kept(one, without).identity(), kept(other, without).identity(),
                                    "these two recordings do not show why the rule is there")

    def test_a_crash_of_the_application_is_told_by_its_end(self):
        # Master died of SIGSEGV in a browser's seek in three of the ten recordings of `browser-seek`.
        said = []
        status = sessions.compare([BASE / "browser-seek"], TABLE, said.append)
        self.assertEqual(status, 1)
        self.assertEqual("\n".join(said).replace(str(RECORDINGS) + "/", ""), textwrap.dedent("""
            session browser-seek: 1 of 2 recordings differ from rtx-4090/browser-seek/1 (2 first)
              rtx-4090/browser-seek/4:
                steps:
                  5 wait /^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")(?=.*"status":"(completed|failed)")/ within 120 s: matched in first, the application ended first in other
                  and 3 of the steps after it not reached on one side
                end: status 0 in first, signal SIGSEGV in other
                lane main: 88 in first, 82 in other
                  after: Pipeline running
                    only first: HSTREAM_SEEK_TIMING generation=7 elapsed_ms=* source_pts_ns=0 (output.log line 244)
                    only first: HSTREAM_SEEK status=ok generation=7 position_ns=20000000000 (output.log line 246)
                    only first: HSTREAM_PREVIEW_SEEK {"positionNs":"20000000000","reason":"","requestId":"7","resultTopology":"2","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":"0","stage":0,"status":"completed","topology":"1","version":1} (output.log line 248)
                    only first: HSTREAM_PREVIEW_TRANSPORT run=5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10 topology=2 admitted=* encoded=* packetized=* presented=0 rejected-presented=0 probe-failures=0 (output.log line 256)
                    only first: HSTREAM_PLAYER_OVERLAY renders=* launches=* upload-bytes=* device-bytes=6586368 suppressed=0 rejected-commands=0 (output.log line 259)
                    only first: App run successful (output.log line 260)
                and from there on: lane mux 0, lane mux 1, lane overlay artifact, game
            """).strip("\n"))

    def test_an_edit_of_the_application_is_caught_and_named(self):
        self.assertTrue(self.EDITS)
        for edit, session, expected in self.EDITS:
            with self.subTest(edit=edit):
                said = []
                status = sessions.compare([BASE / session, RECORDINGS / ("rtx-4090-" + edit) / session], TABLE, said.append)
                self.assertEqual(status, 1)
                self.assertEqual("\n".join(said).replace(str(RECORDINGS) + "/", ""), textwrap.dedent(expected).strip("\n"))


# --- The recorder, against the stand-in ------------------------------------------------------------------------------


class StandIn(unittest.TestCase):
    """A fixture, a stand-in to start and sessions of it: quick ones, with the application's own protocol."""

    PLAY = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_PROGRESS processed_ns=[1-9]", "within": 20}]

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)
        self.state = self.directory / "fixture"
        (self.state / "hstream-ui").mkdir(parents=True)
        for name in ("config.yaml", "hm_project.pto", "mapping_0000.tif", "seam_file.png", "stitching_generation_id",
                     "hstream-ui/play_tracker_config.yaml"):
            (self.state / name).write_text(name + "\n")
        self.chapters = []
        for name in ("GX010106.MP4", "GX010107.MP4"):
            (self.directory / name).write_text("video\n")
            self.chapters.append(self.directory / name)
        # The stand-in is started as a program of its own, by this test's interpreter.
        self.cli = self.directory / "hstream-cli"
        self.cli.write_text(f'#!/bin/sh\nexec "{sys.executable}" -B "{DATA / "stand_in_cli.py"}" "$@"\n')
        self.cli.chmod(0o755)
        self.work = self.directory / "work"
        self.count = 0
        # A case that hangs is a failure, not a test that never ends.
        signal.signal(signal.SIGALRM, self.hung)
        signal.alarm(120)
        self.addCleanup(signal.alarm, 0)

    def hung(self, _number, _frame):
        raise AssertionError("the case did not end in two minutes")

    def session(self, steps, arguments=("--enable-sinks=FAKE",), desktop=True, name="case", **launch):
        document = {"description": "A case.",
                    "launch": dict({"desktop": desktop, "arguments": ["-g", "{game}", *arguments]}, **launch),
                    "steps": steps}
        path = self.directory / f"{name}.yaml"
        path.write_text(yaml.safe_dump(document))
        return sessions.load_session(path)

    def record(self, session, grace=2.0):
        self.count += 1
        target = self.directory / "recordings" / session["name"] / str(self.count)
        sessions.prepare_work(self.work)
        value = sessions.record_once(session, self.cli, self.work.resolve(), target, self.state, self.chapters, grace=grace)
        return value, target

    def outcomes(self, value):
        return [step["outcome"] for step in value["steps"]]

    def said(self, target):
        return (target / sessions.OUTPUT).read_text()


class Recorder(StandIn):
    def test_a_session_runs_to_its_end_and_everything_is_kept(self):
        value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "ended"])
        self.assertEqual(value["end"], "status 0")
        self.assertTrue(sessions.complete(value))
        output = self.said(target)
        self.assertIn("HSTREAM_STARTUP stage=configuration ", output)
        self.assertTrue(output.endswith("App run successful\n"))
        timeline = (target / sessions.TIMELINE).read_text()
        self.assertRegex(timeline, r"(?m)^\d{10}\.\d{6} >> step 3 send \"q\": sent$")
        self.assertRegex(timeline, r"(?m)^\d{10}\.\d{6} << \*\* INFO: <bus_callback:509>: Pipeline running$")
        # What was read is what the form is made of, and the recording is found again.
        self.assertEqual(sessions.read_recording(target)[1], output)
        self.assertEqual(sessions.recordings_under(self.directory / "recordings"), [target])

    def test_the_last_line_is_kept_without_its_line_end(self):
        value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}],
                                                 arguments=("--enable-sinks=FAKE", "--stand-in=no-newline")))
        self.assertTrue(self.said(target).endswith("App run successful"))
        self.assertIn("App run successful", sessions.normal_form(value, self.said(target), TABLE).sections["lane main"])

    def test_the_desktops_protocol_names_the_recorder_as_the_parent(self):
        _, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
        self.assertEqual(seen["HSTREAM_UI_PARENT_PID"], str(os.getpid()))
        self.assertNotIn("refused a stale", self.said(target))

    def test_a_launch_that_is_not_the_desktops_names_no_parent(self):
        value, target = self.record(self.session([{"wait": "Pipeline running$", "within": 20}, {"send": "q"}, {"exit": 20}],
                                                 desktop=False))
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
        self.assertNotIn("HSTREAM_UI_PARENT_PID", seen)
        self.assertNotIn("HSTREAM_STARTUP", self.said(target))
        self.assertEqual(value["end"], "status 0")

    def test_the_application_gets_an_environment_built_from_nothing(self):
        os.environ["HM_CONFIG_ROOT"] = "/a/callers/configuration"
        os.environ["HSTREAM_CALIBRATION_PENDING"] = "1"
        self.addCleanup(os.environ.pop, "HM_CONFIG_ROOT")
        self.addCleanup(os.environ.pop, "HSTREAM_CALIBRATION_PENDING")
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], environment={"HSTREAM_RENDER_AUDIO_MUTED": "0"})
        self.record(session)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        environment = seen["environment"]
        work = str(self.work.resolve())
        # PWD is the shell's that starts the stand-in here; the recorder sets no such thing.
        # PWD is the shell's that starts the stand-in, and LC_CTYPE its interpreter's, which says so in its own
        # environment when it is started without a locale.
        self.assertEqual(set(environment) - {"HOME", "PATH", "USER", "LOGNAME", "LANG", "LC_ALL", "PWD", "LC_CTYPE"}, {
            "TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "HM_GAME_DIR",
            "HM_OUTPUT_WORK_DIR", "HSTREAM_USER_CONFIG_SNAPSHOT", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR",
            "HSTREAM_SCOREBOARD_BROWSER", "ALSA_CONFIG_PATH", "HSTREAM_UI_PARENT_PID", "HSTREAM_RENDER_AUDIO_MUTED"})
        for name in ("TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "HM_GAME_DIR",
                     "HM_OUTPUT_WORK_DIR", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR"):
            self.assertTrue(environment[name].startswith(work + "/"), name)
            self.assertTrue(os.path.isdir(environment[name]), name)
        self.assertEqual(stat.S_IMODE(os.stat(environment["XDG_RUNTIME_DIR"]).st_mode), 0o700)
        # The user configuration is the repository's empty one, and the sound device plays nothing.
        self.assertEqual(yaml.safe_load(pathlib.Path(environment["HSTREAM_USER_CONFIG_SNAPSHOT"]).read_text())["values"], {})
        self.assertIn("type null", pathlib.Path(environment["ALSA_CONFIG_PATH"]).read_text())
        self.assertEqual(seen["arguments"], ["-g", "session", "--enable-sinks=FAKE"])
        self.assertEqual(seen["directory"], work)

    def test_the_game_is_a_private_copy_and_the_fixture_is_not_written(self):
        before = {path.name: path.read_bytes() for path in self.state.rglob("*") if path.is_file()}
        value, _ = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        game = self.work / "games/session"
        self.assertTrue(all((game / chapter.name).is_symlink() for chapter in self.chapters))
        self.assertEqual((game / "GX010106.MP4").resolve(), self.chapters[0].resolve())
        self.assertEqual({path.name: path.read_bytes() for path in self.state.rglob("*") if path.is_file()}, before)
        # What the run did to its copy is in the recording: the settings saved again, the tracker's file added.
        self.assertEqual(value["game"], ["changed config.yaml", "added hstream-runtime",
                                         f"added hstream-runtime/{next((game / '_hockeymon/hstream-runtime').iterdir()).name}"])
        self.assertEqual(value["output"], ["session", "session/stand-in-output.log"])

    def test_every_run_starts_from_the_fixtures_state(self):
        clean = self.session([{"exit": 20}], arguments=("--clean",), desktop=False, name="clean")
        first, _ = self.record(clean)
        removed = ["removed hm_project.pto", "removed mapping_0000.tif", "removed seam_file.png", "removed stitching_generation_id"]
        self.assertEqual(first["game"], removed)
        state = self.work / "games/session/_hockeymon"
        self.assertFalse((state / "seam_file.png").exists())
        untouched = (state / "hstream-ui/play_tracker_config.yaml").stat().st_ctime_ns
        # The next run finds what the clean removed, and removes it again.
        second, _ = self.record(clean)
        self.assertEqual(second["game"], removed)
        # A file no run changed stays where it was.
        self.assertEqual((state / "hstream-ui/play_tracker_config.yaml").stat().st_ctime_ns, untouched)
        play, _ = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertNotIn("removed seam_file.png", play["game"])
        self.assertEqual((state / "seam_file.png").read_text(), "seam_file.png\n")
        # And what a run added is gone before the next.
        again, _ = self.record(clean)
        self.assertEqual(again["game"], removed)

    def test_a_runs_own_directories_are_new_for_every_run(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        self.record(session)
        for name in ("output/session/left-by-the-run-before.mkv", "config/hstream-ui/settings.ini", "state/old.log"):
            (self.work / "run" / name).parent.mkdir(parents=True, exist_ok=True)
            (self.work / "run" / name).write_text("left\n")
        value, _ = self.record(session)
        self.assertEqual(value["output"], ["session", "session/stand-in-output.log"])
        self.assertFalse((self.work / "run/config/hstream-ui").exists())
        self.assertFalse((self.work / "run/state/old.log").exists())

    def test_a_claim_a_killed_run_left_does_not_stop_the_next(self):
        hang = self.session(self.PLAY + [{"signal": "TERM"}, {"exit": 20}], name="killed")
        value, _ = self.record(hang)
        self.assertEqual(value["end"], "signal SIGTERM")
        self.assertIn("added game-operation.yaml", value["game"])
        value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual(value["end"], "status 0")
        self.assertNotIn("is in use", self.said(target))

    def test_a_key_is_sent_as_its_byte(self):
        keys = self.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 20}, {"send": "r"},
                            {"wait": "Pipeline running$", "within": 20}, {"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(keys))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "matched", "sent", "matched", "sent", "ended"])
        kept = sessions.normal_form(value, self.said(target), TABLE).sections["lane main"]
        self.assertEqual([line for line in kept if line.startswith("Pipeline ")],
                         ["Pipeline ready", "Pipeline running", "Pipeline paused", "Pipeline running"])

    def test_an_application_that_waits_for_the_line_does_not_answer_a_key(self):
        keys = self.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 1}, {"send": "q"}, {"exit": 20}]
        value, _ = self.record(self.session(keys, arguments=("--enable-sinks=FAKE", "--stand-in=key-at-line-end")))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "timed out", "not reached", "not reached"])
        self.assertEqual(value["end"], "stopped by the recorder")
        self.assertFalse(sessions.complete(value))

    def test_a_wait_begins_after_the_line_the_wait_before_it_found(self):
        # `Pipeline running` is printed at the start and after the resume: the second wait finds the second.
        steps = self.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 20}, {"send": "r"},
                             {"wait": "Pipeline running$", "within": 20}, {"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps))
        lines = self.said(target).split("\n")
        first, second = value["steps"][0]["line"], value["steps"][5]["line"]
        self.assertLess(first, second)
        self.assertTrue(lines[first - 1].endswith("Pipeline running"))
        self.assertTrue(lines[second - 1].endswith("Pipeline running"))
        self.assertTrue(any(line.endswith("Pipeline paused") for line in lines[first:second - 1]))

    def test_a_wait_gives_up_at_its_deadline_and_the_application_is_stopped(self):
        began = time.monotonic()
        value, target = self.record(self.session([{"wait": "^HSTREAM_NEVER", "within": 0.5}, {"send": "q"}, {"exit": 20}]))
        self.assertLess(time.monotonic() - began, 10)
        self.assertEqual(self.outcomes(value), ["timed out", "not reached", "not reached"])
        self.assertEqual(value["end"], "stopped by the recorder")
        # It was interrupted, as a Stop does, and ended by itself: its claim is gone.
        self.assertIn("User Interrupted", self.said(target))
        self.assertNotIn("added game-operation.yaml", value["game"])

    def test_an_application_that_ends_first_is_said_so(self):
        steps = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_NEVER", "within": 20}, {"exit": 20}]
        began = time.monotonic()
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=exit=7")))
        self.assertLess(time.monotonic() - began, 10, "the wait went on after the application had ended")
        self.assertEqual(self.outcomes(value), ["matched", "the application ended first", "not reached"])
        self.assertEqual(value["end"], "status 7")
        self.assertIn("INTERNAL: App run failed", sessions.normal_form(value, self.said(target), TABLE).sections["lane main"])

    def test_an_application_that_crashes_is_recorded_with_its_signal(self):
        # The application's output closes before its status can be read. The RTX 4090's recordings hold one such
        # end: master died of SIGSEGV in a browser's seek once in forty runs.
        steps = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_NEVER", "within": 20}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=crash")))
        self.assertEqual(self.outcomes(value), ["matched", "the application ended first", "not reached"])
        self.assertEqual(value["end"], "signal SIGSEGV")
        self.assertFalse(sessions.complete(value))
        self.assertIn("ended status=-11 ", (target / sessions.TIMELINE).read_text())

    def test_an_application_that_is_still_dying_of_its_signal_when_it_is_stopped_died_of_that_signal(self):
        # Its output has closed and its status does not come: it is writing its core, which takes a Jetson longer
        # than the recorder waits. The recorder stops it, and it ends by the signal that began its end.
        steps = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_NEVER", "within": 20}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=crash-slowly")))
        self.assertEqual(self.outcomes(value), ["matched", "the application ended first", "not reached"])
        self.assertIn("ended status=-11 stopped=1 ", (target / sessions.TIMELINE).read_text())
        self.assertEqual(value["end"], "signal SIGSEGV")

    def test_an_application_the_recorders_interrupt_ended_was_stopped_by_the_recorder(self):
        # The stand-in takes no interrupt before it plays on: the recorder's own signal ends it.
        steps = [{"wait": "^HSTREAM_NEVER", "within": 0.5}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=die-of-interrupt")))
        self.assertIn("ended status=-2 stopped=1 ", (target / sessions.TIMELINE).read_text())
        self.assertEqual(value["end"], "stopped by the recorder")

    def test_an_application_that_ended_is_seen_though_something_holds_its_output(self):
        steps = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_NEVER", "within": 30}, {"exit": 20}]
        began = time.monotonic()
        value, _ = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-child",
                                                              "--stand-in=exit=7")), grace=0.5)
        self.assertLess(time.monotonic() - began, 15, "the wait went on to its deadline")
        self.assertEqual(self.outcomes(value), ["matched", "the application ended first", "not reached"])
        self.assertEqual(value["end"], "status 7")
        self.assertEqual(sessions.group_processes(value["process"]), [])

    def test_two_waits_for_one_pattern_find_two_lines(self):
        steps = [{"wait": "Pipeline (ready|running)$", "within": 20}, {"wait": "Pipeline (ready|running)$", "within": 20},
                 {"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps))
        lines = self.said(target).split("\n")
        found = [lines[step["line"] - 1] for step in value["steps"][:2]]
        self.assertEqual([line.rsplit(" ", 1)[1] for line in found], ["ready", "running"])

    def test_a_session_that_gives_up_on_a_stopped_application_lets_it_end_by_itself(self):
        steps = self.PLAY + [{"signal": "STOP"}, {"wait": "^HSTREAM_NEVER", "within": 0.3}, {"exit": 20}]
        value, target = self.record(self.session(steps))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "timed out", "not reached"])
        self.assertEqual(value["end"], "stopped by the recorder")
        # It was continued, took the interrupt and released its game: nothing had to be killed.
        self.assertIn("User Interrupted", self.said(target))
        self.assertNotIn("added game-operation.yaml", value["game"])

    def test_an_application_that_ignores_the_interrupt_is_killed(self):
        steps = self.PLAY + [{"wait": "^HSTREAM_NEVER", "within": 0.3}, {"exit": 20}]
        value, _ = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=ignore-interrupt")), grace=0.5)
        self.assertEqual(value["end"], "stopped by the recorder")
        self.assertEqual(sessions.group_processes(value["process"]), [])
        self.assertIn("added game-operation.yaml", value["game"])

    def test_what_the_application_started_does_not_outlive_the_recording(self):
        # The stand-in's helper ignores the interrupt: it is killed when the grace is over, with its group.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        began = time.monotonic()
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-child")), grace=0.5)
        self.assertEqual(value["end"], "status 0")
        self.assertEqual(sessions.group_processes(value["process"]), [])
        self.assertLess(time.monotonic() - began, 15)
        self.assertGreaterEqual(time.monotonic() - began, 0.5, "the helper was not given its grace")
        self.assertTrue(self.said(target).endswith("App run successful\n"))

    def test_the_desktops_pause_stops_the_process_and_lets_it_go_on(self):
        steps = self.PLAY + [{"send": "@process-pause 1\n"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=prepared generation=1$", "within": 20},
                             {"signal": "STOP"}, {"idle": 0.3}, {"signal": "CONT"}, {"send": "@process-resume 1\n"},
                             {"wait": "^HSTREAM_PROCESS_PAUSE status=resumed generation=1$", "within": 20},
                             {"send": "@reset-progress-rate 1\n"},
                             {"wait": "^HSTREAM_PROGRESS status=reset generation=1 ", "within": 20}, {"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps))
        self.assertTrue(sessions.complete(value), self.outcomes(value))
        timeline = (target / sessions.TIMELINE).read_text().split("\n")
        stopped = next(index for index, line in enumerate(timeline) if ">> step 5 signal STOP" in line)
        resumed = next(index for index, line in enumerate(timeline) if ">> step 7 signal CONT" in line)
        # Nothing was printed while the process was stopped.
        self.assertEqual([line for line in timeline[stopped + 1:resumed] if " << " in line and "HSTREAM_" in line], [])

    def test_a_signal_goes_to_everything_the_application_started(self):
        # The desktop signals its runner's process group. The stand-in's helper ignores an interrupt and ends at
        # the session's TERM with the application; left alone it would be there until the grace is over.
        steps = self.PLAY + [{"signal": "TERM"}, {"exit": 20}]
        began = time.monotonic()
        value, _ = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-child")), grace=8.0)
        self.assertEqual(value["end"], "signal SIGTERM")
        self.assertLess(time.monotonic() - began, 6.0, "the helper was not signalled with the application")
        self.assertEqual(sessions.group_processes(value["process"]), [])

    def test_an_interrupt_ends_the_run_as_a_stop_does(self):
        value, target = self.record(self.session(self.PLAY + [{"signal": "INT"}, {"exit": 20}]))
        self.assertEqual((self.outcomes(value), value["end"]), (["matched", "matched", "sent", "ended"], "status 0"))
        self.assertIn("ERROR: User Interrupted..", sessions.normal_form(value, self.said(target), TABLE).sections["lane main"])

    def test_closing_the_input_is_a_step(self):
        steps = self.PLAY + [{"close": "stdin"}, {"wait": "^stand-in: the input was closed$", "within": 10},
                             {"signal": "INT"}, {"exit": 20}]
        value, _ = self.record(self.session(steps))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "done", "matched", "sent", "ended"])

    def test_idle_waits(self):
        steps = self.PLAY + [{"idle": 0.4}, {"send": "q"}, {"exit": 20}]
        value, _ = self.record(self.session(steps))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "done", "sent", "ended"])
        # Each step's time is kept to a thousandth of a second.
        self.assertGreaterEqual(value["steps"][2]["seconds"] - value["steps"][1]["seconds"], 0.398)

    def test_a_wait_finds_a_last_line_that_has_no_line_end(self):
        steps = self.PLAY + [{"send": "q"}, {"wait": "^App run successful$", "within": 10}, {"exit": 20}]
        value, _ = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=no-newline")))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "matched", "ended"])

    def test_a_sessions_own_line_rules_go_with_its_recording(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        session["lines"] = [{"match": "^HStream diagnostics: ", "why": "this session keeps it"}]
        value, target = self.record(session)
        kept = sessions.normal_form(*sessions.read_recording(target), TABLE).sections["lane main"]
        self.assertTrue(any(line.startswith("HStream diagnostics: {state}/hstream/diagnostics/run-") for line in kept), kept)

    def test_remove_takes_one_of_the_games_links_and_nothing_else(self):
        value, _ = self.record(self.session(self.PLAY + [{"remove": "GX010107.MP4"}, {"send": "q"}, {"exit": 20}]))
        self.assertEqual(self.outcomes(value)[2], "done")
        self.assertFalse((self.work / "games/session/GX010107.MP4").exists())
        self.assertEqual(self.chapters[1].read_text(), "video\n")
        with self.assertRaises(sessions.Refused):
            self.record(self.session(self.PLAY + [{"remove": "_hockeymon"}, {"send": "q"}, {"exit": 20}]))
        # The application was stopped all the same.
        self.assertFalse((self.work / "games/session/_hockeymon/game-operation.yaml").exists())

    def test_an_exit_that_does_not_come_is_a_timed_out_step(self):
        value, _ = self.record(self.session(self.PLAY + [{"exit": 0.3}]))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "timed out"])
        self.assertEqual(value["end"], "stopped by the recorder")

    def test_a_bounded_run_ends_by_itself(self):
        steps = [{"wait": r"^Bounded run: the cameras deliver \d+ pairs$", "within": 20}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "-t", "2")))
        self.assertTrue(sessions.complete(value))
        self.assertIn("Bounded run: the cameras deliver 120 pairs",
                      sessions.normal_form(value, self.said(target), TABLE).sections["lane main"])

    def test_a_port_is_chosen_for_the_launch_and_named_in_the_form(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}],
                               arguments=("--enable-sinks=FAKE", "--options=pipeline.sink4.webrtc-port={port}"), port=True)
        value, _ = self.record(session)
        port = value["per_run"]["port"]
        self.assertTrue(1024 < int(port) < 65536)
        self.assertEqual(value["arguments"][-1], "--options=pipeline.sink4.webrtc-port=" + port)
        kept = sessions.normal_form(value, f"runtime preview listens on port {port}\n", TABLE).sections["lane main"]
        self.assertEqual(kept, ["runtime preview listens on port {port}"])

    def test_windows_need_a_display(self):
        display = os.environ.pop("DISPLAY", None)
        if display is not None:
            self.addCleanup(os.environ.__setitem__, "DISPLAY", display)
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], windows=["program", "stitched"])
        with self.assertRaises(sessions.Refused) as refusal:
            self.record(session)
        self.assertIn("a session with preview windows needs ", str(refusal.exception))

    def test_two_recordings_of_one_session_are_equal_and_a_camera_branchs_record_moves(self):
        seek = self.PLAY + [{"send": "@seek 20000000000 1\n"}, {"wait": r"^HSTREAM_SEEK status=\w+ generation=1 ", "within": 20},
                            {"send": "@set-render-audio-muted 1\n"}, {"wait": "^HSTREAM_RENDER_AUDIO ", "within": 20},
                            {"send": "q"}, {"exit": 20}]
        session = self.session(seek, arguments=("--enable-sinks=RENDER",), name="seek")
        forms = []
        orders = set()
        for _ in range(8):
            value, target = self.record(session)
            output = self.said(target)
            forms.append(sessions.normal_form(value, output, TABLE))
            records = [line for line in output.split("\n") if line.startswith("HSTREAM_")]
            orders.add(next(index for index, line in enumerate(records) if line.startswith("HSTREAM_PREVIEW_RESOLUTION "))
                       - next(index for index, line in enumerate(records) if " step=video " in line))
        self.assertEqual(len({found.identity() for found in forms}), 1, forms[0].text())
        self.assertEqual(forms[0].unclassified, [])
        self.assertIn("HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", forms[0].sections["lane main"])
        self.assertIn("HSTREAM_RENDER_AUDIO muted=1 branches=1", forms[0].sections["lane main"])
        # The stand-in's camera branch reports from a thread of its own: over eight starts it came on both sides
        # of the main thread's record. Without the lane these forms would differ.
        self.assertGreater(len(orders), 1, "the stand-in's two threads always came in one order")
        status = sessions.compare([self.directory / "recordings"], TABLE, lambda line: None)
        self.assertEqual(status, 0)


class BrokenApplication(StandIn):
    """What the comparison says of an application that a change broke, session against session."""

    SESSION = StandIn.PLAY + [
        {"send": "@process-pause 1\n"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=prepared generation=1$", "within": 2},
        {"send": "@process-resume 1\n"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=resumed generation=1$", "within": 20},
        {"send": "@seek 20000000000 1\n"}, {"wait": r"^HSTREAM_SEEK status=\w+ generation=1 ", "within": 20},
        {"send": "q"}, {"exit": 20}]

    def versus(self, behaviour, sinks="RENDER"):
        base = self.session(self.SESSION, arguments=(f"--enable-sinks={sinks}",), name="play")
        head = self.session(self.SESSION, arguments=(f"--enable-sinks={sinks}", f"--stand-in={behaviour}"), name="play")
        # The broken application is another program, not another session: the session file is the same one.
        self.assertNotEqual(base["arguments"], head["arguments"])
        head["sha256"] = base["sha256"]
        for side, session in (("base", base), ("head", head)):
            self.count += 1
            sessions.prepare_work(self.work)
            sessions.record_once(session, self.cli, self.work.resolve(), self.directory / side / "play" / "1", self.state,
                                 self.chapters, grace=2.0)
        said = []
        status = sessions.compare([self.directory / "base", self.directory / "head"], TABLE, said.append)
        return status, "\n".join(said)

    def test_the_same_application_twice_is_equal(self):
        self.assertEqual(self.versus("nothing"), (0, "session play: 2 recordings equal (1 base, 1 head)"))

    def test_two_acknowledgements_swapped(self):
        status, said = self.versus("swap-seek-records")
        self.assertEqual(status, 1)
        self.assertIn("these two come in the other order:", said)
        self.assertIn("base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0", said)
        self.assertIn("base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", said)

    def test_an_acknowledgement_dropped(self):
        status, said = self.versus("drop-pause-answer")
        self.assertEqual(status, 1)
        self.assertIn("4 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 2 s: matched in base, timed out in head",
                      said)
        self.assertIn("and 6 of the steps after it not reached on one side", said)
        self.assertIn("end: status 0 in base, stopped by the recorder in head", said)
        # The record that is missing is the first thing the main lane shows.
        self.assertIn("after: Pipeline running\n        only base: HSTREAM_PROCESS_PAUSE status=prepared generation=1", said)

    def test_a_commands_answer_changed(self):
        status, said = self.versus("seek-answer", sinks="FAKE")
        self.assertEqual(status, 1)
        self.assertIn("only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active", said)
        self.assertIn("only head: HSTREAM_SEEK status=rejected generation=1 reason=local-render-required", said)

    def test_a_key_that_waits_for_its_line(self):
        self.SESSION = StandIn.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 1}, {"send": "q"}, {"exit": 20}]
        status, said = self.versus("key-at-line-end", sinks="FAKE")
        self.assertEqual(status, 1)
        self.assertIn("4 wait /Pipeline paused$/ within 1 s: matched in base, timed out in head", said)
        self.assertIn("only base: Pipeline paused", said)

    def test_a_record_no_table_knows(self):
        status, said = self.versus("new-record")
        self.assertEqual(status, 2)
        self.assertIn("the table does not classify HSTREAM_NEW_RECORD", said)
        self.assertIn("only head: HSTREAM_NEW_RECORD value=1", said)


class CommandLine(StandIn):
    def run_tool(self, *arguments):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = sessions.main([str(argument) for argument in arguments])
        return status, out.getvalue(), err.getvalue()

    def common(self, session):
        return ["record", "--session", self.directory / f"{session}.yaml", "--cli", self.cli, "--state", self.state,
                "--chapters", *self.chapters, "--work", self.work, "--out", self.directory / "out", "--grace-seconds", "1"]

    def test_record_then_compare_then_normal(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        status, said, _ = self.run_tool(*self.common("play"), "--runs", "2")
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [f"{self.directory}/out/play/1: status 0", f"{self.directory}/out/play/2: status 0"])
        # More recordings are numbered on.
        status, said, _ = self.run_tool(*self.common("play"))
        self.assertEqual(said.splitlines(), [f"{self.directory}/out/play/3: status 0"])
        status, said, _ = self.run_tool("compare", self.directory / "out")
        self.assertEqual((status, said), (0, "session play: 3 recordings equal (3 first)\n"))
        status, said, _ = self.run_tool("normal", self.directory / "out/play/2")
        self.assertEqual(status, 0)
        self.assertTrue(said.startswith("session\n  play "))
        self.assertIn("\n  HSTREAM_TIMING scope=stitcher step=load-masks ms=*\n  HSTREAM_STITCHER class=CudaStitchPano cameras=2\n", said)
        self.assertIn("\nlane preview caps source0_gpu_preview_caps\n  HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps ", said)

    def test_a_session_that_does_not_run_to_its_end_is_a_status_of_its_own(self):
        self.session([{"wait": "^HSTREAM_NEVER", "within": 0.3}, {"exit": 20}], name="stuck")
        status, said, _ = self.run_tool(*self.common("stuck"))
        self.assertEqual(status, 3)
        self.assertIn("stopped by the recorder; the session did not run to its end", said)

    def test_a_work_directory_the_tool_did_not_make_is_refused(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        self.work.mkdir()
        (self.work / "somebodys-game").mkdir()
        status, _, said = self.run_tool(*self.common("play"))
        self.assertEqual(status, 2)
        self.assertIn("was not made by this tool", said)
        self.assertEqual(sorted(path.name for path in self.work.iterdir()), ["somebodys-game"])

    def test_a_claimed_fixture_is_refused(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        (self.state / "game-operation.yaml").write_text("pid: 1\n")
        status, _, said = self.run_tool(*self.common("play"))
        self.assertEqual(status, 2)
        self.assertIn("is claimed by a run", said)

    def test_compare_takes_one_directory_or_two(self):
        status, _, said = self.run_tool("compare", self.directory, self.directory, self.directory)
        self.assertEqual(status, 2)
        self.assertIn("one directory of recordings or two", said)

    def test_normal_reports_a_record_the_table_does_not_name(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", "--stand-in=new-record"),
                     name="play")
        self.run_tool(*self.common("play"))
        status, said, err = self.run_tool("normal", self.directory / "out/play/1")
        self.assertEqual(status, 2)
        self.assertIn("HSTREAM_NEW_RECORD value=1", said)
        self.assertIn("the table does not classify HSTREAM_NEW_RECORD", err)

    def test_a_recorder_that_is_told_to_end_stops_its_application_first(self):
        self.session(self.PLAY + [{"wait": "^HSTREAM_NEVER", "within": 60}, {"exit": 20}], name="long")
        ready = self.directory / "out/long/1" / sessions.TIMELINE
        child = os.fork()
        if child == 0:
            # The recorder, as a process of its own, so that a signal to it is not a signal to this test.
            status = 70
            try:
                os.setsid()
                with open(self.directory / "recorder.log", "w") as log:
                    os.dup2(log.fileno(), 1)
                    os.dup2(log.fileno(), 2)
                status = sessions.main([str(argument) for argument in self.common("long")]) or 0
            except BaseException as error:  # whatever happens, this process is not the test
                print(repr(error), file=sys.stderr, flush=True)
            finally:
                os._exit(status)
        try:
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline and not (ready.exists() and "step 2 " in ready.read_text()):
                time.sleep(0.05)
            self.assertTrue(ready.exists(), (self.directory / "recorder.log").read_text())
            self.assertIn("step 2 ", ready.read_text())
            os.kill(child, signal.SIGTERM)
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline and os.waitpid(child, os.WNOHANG) == (0, 0):
                time.sleep(0.05)
        finally:
            with contextlib.suppress(ProcessLookupError):
                os.killpg(child, signal.SIGKILL)
        # The application took the interrupt and released its game before the recorder went.
        self.assertIn("User Interrupted", ready.read_text())
        self.assertFalse((self.work / "games/session/_hockeymon/game-operation.yaml").exists())


if __name__ == "__main__":
    unittest.main()
