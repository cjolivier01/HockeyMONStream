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
import re
import signal
import stat
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest
import unittest.mock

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
        # A step is (what it is, what it came to), and for a wait that found its line, that line's number.
        "steps": [dict({"step": step[0], "outcome": step[1]}, **({"line": step[2]} if len(step) > 2 else {})) for step in steps],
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


def lane(printed, **more):
    """The records of the normal form of what was printed."""
    return form(printed, **more).sections.get(sessions.RECORDS, [])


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
          environment: {HSTREAM_RENDER_AUDIO_MUTED: "1"}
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

    def test_a_session_sets_only_the_environment_the_recorder_allows(self):
        # Where the game, the output, the settings, the caches and the home are is the recorder's to say: a
        # session that named one of these ran its application on a game outside the work directory.
        for name in ("HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HM_CONFIG_ROOT", "HOME", "PATH", "USER", "LOGNAME", "LANG",
                     "LC_ALL", "TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR",
                     "HSTREAM_USER_CONFIG_SNAPSHOT", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR",
                     "HSTREAM_SCOREBOARD_BROWSER", "HSTREAM_UI_PARENT_PID", "ALSA_CONFIG_PATH", "DISPLAY", "XAUTHORITY",
                     "LD_LIBRARY_PATH", "LD_PRELOAD", "GST_PLUGIN_PATH", "HSTREAM_JOB_MANAGED_RUNTIME", "ANOTHER_NAME"):
            with self.subTest(name=name):
                self.refused(f"launch:\n  arguments: []\n  environment: {{{name}: /somewhere}}\nsteps:\n  - exit: 1\n",
                             f"launch.environment sets {name}")
        for name in sessions.SESSION_ENVIRONMENT:
            with self.subTest(name=name):
                session = self.session(f"launch:\n  arguments: []\n  environment: {{{name}: '1'}}\nsteps:\n  - exit: 1\n")
                self.assertEqual(session["environment"], {name: "1"})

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
        self.refused("records:\n  HSTREAM_X: {keep: true, counted: [renders]}\n", "says why")

    def test_a_rule_for_some_sessions_or_for_a_waited_record_says_why(self):
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true, sessions: [keys]}\n    - {keep: true}\n", "says why")
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true, found_by_a_wait: true}\n    - {keep: true}\n", "says why")

    def test_sessions_are_named_in_a_list(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, sessions: keys, why: because}\n", "a list of session names")
        self.refused("records:\n  HSTREAM_X: {keep: true, sessions: [], why: because}\n", "a list of session names")
        self.refused("records:\n  HSTREAM_X: {keep: true, found_by_a_wait: false, why: because}\n", "true or absent")

    def test_a_lane_says_why_and_where_it_ends(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, until: '^x'}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, why: a thread}\n", "`until`, or the one it may follow")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, until: '^x', past: '^y', why: a thread}\n",
                     "`until`, or the one it may follow")
        self.refused("records:\n  HSTREAM_X: {keep: true, until: '^x'}\n", "names no lane")
        self.refused("records:\n  HSTREAM_X: {keep: true, from: '^x'}\n", "names no lane")
        self.refused("lines:\n  - {match: '^x', lane: other, why: a thread}\n", "`until`, or the one it may follow")
        table = sessions.Table(yaml.safe_load("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', past: '^b', why: a thread}\n"))
        self.assertEqual([rule["lane"] for rule in table.lanes()], ["other"])

    def test_a_kept_line_says_why(self):
        self.refused("lines:\n  - match: '^x'\n", "says why")

    def test_a_rule_says_whether_it_keeps(self):
        self.refused("records:\n  HSTREAM_X: {why: none}\n", "keep: true")

    def test_an_unknown_key_is_refused(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, order: any}\n", "unknown key order")
        self.refused("recordz: {}\n", "unknown key recordz")
        # What no recording asked for is not in the table's language: a field of one run, a pattern replaced,
        # a name of a file rewritten.
        self.refused("records:\n  HSTREAM_X: {keep: true, per_run: [path], why: because}\n", "unknown key per_run")
        self.refused("records:\n  HSTREAM_X: {keep: true, replace: [], why: because}\n", "unknown key replace")
        self.refused("per_run_names: []\n", "unknown key per_run_names")
        self.refused("lines:\n  - {match: '^x', measured: [a], why: because}\n", "unknown key measured")

    def test_only_a_record_is_named(self):
        self.refused("records:\n  Pipeline: {keep: true}\n", "not a record's name")

    def test_only_the_last_rule_goes_without_a_condition(self):
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true}\n    - {keep: false, why: noise}\n", "only the last rule")
        # A list whose every rule has a condition leaves the record's other forms unclassified.
        sessions.Table(yaml.safe_load("records:\n  HSTREAM_X:\n    - {keep: true, when: ' a='}\n"))

    def test_a_graph_is_a_json_record_and_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, graph: true, why: because}\n", "a graph is a JSON record")
        self.refused("records:\n  HSTREAM_X: {keep: true, json: true, graph: true}\n", "says why")

    def test_nothing_is_taken_out_of_a_json_record(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, json: true, measured: [ms], why: time}\n", "compared by value")
        self.refused("records:\n  HSTREAM_X: {keep: true, json: true, counted: [n], why: work}\n", "compared by value")

    def test_a_dropped_record_has_nothing_else_to_say(self):
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, measured: [ms]}\n", "nothing else to say")
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, counted: [n]}\n", "nothing else to say")
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, json: true}\n", "nothing else to say")
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise, lane: other, until: '^x'}\n", "nothing else to say")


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

    def test_a_count_of_work_keeps_whether_any_was_done(self):
        self.assertEqual(sessions.without_counts("A renders=300 launches=0 upload-bytes=10 bytes=3", ["renders", "launches", "bytes"]),
                         "A renders=* launches=0 upload-bytes=10 bytes=*")
        self.assertEqual(sessions.without_counts("A draws=0.0 uploads=2.5", ["draws", "uploads"]), "A draws=0.0 uploads=*")
        # What is not a number is not a count, and stays.
        self.assertEqual(sessions.without_counts("A renders=unknown renders=", ["renders"]), "A renders=unknown renders=")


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
            "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.",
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

    def test_a_time_no_recording_has_is_not_taken_out(self):
        # A seek that takes the camera's place from a recording prints how long that took. No session has one,
        # so no recording says that the value varies, and it is compared.
        self.assertNotEqual(lane("HSTREAM_SEEK_TRACKER source=recording database=/x.db origin=1 elapsed_ms=12\n"),
                            lane("HSTREAM_SEEK_TRACKER source=recording database=/x.db origin=1 elapsed_ms=13\n"))

    PROGRESS = ("HSTREAM_PROGRESS processed_ns={processed} total_ns={total} remaining_ns=4432766666 eta_ns=unknown "
                "speed_x=0.000000 fps=7.764803 fps_avg=7.661361 fraction=0.113447 stage=0 instance=aggregate "
                "instances=1 generation={generation} topology={topology}\n")

    def progress(self, processed=567233334, total=5000000000, generation=0, topology=1):
        return self.PROGRESS.format(processed=processed, total=total, generation=generation, topology=topology)

    def test_progress_is_dropped_and_a_reset_stays(self):
        output = (self.progress(1) + "HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1\n"
                  + self.progress(2, generation=4)
                  + "HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1\n")
        self.assertEqual(lane(output), [
            "HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1",
            "HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1",
        ])

    def test_any_number_of_progress_records_is_the_same_run(self):
        once = START
        more = START.replace("**PERF:", self.progress(9).strip() + "\n    **PERF:")
        self.assertEqual(form(once).text(), form(more).text())

    def waited(self, output, line):
        steps = (("wait /^HSTREAM_PROGRESS processed_ns=[1-9]/ within 120 s", "matched", line), ("exit within 60 s", "ended"))
        return lane(output, steps=steps)

    def test_the_progress_record_a_wait_found_is_kept_with_how_far_and_how_fast_taken_out(self):
        output = self.progress(1) + self.progress(2) + self.progress(3)
        self.assertEqual(self.waited(output, 2), [
            "HSTREAM_PROGRESS processed_ns=* total_ns=5000000000 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1"])
        # Which of the progress records the wait found is the host's doing.
        self.assertEqual(self.waited(output, 2), self.waited(output, 3))
        self.assertEqual(self.waited(output, 2), self.waited(self.progress(77), 1))

    def test_the_waited_progress_holds_the_horizon_the_generation_and_the_topology(self):
        kept = self.waited(self.progress(), 1)
        self.assertNotEqual(kept, self.waited(self.progress(total=6000000000), 1))
        self.assertNotEqual(kept, self.waited(self.progress(generation=1), 1))
        self.assertNotEqual(kept, self.waited(self.progress(topology=2), 1))
        self.assertNotEqual(kept, self.waited(self.progress().replace(" instances=1", " instances=2"), 1))
        self.assertNotEqual(kept, self.waited(self.progress().replace(" stage=0", " stage=1"), 1))
        # The first record with time played has no speed yet. One that had would be another record.
        self.assertNotEqual(kept, self.waited(self.progress().replace("speed_x=0.000000", "speed_x=1.987000"), 1))
        self.assertNotEqual(kept, self.waited(self.progress().replace("eta_ns=unknown", "eta_ns=2610000000"), 1))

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
        self.assertEqual(lane("** WARN: <watch_source_status:3351>: No data from source 1 since last 5 sec. \n"),
                         ["WARN: No data from source 1 since last 5 sec."])

    # --- Counts ---

    OVERLAY = "HSTREAM_PLAYER_OVERLAY renders={n} launches={n} upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0\n"

    def test_a_run_that_ends_by_itself_draws_the_same_pictures_every_time(self):
        for session in ("bounded-run", "archive", "low-memory", "source-error"):
            with self.subTest(session=session):
                self.assertEqual(lane(self.OVERLAY.format(n=300), name=session),
                                 [self.OVERLAY.format(n=300).strip()])
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), name=session), lane(self.OVERLAY.format(n=299), name=session))

    def test_a_run_that_a_key_ends_draws_as_many_as_the_host_got_to(self):
        for session in ("keys", "seek", "mute", "browser-preview", "browser-seek", "desktop-play", "desktop-stitched", "desktop-camera"):
            with self.subTest(session=session):
                self.assertEqual(lane(self.OVERLAY.format(n=300), name=session), lane(self.OVERLAY.format(n=151), name=session))
                # A run that drew nothing is another run.
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), name=session), lane(self.OVERLAY.format(n=0), name=session))

    def test_a_session_the_table_does_not_name_has_its_counts_compared(self):
        self.assertNotEqual(lane(self.OVERLAY.format(n=300), name="a-new-session"), lane(self.OVERLAY.format(n=299), name="a-new-session"))

    # --- Lanes ---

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

    CAPS = "HSTREAM_PREVIEW_RESOLUTION name=source{camera}_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912"
    VIDEO = ["HSTREAM_STARTUP stage=video message=Opening video sources and preparing output branches",
             "Stitched canvas size: 12348 x 3258",
             "URI-playlist source 0 selected chapter 0 at local position 0:01:00.017729161",
             "URI-playlist source 1 selected chapter 0 at local position 0:01:00.000000000",
             "HSTREAM_TIMING scope=startup step=video ms=1894.4",
             "HSTREAM_STARTUP stage=decoding message=Starting decoders and waiting for the first frame"]

    def at(self, lines, *inserted):
        """`lines` with (index, text) pairs put in, each before the line that had that index."""
        made = list(lines)
        for index, text in sorted(inserted, key=lambda item: -item[0]):
            made.insert(index, text)
        return "\n".join(made) + "\n"

    def test_a_preview_branch_reports_its_size_anywhere_in_the_video_stage(self):
        zero, one = self.CAPS.format(camera=0), self.CAPS.format(camera=1)
        first = self.at(self.VIDEO, (2, zero), (2, one))
        self.assertEqual(lane(first), self.VIDEO[:4] + [zero, one] + [line.replace("1894.4", "*") for line in self.VIDEO[4:]])
        for other in (self.at(self.VIDEO, (2, one), (2, zero)), self.at(self.VIDEO, (1, one), (3, zero)),
                      self.at(self.VIDEO, (4, zero), (2, one)), self.at(self.VIDEO, (1, zero), (1, one))):
            self.assertEqual(form(first).text(), form(other).text())

    def test_a_size_reported_outside_the_video_stage_stays_where_it_came(self):
        zero, one = self.CAPS.format(camera=0), self.CAPS.format(camera=1)
        first = self.at(self.VIDEO, (2, zero), (2, one))
        # After the stage's end, and before its beginning.
        self.assertNotEqual(form(first).text(), form(self.at(self.VIDEO, (2, zero), (5, one))).text())
        self.assertNotEqual(form(first).text(), form(self.at(self.VIDEO, (0, zero), (2, one))).text())
        self.assertEqual(lane(self.at(self.VIDEO, (2, zero), (5, one)))[-3:],
                         ["HSTREAM_TIMING scope=startup step=video ms=*", one, self.VIDEO[5]])

    def test_one_branchs_sizes_keep_their_order(self):
        zero = self.CAPS.format(camera=0)
        small = zero.replace("7680x4320 texture=7680x4320", "3840x2160 texture=3840x2160")
        self.assertNotEqual(form(self.at(self.VIDEO, (2, zero), (3, small))).text(),
                            form(self.at(self.VIDEO, (2, small), (3, zero))).text())
        # And a size reported twice is reported twice.
        self.assertNotEqual(form(self.at(self.VIDEO, (2, zero))).text(), form(self.at(self.VIDEO, (2, zero), (3, zero))).text())

    def test_the_sizes_are_reported_again_at_a_seek_before_the_pipeline_runs(self):
        zero, one = self.CAPS.format(camera=0), self.CAPS.format(camera=1)
        seek = ["HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-create",
                "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271", "HSTREAM_SEEK_RECREATION status=published generation=1",
                "** INFO: <bus_callback:509>: Pipeline running", "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000"]
        first = self.at(seek, (2, zero), (4, one))
        self.assertEqual(lane(first)[3:6], ["HSTREAM_SEEK_RECREATION status=published generation=1", zero, one])
        self.assertEqual(form(first).text(), form(self.at(seek, (3, one), (3, zero))).text())
        self.assertNotEqual(form(first).text(), form(self.at(seek, (2, zero), (5, one))).text())
        self.assertNotEqual(form(first).text(), form(self.at(seek, (1, zero), (4, one))).text())

    START_OF_PLAY = ["HSTREAM_TIMING scope=startup step=video ms=1.0",
                     "HSTREAM_TIMING scope=startup step=decoding ms=0.0",
                     'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":1}',
                     "** INFO: <bus_callback:522>: Pipeline ready",
                     "** INFO: <bus_callback:509>: Pipeline running",
                     "HSTREAM_PROCESS_PAUSE status=prepared generation=1"]
    BATCH = "HSTREAM_TIMING scope=startup step=first-batch ms=779.6"

    def test_the_first_batch_comes_right_after_the_pipeline_runs_or_before_it(self):
        usual = self.at(self.START_OF_PLAY, (5, self.BATCH))
        self.assertEqual(lane(usual)[-3:], ["Pipeline running", "HSTREAM_TIMING scope=startup step=first-batch ms=*",
                                            "HSTREAM_PROCESS_PAUSE status=prepared generation=1"])
        for index in (2, 3, 4):
            self.assertEqual(form(usual).text(), form(self.at(self.START_OF_PLAY, (index, self.BATCH))).text())

    def test_a_first_batch_that_comes_later_or_before_the_starts_last_stage_stays_where_it_came(self):
        usual = self.at(self.START_OF_PLAY, (5, self.BATCH))
        self.assertNotEqual(form(usual).text(), form(self.at(self.START_OF_PLAY, (6, self.BATCH))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.START_OF_PLAY, (1, self.BATCH))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.START_OF_PLAY, (0, self.BATCH))).text())
        # None at all, and two, are other runs.
        self.assertNotEqual(form(usual).text(), form(self.at(self.START_OF_PLAY)).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.START_OF_PLAY, (5, self.BATCH), (5, self.BATCH))).text())

    BROWSER_SEEK = ['HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":1}',
                    "HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-create",
                    "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271",
                    "HSTREAM_SEEK_RECREATION status=published generation=7",
                    "** INFO: <bus_callback:509>: Pipeline running",
                    "HSTREAM_SEEK status=ok generation=7 position_ns=20000000000",
                    'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"completed"}', "App run successful"]
    ACCEPTED = 'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"accepted"}'

    def test_a_browsers_seek_is_accepted_before_it_is_published(self):
        usual = self.at(self.BROWSER_SEEK, (1, self.ACCEPTED))
        self.assertEqual(lane(usual)[3:6], ["HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*", self.ACCEPTED,
                                            "HSTREAM_SEEK_RECREATION status=published generation=7"])
        for index in (2, 3, 4):
            self.assertEqual(form(usual).text(), form(self.at(self.BROWSER_SEEK, (index, self.ACCEPTED))).text())

    def test_an_accepted_that_follows_what_it_accepted_stays_where_it_came(self):
        usual = self.at(self.BROWSER_SEEK, (1, self.ACCEPTED))
        for index in (5, 7, 8, 9):
            with self.subTest(before=self.BROWSER_SEEK[index] if index < 9 else "the end"):
                self.assertNotEqual(form(usual).text(), form(self.at(self.BROWSER_SEEK, (index, self.ACCEPTED))).text())
        # The session's second seek is not the first one's.
        twice = self.BROWSER_SEEK[:8] + self.BROWSER_SEEK[1:]
        self.assertNotEqual(form(self.at(twice, (1, self.ACCEPTED), (8, self.ACCEPTED))).text(),
                            form(self.at(twice, (8, self.ACCEPTED), (8, self.ACCEPTED))).text())

    WARNING = "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'."
    POSITIONED = ["HSTREAM_SEEK_RECREATION status=published generation=4",
                  'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":5}',
                  "URI-playlist source 0 selected chapter 1 at local position 0:00:11.249729161",
                  "URI-playlist source 1 selected chapter 1 at local position 0:00:11.232000000",
                  "** INFO: <bus_callback:509>: Pipeline running",
                  "HSTREAM_SEEK status=ok generation=4 position_ns=720000000000"]

    def test_an_elements_warning_comes_before_the_pipeline_runs_again(self):
        usual = self.at(self.POSITIONED, (2, self.WARNING), (2, self.WARNING))
        self.assertEqual(lane(usual)[3:7], [self.POSITIONED[3], self.WARNING, self.WARNING, "Pipeline running"])
        # After the cameras' positions, as on the Jetson once, or between them.
        self.assertEqual(form(usual).text(), form(self.at(self.POSITIONED, (4, self.WARNING), (4, self.WARNING))).text())
        self.assertEqual(form(usual).text(), form(self.at(self.POSITIONED, (1, self.WARNING), (3, self.WARNING))).text())
        # One warning is not two, and one after the pipeline runs is not one before.
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING), (5, self.WARNING))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING), (0, self.WARNING))).text())

    def test_a_warning_follows_a_ready_pipeline_and_a_chapters_handoff_too(self):
        start = ["** INFO: <bus_callback:522>: Pipeline ready", self.WARNING, "** INFO: <bus_callback:509>: Pipeline running"]
        self.assertEqual(lane(self.at(start)), ["Pipeline ready", self.WARNING, "Pipeline running"])
        handoff = ["HSTREAM_URI_PLAYLIST_HANDOFF source=0 next_uri=1 drain_ms=26", self.WARNING,
                   "** INFO: <bus_callback:509>: Pipeline running"]
        self.assertEqual(lane(self.at(handoff)), ["HSTREAM_URI_PLAYLIST_HANDOFF source=0 next_uri=1 drain_ms=*", self.WARNING,
                                                  "Pipeline running"])

    def test_two_lanes_that_end_at_one_record_come_in_the_tables_order(self):
        zero = self.CAPS.format(camera=0)
        seek = ["HSTREAM_SEEK_PHASE phase=sources-create", "HSTREAM_SEEK_RECREATION status=published generation=1",
                "** INFO: <bus_callback:509>: Pipeline running"]
        self.assertEqual(lane(self.at(seek, (2, self.WARNING), (2, zero))), lane(self.at(seek, (2, zero), (2, self.WARNING))))
        self.assertEqual(lane(self.at(seek, (2, self.WARNING), (2, zero)))[2:], [zero, self.WARNING, "Pipeline running"])

    def test_a_previews_first_picture_keeps_its_place_among_the_commands_answers(self):
        # The renderer's own threads print these, and no recording has them anywhere else.
        output = """\
            HSTREAM_PREVIEW channel=program status=deactivated generation=3 message=GPU renderer released and quiesced
            HSTREAM_PREVIEW channel=stitched status=activated generation=3 message=GPU preview branch activated
            HSTREAM_PREVIEW channel=stitched status=initialized generation=3 message=GPU-resident renderer ready
            HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=/x/rink_mask_0.png status=loaded
            HSTREAM_PREVIEW channel=stitched status=ready generation=3 message=first GPU frame presented resolution=12348x3258
            HSTREAM_PROCESS_PAUSE status=prepared generation=1
            """
        lines = textwrap.dedent(output).splitlines()
        self.assertEqual(lane(output), lines)
        moved = "\n".join(lines[:2] + lines[5:] + lines[2:5]) + "\n"
        self.assertNotEqual(form(output).text(), form(moved).text())

    def test_the_cameras_end_in_either_order_and_at_one_place(self):
        end = ["HSTREAM_PIPELINE_INSPECTOR {\"requestId\":9}", "nvstreammux: Successfully handled EOS for source_id=0",
               "nvstreammux: Successfully handled EOS for source_id=1", self.OVERLAY.format(n=7).strip(), "App run successful"]
        other = [end[0], end[2], end[1], end[3], end[4]]
        self.assertEqual(lane(self.at(end)), lane(self.at(other)))
        self.assertEqual(lane(self.at(end))[1:3], ["nvstreammux: Successfully handled EOS for source_id=*"] * 2)
        # One camera's end is not two, and an end after the run's last record is another run.
        self.assertNotEqual(lane(self.at(end)), lane(self.at(end[:2] + end[3:])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[0], end[1], end[3], end[4], end[2]])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[1], end[0], end[2], end[3], end[4]])))

    def test_the_browsers_artifact_reports_keep_their_place(self):
        # The status timer and the commands share the main loop, and the session waits for each report.
        route = 'HSTREAM_PREVIEW_ROUTE {"requestId":"route-1","status":"activated"}'
        report = 'HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"artifact":"rink-mini-map","operation":"2"}'
        layers = 'HSTREAM_PREVIEW_OVERLAY_STATE {"requestId":"overlay-1","status":"applied"}'
        self.assertNotEqual(lane(self.at([route, report, layers])), lane(self.at([route, layers, report])))
        self.assertNotEqual(lane(self.at([route, report, layers])), lane(self.at([report, route, layers])))

    def test_a_lanes_bounds_are_the_tables(self):
        # A lane with `from` and `until`, one with `until` alone and one with `past`, in a table of the test's own.
        table = sessions.Table({"records": {
            "HSTREAM_A": {"keep": True, "lane": "a {n}", "from": "^HSTREAM_OPEN", "until": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_B": {"keep": True, "lane": "b", "until": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_C": {"keep": True, "lane": "c", "past": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_OPEN": {"keep": True}, "HSTREAM_CLOSE": {"keep": True}, "HSTREAM_M": {"keep": True}}})

        def records(*names):
            return sessions.normal_form(*recording("".join(name + "\n" for name in names)), table).sections[sessions.RECORDS]

        open_, close, main = "HSTREAM_OPEN", "HSTREAM_CLOSE", "HSTREAM_M"
        a1, a2, b, c = "HSTREAM_A n=1", "HSTREAM_A n=2", "HSTREAM_B", "HSTREAM_C"
        # Inside its bounds a record is put at their end: before `until`, behind the other lanes by name.
        self.assertEqual(records(open_, a2, main, a1, close), [open_, main, a1, a2, close])
        self.assertEqual(records(open_, a1, a1, main, close), [open_, main, a1, a1, close])
        # A lane without `from` is open from the start, and again after each end.
        self.assertEqual(records(b, main, open_, close, b, main, close), [main, open_, b, close, main, b, close])
        # With `from`, a record before the bounds open stays where it came, and so does one after they end.
        self.assertEqual(records(a1, open_, main, close, a1), [a1, open_, main, close, a1])
        # `past`: a record may come before the record that ends the bounds, and is put right behind it.
        self.assertEqual(records(c, main, close, main), [main, close, c, main])
        self.assertEqual(records(main, close, c, main), [main, close, c, main])
        self.assertEqual(records(main, close, main, c), [main, close, main, c])
        # Bounds that never end leave their records where they came.
        self.assertEqual(records(open_, a1, main, b, main), [open_, a1, main, b, main])
        self.assertEqual(records(main, c, main, c), [main, c, main, c])
        # Two lanes that end at one record come in the table's order, and one lane's records by its name.
        self.assertEqual(records(open_, b, a2, a1, close), [open_, a1, a2, b, close])

    # --- Names of the run ---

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

    # --- What the table does not name ---

    def test_a_record_the_table_does_not_name_is_kept_whole_and_reported(self):
        found = form("HSTREAM_NEW_THING value=1 ms=7\nHSTREAM_NEW_THING value=2 ms=8\n")
        self.assertEqual(found.unclassified, ["HSTREAM_NEW_THING"])
        self.assertEqual(found.sections[sessions.RECORDS], ["HSTREAM_NEW_THING value=1 ms=7", "HSTREAM_NEW_THING value=2 ms=8"])

    def test_a_form_of_a_record_that_none_of_its_rules_is_for_is_kept_whole_and_reported(self):
        # The table names the overlay record only as a channel's renderer prints it.
        found = form("HSTREAM_PREVIEW_OVERLAY status=snapshot-unavailable\n"
                     "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/rink_mask_0.png status=loaded\n")
        self.assertEqual(found.unclassified, ["HSTREAM_PREVIEW_OVERLAY"])
        self.assertEqual(found.sections[sessions.RECORDS], [
            "HSTREAM_PREVIEW_OVERLAY status=snapshot-unavailable",
            "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/rink_mask_0.png status=loaded"])

    def test_the_recovery_record_that_comes_and_goes_is_dropped_and_another_form_of_it_is_kept(self):
        self.assertEqual(lane("HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok\n"), [])
        for other in ("HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=error",
                      "HSTREAM_SEEK_INFERENCE element=secondary_gie first-buffer-result=ok",
                      "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok again"):
            self.assertEqual(lane(other + "\n"), [other])

    def test_a_record_is_a_whole_word_at_the_start_of_a_line(self):
        # In the middle of a line the word is no record.
        self.assertEqual(lane("see HSTREAM_SEEK status=ok generation=1\nhstream-cli refused a stale HSTREAM_UI_PARENT_PID\n"), [])
        self.assertEqual(form("HSTREAM_SEEKING generation=1\n").unclassified, ["HSTREAM_SEEKING"])
        # A tab after the name, and the name alone, are records.
        self.assertEqual(lane("HSTREAM_SEEK\tstatus=ok generation=1\n"), ["HSTREAM_SEEK\tstatus=ok generation=1"])
        self.assertEqual(form("HSTREAM_NEW_THING\n").unclassified, ["HSTREAM_NEW_THING"])

    def test_a_line_that_begins_as_a_record_and_is_not_one_is_kept_whole_and_reported(self):
        # A cut that changes a record's punctuation, its case or what stands before it must not make it go away.
        for line, name in (("HSTREAM_SEEK: status=ok generation=1", "HSTREAM_SEEK"),
                           ("HSTREAM_SEEK=ok", "HSTREAM_SEEK"),
                           ("Hstream_Seek status=ok generation=1", "Hstream_Seek"),
                           ("hstream_seek status=ok", "hstream_seek"),
                           (" HSTREAM_SEEK status=ok generation=1", "HSTREAM_SEEK"),
                           ("\tHSTREAM_SEEK status=ok generation=1", "HSTREAM_SEEK"),
                           ("\x1b[0mHSTREAM_SEEK status=ok generation=1", "HSTREAM_SEEK"),
                           ("\x1b[1;31m  HSTREAM_SEEK status=ok generation=1", "HSTREAM_SEEK"),
                           ("HSTREAM_", "HSTREAM_")):
            with self.subTest(line=line):
                # As the application printed it, its leading blanks included.
                found = sessions.normal_form(recording()[0], line + "\n", TABLE)
                self.assertEqual(found.unclassified, [name])
                self.assertEqual(found.sections[sessions.RECORDS], [line])

    def test_a_carriage_return_begins_a_line(self):
        found = form("progress 10%\rHSTREAM_NEW_THING status=ok\nloading\rHSTREAM_SEEK status=ok generation=1 position_ns=0\n")
        self.assertEqual(found.unclassified, ["HSTREAM_NEW_THING"])
        self.assertEqual(found.sections[sessions.RECORDS], ["HSTREAM_NEW_THING status=ok",
                                                            "HSTREAM_SEEK status=ok generation=1 position_ns=0"])
        # And a line that the application ended with one is the line.
        self.assertEqual(lane("App run successful\r\n"), ["App run successful"])

    def test_a_session_keeps_lines_of_its_own(self):
        own = [{"match": "^(?!HStream diagnostics: ).+$", "why": "the launch's whole answer"}]
        output = "HStream diagnostics: /x/run-1\ndeepstream-app version 7.1.0\nDeepStreamSDK 9.2.0\n"
        self.assertEqual(lane(output, lines=own), ["deepstream-app version 7.1.0", "DeepStreamSDK 9.2.0"])
        self.assertEqual(lane(output), [])

    def test_the_steps_the_end_and_what_the_run_left_are_sections(self):
        found = form(steps=(("wait /Pipeline running$/ within 300 s", "matched"), ('send "q"', "sent"),
                            ("exit within 120 s", "ended")), end="status 0",
                     game=["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml", "changed config.yaml"],
                     output=["session", "session/program_4k_output-with-audio.mkv"])
        self.assertEqual(list(found.sections), ["session", "steps", "end", "game", "output"])
        self.assertEqual(found.sections["steps"], ["1 wait /Pipeline running$/ within 300 s: matched", '2 send "q": sent',
                                                   "3 exit within 120 s: ended"])
        self.assertEqual(found.sections["end"], ["status 0"])
        self.assertEqual(found.sections["game"], ["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml",
                                                  "changed config.yaml"])
        self.assertEqual(found.sections["output"], ["session", "session/program_4k_output-with-audio.mkv"])

    def test_a_file_named_by_a_hash_of_what_the_application_resolved_is_a_result(self):
        # The tracker's settings are written under a hash of that document: another hash is another document.
        one = form(game=["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml"])
        other = form(game=["added hstream-runtime/play_tracker_config-807787ec5bc7868.yaml"])
        self.assertNotEqual(one.text(), other.text())
        # Two files are not one.
        self.assertNotEqual(form(output=["session/config_infer.aaaaaaaaaaaaaaaa.runtime.yaml"]).text(),
                            form(output=["session/config_infer.aaaaaaaaaaaaaaaa.runtime.yaml",
                                         "session/config_infer.bbbbbbbbbbbbbbbb.runtime.yaml"]).text())

    def test_a_sessions_own_rule_comes_before_the_tables(self):
        line = 'TensorRT engine cache hit: "/trt/roles.onnx_b2_gpu0_fp32.engine"\n'
        own = [{"match": "^TensorRT engine cache ", "why": "this session wants the whole line"}]
        self.assertEqual(lane(line, lines=own), ['TensorRT engine cache hit: "/trt/roles.onnx_b2_gpu0_fp32.engine"'])
        self.assertEqual(lane(line), ["TensorRT engine roles.onnx_b2_gpu0_fp32.engine"])

    def test_the_first_rule_that_fits_a_line_is_the_one(self):
        # `runtime ...` is kept by its own rule though it could be read as nothing else; a status line is one rule's.
        self.assertEqual(lane("INTERNAL: App run failed\nApp run failed\n"), ["INTERNAL: App run failed", "App run failed"])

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
            "records: 9 in base, 9 in head",
            "  after:   link pipeline/src_elem0/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_0",
            f"    only base:   link pipeline/src_elem1/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_1 ({sessions.OUTPUT} line 1)",
            f"    only head:   link pipeline/src_elem1/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_2 ({sessions.OUTPUT} line 1)",
        ])

    def test_an_elements_state_and_kind_are_compared(self):
        self.assertNotEqual(lane(graph()), lane(graph().replace('"state":"PLAYING","bin":false}', '"state":"PAUSED","bin":false}', 1)))
        self.assertNotEqual(lane(graph()), lane(graph().replace('"factory":"hmstitcher"', '"factory":"hmstitcher2"')))

    def test_two_elements_that_read_alike_are_two_elements(self):
        # A camera whose `uridecodebin` holds two elements of one factory: each is a line, though they read alike.
        value = json.loads(graph().split(" ", 1)[1])
        source = "0:8:pipeline/8:src_elem0"
        for number in ("0", "1"):
            value["nodes"].append({"id": f"{source}/11:capsfilter{number}", "appIndex": 0, "path": f"{source[2:]}/11:capsfilter{number}",
                                   "parentId": source, "name": f"capsfilter{number}", "factory": "capsfilter",
                                   "type": "GstCapsFilter", "state": "PLAYING", "bin": False})
        kept = lane("HSTREAM_PIPELINE_INSPECTOR " + json.dumps(value) + "\n")
        alike = "  element pipeline/src_elem0/capsfilter# appIndex=0 bin=false factory=capsfilter state=PLAYING type=GstCapsFilter"
        self.assertEqual(kept.count(alike), 2)
        self.assertEqual(len(kept), len(lane(graph())) + 2)

    def test_two_links_that_read_alike_are_two_links(self):
        value = json.loads(graph().split(" ", 1)[1])
        value["edges"].append(dict(value["edges"][0]))
        kept = lane("HSTREAM_PIPELINE_INSPECTOR " + json.dumps(value) + "\n")
        self.assertEqual(kept.count("  link pipeline/src_elem0/nvv4l2decoder#:src -> pipeline/hmstitcher0:sink_0"), 2)
        self.assertEqual(len(kept), len(lane(graph())) + 1)

    def test_an_answer_without_a_graph_is_one_line(self):
        self.assertEqual(lane('HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"error","requestId":3,"message":"stale"}\n'),
                         ['HSTREAM_PIPELINE_INSPECTOR {"kind":"error","message":"stale","requestId":3,"version":1}'])


# --- Each rule of the table, with the line it is for ----------------------------------------------------------------

# rule: (what the application prints, what is kept or None when it is dropped, the session, whether a wait found it).
# A rule's name is the record's with its conditions, or `line` and its pattern.
HELD = {}
A_KEY_ENDS = "keys seek mute browser-preview browser-seek desktop-play desktop-stitched desktop-camera"


def held(rule, printed, kept, session="made-up", waited=False):
    HELD.setdefault(rule, []).append((printed, kept, session, waited))


def same(rule, printed, **where):
    held(rule, printed, printed, **where)


same("HSTREAM_STARTUP", "HSTREAM_STARTUP stage=models message=Preparing TensorRT models and engine caches")
held("HSTREAM_TIMING when  scope=startup step=first-batch ", "HSTREAM_TIMING scope=startup step=first-batch ms=779.6",
     "HSTREAM_TIMING scope=startup step=first-batch ms=*")
held("HSTREAM_TIMING", "HSTREAM_TIMING scope=startup step=bit-depth ms=4450.6 detail=probed 14",
     "HSTREAM_TIMING scope=startup step=bit-depth ms=* detail=probed 14")
held("HSTREAM_TIMING", "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=4.5 detail=pinned files",
     "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=* detail=pinned files")
same("HSTREAM_HIGH_BIT_DEPTH", "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10")
same("HSTREAM_STITCHER", "HSTREAM_STITCHER class=CudaStitchPano cameras=2")
held("HSTREAM_PIPELINE_INSPECTOR", 'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":2}',
     'HSTREAM_PIPELINE_INSPECTOR {"generation":2,"kind":"session","version":1}')
same("HSTREAM_TENSORRT_RUNTIME", "HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid=0123 gpu_name=NVIDIA_GeForce_RTX_4090")
same("HSTREAM_PROGRESS when ^HSTREAM_PROGRESS status=", "HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1")
PROGRESS = ("HSTREAM_PROGRESS processed_ns=2002000000 total_ns=5005000000 remaining_ns=3003000000 eta_ns=unknown speed_x=0.000000 "
            "fps=119.4 fps_avg=118.2 fraction=0.400 stage=0 instance=aggregate instances=1 generation=1 topology=2")
held("HSTREAM_PROGRESS found by a wait", PROGRESS,
     "HSTREAM_PROGRESS processed_ns=* total_ns=5005000000 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* "
     "stage=0 instance=aggregate instances=1 generation=1 topology=2", waited=True)
held("HSTREAM_PROGRESS", PROGRESS, None)
OVERLAY = "HSTREAM_PLAYER_OVERLAY renders=300 launches=299 upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0"
held("HSTREAM_PLAYER_OVERLAY in " + A_KEY_ENDS, OVERLAY,
     "HSTREAM_PLAYER_OVERLAY renders=* launches=* upload-bytes=* device-bytes=6586368 suppressed=0 rejected-commands=0", session="keys")
same("HSTREAM_PLAYER_OVERLAY", OVERLAY, session="bounded-run")
same("HSTREAM_PROCESS_PAUSE", "HSTREAM_PROCESS_PAUSE status=prepared generation=1")
same("HSTREAM_RENDER_AUDIO", "HSTREAM_RENDER_AUDIO muted=1 branches=1")
same("HSTREAM_SEEK", "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000")
held("HSTREAM_SEEK_PHASE", "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271", "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*")
same("HSTREAM_SEEK_TRACKER", "HSTREAM_SEEK_TRACKER source=last-position")
same("HSTREAM_SEEK_RECREATION", "HSTREAM_SEEK_RECREATION status=published generation=1")
held("HSTREAM_SEEK_INFERENCE when ^HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok$",
     "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok", None)
same("HSTREAM_SEEK_INFERENCE", "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=flushing")
held("HSTREAM_SEEK_TIMING", "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0",
     "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0")
same("HSTREAM_PREVIEW_RUNTIME", "HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=2")
same("HSTREAM_PREVIEW", "HSTREAM_PREVIEW channel=program status=ready generation=2 message=first GPU frame presented resolution=5792x3258")
same("HSTREAM_PREVIEW", "HSTREAM_PREVIEW channel=none status=deactivated generation=5 message=all GPU preview branches are inactive")
same("HSTREAM_PREVIEW_MEMORY", "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4")
same("HSTREAM_PREVIEW_RESOLUTION",
     "HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912")
same("HSTREAM_PREVIEW_OVERLAYS", "HSTREAM_PREVIEW_OVERLAYS status=applied generation=1 players=1 play=1 rink=1")
same("HSTREAM_PREVIEW_OVERLAY when  channel=", "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/_hockeymon/rink_mask_0.png status=loaded")
same("HSTREAM_PLAYER_DRAWING", "HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=0")
held('HSTREAM_PREVIEW_SEEK when "status":"accepted"',
     'HSTREAM_PREVIEW_SEEK {"version":1,"requestId":"7","status":"accepted","reason":"","positionNs":null}',
     'HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","status":"accepted","version":1}')
for _record in ("HSTREAM_PREVIEW_PRESENTATION", "HSTREAM_PREVIEW_ROUTE", "HSTREAM_PREVIEW_OVERLAY_STATE",
                "HSTREAM_PREVIEW_SEEK", "HSTREAM_PREVIEW_OVERLAY_ARTIFACT", "HSTREAM_WEB_ROTATION_CONTROLS",
                "HSTREAM_WEB_PLAYER_DRAWING", "HSTREAM_WEB_CAMERA_CONTROLS", "HSTREAM_WEB_SCOREBOARD"):
    held(_record, _record + ' {"version":1,"run":"5d0f","status":"state"}', _record + ' {"run":"5d0f","status":"state","version":1}')
same("HSTREAM_ARCHIVE_BITRATE_REFERENCE",
     "HSTREAM_ARCHIVE_BITRATE_REFERENCE route=program bitrate=118022000 width=7680 height=4320 ratio=295055/82944 source=/x/GX030107.MP4")
same("HSTREAM_ARCHIVE_BITRATE", "HSTREAM_ARCHIVE_BITRATE bitrate=29505500 width=3840 height=2160")
same("HSTREAM_OUTPUT", "HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/x/program_4k.mkv")
held("HSTREAM_URI_PLAYLIST_HANDOFF", "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=24",
     "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=*")
PREVIEW = "HSTREAM_PLAYER_PREVIEW draws=46 uploads=45 upload-bytes=187680 suppressed=0"
held("HSTREAM_PLAYER_PREVIEW in desktop-play desktop-stitched", PREVIEW, "HSTREAM_PLAYER_PREVIEW draws=* uploads=* upload-bytes=* suppressed=0",
     session="desktop-stitched")
same("HSTREAM_PLAYER_PREVIEW", PREVIEW, session="desktop-camera")
TRANSPORT = "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=62 encoded=59 packetized=59 presented=0 rejected-presented=0 probe-failures=0"
held("HSTREAM_PREVIEW_TRANSPORT in browser-preview browser-seek", TRANSPORT,
     "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=* encoded=* packetized=* presented=0 rejected-presented=0 probe-failures=0",
     session="browser-seek")
same("HSTREAM_PREVIEW_TRANSPORT", TRANSPORT)

# The lines the application prints outside a record. A line rule is named by its pattern.
LINES = [
    (r"^\*\* INFO: <bus_callback:\d+>: (Pipeline (?:ready|running|paused|stopped))$",
     "** INFO: <bus_callback:515>: Pipeline paused", "Pipeline paused"),
    (r"^\*\* ERROR: <\w+:\d+>: (.*?)\s*$", "** ERROR: <handle_intr:4850>: User Interrupted.. ", "ERROR: User Interrupted.."),
    (r"^\*\* WARN: <\w+:\d+>: (.*?)\s*$", "** WARN: <parse_tiled_display:1851>: Unknown key 'rows' for group [tiled-display] ",
     "WARN: Unknown key 'rows' for group [tiled-display]"),
    (r"^ERROR from ", "ERROR from src_elem: Resource not found.", "ERROR from src_elem: Resource not found."),
    (r"^WARNING from ", "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.",
     "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'."),
    (r"^Source file error: ", "Source file error: source=1 path=/x/GX020106.MP4 gst-domain=gst-resource-error-quark gst-code=3",
     "Source file error: source=1 path=/x/GX020106.MP4 gst-domain=gst-resource-error-quark gst-code=3"),
    (r"^runtime ", "runtime command failed: set-render-audio-muted requires 0 or 1",
     "runtime command failed: set-render-audio-muted requires 0 or 1"),
    (r"^Bounded run: the cameras deliver \d+ pairs$", "Bounded run: the cameras deliver 300 pairs",
     "Bounded run: the cameras deliver 300 pairs"),
    (r"^App run (successful|failed)$", "App run failed", "App run failed"),
    (r"^(CANCELLED|UNKNOWN|INVALID_ARGUMENT|DEADLINE_EXCEEDED|NOT_FOUND|ALREADY_EXISTS|PERMISSION_DENIED|"
     r"RESOURCE_EXHAUSTED|FAILED_PRECONDITION|ABORTED|OUT_OF_RANGE|UNIMPLEMENTED|INTERNAL|UNAVAILABLE|DATA_LOSS|"
     r"UNAUTHENTICATED): ", "CANCELLED: Stitching artifacts cleaned", "CANCELLED: Stitching artifacts cleaned"),
    (r"^Timed run saw no video-time progress for \d+ wall-clock seconds; stopping$",
     "Timed run saw no video-time progress for 60 wall-clock seconds; stopping",
     "Timed run saw no video-time progress for 60 wall-clock seconds; stopping"),
    (r"^Removed \d+ .*stitch artifact file\(s\) from ",
     'Removed 15 control-point-dependent stitch artifact file(s) from "/x/games/session"',
     'Removed 15 control-point-dependent stitch artifact file(s) from "/x/games/session"'),
    (r"^GPU memory profile: ", "GPU memory profile: low (GPU 0, 24082 MiB)", "GPU memory profile: low (GPU 0, 24082 MiB)"),
    (r'^TensorRT engine cache (?:hit|miss): ".*/([^/"]+\.engine)"$',
     'TensorRT engine cache miss: "/trt/0940-4d97-RTX_4090/roles.onnx_b1_gpu0_fp16.engine"',
     "TensorRT engine roles.onnx_b1_gpu0_fp16.engine"),
    (r"^Enabled bins: $", "Enabled bins: ", "Enabled bins: "),
    (r"^  ([a-z][a-z0-9-]*)$", "  primary-gie", "bin primary-gie"),
    (r"^Lowest common ancestor is: ", "Lowest common ancestor is: pipeline", "Lowest common ancestor is: pipeline"),
    (r"^Successfully linked pad ", 'Successfully linked pad "hmaudio_uri_src_sub_bin1_0" to pad "hmaudio_uri_src_sub_bin1_0_peer_sink".',
     'Successfully linked pad "hmaudio_uri_src_sub_bin1_0" to pad "hmaudio_uri_src_sub_bin1_0_peer_sink".'),
    (r"^hmstitcher: using ", "hmstitcher: using RGB10A2 input with fp16 stitch compute (fused unpack/remap)",
     "hmstitcher: using RGB10A2 input with fp16 stitch compute (fused unpack/remap)"),
    (r"^Stitched canvas size: \d+ x \d+$", "Stitched canvas size: 12348 x 3258", "Stitched canvas size: 12348 x 3258"),
    (r"^URI-playlist source \d+ ", "URI-playlist source 1 selected chapter 0 at local position 0:01:20.000000000",
     "URI-playlist source 1 selected chapter 0 at local position 0:01:20.000000000"),
    (r"^gstnvtracker: Successfully removed stream", "gstnvtracker: Successfully removed stream 1.",
     "gstnvtracker: Successfully removed stream 1."),
    (r"^nvstreammux: Successfully handled EOS for source_id=\d+$", "nvstreammux: Successfully handled EOS for source_id=1",
     "nvstreammux: Successfully handled EOS for source_id=*"),
    (r"^ \*\*\* HStream: WebRTC preview signaling on http://[^/]+/ \*\*\*$",
     " *** HStream: WebRTC preview signaling on http://0.0.0.0:38033/ ***", "WebRTC preview signaling is up"),
]
for _pattern, _printed, _kept in LINES:
    held("line " + _pattern, _printed, _kept)

# The lanes: a lane's name, as the table has it, with its bounds.
LANES = {
    "first batch": ("^HSTREAM_TIMING scope=startup step=decoding ", None, "^Pipeline running$"),
    "preview caps {name}": ("^(HSTREAM_STARTUP stage=video |HSTREAM_SEEK_PHASE phase=sources-create$)",
                            "^(HSTREAM_TIMING scope=startup step=video |Pipeline running$)", None),
    "preview seek accepted": (None, "^HSTREAM_SEEK_RECREATION status=published ", None),
    "warning": ("^(Pipeline ready$|HSTREAM_SEEK_RECREATION status=published |HSTREAM_URI_PLAYLIST_HANDOFF )", "^Pipeline running$", None),
}
# The fields a rule takes out, and how.
TAKEN_OUT = {
    "HSTREAM_TIMING when  scope=startup step=first-batch ": {"measured": ["ms"]},
    "HSTREAM_TIMING": {"measured": ["ms"]},
    "HSTREAM_PROGRESS found by a wait": {"measured": ["processed_ns", "remaining_ns", "fps", "fps_avg", "fraction"]},
    "HSTREAM_PLAYER_OVERLAY in " + A_KEY_ENDS: {"counted": ["renders", "launches", "upload-bytes"]},
    "HSTREAM_SEEK_PHASE": {"measured": ["elapsed_ms"]},
    "HSTREAM_SEEK_TIMING": {"measured": ["elapsed_ms"]},
    "HSTREAM_URI_PLAYLIST_HANDOFF": {"measured": ["drain_ms"]},
    "HSTREAM_PLAYER_PREVIEW in desktop-play desktop-stitched": {"counted": ["draws", "uploads", "upload-bytes"]},
    "HSTREAM_PREVIEW_TRANSPORT in browser-preview browser-seek": {"counted": ["admitted", "encoded", "packetized"]},
}


def exactly(printed, session="made-up", waited=False):
    """The normal form of one line as the application printed it, its leading blanks included."""
    steps = [("wait /x/ within 5 s", "matched", 1)] if waited else []
    return sessions.normal_form(recording(name=session, steps=steps + [("exit within 60 s", "ended")])[0], printed + "\n", TABLE)


class EveryRule(unittest.TestCase):
    """Each rule of the table has a line of the application's here, and keeps of it what this says."""

    def rules(self):
        return [rule for rules in TABLE.records.values() for rule in rules] + TABLE.lines

    def test_every_rule_has_a_case_and_every_case_a_rule(self):
        self.assertEqual(sorted(rule["id"] for rule in self.rules()), sorted(HELD))

    def test_a_rule_keeps_what_its_case_says(self):
        for rule, cases in HELD.items():
            for printed, kept, session, waited in cases:
                with self.subTest(rule=rule, printed=printed):
                    found = exactly(printed, session, waited)
                    self.assertEqual(found.unclassified, [])
                    self.assertIn(rule, found.used, "another rule took the line")
                    self.assertEqual(found.sections.get(sessions.RECORDS, []), [] if kept is None else [kept])

    def test_the_fields_a_rule_takes_out_are_these_and_no_others(self):
        # A field that is taken out is one a recording showed to differ. What the table takes out is this list:
        # one more starred field is one more thing a comparison no longer sees.
        found = {rule["id"]: {kind: rule[kind] for kind in ("measured", "counted") if rule[kind]} for rule in self.rules()}
        self.assertEqual({rule: fields for rule, fields in found.items() if fields}, TAKEN_OUT)

    def test_every_field_a_rule_takes_out_is_in_its_case(self):
        for rule, kinds in TAKEN_OUT.items():
            for kind, fields in kinds.items():
                for field in fields:
                    with self.subTest(rule=rule, field=field):
                        used = set()
                        for printed, _, session, waited in HELD[rule]:
                            used |= exactly(printed, session, waited).used
                        self.assertIn(f"{rule} {kind} {field}", used)
                        self.assertTrue(any(f"{field}=*" in (kept or "") for _, kept, _, _ in HELD[rule]),
                                        "the case does not show the field")

    def test_the_lanes_and_their_bounds_are_these_and_no_others(self):
        # A lane is where two orders compare equal. Each is here with its bounds: one more lane, or a lane
        # without a bound, is more that a comparison lets through.
        found = {rule["lane"]: tuple(rule[key].pattern if rule[key] is not None else None for key in ("from", "until", "past"))
                 for rule in TABLE.lanes()}
        self.assertEqual(found, LANES)
        self.assertEqual(len(TABLE.lanes()), len(LANES))

    def test_what_is_dropped_is_this_and_nothing_else(self):
        dropped = sorted(rule["id"] for rule in self.rules() if not rule["keep"])
        self.assertEqual(dropped, ["HSTREAM_PROGRESS",
                                   "HSTREAM_SEEK_INFERENCE when ^HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok$"])

    def test_a_kept_record_differs_when_any_other_field_does(self):
        # What a rule does not take out is compared: a case's line with one more character in a kept value is
        # another line. The value changed is the last one, where that is not taken out and the record is not JSON.
        for rule, cases in HELD.items():
            for printed, kept, session, waited in cases:
                if kept is None or kept.endswith("*") or kept.endswith("}") or kept == "WebRTC preview signaling is up":
                    continue
                with self.subTest(rule=rule):
                    self.assertNotEqual(exactly(printed, session, waited).text(), exactly(printed + "x", session, waited).text())

    def test_a_conditional_rule_is_for_its_sessions_only(self):
        # The same record in another session is another rule's: a count that a bounded run prints is compared.
        for rule, cases in HELD.items():
            if " in " not in rule:
                continue
            for printed, kept, _, waited in cases:
                with self.subTest(rule=rule):
                    other = exactly(printed, "bounded-run", waited)
                    self.assertNotIn(rule, other.used)
                    self.assertEqual(other.sections[sessions.RECORDS], [printed])
                    self.assertNotEqual(kept, printed)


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
        self.assertIn("records: 10 in base, 10 in head", said)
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
            "    records: 10 in base, 10 in head",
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
        self.assertIn("records: 10 in base, 9 in head", said)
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

    STEPS = (("wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s", "matched"), ('send "q"', "sent"),
             ("exit within 120 s", "ended"))
    LATE = ((STEPS[0][0], "timed out"), (STEPS[1][0], "not reached"), (STEPS[2][0], "not reached"))

    def test_a_recording_that_did_not_run_to_its_end_is_set_aside_and_is_not_compared(self):
        self.write("base/made-up/1", steps=self.STEPS)
        self.write("base/made-up/2", steps=self.STEPS)
        late = self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        self.write("head/made-up/2", steps=self.STEPS)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines(), [
            "session made-up: set aside, did not run to the session's end: 0 of 2 base, 1 of 2 head",
            f"  {late}: stopped by the recorder; step 1 {self.STEPS[0][0]}: timed out; no base recording ended this way",
            "    steps:",
            "      1 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s: matched in base, timed out in head",
            "      and 2 of the steps after it not reached on one side",
            "    end: status 0 in base, stopped by the recorder in head",
            "session made-up: 3 recordings equal (2 base, 1 head)",
        ])

    def test_a_side_with_nothing_that_ran_to_its_end_is_not_equal(self):
        self.write("base/made-up/1", steps=self.STEPS)
        self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head")
        self.assertEqual(said.splitlines()[-1], "session made-up: no head recording ran to the session's end")
        self.assertNotIn("equal", said)

    def test_two_recordings_that_stopped_alike_are_not_equal(self):
        # Both ended at their first step, alike: nothing of the session was run, and nothing is compared.
        self.write("base/made-up/1", steps=self.LATE, end="stopped by the recorder")
        self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 1 of 1 base, 1 of 1 head")
        self.assertIn("; as the one before", said)
        self.assertNotIn("no base recording ended this way", said)
        self.assertEqual(said.splitlines()[-2:], ["session made-up: no base recording ran to the session's end",
                                                  "session made-up: no head recording ran to the session's end"])
        self.assertNotIn("equal", said)
        # In one directory too.
        status, said = self.compare("base")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[-1], "session made-up: no first recording ran to the session's end")

    def test_two_recordings_that_crashed_alike_are_not_equal(self):
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        for side in ("base", "head"):
            self.write(f"{side}/made-up/1", "*** SIGSEGV received\n", steps=crashed, end="signal SIGSEGV")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertIn("signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first", said)
        self.assertNotIn("equal", said)

    def test_a_run_that_a_signal_ended_after_its_last_step_is_set_aside(self):
        # Every step came out, and the application then died: it did not end by itself.
        self.write("base/made-up/1")
        died = self.write("base/made-up/2", end="signal SIGABRT")
        status, said = self.compare("base")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[:2], ["session made-up: set aside, did not run to the session's end: 1 of 2 first",
                                                 f"  {died}: signal SIGABRT"])
        self.assertIn("end: status 0 in first, signal SIGABRT in other", said)

    def test_any_one_sign_says_that_a_recording_did_not_run_to_its_end(self):
        fine = (("wait /x/ within 1 s", "matched"), ('send "q"', "sent"), ("idle 1 s", "done"), ("exit within 1 s", "ended"))
        self.assertTrue(sessions.complete(recording(steps=fine)[0]))
        self.assertTrue(sessions.complete(recording(steps=fine, end="status 13")[0]))
        # How it ended.
        self.assertFalse(sessions.complete(recording(steps=fine, end="stopped by the recorder")[0]))
        self.assertFalse(sessions.complete(recording(steps=fine, end="signal SIGSEGV")[0]))
        # What a step came to.
        for outcome in ("timed out", "not reached", "the application ended first", "the application had closed its input",
                        "the application had ended"):
            with self.subTest(outcome=outcome):
                steps = (fine[0], (fine[1][0], outcome), fine[2], fine[3])
                self.assertFalse(sessions.complete(recording(steps=steps)[0]))

    def test_a_signal_the_session_sent_itself_ends_a_run_that_is_compared(self):
        steps = (("signal INT", "sent"), ("exit within 5 s", "ended"))
        for number in (1, 2):
            self.write(f"base/made-up/{number}", steps=steps, end="signal SIGINT")
        self.assertEqual(self.compare("base"), (0, "session made-up: 2 recordings equal (2 first)"))

    def test_a_crash_as_the_first_recording_does_not_make_the_others_differ(self):
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        whole = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        first = self.write("base/made-up/1", steps=crashed, end="signal SIGSEGV")
        for number in (2, 3):
            self.write(f"base/made-up/{number}", steps=whole)
        self.write("head/made-up/1", steps=whole)
        again = self.write("head/made-up/2", steps=crashed, end="signal SIGSEGV")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 1 of 3 base, 1 of 2 head")
        self.assertIn(f"  {first}: signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first", said.splitlines())
        # The head's crash is the base's own way of ending.
        self.assertIn(f"  {again}: signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first; as the one before",
                      said.splitlines())
        self.assertEqual(said.splitlines()[-1], "session made-up: 3 recordings equal (2 base, 1 head)")

    def test_a_head_that_stops_where_no_base_did_says_so(self):
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        whole = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        self.write("base/made-up/1", steps=whole)
        self.write("base/made-up/2", steps=crashed, end="signal SIGSEGV")
        self.write("head/made-up/1", steps=whole)
        other = self.write("head/made-up/2", steps=crashed, end="signal SIGABRT")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertIn(f"  {other}: signal SIGABRT; step 1 wait /x/ within 1 s: the application ended first; "
                      "no base recording ended this way", said.splitlines())
        self.assertEqual(said.count("no base recording ended this way"), 1)

    def test_what_the_table_does_not_classify_says_more_than_a_recording_set_aside_or_a_difference(self):
        self.write("base/made-up/1")
        self.write("base/made-up/2", SEEK.replace("position_ns=20000000000", "position_ns=1"))
        self.assertEqual(self.compare("base")[0], 1)
        self.write("base/made-up/3", end="signal SIGSEGV")
        self.assertEqual(self.compare("base")[0], 3)
        self.write("base/made-up/4", "HSTREAM_NEW_RECORD value=1\n")
        self.assertEqual(self.compare("base")[0], 2)

    def test_a_session_cut_short_shows_its_first_difference_and_names_the_rest(self):
        whole = "".join(f"nvstreammux: Successfully handled EOS for source_id={n % 2}\n"
                        f"HSTREAM_SEEK status=ok generation={n} position_ns=1\n" for n in range(1, 9))
        steps = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        short = ((steps[0][0], "timed out"), (steps[1][0], "not reached"))
        self.write("base/made-up/1", whole, steps=steps, game=["removed seam_file.png"], output=["session/telemetry.db"])
        cut = self.write("head/made-up/1", "", steps=short, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines(), [
            "session made-up: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head",
            f"  {cut}: stopped by the recorder; step 1 wait /x/ within 1 s: timed out; no base recording ended this way",
            "    steps:",
            "      1 wait /x/ within 1 s: matched in base, timed out in head",
            "      and 1 of the steps after it not reached on one side",
            "    end: status 0 in base, stopped by the recorder in head",
            "    records: 16 in base, 0 in head",
            "      at the start",
            "        only base: nvstreammux: Successfully handled EOS for source_id=* (output.log line 1)",
            "        only base: HSTREAM_SEEK status=ok generation=1 position_ns=1 (output.log line 2)",
            "        only base: nvstreammux: Successfully handled EOS for source_id=* (output.log line 3)",
            "        only base: HSTREAM_SEEK status=ok generation=2 position_ns=1 (output.log line 4)",
            "        only base: nvstreammux: Successfully handled EOS for source_id=* (output.log line 5)",
            "        only base: HSTREAM_SEEK status=ok generation=3 position_ns=1 (output.log line 6)",
            "        and 10 more only base",
            "    and from there on: game, output",
            "session made-up: no head recording ran to the session's end",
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

    def test_a_record_of_a_lane_may_come_anywhere_inside_its_bounds_and_nowhere_else(self):
        accepted = 'HSTREAM_PREVIEW_SEEK {"version":1,"requestId":"7","status":"accepted"}\n'
        seek = textwrap.dedent(SEEK)
        stop, create = "HSTREAM_SEEK_PHASE phase=sources-stop\n", "HSTREAM_SEEK_PHASE phase=sources-create\n"
        self.write("base/made-up/1", seek.replace(stop, accepted + stop))
        self.write("base/made-up/2", seek.replace(create, create + accepted))
        self.assertEqual(self.compare("base"), (0, "session made-up: 2 recordings equal (2 first)"))
        # Past what the lane ends at, the record is where it came, and that is another run.
        timing = "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0\n"
        self.write("head/made-up/1", seek.replace(timing, timing + accepted))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        kept = 'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"accepted","version":1}'
        self.assertEqual(said.splitlines()[2:], [
            "    records: 11 in base, 11 in head",
            "      after: HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*",
            f"        only base: {kept} (output.log line 3)",
            "      after: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0",
            f"        only head: {kept} (output.log line 15)",
        ])
        # A record that is in no lane may not move at all.
        self.write("other/made-up/1", "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n" + seek)
        self.write("other/made-up/2", seek + "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n")
        self.assertEqual(self.compare("other")[0], 1)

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
# The hosts AGENTS.md names for validation. A kept recording names none of them.
HOSTS = ("monster", "mini", "meshy", "stubby", "ripper", "rocky")
# The identifiers the session files give the application themselves: the browser's run.
GIVEN = {value for path in (HERE / "sessions").glob("*.yaml") for value in re.findall(sessions.UUID, path.read_text())}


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


def unbound(rule):
    for key in ("lane", "from", "until", "past"):
        rule.pop(key, None)


def no_lane(record, when=None):
    def change(document):
        for rule in rules_of(document, record):
            if rule.get("when") == when:
                unbound(rule)
    return change


def no_line_lane(lane_name):
    def change(document):
        for rule in document["lines"]:
            if rule.get("lane") == lane_name:
                unbound(rule)
    return change


def no_graph(document):
    del document["records"]["HSTREAM_PIPELINE_INSPECTOR"]["graph"]


def keep_whole(record):
    def change(document):
        document["records"][record] = {"keep": True}
    return change


def not_taken_out(record, kind):
    """The record's first rule that takes fields out, without that."""
    def change(document):
        del next(rule for rule in rules_of(document, record) if kind in rule)[kind]
    return change


def every_progress(document):
    """Progress between two waits kept as the progress a wait found is."""
    rules = rules_of(document, "HSTREAM_PROGRESS")
    rules[-1].update(keep=True, measured=rules[1]["measured"])


def each_camera(document):
    """The mux's line with the camera's number."""
    del next(rule for rule in document["lines"] if "nvstreammux" in rule["match"])["as"]


class Canned(unittest.TestCase):
    """Recordings the recorder made of master `de0d25c2f` on an RTX 4090 and on a Jetson Orin, and of scratch
    builds with one edit each, kept with the tool's own `keep`: the application's output and the recording as
    they were made, with the directories, the account, the host and the GPU's identifier replaced. They are
    not made again when a session file changes: a recording names the session it is of by that file's hash.
    """

    maxDiff = None

    # (what may differ, the session's recordings, two of one build, the table without the rule that says so)
    ORDER = [
        ("which camera's end of stream reached the mux first", "rtx-4090/bounded-run", (1, 6), each_camera),
        ("where the first batch came", "rtx-4090-first-proof/source-error", (1, 12),
         no_lane("HSTREAM_TIMING", " scope=startup step=first-batch ")),
        ("where each preview branch reported its size", "rtx-4090/desktop-stitched", (1, 7), no_lane("HSTREAM_PREVIEW_RESOLUTION")),
        ("the numbers of the decoders in the pipeline's graph", "rtx-4090/desktop-stitched", (1, 7), no_graph),
        ("the detector's recovery after a seek", "rtx-4090/seek", (1, 2), keep_whole("HSTREAM_SEEK_INFERENCE")),
        ("where a browser's seek was accepted", "rtx-4090/browser-seek", (1, 7), no_lane("HSTREAM_PREVIEW_SEEK", '"status":"accepted"')),
        ("where an element's warning came", "jetson/seek", (1, 2), no_line_lane("warning")),
        ("how many progress records came between two waits", "rtx-4090/bounded-run", (1, 2), every_progress),
        ("how far and how fast a run had come when a wait found its progress", "rtx-4090/keys", (1, 2),
         not_taken_out("HSTREAM_PROGRESS", "measured")),
        ("how many pictures a run drew before a key ended it", "rtx-4090/keys", (1, 2), not_taken_out("HSTREAM_PLAYER_OVERLAY", "counted")),
        ("how many pictures a preview drew", "rtx-4090/desktop-stitched", (1, 7), not_taken_out("HSTREAM_PLAYER_PREVIEW", "counted")),
        ("how many pictures a preview drew, on the Jetson", "jetson/desktop-play", (1, 3), not_taken_out("HSTREAM_PLAYER_PREVIEW", "counted")),
        ("how many pictures the browser's encoder took", "rtx-4090/browser-seek", (1, 7), not_taken_out("HSTREAM_PREVIEW_TRANSPORT", "counted")),
        ("how long a step took", "rtx-4090/clean", (1, 1), None),
    ]
    # (the edit, the session, the comparison's status, what the comparison of the base with the edited build says)
    EDITS = [
        # The seek prints its answer before its timing record.
        ("a-swap", "seek", 1, """
            session seek: 1 of 3 recordings differ from rtx-4090/seek/1 (2 base, 1 head)
              rtx-4090-a-swap/seek/1:
                records: 137 in base, 137 in head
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
                    base: HSTREAM_SEEK_TIMING generation=3 elapsed_ms=* source_pts_ns=0 (output.log line 287)
                    base: HSTREAM_SEEK status=ok generation=3 position_ns=30000000000 (output.log line 289)
                  after: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=4 elapsed_ms=* source_pts_ns=0 (output.log line 329)
                    base: HSTREAM_SEEK status=ok generation=4 position_ns=720000000000 (output.log line 331)
            """),
        # A progress reset is not acknowledged: the session stops at its wait for it, and the head is set aside.
        ("b-drop", "desktop-play", 3, """
            session desktop-play: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head
              rtx-4090-b-drop/desktop-play/1: stopped by the recorder; step 11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: timed out; no base recording ended this way
                steps:
                  11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: matched in base, timed out in head
                  and 24 of the steps after it not reached on one side
                end: status 0 in base, stopped by the recorder in head
                records: 314 in base, 75 in head
                  after: HSTREAM_PROCESS_PAUSE status=resumed generation=1
                    only base: HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1 (output.log line 181)
                    only base: HSTREAM_SEEK_PHASE phase=sources-stop (output.log line 184)
                    only base: HSTREAM_SEEK_PHASE phase=sources-create (output.log line 186)
                    only base: gstnvtracker: Successfully removed stream from low level tracker with Id 0. (output.log line 188)
                    only base: gstnvtracker: Successfully removed stream 0. (output.log line 189)
                    only base: gstnvtracker: Successfully removed stream 1. (output.log line 190)
                    and 234 more only base
                    only head: ERROR: User Interrupted.. (output.log line 200)
            session desktop-play: no head recording ran to the session's end
            """),
        # The seek a discard sink refuses gives another reason.
        ("c-answer", "keys", 1, """
            session keys: 1 of 3 recordings differ from rtx-4090/keys/1 (2 base, 1 head)
              rtx-4090-c-answer/keys/1:
                records: 220 in base, 220 in head
                  after: Pipeline running
                    only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active (output.log line 168)
                    only head: HSTREAM_SEEK status=rejected generation=1 reason=local-render-required (output.log line 168)
            """),
        # `p` acts only when a line end follows it: the session stops at its wait for the pause.
        ("d-key", "keys", 3, """
            session keys: set aside, did not run to the session's end: 0 of 2 base, 1 of 1 head
              rtx-4090-d-key/keys/1: stopped by the recorder; step 4 wait /Pipeline paused$/ within 30 s: timed out; no base recording ended this way
                steps:
                  4 wait /Pipeline paused$/ within 30 s: matched in base, timed out in head
                  and 8 of the steps after it not reached on one side
                end: status 0 in base, stopped by the recorder in head
                records: 220 in base, 63 in head
                  after: HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1
                    only base: Pipeline paused (output.log line 161)
                    only base: Pipeline running (output.log line 164)
                    only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active (output.log line 168)
                    only base: HSTREAM_PIPELINE_INSPECTOR {"elements":86,"generation":1,"kind":"graph","links":68,"requestId":9,"stage":0,"status":"ok","version":1} (output.log line 171)
                    only base:   element pipeline appIndex=0 bin=true factory=pipeline state=PLAYING type=GstPipeline (output.log line 171)
                    only base:   element pipeline/common_analytics_tee appIndex=0 bin=false factory=tee state=PLAYING type=GstTee (output.log line 171)
                    and 152 more only base
                    only head: ERROR: User Interrupted.. (output.log line 179)
            session keys: no head recording ran to the session's end
            """),
        # A bounded run delivers one picture fewer.
        ("e-fewer", "bounded-run", 1, """
            session bounded-run: 1 of 4 recordings differ from rtx-4090/bounded-run/1 (3 base, 1 head)
              rtx-4090-e-fewer/bounded-run/1:
                records: 62 in base, 62 in head
                  after: nvstreammux: Successfully handled EOS for source_id=*
                    only base: HSTREAM_PLAYER_OVERLAY renders=300 launches=300 upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0 (output.log line 163)
                    only head: HSTREAM_PLAYER_OVERLAY renders=299 launches=299 upload-bytes=1433504 device-bytes=6586368 suppressed=0 rejected-commands=0 (output.log line 163)
            """),
        # The tracker's settings are another document: the file the configurator names by their hash is another.
        ("f-tracker", "bounded-run", 1, """
            session bounded-run: 1 of 4 recordings differ from rtx-4090/bounded-run/1 (3 base, 1 head)
              rtx-4090-f-tracker/bounded-run/1:
                game: 6 in base, 6 in head
                  after: changed config.yaml
                    only base: added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml
                    only head: added hstream-runtime/play_tracker_config-33b18023775f9298.yaml
            """),
        # Progress reports a playback horizon one second longer.
        ("g-horizon", "keys", 1, """
            session keys: 1 of 3 recordings differ from rtx-4090/keys/1 (2 base, 1 head)
              rtx-4090-g-horizon/keys/1:
                records: 220 in base, 220 in head
                  after: HSTREAM_TIMING scope=startup step=first-batch ms=*
                    only base: HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1 (output.log line 156)
                    only head: HSTREAM_PROGRESS processed_ns=* total_ns=5188457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1 (output.log line 156)
            """),
        # A browser's seek is answered `accepted` after it is completed. The base's own crash is set aside first,
        # which the case above reads: this is what follows it.
        ("h-late", "browser-seek", 3, """
            session browser-seek: 1 of 3 recordings differ from rtx-4090/browser-seek/1 (2 base, 1 head)
              rtx-4090-h-late/browser-seek/1:
                records: 100 in base, 100 in head
                  after: WebRTC preview signaling is up
                    only base: HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","resultTopology":"1","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":null,"stage":0,"status":"accepted","topology":"1","version":1} (output.log line 189)
                  after: HSTREAM_PREVIEW_SEEK {"positionNs":"20000000000","reason":"","requestId":"7","resultTopology":"2","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":"0","stage":0,"status":"completed","topology":"1","version":1}
                    only head: HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","resultTopology":"1","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":null,"stage":0,"status":"accepted","topology":"1","version":1} (output.log line 248)
            """),
    ]

    def test_every_session_has_a_recording(self):
        recorded = sorted(path.name for path in BASE.iterdir())
        self.assertEqual(recorded, sorted(path.stem for path in (HERE / "sessions").glob("*.yaml")))

    def test_a_recording_has_the_normal_form_kept_beside_it(self):
        found = sorted(RECORDINGS.rglob(sessions.KEPT_FORM))
        self.assertEqual(len(found), len(list(RECORDINGS.rglob(sessions.RECORDING))))
        self.assertGreaterEqual(len(found), 37)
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

    UNSEEN = [
        # The watchdog's line: a run that stalls is not one of the sessions.
        r"line ^Timed run saw no video-time progress for \d+ wall-clock seconds; stopping$",
        # No session made the application warn in its own words.
        r"line ^\*\* WARN: <\w+:\d+>: (.*?)\s*$",
        # The detector's recovery came in one text only, which is dropped.
        "HSTREAM_SEEK_INFERENCE",
        # Only the browser's sessions print the transport's counts, and only the two desktop sessions the
        # table names a preview's: the rule for another session's has no recording.
        "HSTREAM_PREVIEW_TRANSPORT",
        "HSTREAM_PLAYER_PREVIEW",
    ]

    def test_two_recordings_of_one_build_are_equal_by_the_rule_that_says_they_may_differ(self):
        for rule, session, (first, second), change in self.ORDER:
            if change is None:
                continue
            with self.subTest(rule=rule):
                one, other = RECORDINGS / session / str(first), RECORDINGS / session / str(second)
                self.assertEqual(kept(one).text(), kept(other).text())
                without = table_without(change)
                self.assertNotEqual(kept(one, without).identity(), kept(other, without).identity(),
                                    "these two recordings do not show why the rule is there")

    def test_a_run_that_ends_by_itself_keeps_the_count_of_its_pictures(self):
        # The cameras deliver a bounded run's pairs and no more, and a run that loses a chapter ends at that
        # chapter's last picture: each recording of such a session drew the same number, which is compared.
        for session, drawn in (("bounded-run", 300), ("archive", 300), ("low-memory", 180), ("source-error", 826)):
            with self.subTest(session=session):
                records = kept(BASE / session / "1").sections[sessions.RECORDS]
                overlay = [line for line in records if line.startswith("HSTREAM_PLAYER_OVERLAY ")]
                self.assertEqual(len(overlay), 1)
                self.assertTrue(overlay[0].startswith(f"HSTREAM_PLAYER_OVERLAY renders={drawn} launches={drawn} upload-bytes="),
                                overlay[0])
                self.assertNotIn("=*", overlay[0])

    def test_the_tracker_configurations_name_is_compared(self):
        # The name is a hash of the tracker document the configurator resolved: a result, the same in every
        # recording of one build on both hosts.
        names = set()
        for directory in ("rtx-4090/keys/1", "rtx-4090/bounded-run/1", "jetson/seek/1"):
            names |= {line for line in kept(RECORDINGS / directory).sections["game"] if "play_tracker_config-" in line}
        self.assertEqual(len(names), 1, names)
        self.assertRegex(names.pop(), r"^added hstream-runtime/play_tracker_config-[0-9a-f]{15}\.yaml$")

    def test_the_progress_a_wait_found_is_kept_with_the_playback_horizon(self):
        records = kept(BASE / "browser-seek" / "1").sections[sessions.RECORDS]
        progress = [line for line in records if line.startswith("HSTREAM_PROGRESS processed_ns=")]
        # One for each of the session's two progress waits: before the seek, and after it in the next topology.
        self.assertEqual(progress, [
            "HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* "
            f"stage=0 instance=aggregate instances=1 generation=0 topology={topology}" for topology in (1, 2)])

    def test_a_crash_of_the_application_is_set_aside_and_told_by_its_end(self):
        # Master died of SIGSEGV in a browser's seek in three of the ten recordings of `browser-seek`.
        said = []
        status = sessions.compare([BASE / "browser-seek"], TABLE, said.append)
        self.assertEqual(status, 3)
        self.assertEqual("\n".join(said).replace(str(RECORDINGS) + "/", ""), textwrap.dedent("""
            session browser-seek: set aside, did not run to the session's end: 1 of 3 first
              rtx-4090/browser-seek/4: signal SIGSEGV; step 5 wait /^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")(?=.*"status":"(completed|failed)")/ within 120 s: the application ended first
                steps:
                  5 wait /^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")(?=.*"status":"(completed|failed)")/ within 120 s: matched in first, the application ended first in other
                  and 3 of the steps after it not reached on one side
                end: status 0 in first, signal SIGSEGV in other
                records: 100 in first, 90 in other
                  after: Pipeline running
                    only first: HSTREAM_SEEK_TIMING generation=7 elapsed_ms=* source_pts_ns=0 (output.log line 244)
                    only first: HSTREAM_SEEK status=ok generation=7 position_ns=20000000000 (output.log line 246)
                    only first: HSTREAM_PREVIEW_SEEK {"positionNs":"20000000000","reason":"","requestId":"7","resultTopology":"2","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":"0","stage":0,"status":"completed","topology":"1","version":1} (output.log line 248)
                    only first: HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"artifact":"rink-mini-map","channel":"program","generation":"0","operation":"3","reason":"Review and save a rink map for this calibration before restarting playback.","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","stage":0,"status":"unavailable","topology":"2","version":1} (output.log line 250)
                    only first: HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=2 (output.log line 252)
                    only first: HSTREAM_PREVIEW_TRANSPORT run=5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10 topology=2 admitted=* encoded=* packetized=* presented=0 rejected-presented=0 probe-failures=0 (output.log line 256)
                    and 4 more only first
                and from there on: game
            session browser-seek: 2 recordings equal (2 first)
            """).strip("\n"))

    def test_an_edit_of_the_application_is_caught_and_named(self):
        self.assertEqual(len(self.EDITS), 8)
        for edit, session, expected_status, expected in self.EDITS:
            with self.subTest(edit=edit):
                said = []
                status = sessions.compare([BASE / session, RECORDINGS / ("rtx-4090-" + edit) / session], TABLE, said.append)
                self.assertEqual(status, expected_status)
                told = "\n".join(said).replace(str(RECORDINGS) + "/", "")
                expected = textwrap.dedent(expected).strip("\n")
                # What is expected begins where the comparison says so: a base recording that was set aside is
                # told before it, where the base has one.
                self.assertIn(expected.split("\n")[0], told.split("\n"))
                self.assertEqual(told[told.index(expected.split("\n")[0]):], expected)

    def test_no_kept_recording_names_a_machine_or_a_person(self):
        # The repository is public. A recording is kept only through the tool's `keep`, which replaces what
        # names the machine and the account; this is the same list, read over everything kept here.
        names = set(HOSTS) | set(sessions.named_here())
        files = [path for path in DATA.rglob("*") if path.is_file()]
        self.assertGreater(len(files), 100)
        for path in files:
            with self.subTest(file=str(path.relative_to(DATA))):
                self.assertEqual(sessions.identifying(path.read_text(), names, GIVEN), [])

    def test_a_recording_that_was_not_rewritten_is_found(self):
        # What the case above would say of a recording that was copied here as the recorder left it.
        output = (BASE / "runtime-info/1" / sessions.OUTPUT).read_text()
        self.assertIn("gpu_uuid=" + sessions.NO_DEVICE, output)
        device = "9f8e7d6c" * 4
        self.assertEqual(sessions.identifying(output.replace(sessions.NO_DEVICE, device), HOSTS, GIVEN),
                         [f"a device's identifier, {device}"])
        recording = (BASE / "keys/1" / sessions.RECORDING).read_text()
        self.assertEqual(sessions.identifying(recording.replace("/home/user", "/home/somebody"), HOSTS, GIVEN),
                         ["a home directory, /home/somebody"])
        self.assertEqual(sessions.identifying(recording.replace('"host": "host"', '"host": "stubby"'), HOSTS, GIVEN),
                         ["the name stubby"])
        self.assertEqual(sessions.identifying(recording.replace('"USER": "user"', '"USER": "somebody"'), ["somebody"], GIVEN),
                         ["the name somebody"])
        # The account and the host this test runs as and on are looked for by their own names.
        for name in sessions.named_here():
            self.assertEqual(sessions.identifying(recording.replace('"LOGNAME": "user"', f'"LOGNAME": "{name}"'),
                                                  sessions.named_here(), GIVEN), [f"the name {name}"])

    def test_a_kept_recording_says_who_and_where_in_the_tools_words(self):
        for path in RECORDINGS.rglob(sessions.RECORDING):
            with self.subTest(recording=str(path.parent.relative_to(RECORDINGS))):
                value = json.loads(path.read_text())
                self.assertEqual(value["host"], "host")
                self.assertEqual((value["environment"]["HOME"], value["environment"]["USER"]), ("/home/user", "user"))
                self.assertEqual(value["roots"]["work"], "/work")
                self.assertTrue(value["cli"]["path"].startswith("/build/"), value["cli"]["path"])
                for name, where in value["roots"].items():
                    self.assertRegex(where, r"^/(work|tensorrt|home/user)(/|$)", name)


# --- A recording for the repository ----------------------------------------------------------------------------------


class Keeping(unittest.TestCase):
    """`keep`: a recording rewritten for the repository, and the list of what may not be left in one."""

    maxDiff = None
    # A home that is not named for its account, and not under /home.
    HOME = "/srv/people/sb"
    WORK = "/var/tmp/somebodys-work/rec"
    BUILD = "/var/tmp/somebodys-work/bazel/" + "ab12" * 8
    DEVICE = "9f8e7d6c" * 4
    GPU = "GPU-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0"
    RUN = "5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10"
    PRINTED = f"""\
        HStream diagnostics: {WORK}/run/state/hstream/diagnostics/run-1-hstream-cli-2
        HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid={DEVICE} gpu_name=NVIDIA_GeForce_RTX_4090
        TensorRT engine cache hit: "/var/tmp/somebodys-work/trt/0940-93ca-RTX/roles.onnx_b2_gpu0_fp32.engine"
        HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path={WORK}/run/output/session/program.mkv
        Removed 15 control-point-dependent stitch artifact file(s) from "{WORK}/games/session"
        runtime plugins of {BUILD}/execroot/_main/bazel-out/k8-opt/bin/src/gst-plugins read by somebody on tower
        runtime device {GPU} at 0a:1b:2c:3d:4e:5f for run {RUN}
        runtime settings of {HOME}/.config/hstream-ui
        """

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def recorded(self, printed=PRINTED, name="source", **more):
        """A recording as the recorder leaves it on somebody's machine."""
        cli = self.BUILD + "/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli"
        scripts = self.HOME + "/src/hstream/scripts"
        value, output = recording(
            printed, host="tower", cli={"path": cli, "sha256": "1" * 64},
            arguments=[cli, "-g", "session", "--web-preview-run-id=" + self.RUN],
            environment={"HOME": self.HOME, "USER": "somebody", "LOGNAME": "somebody", "TMPDIR": self.WORK + "/run/tmp",
                         "HSTREAM_USER_CONFIG_SNAPSHOT": scripts + "/reference_run_user_config.yaml",
                         "ALSA_CONFIG_PATH": scripts + "/sessions/silent-sound.conf",
                         "HSTREAM_TENSORRT_CACHE_DIR": "/var/tmp/somebodys-work/trt"},
            roots={"game": self.WORK + "/games/session", "output": self.WORK + "/run/output", "state": self.WORK + "/run/state",
                   "tmp": self.WORK + "/run/tmp", "tensorrt": "/var/tmp/somebodys-work/trt", "work": self.WORK, "home": self.HOME},
            **more)
        source = self.directory / name
        source.mkdir()
        (source / sessions.RECORDING).write_text(json.dumps(value))
        (source / sessions.OUTPUT).write_text(output)
        return source

    def test_what_names_the_machine_and_the_person_is_replaced(self):
        source = self.recorded()
        form = sessions.keep_recording(source, self.directory / "kept", TABLE)
        output = (self.directory / "kept" / sessions.OUTPUT).read_text()
        self.assertEqual(output, textwrap.dedent(f"""\
            HStream diagnostics: /work/run/state/hstream/diagnostics/run-1-hstream-cli-2
            HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid={sessions.NO_DEVICE} gpu_name=NVIDIA_GeForce_RTX_4090
            TensorRT engine cache hit: "/tensorrt/0940-93ca-RTX/roles.onnx_b2_gpu0_fp32.engine"
            HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/work/run/output/session/program.mkv
            Removed 15 control-point-dependent stitch artifact file(s) from "/work/games/session"
            runtime plugins of /build/execroot/_main/bazel-out/k8-opt/bin/src/gst-plugins read by user on host
            runtime device {sessions.NO_GPU} at {sessions.NO_HARDWARE_ADDRESS} for run {self.RUN}
            runtime settings of /home/user/.config/hstream-ui
            """))
        value = json.loads((self.directory / "kept" / sessions.RECORDING).read_text())
        self.assertEqual(value["host"], "host")
        self.assertEqual(value["cli"]["path"], "/build/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli")
        self.assertEqual(value["environment"], {
            "HOME": "/home/user", "USER": "user", "LOGNAME": "user", "TMPDIR": "/work/run/tmp",
            "HSTREAM_USER_CONFIG_SNAPSHOT": "/scripts/reference_run_user_config.yaml",
            "ALSA_CONFIG_PATH": "/scripts/sessions/silent-sound.conf", "HSTREAM_TENSORRT_CACHE_DIR": "/tensorrt"})
        self.assertEqual(value["roots"], {"game": "/work/games/session", "output": "/work/run/output", "state": "/work/run/state",
                                          "tmp": "/work/run/tmp", "tensorrt": "/tensorrt", "work": "/work", "home": "/home/user"})
        for name in (sessions.OUTPUT, sessions.RECORDING, sessions.KEPT_FORM):
            left = (self.directory / "kept" / name).read_text()
            self.assertEqual(sessions.identifying(left, ["somebody", "tower"], [self.RUN]), [], name)
            self.assertNotIn("somebodys-work", left)
        # The normal form beside it is the copy's, and what is compared of the copy is what was compared of the original.
        self.assertEqual((self.directory / "kept" / sessions.KEPT_FORM).read_text(), form.text())
        self.assertEqual(form.text(), kept(self.directory / "kept").text())
        original = kept(source).sections[sessions.RECORDS]
        self.assertEqual(form.sections[sessions.RECORDS][2:4], original[2:4])
        self.assertEqual(original[2], 'HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc '
                                      'path={output}/session/program.mkv')
        self.assertEqual(original[3], 'Removed 15 control-point-dependent stitch artifact file(s) from "{game}"')

    def test_the_original_is_left_as_it_was(self):
        source = self.recorded()
        before = {path.name: path.read_bytes() for path in source.iterdir()}
        sessions.keep_recording(source, self.directory / "kept", TABLE)
        self.assertEqual({path.name: path.read_bytes() for path in source.iterdir()}, before)

    def test_a_destination_that_exists_is_refused(self):
        source = self.recorded()
        (self.directory / "kept").mkdir()
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.keep_recording(source, self.directory / "kept", TABLE)
        self.assertIn("exists", str(refusal.exception))

    # What the rewriting does not know how to replace: such a recording is not kept until the tool's list has it.
    LEFT = [
        ("runtime machine " + "0a1b2c3d" * 4, "a device's identifier, " + "0a1b2c3d" * 4),
        ("runtime peer 10.1.2.3 connected", "a network address, 10.1.2.3"),
        ("runtime reads /home/another/.config", "a home directory, /home/another"),
        ("runtime disk 0a1b2c3d-0a1b-0a1b-0a1b-0a1b2c3d4e5f", "a machine's identifier, 0a1b2c3d-0a1b-0a1b-0a1b-0a1b2c3d4e5f"),
    ]

    def test_what_the_rewriting_cannot_replace_is_refused_and_named(self):
        for number, (line, expected) in enumerate(self.LEFT):
            with self.subTest(line=line):
                source = self.recorded(textwrap.dedent(self.PRINTED) + line + "\n", name=f"source-{number}")
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.keep_recording(source, self.directory / f"kept-{number}", TABLE)
                self.assertIn("still names a machine or a person after the rewriting: " + expected, str(refusal.exception))
                self.assertFalse((self.directory / f"kept-{number}").exists())

    def test_a_record_the_table_does_not_classify_is_refused(self):
        source = self.recorded(textwrap.dedent(self.PRINTED) + "HSTREAM_NEW_RECORD value=1\n")
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.keep_recording(source, self.directory / "kept", TABLE)
        self.assertIn("does not classify HSTREAM_NEW_RECORD", str(refusal.exception))

    # (a text, what it names): the list a kept recording is held to.
    NAMED = [
        ("gpu_uuid=" + "9f8e7d6c" * 4, ["a device's identifier, " + "9f8e7d6c" * 4]),
        ("gpu_uuid=" + sessions.NO_DEVICE, []),
        # A hash of 64 digits, or one of 16, is not a device's identifier.
        ("sha256 " + "9f8e7d6c" * 8 + " and " + "9f8e7d6c" * 2, []),
        ("GPU-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0", ["a GPU's identifier, GPU-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0"]),
        (sessions.NO_GPU, []),
        ("run 9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0", ["a machine's identifier, 9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0"]),
        ("run 5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10", []),
        ("0a:1b:2c:3d:4e:5f", ["a hardware address, 0a:1b:2c:3d:4e:5f"]),
        (sessions.NO_HARDWARE_ADDRESS + " at 0:01:20.000000000", []),
        ("http://192.168.1.20:8080/", ["a network address, 192.168.1.20"]),
        ("http://0.0.0.0:38033/ and 127.0.0.1 and version 10.16.1.11.2", []),
        ("/home/another/src", ["a home directory, /home/another"]),
        ("/home/user/src", []),
        ("read by somebody on tower", ["the name somebody", "the name tower"]),
        # A name inside another word is not that name.
        ("somebodys rink-tower-map towers", []),
    ]

    def test_what_names_a_machine_or_a_person(self):
        for line, expected in self.NAMED:
            with self.subTest(line=line):
                self.assertEqual(sessions.identifying(line, ["somebody", "tower"], ["5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10"]), expected)

    def test_keep_on_the_command_line(self):
        source = self.recorded()
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = sessions.main(["keep", str(source), str(self.directory / "kept")])
            again = sessions.main(["keep", str(source), str(self.directory / "kept")])
        self.assertEqual((status, out.getvalue()), (0, f"{self.directory / 'kept'}: 7 records kept\n"))
        self.assertEqual(again, 2)
        self.assertIn("exists", err.getvalue())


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
        start = ["-g", "{game}", "--enable-sources=URI-MULTIPLE", "--options=telemetry.enabled=0"]
        document = {"description": "A case.",
                    "launch": dict({"desktop": desktop, "arguments": [*start, *arguments]}, **launch),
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
        self.assertIn("App run successful", sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS])

    def test_the_desktops_protocol_names_the_recorder_as_the_parent(self):
        _, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
        self.assertEqual(seen["HSTREAM_UI_PARENT_PID"], str(os.getpid()))
        self.assertNotIn("refused a stale", self.said(target))

    def test_the_application_starts_with_the_interrupt_as_it_is_by_default(self):
        # A recorder that a shell started in the background ignores the interrupt, and so would its application.
        # A shell without job control does the same with the quit signal.
        for number in (signal.SIGINT, signal.SIGQUIT):
            self.addCleanup(signal.signal, number, signal.signal(number, signal.SIG_IGN))
        value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}],
                                                 arguments=("--enable-sinks=FAKE", "--stand-in=say-signals")))
        self.assertIn("stand-in: started ignoring no signal\n", self.said(target))
        self.assertEqual(value["end"], "status 0")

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
        self.assertEqual(seen["arguments"], ["-g", "session", "--enable-sources=URI-MULTIPLE", "--options=telemetry.enabled=0",
                                             "--enable-sinks=FAKE"])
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
        kept = sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS]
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
        self.assertIn("INTERNAL: App run failed", sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS])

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

    def test_a_process_group_is_interrupted_and_what_ignores_that_is_killed(self):
        # The recorder's own way with the application's process group, without the application: a member that
        # ignores the interrupt is there until the grace is over, and gone after it.
        helper = subprocess.Popen(["sleep", "600"], start_new_session=True,
                                  preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
        self.addCleanup(lambda: helper.poll() is None and helper.kill())
        began = time.monotonic()
        sessions.end_group(helper.pid, 0.4)
        self.assertEqual(helper.wait(5), -signal.SIGKILL)
        self.assertGreaterEqual(time.monotonic() - began, 0.4)
        self.assertEqual(sessions.group_processes(helper.pid), [])
        # One that takes the interrupt is not waited for longer than it takes to end.
        helper = subprocess.Popen(["sleep", "600"], start_new_session=True,
                                  preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
        began = time.monotonic()
        sessions.end_group(helper.pid, 30.0)
        self.assertEqual(helper.wait(5), -signal.SIGINT)
        self.assertLess(time.monotonic() - began, 10)

    def test_what_the_application_started_in_a_session_of_its_own_does_not_outlive_the_recording(self):
        # A signal to the application's process group does not reach this helper. The kernel hands it to the
        # recorder when the application ends, and the recorder ends it.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-session-child")), grace=0.5)
        self.assertEqual(value["end"], "status 0")
        helper = int((self.work / "run/state/stand-in-helper").read_text())
        self.assertFalse(pathlib.Path("/proc", str(helper)).exists(), "the helper outlived the recording")
        self.assertIn(" orphans-ended=1 ", (target / sessions.TIMELINE).read_text())
        self.assertTrue(self.said(target).endswith("App run successful\n"))

    def test_a_recording_that_left_nothing_behind_ended_no_orphan(self):
        value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertIn(" orphans-ended=0 ", (target / sessions.TIMELINE).read_text())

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
        self.assertIn("ERROR: User Interrupted..", sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS])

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
        kept = sessions.normal_form(*sessions.read_recording(target), TABLE).sections[sessions.RECORDS]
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
                      sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS])

    def test_a_port_is_chosen_for_the_launch_and_named_in_the_form(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}],
                               arguments=("--enable-sinks=FAKE", "--options=pipeline.sink4.webrtc-port={port}"), port=True)
        value, _ = self.record(session)
        port = value["per_run"]["port"]
        self.assertTrue(1024 < int(port) < 65536)
        self.assertEqual(value["arguments"][-1], "--options=pipeline.sink4.webrtc-port=" + port)
        kept = sessions.normal_form(value, f"runtime preview listens on port {port}\n", TABLE).sections[sessions.RECORDS]
        self.assertEqual(kept, ["runtime preview listens on port {port}"])

    def test_windows_need_a_display(self):
        display = os.environ.pop("DISPLAY", None)
        if display is not None:
            self.addCleanup(os.environ.__setitem__, "DISPLAY", display)
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], windows=["program", "stitched"])
        with self.assertRaises(sessions.Refused) as refusal:
            self.record(session)
        self.assertIn("a session with preview windows needs ", str(refusal.exception))

    def test_recordings_of_one_session_are_equal(self):
        seek = self.PLAY + [{"send": "@seek 20000000000 1\n"}, {"wait": r"^HSTREAM_SEEK status=\w+ generation=1 ", "within": 20},
                            {"send": "@set-render-audio-muted 1\n"}, {"wait": "^HSTREAM_RENDER_AUDIO ", "within": 20},
                            {"send": "q"}, {"exit": 20}]
        session = self.session(seek, arguments=("--enable-sinks=RENDER", "--headless-render-video",
                                                "--options=pipeline.hmaudio.enable=1"), name="seek")
        forms = []
        for _ in range(4):
            value, target = self.record(session)
            forms.append(sessions.normal_form(value, self.said(target), TABLE))
        self.assertEqual(len({found.identity() for found in forms}), 1, forms[0].text())
        self.assertEqual(forms[0].unclassified, [])
        self.assertIn("HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", forms[0].sections[sessions.RECORDS])
        self.assertIn("HSTREAM_RENDER_AUDIO muted=1 branches=1", forms[0].sections[sessions.RECORDS])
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
        # The session is named as one of the table's whose runs a key ends: how many pictures it drew is not compared.
        launch = (f"--enable-sinks={sinks}", "--headless-render-video")
        base = self.session(self.SESSION, arguments=launch, name="seek")
        head = self.session(self.SESSION, arguments=(*launch, f"--stand-in={behaviour}"), name="seek")
        # The broken application is another program, not another session: the session file is the same one.
        self.assertNotEqual(base["arguments"], head["arguments"])
        head["sha256"] = base["sha256"]
        for side, session in (("base", base), ("head", head)):
            self.count += 1
            sessions.prepare_work(self.work)
            sessions.record_once(session, self.cli, self.work.resolve(), self.directory / side / "seek" / "1", self.state,
                                 self.chapters, grace=2.0)
        said = []
        status = sessions.compare([self.directory / "base", self.directory / "head"], TABLE, said.append)
        return status, "\n".join(said)

    def test_the_same_application_twice_is_equal(self):
        self.assertEqual(self.versus("nothing"), (0, "session seek: 2 recordings equal (1 base, 1 head)"))

    def test_two_acknowledgements_swapped(self):
        status, said = self.versus("swap-seek-records")
        self.assertEqual(status, 1)
        self.assertIn("these two come in the other order:", said)
        self.assertIn("base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0", said)
        self.assertIn("base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", said)

    def test_an_acknowledgement_dropped(self):
        status, said = self.versus("drop-pause-answer")
        # The head did not run to the session's end: it is set aside, and nothing of the head is left to compare.
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[0], "session seek: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head")
        self.assertIn("stopped by the recorder; step 4 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 2 s: "
                      "timed out; no base recording ended this way", said.splitlines()[1])
        self.assertIn("4 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 2 s: matched in base, timed out in head",
                      said)
        self.assertIn("and 6 of the steps after it not reached on one side", said)
        self.assertIn("end: status 0 in base, stopped by the recorder in head", said)
        # The record that is missing is the first thing the records show.
        self.assertIn("only base: HSTREAM_PROCESS_PAUSE status=prepared generation=1", said)
        self.assertEqual(said.splitlines()[-1], "session seek: no head recording ran to the session's end")

    def test_a_commands_answer_changed(self):
        status, said = self.versus("seek-answer", sinks="FAKE")
        self.assertEqual(status, 1)
        self.assertIn("only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active", said)
        self.assertIn("only head: HSTREAM_SEEK status=rejected generation=1 reason=local-render-required", said)

    def test_a_key_that_waits_for_its_line(self):
        self.SESSION = StandIn.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 1}, {"send": "q"}, {"exit": 20}]
        status, said = self.versus("key-at-line-end", sinks="FAKE")
        self.assertEqual(status, 3)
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
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="keys")
        status, said, _ = self.run_tool(*self.common("keys"), "--runs", "2")
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [f"{self.directory}/out/keys/1: status 0", f"{self.directory}/out/keys/2: status 0"])
        # More recordings are numbered on.
        status, said, _ = self.run_tool(*self.common("keys"))
        self.assertEqual(said.splitlines(), [f"{self.directory}/out/keys/3: status 0"])
        status, said, _ = self.run_tool("compare", self.directory / "out")
        self.assertEqual((status, said), (0, "session keys: 3 recordings equal (3 first)\n"))
        status, said, _ = self.run_tool("normal", self.directory / "out/keys/2")
        self.assertEqual(status, 0)
        self.assertTrue(said.startswith("session\n  keys "))
        self.assertIn("\n  HSTREAM_TIMING scope=stitcher step=load-masks ms=*\n  HSTREAM_STITCHER class=CudaStitchPano cameras=2\n", said)
        self.assertIn("\nrecords\n  HSTREAM_TIMING scope=startup step=process ms=*\n", said)

    def test_a_session_that_does_not_run_to_its_end_is_a_status_of_its_own(self):
        self.session([{"wait": "^HSTREAM_NEVER", "within": 0.3}, {"exit": 20}], name="stuck")
        status, said, _ = self.run_tool(*self.common("stuck"))
        self.assertEqual(status, 3)
        self.assertIn("stopped by the recorder; the session did not run to its end", said)

    def test_a_session_that_names_the_recorders_environment_is_refused_before_anything_starts(self):
        # Such a session pointed the application at a game of the caller's, outside the work directory.
        outside = self.directory / "somebodys-games"
        (outside / "session/_hockeymon").mkdir(parents=True)
        (self.directory / "astray.yaml").write_text(yaml.safe_dump({
            "launch": {"arguments": ["-g", "{game}", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"],
                       "environment": {"HM_GAME_DIR": str(outside)}},
            "steps": [{"wait": "Pipeline running$", "within": 5}, {"send": "q"}, {"exit": 5}]}))
        status, said, err = self.run_tool(*self.common("astray"))
        self.assertEqual((status, said), (2, ""))
        self.assertIn("launch.environment sets HM_GAME_DIR", err)
        self.assertFalse(self.work.exists())
        self.assertFalse((self.directory / "out").exists())
        self.assertEqual(sorted(path.name for path in (outside / "session/_hockeymon").iterdir()), [])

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


# --- Each session file, against the stand-in -------------------------------------------------------------------------


class NoDisplay:
    """The recorder's windows on a host without a display: a number for each, as an X11 server would give."""

    def __init__(self, names):
        self.ids = {name: 0x2a00001 + index for index, name in enumerate(names)}

    def argument(self):
        return ",".join(f"{name}:{number}" for name, number in self.ids.items())

    def close(self):
        pass


def launch_of(session):
    """What a session file says of its launch, as lines."""
    lines = [f"  desktop: {str(session['desktop']).lower()}", f"  port: {str(session['port']).lower()}"]
    lines += [f"  window: {name}" for name in session["windows"]]
    lines += [f"  argument: {argument}" for argument in session["arguments"]]
    lines += [f"  environment: {name}={value}" for name, value in session["environment"].items()]
    lines += [f"  line: {rule['match']}" + (f" as {rule['as']}" if "as" in rule else "") for rule in session["lines"]]
    return ["launch"] + lines


class Sessions(StandIn):
    """Each session of scripts/sessions, run against the stand-in.

    session_comparison_testdata/sessions/NAME.txt is what the session says of its launch, and what came of its
    steps against the stand-in, in the normal form: an edit of a session file changes it. To write these files
    again after a session or the stand-in has changed on purpose, run this file with
    SESSION_COMPARISON_REWRITE=1 and the case test_a_session_does_to_the_stand_in_what_is_kept_for_it, and
    read what changed.

    The stand-in can be told to behave as an application that a change broke. A session whose point is such a
    behaviour stops at it, or leaves another normal form: the cases below say which sessions see which.
    """

    maxDiff = None
    KEPT = DATA / "sessions"
    NAMES = sorted(path.stem for path in (HERE / "sessions").glob("*.yaml"))
    # The stand-in answers in milliseconds, and a session gives the application minutes. A wait is given up
    # after this many seconds here, so that a session file with a step that cannot come true fails its case
    # soon. What a step says is the session's own text.
    PATIENCE = float(os.environ.get("SESSION_COMPARISON_TEST_PATIENCE", "30"))

    def setUp(self):
        super().setUp()
        # Two cameras with two chapters each, as the reference game has more than one.
        for name in ("GX020106.MP4", "GX020107.MP4"):
            (self.directory / name).write_text("video\n")
            self.chapters.append(self.directory / name)
        patched = unittest.mock.patch.object(sessions, "Windows", NoDisplay)
        patched.start()
        self.addCleanup(patched.stop)
        signal.alarm(600)

    def play(self, name, *behaviours, within=None):
        """Records a session of the stand-in: (the session, the recording, its directory, what is told of it)."""
        session = sessions.load_session(HERE / "sessions" / f"{name}.yaml")
        session["arguments"] = [*session["arguments"], *(f"--stand-in={behaviour}" for behaviour in behaviours)]
        said = [sessions.shown(step) for step in session["steps"]]
        for step in session["steps"]:
            if "within" in step:
                step["within"] = min(step["within"], self.PATIENCE if within is None else within)
        value, target = self.record(session)
        for step, text in zip(value["steps"], said):
            step["step"] = text
        form = sessions.normal_form(value, self.said(target), TABLE)
        self.assertEqual(form.unclassified, [])
        session["arguments"] = session["arguments"][:len(session["arguments"]) - len(behaviours)]
        told = "\n".join(launch_of(session)) + "\n" + form.text().split("\n", 2)[2]
        return session, value, target, told

    def kept(self, name):
        return (self.KEPT / f"{name}.txt").read_text()

    def test_what_is_kept_is_kept_for_the_sessions_there_are(self):
        self.assertEqual(sorted(path.stem for path in self.KEPT.glob("*.txt")), self.NAMES)
        self.assertEqual(len(self.NAMES), 16)

    def test_a_session_does_to_the_stand_in_what_is_kept_for_it(self):
        for name in self.NAMES:
            with self.subTest(session=name):
                _, value, _, told = self.play(name)
                self.assertTrue(sessions.complete(value), value["steps"])
                if os.environ.get("SESSION_COMPARISON_REWRITE") == "1":
                    self.KEPT.mkdir(exist_ok=True)
                    (self.KEPT / f"{name}.txt").write_text(told)
                self.assertEqual(told, self.kept(name))

    # (the session, how the application is broken, the step the session stops at, what comes of that step)
    STOPS = [
        # A key is acted on at its byte: an application that waits for the line's end never pauses.
        ("keys", "key-at-line-end", 4, "timed out"),
        # The last key too: a run that only a line would end is not ended.
        ("desktop-camera", "key-at-line-end", 6, "timed out"),
        # A seek's answer is the one that names the command's generation.
        ("seek", "seek-generation", 4, "timed out"),
        ("mute", "seek-generation", 6, "timed out"),
        ("desktop-play", "seek-generation", 13, "timed out"),
        # The desktop's pause is acknowledged before the process is stopped.
        ("desktop-play", "drop-pause-answer", 4, "timed out"),
    ]

    def test_a_session_stops_at_an_application_that_does_not_do_what_it_waits_for(self):
        for name, behaviour, number, outcome in self.STOPS:
            with self.subTest(session=name, behaviour=behaviour):
                _, value, _, _ = self.play(name, behaviour, within=1.0)
                self.assertFalse(sessions.complete(value))
                self.assertEqual([step["outcome"] for step in value["steps"][:number - 1] if step["outcome"] == "timed out"], [])
                self.assertEqual(value["steps"][number - 1]["outcome"], outcome, value["steps"][number - 1]["step"])

    def test_the_desktops_pause_stops_the_process(self):
        # The stand-in says whether it stood still between the pause's two commands.
        _, value, target, _ = self.play("desktop-play")
        self.assertTrue(sessions.complete(value))
        self.assertIn("stand-in: the process was stopped\n", self.said(target))
        self.assertNotIn("stand-in: the process was not stopped", self.said(target))

    def test_a_session_gives_the_application_the_environment_it_names(self):
        _, value, target, _ = self.play("mute")
        seen = json.loads((pathlib.Path(value["roots"]["state"]) / "stand-in-environment.json").read_text())
        self.assertEqual(seen["environment"]["HSTREAM_RENDER_AUDIO_MUTED"], "0")
        self.assertEqual(seen["environment"]["HM_GAME_DIR"], str(self.work.resolve() / "games"))

    PLAYS = ["archive", "bounded-run", "browser-preview", "browser-seek", "desktop-camera", "desktop-play",
             "desktop-stitched", "keys", "low-memory", "mute", "seek", "source-error"]
    # How the application is broken: the sessions whose normal form is then another. The rest are equal, and
    # a session that is not here does not see that change.
    SEEN = {
        # A run that ends by itself draws its pairs: one picture fewer is another count.
        "lose-a-picture": ["archive", "bounded-run", "low-memory"],
        # Another tracker document is another file in the game, in every launch that plays.
        "other-tracker": PLAYS,
        # The playback horizon is in the progress record a wait found. A bounded run has no such wait: its
        # sessions cannot wait for progress, which the fastest host does not always print in five seconds.
        "long-horizon": ["browser-preview", "browser-seek", "desktop-camera", "desktop-play", "desktop-stitched", "keys",
                         "mute", "seek", "source-error"],
        "late-accepted": ["browser-seek"],
        "swap-seek-records": ["browser-seek", "desktop-play", "mute", "seek"],
        "seek-answer": ["keys"],
    }

    def test_which_sessions_see_a_change_of_the_application(self):
        for behaviour, expected in self.SEEN.items():
            seen = []
            for name in self.NAMES:
                _, value, _, told = self.play(name, behaviour)
                self.assertTrue(sessions.complete(value), (behaviour, name))
                if told != self.kept(name):
                    seen.append(name)
            with self.subTest(behaviour=behaviour):
                self.assertEqual(seen, expected)

    def test_a_camera_branchs_size_comes_on_either_side_of_the_others_and_the_recordings_are_equal(self):
        # The stand-in's two camera branches report from threads of their own, as the application's do, and come
        # in either order. Starts are recorded until both orders have come: the recordings are equal all the
        # same, which without the lane they would not be.
        orders, told = set(), set()
        for _ in range(40):
            _, value, target, text = self.play("desktop-camera")
            sizes = [line for line in self.said(target).split("\n") if line.startswith("HSTREAM_PREVIEW_RESOLUTION ")]
            orders.add(tuple(line.split()[1] for line in sizes))
            told.add(text)
            if len(orders) == 2:
                break
        self.assertEqual(orders, {("name=source0_gpu_preview_caps", "name=source1_gpu_preview_caps"),
                                  ("name=source1_gpu_preview_caps", "name=source0_gpu_preview_caps")})
        self.assertEqual(told, {self.kept("desktop-camera")})

    def test_a_browsers_seek_with_other_generations_is_another_form(self):
        _, value, _, told = self.play("browser-seek", "seek-generation")
        self.assertTrue(sessions.complete(value))
        self.assertNotEqual(told, self.kept("browser-seek"))


if __name__ == "__main__":
    unittest.main()
