#!/usr/bin/env python3
"""The session comparison on made-up and recorded output and against a stand-in application: no GPU, no hstream-cli.

docs/session-comparison.md describes the tool. The cases here are in groups: what a session file and the table
may say; what the normal form keeps of a recording; each rule of the table with a line it is for; where a
comparison says two recordings differ, which it sets aside and what its status is; the recordings of the real
application that are kept beside this test, with the two recordings that show why for everything the table lets
through; `keep`; and the recorder against session_comparison_testdata/stand_in_cli.py: what it gives the
application, how it ends it whatever tells the recorder to end, what a broken application comes to, and each
session file of scripts/sessions.
"""
import contextlib
import copy
import io
import json
import os
import pathlib
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import textwrap
import threading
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
        "format": 2,
        "session": {"name": name, "sha256": "0" * 64, "description": ""},
        "lines": [],
        # A step is (what it is, what it came to), and for a wait that found its line, that line's number.
        "steps": [dict({"step": step[0], "outcome": step[1]}, **({"line": step[2]} if len(step) > 2 else {})) for step in steps],
        "end": end,
        "arguments": ["/build/hstream-cli"],
        "environment": {},
        "roots": {},
        "per_run": {},
        "window_ids": {},
        "game": [],
        "beside": [],
        "output": [],
        "left": {"settings": [], "cache": [], "runtime": [], "processes": 0},
        "fixture": [],
        "told": None,
    }
    value.update(more)
    return value, textwrap.dedent(printed)


# The steps of a session that ends the run itself, and of one that waits for the run to end.
ENDS_THE_RUN = (('send "q"', "sent"), ("exit within 60 s", "ended"))
WAITS_FOR_THE_END = (("exit within 60 s", "ended"),)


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
          game: true
          arguments: ["--enable-sources=URI-MULTIPLE"]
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

    def launch(self, arguments, more=""):
        return f"launch:\n  arguments: {json.dumps(arguments)}\n{more}steps:\n  - exit: 1\n"

    def test_a_session_is_read_with_its_steps_in_order(self):
        session = self.session(self.GOOD)
        self.assertEqual(session["name"], "case")
        self.assertTrue(session["desktop"])
        self.assertTrue(session["game"])
        self.assertEqual(session["arguments"], ["--enable-sources=URI-MULTIPLE"])
        self.assertEqual([step["kind"] for step in session["steps"]],
                         ["wait", "send", "signal", "idle", "remove", "close", "exit"])
        self.assertEqual(len(session["sha256"]), 64)
        self.assertFalse(self.session(self.launch([]))["game"])
        self.refused("launch: {arguments: [], game: 1}\nsteps:\n  - exit: 1\n", "launch.game is true or false")

    def test_every_session_in_the_repository_is_read(self):
        found = sorted((HERE / "sessions").glob("*.yaml"))
        self.assertGreaterEqual(len(found), 10)
        without_a_game = set()
        for path in found:
            with self.subTest(session=path.name):
                session = sessions.load_session(path)
                self.assertTrue(session["description"], "a session says what it is for")
                # Nothing waits without a deadline, and the application's end is waited for.
                self.assertEqual(session["steps"][-1]["kind"], "exit")
                for step in session["steps"]:
                    if step["kind"] == "wait":
                        self.assertGreater(step["within"], 0)
                if not session["game"]:
                    without_a_game.add(session["name"])
        # The launches that answer and end open no game. Every other session plays the recorder's.
        self.assertEqual(without_a_game, {"version", "runtime-info", "backend"})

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
                     "LD_LIBRARY_PATH", "LD_PRELOAD", "GST_PLUGIN_PATH", "GST_REGISTRY", "HSTREAM_GST_REGISTRY_DIR",
                     "HSTREAM_JOB_MANAGED_RUNTIME", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_WINDOWS",
                     "ANOTHER_NAME"):
            with self.subTest(name=name):
                self.refused(self.launch([], f"  environment: {{{name}: '1'}}\n"), f"launch.environment sets {name}")

    def test_the_environment_a_session_may_set_is_three_flags_by_name(self):
        # The list is held here by name: a fourth name is a change of what a session may do to its application.
        self.assertEqual(sorted(sessions.SESSION_ENVIRONMENT),
                         ["HSTREAM_RENDER_AUDIO_MUTED", "HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_UI_PREVIEW_RINK_MAP"])
        for name, good, bad in (("HSTREAM_RENDER_AUDIO_MUTED", ("0", "1"), ("2", "", "/somewhere", "yes")),
                                ("HSTREAM_UI_PREVIEW_OVERLAYS", ("", "players", "players,play,rink"),
                                 ("/somewhere", "players,", "a b", "Players", "../x")),
                                ("HSTREAM_UI_PREVIEW_RINK_MAP", ("0", "1"), ("2", "", "/somewhere"))):
            for value in good:
                with self.subTest(name=name, value=value):
                    session = self.session(self.launch([], f"  environment: {{{name}: {json.dumps(value)}}}\n"))
                    self.assertEqual(session["environment"], {name: value})
            for value in bad:
                with self.subTest(name=name, value=value):
                    self.refused(self.launch([], f"  environment: {{{name}: {json.dumps(value)}}}\n"),
                                 f"launch.environment gives {name} the value")

    def test_the_game_is_the_recorders_to_name_in_every_spelling(self):
        # Every way the applications' option tables take the game, and the forms a reviewer ran: a relative
        # path out of the recorder's directory, an absolute one, and a clean of a game elsewhere.
        for arguments in (["-g", "../../Videos/real-game", "--clean"],
                          ["-g", "/somewhere/Videos/real-game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "-t", "1"],
                          ["--clean", "-g", "/somewhere/Videos/owner-game"],
                          ["-g", "session"], ["-g", "{game}"], ["-gsession"], ["-g=session"], ["-g"],
                          ["--game-id=session"], ["--game-id", "session"], ["--game-id"], ["--game=session"],
                          ["--clean", "--game-id=/somewhere/Videos/owner-game"]):
            with self.subTest(arguments=arguments):
                self.refused(self.launch(arguments), "names the game. The recorder names it")
        self.refused(self.launch(["--enable-sinks={game}"]), "holds {game}")

    def test_a_session_gives_only_the_options_the_recorder_allows(self):
        # An option whose value is a path or a URI, and every option that is not on the list, is refused by name.
        for arguments, said in (
                (["-c", "/somewhere/app.yaml"], "-c is not an option a session may give"),
                (["--cfg-file=/somewhere/app.yaml"], "--cfg-file=/somewhere/app.yaml is not an option"),
                (["--settings-overlay=/somewhere/x.yaml"], "is not an option a session may give"),
                (["-i", "file:///somewhere/x.mp4"], "-i is not an option"),
                (["--input-uri=file:///somewhere/x.mp4"], "is not an option a session may give"),
                (["--tensorrt-cache=/somewhere"], "is not an option a session may give"),
                (["-p", "paths.game-root=/somewhere"], "-p is not an option"),
                (["--options=paths.game-root=/somewhere"], "is not a setting a session may give"),
                (["--options=paths.output-root=/somewhere"], "is not a setting a session may give"),
                (["--options=telemetry.enabled"], "is not a setting a session may give"),
                (["--options=telemetry.enabled=0,paths.game-root=/somewhere"], "--options=telemetry.enabled takes 0 or 1"),
                (["--options=pipeline.sink4.webrtc-port=8080"], "takes the recorder's port, {port}"),
                (["--options=runtime.gpu_memory_profile=/somewhere"], "takes a memory profile"),
                (["--no-such-option"], "--no-such-option is not an option a session may give"),
                (["--stand-in=crash"], "is not an option a session may give"),
                (["session"], "session is not an option a session may give"),
                (["--enable-sources=URI"], "--enable-sources takes"),
                (["--enable-sinks=FILE"], "--enable-sinks takes sinks of"),
                (["--enable-sinks=FAKE,/somewhere"], "--enable-sinks takes sinks of"),
                (["--start-time=/somewhere"], "--start-time takes a time"),
                (["--ui-preview-windows=program:77"], "takes the recorder's windows, {windows}"),
                (["--ui-preview-active=../x"], "--ui-preview-active takes a channel's name"),
                (["--web-preview-run-id=/somewhere"], "--web-preview-run-id takes a run's identifier"),
                (["-t", "soon"], "-t takes whole seconds"),
                (["-t"], "nothing follows it"),
                (["-t=5"], "is not an option a session may give"),
                (["--clean=1"], "is not an option a session may give")):
            with self.subTest(arguments=arguments):
                self.refused(self.launch(arguments), said)
        good = ["--version-all", "--tensorrt-runtime-info", "--benchmark-backend", "--clean", "--show",
                "--headless-render-video", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER,ENCODE_PROGRAM_4K_FILE",
                "--start-time=0:12:35.5", "--ui-preview-windows={windows}", "--ui-preview-active=stitched",
                "--web-preview-run-id=5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10", "-t", "5", "--options=telemetry.enabled=0",
                "--options=pipeline.hmaudio.enable=1", "--options=runtime.gpu_memory_profile=low",
                "--options=pipeline.sink4.webrtc-port={port}"]
        self.assertEqual(self.session(self.launch(good, "  port: true\n  windows: [program]\n"))["arguments"], good)
        for one in ("--enable-sinks=FAKE", "--enable-sinks=WEBRTC", "--start-time=60", "--start-time=60.25"):
            self.assertEqual(self.session(self.launch([one]))["arguments"], [one])

    def test_an_option_is_given_once(self):
        # The second of two is the one the application takes: a launch that says two things says one of them.
        for arguments, said in ((["--clean", "--clean"], "--clean is given twice"),
                                (["--start-time=60", "--enable-sinks=FAKE", "--start-time=70"], "--start-time is given twice"),
                                (["-t", "5", "-t", "6"], "-t is given twice"),
                                (["--options=telemetry.enabled=0", "--options=telemetry.enabled=1"],
                                 "--options=telemetry.enabled is given twice")):
            with self.subTest(arguments=arguments):
                self.refused(self.launch(arguments), said)
        self.session(self.launch(["--options=telemetry.enabled=0", "--options=pipeline.hmaudio.enable=1"]))

    def test_a_value_is_told_in_ascii(self):
        # A digit of another script is a digit to a pattern that is not held to ASCII, and no number to the application.
        for arguments in (["-t", "\u0665"], ["--start-time=\u0666\u0660"], ["--options=telemetry.enabled=\u0661"]):
            with self.subTest(arguments=arguments):
                self.refused(self.launch(arguments), " takes ")
        self.refused(self.launch([], "  environment: {HSTREAM_RENDER_AUDIO_MUTED: \"\u0661\"}\n"), "gives HSTREAM_RENDER_AUDIO_MUTED the value")

    def test_the_options_a_session_may_give_are_these_by_name(self):
        # Held by name: one more option is one more thing a session may do to its application, and none of
        # these takes a path.
        self.assertEqual(sessions.FLAGS, ("--version-all", "--tensorrt-runtime-info", "--benchmark-backend", "--clean",
                                          "--show", "--headless-render-video"))
        self.assertEqual(sorted(sessions.VALUED), ["--enable-sinks", "--enable-sources", "--start-time",
                                                   "--ui-preview-active", "--ui-preview-windows", "--web-preview-run-id"])
        self.assertEqual(sorted(sessions.SEPARATE), ["-t"])
        self.assertEqual(sorted(sessions.SETTINGS), ["pipeline.hmaudio.enable", "pipeline.sink4.webrtc-port",
                                                     "runtime.gpu_memory_profile", "telemetry.enabled"])
        self.assertEqual(sessions.SINKS, ("FAKE", "RENDER", "WEBRTC", "ENCODE_PROGRAM_4K_FILE"))
        for kind, pattern in list(sessions.VALUED.values()) + list(sessions.SEPARATE.values()) + list(sessions.SETTINGS.values()):
            for path in ("/somewhere", "../x", "file:///x", "a/b", "~"):
                self.assertIsNone(re.fullmatch(pattern, path), f"{kind} takes {path}")

    RUN = "5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10"
    REQUEST = f'{{"version":1,"run":"{RUN}","stage":0,"topology":"1","requestId":"7"'
    # Each command that changes where the run is, with the wait for its answer.
    SEEKS = (("@seek 20000000000 1", r"^HSTREAM_SEEK status=\w+ generation=1 "),
             ("@seek-relative -900000000000 2", r"^HSTREAM_SEEK status=\w+ generation=2 "),
             (REQUEST + ',"positionNs":"20000000000"}', r'^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")(?=.*"status":"(completed|failed)")'))
    SEEKS = SEEKS[:2] + (("@preview-seek " + SEEKS[2][0], SEEKS[2][1]),)
    PROGRESS = {"wait": "^HSTREAM_PROGRESS processed_ns=[1-9]", "within": 5}

    def steps(self, *steps, **more):
        """A session file of these steps and its exit."""
        return yaml.safe_dump({"launch": {"arguments": []}, "steps": list(steps) + [{"exit": 1}]} | more)

    def test_a_step_that_changes_where_the_run_is_is_followed_by_its_answer_and_a_wait_for_progress(self):
        progress, key = self.PROGRESS, {"send": "q"}
        for seek, pattern in self.SEEKS:
            send, answer = {"send": seek}, {"wait": pattern, "within": 5}
            with self.subTest(seek=seek):
                self.assertEqual(sessions.answer_of(self.session(self.steps(send, answer, progress))["steps"][0]), pattern)
                self.session(self.steps(send, answer, progress, key))
                # The answer alone, or a wait for another record, is not where the run says it is.
                self.refused(self.steps(send, answer, key),
                             "step 1 changes where the run is, and no wait for the next progress record")
                self.refused(self.steps(send, answer, {"wait": "^HSTREAM_PROGRESS status=reset", "within": 5}),
                             "step 1 changes where the run is")
                # The wait for progress has one spelling. One that only begins so can find any line.
                for other in ("^HSTREAM_PROGRESS processed_ns=", "^HSTREAM_PROGRESS processed_ns=[1-9]|.",
                              " ^HSTREAM_PROGRESS processed_ns=[1-9]", "^HSTREAM_PROGRESS processed_ns=[0-9]"):
                    self.refused(self.steps(send, answer, {"wait": other, "within": 5}), "no wait for the next progress record")
                # The step after it is the wait for its answer and no other: not progress before the answer,
                # which a record from before the seek would satisfy, not a key, not another seek's answer.
                for after in ([progress, answer], [key, answer, progress], [{"wait": "^HSTREAM_SEEK ", "within": 5}, progress],
                              [{"wait": pattern.replace("=1 ", "=9 ").replace("=2 ", "=9 ").replace('"7"', '"9"'), "within": 5}, progress],
                              [{"wait": pattern + "|.", "within": 5}, progress], [{"idle": 1}, answer, progress], []):
                    self.refused(self.steps(send, *after), "the step after it is not the wait for its answer")
                self.refused(self.steps(progress, send, answer), "step 2 changes where the run is")
                # Before the next such step, not after it.
                self.refused(self.steps(send, answer, send, answer, progress), "follows it before step 3")
                self.session(self.steps(send, answer, progress, send, answer, progress))
        # A seek that a paused run refuses is followed by its wait once the run goes on.
        send, answer = {"send": self.SEEKS[0][0]}, {"wait": self.SEEKS[0][1], "within": 5}
        self.session(self.steps({"send": "p"}, send, answer, {"send": "r"}, progress, key))
        # Any other command changes nothing of where the run is.
        self.session(self.steps({"send": "@set-render-audio-muted 1"}, {"send": "@reset-progress-rate 3"}, key))

    def test_every_session_in_the_repository_waits_for_progress_after_each_seek(self):
        # The rule is the tool's, held over the sessions there are: each seek of each session, the wait for its
        # answer right after it, and the wait for progress that follows.
        seeks = {}
        for path in sorted((HERE / "sessions").glob("*.yaml")):
            steps = sessions.load_session(path)["steps"]
            for index, step in enumerate(steps):
                answer = sessions.answer_of(step)
                if answer is not None:
                    later = steps[index + 1:]
                    stop = next(number for number, other in enumerate(later)
                                if other["kind"] == "exit" or sessions.answer_of(other) is not None)
                    waits = [other["pattern"] for other in later[:stop] if other["kind"] == "wait"]
                    with self.subTest(session=path.stem, step=index + 1):
                        self.assertEqual(later[0].get("pattern"), answer)
                        self.assertIn("^HSTREAM_PROGRESS processed_ns=[1-9]", waits[1:],
                                      "the seek's answer is waited for, and then the next progress record")
                    seeks.setdefault(path.stem, []).append(index + 1)
        self.assertEqual({name: len(steps) for name, steps in seeks.items()},
                         {"browser-seek": 1, "desktop-play": 1, "keys": 1, "mute": 1, "seek": 5})

    def test_what_the_recorder_makes_for_a_launch_is_asked_for_and_used_together(self):
        # A port nothing uses, and windows no argument takes, are a session that says more than it does.
        port, windows = "--options=pipeline.sink4.webrtc-port={port}", "--ui-preview-windows={windows}"
        self.refused(self.launch([], "  port: true\n"), "launch.port and {port} in an argument go together")
        self.refused(self.launch([port]), "launch.port and {port} in an argument go together")
        self.refused(self.launch([], "  windows: [program]\n"), "launch.windows and {windows} in an argument go together")
        self.refused(self.launch([windows]), "launch.windows and {windows} in an argument go together")
        session = self.session(self.launch([port, windows], "  port: true\n  windows: [program, stitched]\n"))
        self.assertEqual((session["port"], session["windows"]), (True, ["program", "stitched"]))

    def test_a_sessions_own_line_rule_keeps_a_line_and_says_nothing_else(self):
        # What drops a line, takes a value out of one or lets one move is the table's to say, where the kept
        # recordings are asked for its evidence. A session's rule has a pattern and a reason.
        def lines(*rules):
            return yaml.safe_dump({"launch": {"arguments": []}, "lines": list(rules), "steps": [{"exit": 1}]})

        good = {"match": "^nvidia$", "why": "the answer"}
        self.assertEqual(self.session(lines(good))["lines"], [good])
        for more in ({"keep": False}, {"keep": True}, {"lane": "x", "from": "a", "until": "b"}, {"from": "a"}, {"until": "a"},
                     {"past": "a"}, {"adjacent_in_any_order": True}, {"when": "x"}, {"measured": {}}, {"anything": 1}):
            with self.subTest(more=more):
                self.refused(lines(good | more), "a session's line rule is a pattern, `match`, and why the line is kept")
        for less in ({"match": "^nvidia$"}, {"why": "the answer"}, {"match": "", "why": "x"}, {"match": "x", "why": ""},
                     {"match": 7, "why": "x"}, {"match": "x", "why": 7}):
            with self.subTest(less=less):
                self.refused(lines(less), "a session's line rule is a pattern, `match`, and why the line is kept")
        for kind in sessions.KINDS:
            self.refused(lines({"match": "^x {" + kind + "}$", "why": "x"}), "takes a value out of the line, which only the table")
        self.refused(lines({"match": "(", "why": "x"}), "line rule 1")
        self.refused(lines("^nvidia$"), "a rule is a mapping")
        self.refused(yaml.safe_dump({"launch": {"arguments": []}, "lines": {"match": "x"}, "steps": [{"exit": 1}]}),
                     "a list of line rules")
        # Every session of the repository that has rules of its own has them in this form.
        own = {path.stem: sessions.load_session(path)["lines"] for path in (HERE / "sessions").glob("*.yaml")}
        self.assertEqual(sorted(name for name, rules in own.items() if rules), ["backend", "runtime-info", "version"])
        for rules in own.values():
            for rule in rules:
                self.assertEqual(sorted(rule), ["match", "why"])

    def test_a_send_is_one_key_or_one_command_of_the_list(self):
        for key in sessions.KEYS:
            self.assertEqual(self.session(self.steps({"send": key}))["steps"][0], {"kind": "send", "key": key, "text": key})
        # Each command of the list in its one spelling: what is written is that text and a line end.
        good = ["@process-pause 1", "@process-resume 1", "@reset-progress-rate 1",
                "@set-render-audio-muted 2", "@set-preview-active stitched 3", "@set-preview-overlays 1 1 0 1",
                "@set-player-drawing 1 0", "@inspect-pipeline 9 -1 2", "@set-property playcropper0 exposure=0.1",
                "@set-property nosuch0 exposure=-1", "@set-property playcropper0 scoreboard-position=upper-center",
                "@set-property dsplaytracker0 fixed-edge-rotation-angle=12.5",
                "@preview-route " + self.REQUEST + ',"operation":"2","channel":"stitched"}',
                "@preview-overlays " + self.REQUEST + ',"generation":"1","players":true,"play":false,"rink":true}',
                "@preview-overlays-query " + self.REQUEST + "}"]
        for text in good:
            with self.subTest(send=text):
                step = self.session(self.steps({"send": text}))["steps"][0]
                self.assertEqual(step["text"], text + "\n")
                self.assertEqual(sessions.shown(step), "send " + json.dumps(text + "\n"))
        # The three that change where the run is are read with their waits, in the case above.
        self.assertEqual({text.split()[0][1:] for text in good} | {"seek", "seek-relative", "preview-seek"}, set(sessions.COMMANDS))
        # Every spelling a reviewer sent a seek in, each read without a wait for progress before this: a blank
        # or a tab after the `@`, a key or a line end before it, a line end after it, another command before
        # it in one send, and the command in two sends.
        seek = "@seek 20000000000 1"
        for text in ("seek 20000000000 1", "p" + seek, "\n" + seek, "pq", "q\n", "x", " ", "\n", "P", " " + seek):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), f"`@NAME ARGUMENT...`, and {text!r} is neither")
        for text in ("@ seek 20000000000 1", "@\tseek 20000000000 1", "p" + seek, "\n" + seek, seek + "\n", seek + "\r",
                     "@set-render-audio-muted 1\n" + seek, "@seek 20000000000", " 1", "@seek", "@", seek + " ", " " + seek,
                     "@seek  20000000000 1", "@seek\t20000000000 1", "@seek 20000000000\t1", "@SEEK 20000000000 1",
                     "seek 20000000000 1", "@seek 20000000000 1 1", "@seek 2e10 1", "@seek +20000000000 1",
                     "@seek 20000000000 -1", "@seek ٢ 1", "@seek {port} 1", "@seek-relative 1.5 2", "pq", "q\n",
                     "x", "", " ", "\n", "P"):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), "step 1: ")
        for other in (7, None, True, ["q"], {"key": "q"}):
            with self.subTest(send=other):
                self.refused(self.steps({"send": other}), "step 1: send takes one key of")

    def test_no_command_takes_a_path_or_free_text(self):
        # The two commands of the application's that take a path, as a reviewer sent them, and the rest of its
        # table that is not on the list.
        for text, said in (
                ("@set-property dsplaytracker0 runtime-tuning-config-file=/somewhere/Videos/owner-game/tuning.yaml",
                 "is not PROPERTY=VALUE with a property a session may set"),
                ("@capture-preview-frame main /somewhere/Videos/owner-game/_hockeymon/rink_mask_0.png",
                 "'@capture-preview-frame' is not a command a session may send"),
                ("@set-render-window 77", "'@set-render-window' is not a command"),
                ("@inspect-set-property 1 0 1 0 abc def 01", "'@inspect-set-property' is not a command"),
                ("@inspect-properties 1 0 1 0 abc", "'@inspect-properties' is not a command"),
                ("@set-properties playcropper0 exposure=0.1;playcropper0 shadow-lift=0.2", "'@set-properties' is not a command"),
                ("@set-property hmstitcher0 stitched-output-epoch=1", "is not PROPERTY=VALUE with a property"),
                ("@set-property playcropper0 scoreboard-reselect=1", "is not PROPERTY=VALUE with a property"),
                ("@set-property playcropper0 scoreboard-perspective-polygon=1,2,3,4,5,6,7,8", "is not PROPERTY=VALUE with a property"),
                ("@web-scoreboard {}", "'@web-scoreboard' is not a command"),
                ("@quit", "'@quit' is not a command")):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), said)
        # Each argument of each command, in turn, as something that is not of its kind.
        samples = {"count": "1", "offset": "-1", "channel": "stitched", "element": "playcropper0", "assignment": "exposure=0.1"}
        strays = ("/somewhere/x", "../x", "a/b", "~", "file:///x", "x.yaml", "", "a b", "{port}", "{windows}", "$HOME", "-", "1;2")
        for name, command in sessions.COMMANDS.items():
            for index, (argument, kind) in enumerate(command.get("arguments", ())):
                for stray in strays:
                    words = [samples[of] for _, of in command["arguments"]]
                    words[index] = stray
                    with self.subTest(command=name, argument=argument, stray=stray):
                        self.refused(self.steps({"send": " ".join(["@" + name] + words)}), f"step 1: @{name}")
        for name, (what, pattern) in sessions.PROPERTIES.items():
            for stray in strays + ("true", "upper", "1e3", "0x10", ".5", "1."):
                with self.subTest(property=name, stray=stray):
                    self.refused(self.steps({"send": f"@set-property playcropper0 {name}={stray}"}), "step 1: @set-property")
        # What is said names the argument and its kind in words.
        self.refused(self.steps({"send": "@set-property playcropper0 exposure=/x"}), "exposure takes a decimal number, and '/x' is not that")
        self.refused(self.steps({"send": "@set-preview-active ../x 3"}), "channel is a channel's name, and '../x' is not that")
        self.refused(self.steps({"send": "@inspect-pipeline 9 x 1"}), "stage is a whole number, with a minus sign or without, and 'x' is not that")
        self.refused(self.steps({"send": "@set-property playcropper0 exposure"}), "is not PROPERTY=VALUE")
        self.refused(self.steps({"send": "@set-property playcropper0 =1"}), "is not PROPERTY=VALUE")
        self.refused(self.steps({"send": "@set-property playcropper0 Exposure=1"}), "is not PROPERTY=VALUE")

    def test_a_browsers_request_is_one_json_object_of_its_fields_in_one_spelling(self):
        whole = "@preview-route " + self.REQUEST + ',"operation":"2","channel":"stitched"}'
        self.session(self.steps({"send": whole}))
        fields = json.loads(whole.split(" ", 1)[1])

        def request(**changes):
            return "@preview-route " + json.dumps(fields | changes, separators=(",", ":"))

        self.assertEqual(request(), whole)
        for text, said in (
                # Another spelling of the same object: a blank, another order, a field twice, an escape.
                (whole.replace(",", ", "), "a command is written in one spelling"),
                (whole.replace(":", ": ", 1), "a command is written in one spelling"),
                ("@preview-route " + json.dumps(dict(reversed(fields.items())), separators=(",", ":")), "a command is written in one spelling"),
                (whole.replace('"stitched"', '"st\\u0069tched"'), "a command is written in one spelling"),
                (whole[:-1] + ',"channel":"program"}', "a field twice"),
                (whole + " ", "a command is written in one spelling"), (whole + whole, "takes one JSON object"),
                ("@preview-route", "takes one JSON object"), ("@preview-route []", "with the fields"),
                ("@preview-route " + json.dumps("x"), "with the fields"), (whole[:-1], "takes one JSON object"),
                # A field more, a field less.
                (request(path="/somewhere/x"), "with the fields"),
                ("@preview-route " + json.dumps({k: v for k, v in fields.items() if k != "channel"}, separators=(",", ":")), "with the fields"),
                # A value of another kind.
                (request(channel="/somewhere/x"), "channel is a channel's name"), (request(channel="../x"), "channel is a channel's name"),
                (request(channel=["stitched"]), "channel is a channel's name"), (request(channel={"a": 1}), "channel is a channel's name"),
                (request(run="/somewhere/x"), "run is a run's identifier"), (request(run=7), "run is a run's identifier"),
                (request(version=2), "version is the number 1"), (request(version="1"), "version is the number 1"),
                (request(version=True), "version is the number 1"), (request(version=1.0), "version is the number 1"),
                (request(stage="0"), "stage is a whole number"), (request(stage=0.5), "stage is a whole number"),
                (request(stage=False), "stage is a whole number"), (request(stage=None), "stage is a whole number"),
                (request(topology=1), "topology is a whole number as a string"), (request(topology="x"), "topology is a whole number as a string"),
                (request(requestId="a b"), "requestId is a request's name"), (request(requestId="../x"), "requestId is a request's name"),
                (request(operation="-2"), "operation is a whole number as a string")):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), said)
        overlays = "@preview-overlays " + self.REQUEST + ',"generation":"1","players":true,"play":false,"rink":true}'
        for value in ("1", '"true"', "null", "0"):
            self.refused(self.steps({"send": overlays.replace('"players":true', '"players":' + value)}), "players is true or false")

    def test_what_a_session_may_send_is_this_by_name(self):
        # Held by name: one more key, command, property or kind is one more thing a session may do to its
        # application, and none of these takes a path.
        self.assertEqual(sorted(sessions.KEYS), ["h", "p", "q", "r"])
        self.assertEqual(sorted(sessions.COMMANDS), [
            "inspect-pipeline", "preview-overlays", "preview-overlays-query", "preview-route", "preview-seek", "process-pause",
            "process-resume", "reset-progress-rate", "seek", "seek-relative", "set-player-drawing", "set-preview-active",
            "set-preview-overlays", "set-property", "set-render-audio-muted"])
        self.assertEqual(sorted(name for name, command in sessions.COMMANDS.items() if "answer" in command),
                         ["preview-seek", "seek", "seek-relative"])
        self.assertEqual(sorted(sessions.PROPERTIES), [
            "draw", "dynamic-acceleration-scaling", "exposure", "fixed-edge-rotation-angle", "fixed-edge-rotation-angle-left",
            "fixed-edge-rotation-angle-right", "player-drawing-layers", "scoreboard-position", "shadow-lift",
            "shadow-lift-black-point", "show-play-tracking", "show-player-tracking", "show-rink-mask"])
        self.assertEqual(sorted(sessions.ARGUMENT_KINDS), ["assignment", "channel", "count", "element", "offset"])
        self.assertEqual(sorted(sessions.FIELD_KINDS), ["boolean", "channel", "digits", "request", "run", "stage", "version"])
        self.assertEqual(sessions.ENDS_THE_RUN, ('send "q"', "signal INT", "signal TERM"))
        patterns = ([pattern for _, pattern in sessions.ARGUMENT_KINDS.values() if pattern]
                    + [pattern for _, pattern in sessions.PROPERTIES.values()]
                    + [pattern for _, _, pattern in sessions.FIELD_KINDS.values() if pattern])
        self.assertEqual(len(patterns), 23)
        for pattern in patterns:
            for path in ("/somewhere", "../x", "file:///x", "a/b", "~", "x.yaml", "a b", "", "١"):
                self.assertFalse(sessions.of_kind(pattern, path), f"{pattern} takes {path!r}")
            # Whole, and to its end: a line end after a value is no part of it.
            self.assertFalse(any(sessions.of_kind(pattern, good + "\n") for good in ("1", "x", "upper-left")))
        # What a command that moves is answered with names the command's own generation or request.
        for name, command in sessions.COMMANDS.items():
            if "answer" in command:
                named = set(re.findall(r"\{(\w+)\}", command["answer"]))
                self.assertEqual(len(named), 1)
                self.assertTrue(named <= {argument for argument, _ in command.get("arguments", command.get("fields"))})

    def test_the_schema_is_the_kept_text(self):
        # What a session file may hold, written down. A change of the tool's lists changes this file, and is seen.
        self.assertEqual(sessions.schema(), (DATA / "schema.txt").read_text())

    def test_a_time_is_a_number_of_seconds_within_its_bound(self):
        for step, said in (("wait", "a deadline in seconds"), ("idle", "idle takes seconds, at most 60"),
                           ("exit", "exit takes the seconds")):
            for value in (0, -1, True, False, "5", None, float("inf"), float("nan"), [5], 3601 if step != "idle" else 60.5):
                with self.subTest(step=step, value=value):
                    if step == "wait":
                        steps = [{"wait": "x", "within": value}, {"exit": 1}]
                    elif step == "idle":
                        steps = [{"idle": value}, {"exit": 1}]
                    else:
                        steps = [{"exit": value}]
                    self.refused(yaml.safe_dump({"launch": {"arguments": []}, "steps": steps}), said)
        self.session(yaml.safe_dump({"launch": {"arguments": []}, "steps": [{"wait": "x", "within": 3600}, {"idle": 60},
                                                                         {"idle": 0.5}, {"exit": 3600}]}))
        self.refused(self.steps({"wait": "", "within": 5}), "a wait is a pattern")
        self.refused(self.steps({"wait": 7, "within": 5}), "a wait is a pattern")

    def test_the_input_is_closed_once_and_a_chapter_removed_once(self):
        close, remove, key = {"close": "stdin"}, {"remove": "GX010106.MP4"}, {"send": "q"}
        self.session(self.steps(key, close, remove, {"remove": "GX020106.MP4"}))
        self.refused(self.steps(close, key), "step 2 sends to the application's input, which step 1 has closed")
        self.refused(self.steps(close, {"idle": 1}, {"send": "@seek 1 1"}), "step 3 sends to the application's input")
        self.refused(self.steps(close, close), "step 2 closes the application's input, which step 1 has closed")
        self.refused(self.steps(remove, key, remove), "step 3 removes GX010106.MP4, which step 1 has removed")
        self.refused(self.steps({"close": "stdout"}), "close takes stdin")
        for name in ("../state", "a/b", "/somewhere/x", "", ".", "..", 7, None, ["x"]):
            with self.subTest(remove=name):
                self.refused(self.steps({"remove": name}), "name of a chapter")

    def test_a_key_given_twice_is_refused_and_so_is_what_is_no_session_file(self):
        # The second of two keys would win, unseen by a reader of the file.
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\nsteps:\n  - send: q\n  - exit: 1\n", "the key 'steps' is given twice")
        self.refused("launch: {arguments: [], game: false, game: true}\nsteps:\n  - exit: 1\n", "the key 'game' is given twice")
        self.refused("launch: {arguments: []}\nsteps:\n  - {send: q, send: p}\n  - exit: 1\n", "the key 'send' is given twice")
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\nlines:\n  - {match: a, why: b, match: c}\n", "the key 'match' is given twice")
        self.refused("launch: {arguments: [], environment: {HSTREAM_RENDER_AUDIO_MUTED: '0', HSTREAM_RENDER_AUDIO_MUTED: '1'}}\n"
                     "steps:\n  - exit: 1\n", "the key 'HSTREAM_RENDER_AUDIO_MUTED' is given twice")
        # A key thrice, and the same key in two mappings, which is each mapping's own.
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\ndescription: a\ndescription: b\ndescription: c\n", "the key 'description' is given twice")
        self.session("launch: {arguments: []}\nsteps:\n  - {wait: x, within: 1}\n  - {wait: y, within: 1}\n  - exit: 1\n")
        # An alias is the node it names, once: a file that names a mapping inside itself is read to its end, and
        # refused for what it holds.
        self.refused("launch: &launch {arguments: [], again: *launch}\nsteps:\n  - exit: 1\n", "unknown key again")
        self.session("launch: {arguments: []}\nsteps:\n  - &wait {wait: x, within: 1}\n  - *wait\n  - exit: 1\n")
        self.refused("launch: {arguments: []}\nsteps:\n  - exit: 1\n---\nlaunch: {arguments: []}\nsteps:\n  - exit: 2\n", "is not a session file")
        self.refused("launch: {arguments: [\n", "is not a session file")
        self.refused("- exit: 1\n", "a session is a mapping")
        self.refused("", "a session is a mapping")
        (self.directory / "case.yaml").write_bytes(b"launch: {arguments: []}\nsteps:\n  - wait: '\xff'\n")
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.load_session(self.directory / "case.yaml")
        self.assertIn("is not a session file", str(refusal.exception))
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.load_session(self.directory / "none.yaml")
        self.assertIn("is not a session file", str(refusal.exception))

    def test_every_key_takes_a_value_of_its_form(self):
        good = {"description": "A case.", "launch": {"arguments": []}, "steps": [{"exit": 1}]}
        self.session(yaml.safe_dump(good))
        for change, said in (
                ({"description": 7}, "description is text"), ({"description": ["a"]}, "description is text"),
                ({"launch": []}, "a session has a launch"), ({"launch": None}, "a session has a launch"),
                ({"launch": {}}, "launch.arguments is a list of strings"),
                ({"launch": {"arguments": "--clean"}}, "launch.arguments is a list of strings"),
                ({"launch": {"arguments": [7]}}, "launch.arguments is a list of strings"),
                ({"launch": {"arguments": [], "desktop": "yes"}}, "launch.desktop is true or false"),
                ({"launch": {"arguments": [], "port": 1}}, "launch.port is true or false"),
                ({"launch": {"arguments": [], "game": None}}, "launch.game is true or false"),
                ({"launch": {"arguments": [], "environment": []}}, "launch.environment maps names to strings"),
                ({"launch": {"arguments": [], "environment": None}}, "launch.environment maps names to strings"),
                ({"launch": {"arguments": [], "environment": {"HSTREAM_RENDER_AUDIO_MUTED": 1}}}, "launch.environment maps names to strings"),
                ({"launch": {"arguments": [], "windows": "program"}}, "launch.windows is a list of channel names"),
                ({"launch": {"arguments": [], "windows": None}}, "launch.windows is a list of channel names"),
                ({"launch": {"arguments": ["--ui-preview-windows={windows}"], "windows": ["program", "program"]}}, "each once"),
                ({"launch": {"arguments": ["--ui-preview-windows={windows}"], "windows": ["../x"]}}, "launch.windows is a list of channel names"),
                ({"launch": {"arguments": ["--ui-preview-windows={windows}"], "windows": [1]}}, "launch.windows is a list of channel names"),
                ({"launch": {"arguments": ["--ui-preview-windows={windows}"], "windows": ["Program"]}}, "launch.windows is a list of channel names"),
                ({"steps": []}, "a session has steps"), ({"steps": {"exit": 1}}, "a session has steps"),
                ({"steps": ["exit"]}, "a step is a mapping"), ({"steps": [{"exit": 1, "idle": 1}]}, "a step is one of"),
                ({"steps": [{}]}, "a step is one of"), ({"steps": [{"signal": ["INT"]}, {"exit": 1}]}, "signal is one of"),
                ({"steps": [{"signal": "int"}, {"exit": 1}]}, "signal is one of"),
                ({"lines": "x"}, "a list of line rules"), ({1: "x"}, "unknown key 1"), ({None: "x"}, "unknown key None")):
            with self.subTest(change=change):
                self.refused(yaml.safe_dump(good | change), said)

    def test_a_step_is_shown_as_the_session_wrote_it(self):
        shown = [sessions.shown(step) for step in self.session(self.GOOD)["steps"]]
        self.assertEqual(shown, ["wait /Pipeline running$/ within 5 s", 'send "p"', "signal INT", "idle 0.5 s",
                                 "remove GX010106.MP4", "close stdin", "exit within 10 s"])


class TableFile(unittest.TestCase):
    def refused(self, document, said):
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.Table(yaml.safe_load(textwrap.dedent(document)))
        self.assertIn(said, str(refusal.exception))

    def test_a_dropped_record_says_why_and_which_form_it_drops(self):
        self.refused("records:\n  HSTREAM_X: {keep: false, when: ' a='}\n", "says why")
        # Another form of the record is not dropped with it.
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise}\n", "says in `when` which form of the record it drops")
        table = sessions.Table(yaml.safe_load("records:\n  HSTREAM_X:\n    - {keep: false, when: ' a=', why: noise}\n"))
        self.assertFalse(table.records["HSTREAM_X"][0]["keep"])

    def test_a_value_taken_out_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, measured: {ms: duration}}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, counted: [renders]}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, varies: [fps]}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, position: at, within_ns: 5}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, lands: at}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, adjacent_in_any_order: true}\n", "says why")

    def test_a_measured_value_has_a_kind_the_tool_knows(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, measured: [ms], why: time}\n", "measured maps a field to its kind")
        self.refused("records:\n  HSTREAM_X: {keep: true, measured: {ms: speed}, why: time}\n", "measured maps a field to its kind")
        # The kinds are these, each told by its form.
        self.assertEqual(sorted(sessions.KINDS), ["duration", "pid", "run", "source", "time"])
        for kind, good, bad in (("duration", ("7", "12.5"), ("fast", "1e3", "-1", "")),
                                ("time", ("20:14:51.123",), ("20:14:51", "8:14:51.123", "noon")),
                                ("pid", ("4711",), ("x", "-1", "")),
                                # What `__func__` gives: a name, a destructor's, an operator's, which a lambda's body is.
                                ("source", ("bus_callback:509", "handle_intr:4850", "operator():77", "~Pipeline:12", "operator==:3",
                                            "operator new:9", "operator<<:1"),
                                 ("bus_callback", "509", "a b:1", "operator:", "bus_callback:", ":509", "a:b:1", "bus_callback:509 ")),
                                ("run", ("run-1798218692118477-hstream-cli-dgUu2p",), ("run-1-hstream-cli", "run-x-hstream-cli-dgUu2p",
                                                                                         "run-1-hstream-cli-dgUu2", "hstream-cli"))):
            for value in good:
                self.assertIsNotNone(re.fullmatch(sessions.KINDS[kind], value), (kind, value))
            # A word, in any case, a sign, a blank and a number in another notation are of no kind.
            for value in bad + ("fast", "FAST", "Fast", "X", "x", "FAILED", "NaN", "inf", "+1", " 1", "1 ", "0x10", "1,5", "*", "#", "--"):
                self.assertIsNone(re.fullmatch(sessions.KINDS[kind], value), (kind, value))

    def test_a_list_of_fields_is_a_list(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, varies: fps, why: the host}\n", "varies is a list of field names")
        self.refused("records:\n  HSTREAM_X: {keep: true, counted: {n: 1}, why: the host}\n", "counted is a list of field names")

    def test_a_rule_for_some_recordings_only_says_why(self):
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true, ended_by_the_session: true}\n    - {keep: true}\n", "says why")
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true, found_by_a_wait: true}\n    - {keep: true}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, found_by_a_wait: false, why: because}\n", "true or absent")
        self.refused("records:\n  HSTREAM_X: {keep: true, ended_by_the_session: no, why: because}\n", "true or absent")
        # A session is not named: what a session does says which rule holds.
        self.refused("records:\n  HSTREAM_X: {keep: true, sessions: [keys], why: because}\n", "unknown key sessions")

    def test_a_position_says_how_far_past_the_landing_it_may_be(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, position: at, why: where}\n", "a position has `position`")
        self.refused("records:\n  HSTREAM_X: {keep: true, within_ns: 5, why: where}\n", "a position has `position`")
        self.refused("records:\n  HSTREAM_X: {keep: true, derived: {left: [difference, a, b]}, why: where}\n", "a position has `position`")
        self.refused("records:\n  HSTREAM_X: {keep: true, position: at, within_ns: soon, why: where}\n", "a number of nanoseconds")
        self.refused("records:\n  HSTREAM_X: {keep: true, position: at, within_ns: 5, derived: {left: [sum, a, b]}, why: where}\n",
                     "derived maps a field to [difference or ratio, a field, a field]")
        self.refused("records:\n  HSTREAM_X: {keep: true, position: at, within_ns: 5, derived: [left], why: where}\n",
                     "derived maps a field")
        self.refused("records:\n  HSTREAM_X: {keep: true, lands: [at], why: where}\n", "lands is a field's name")

    def test_a_lane_says_why_and_where_it_begins_and_ends(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', until: '^x'}\n", "says why")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', why: a thread}\n", "`until`, or the one it may follow")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', until: '^x', past: '^y', why: a thread}\n",
                     "`until`, or the one it may follow")
        # A lane has a lower bound: a record of it is held only once the record it follows has come.
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, until: '^x', why: a thread}\n", "the record it comes after, `from`")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, past: '^x', why: a thread}\n", "the record it comes after, `from`")
        self.refused("records:\n  HSTREAM_X: {keep: true, until: '^x'}\n", "names no lane")
        self.refused("records:\n  HSTREAM_X: {keep: true, from: '^x'}\n", "names no lane")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: '', from: '^a', until: '^x', why: a thread}\n", "a lane has a name")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, from: 1, until: '^x', why: a thread}\n", "`from` is a pattern")
        self.refused("lines:\n  - {match: '^x', lane: other, why: a thread}\n", "`until`, or the one it may follow")
        self.refused("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', until: '^x', adjacent_in_any_order: true, why: a thread}\n",
                     "a lane or says adjacent_in_any_order, not both")
        self.refused("records:\n  HSTREAM_X: {keep: true, adjacent_in_any_order: 1, why: a thread}\n", "adjacent_in_any_order is true or false")
        table = sessions.Table(yaml.safe_load("records:\n  HSTREAM_X: {keep: true, lane: other, from: '^a', past: '^b', why: a thread}\n"))
        self.assertEqual([rule["lane"] for rule in table.lanes()], ["other"])

    def test_a_line_rule_has_a_pattern_and_says_why(self):
        self.refused("lines:\n  - match: '^x'\n", "says why")
        self.refused("lines:\n  - why: because\n", "says why")
        self.refused("lines:\n  - {match: '^x', keep: 0, why: because}\n", "keep is true or false")
        self.refused("lines:\n  - {match: '^x(', why: because}\n", "line rule 1")
        self.refused("lines:\n  - [a]\n", "a rule is a mapping")
        self.refused("lines:\n  - {match: '^x', keep: false, lane: other, from: '^a', until: '^b', why: because}\n",
                     "a dropped line has nothing else to say")
        self.refused("lines:\n  - {match: '^x', keep: false, adjacent_in_any_order: true, why: because}\n",
                     "a dropped line has nothing else to say")

    def test_a_line_rule_takes_out_only_values_of_the_kinds(self):
        # What a kept line loses is named in its pattern, by kind. Nothing else can be said.
        self.refused("lines:\n  - {match: '^x {speed}', why: because}\n", "{speed} is not a kind")
        self.refused("lines:\n  - {match: '^x', as: y, why: because}\n", "unknown key as")
        self.refused("lines:\n  - {match: '^x', measured: {a: duration}, why: because}\n", "unknown key measured")
        table = sessions.Table(yaml.safe_load(r"lines: [{match: '^<{source}> took {duration} ms \d{3}$', why: because}]"))
        self.assertEqual(table.lines[0]["takes_out"], ["taken0", "taken1"])

    def test_a_rule_says_whether_it_keeps(self):
        self.refused("records:\n  HSTREAM_X: {why: none}\n", "keep: true")
        self.refused("records:\n  HSTREAM_X: [keep]\n", "a rule is a mapping")

    def test_an_unknown_key_is_refused(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, order: any}\n", "unknown key order")
        self.refused("recordz: {}\n", "unknown key recordz")
        self.refused("[]\n", "is a mapping")
        # What no recording asked for is not in the table's language: a field of one run, a pattern replaced,
        # a name of a file rewritten.
        self.refused("records:\n  HSTREAM_X: {keep: true, per_run: [path], why: because}\n", "unknown key per_run")
        self.refused("records:\n  HSTREAM_X: {keep: true, replace: [], why: because}\n", "unknown key replace")
        self.refused("per_run_names: []\n", "unknown key per_run_names")

    def test_only_a_record_is_named(self):
        self.refused("records:\n  Pipeline: {keep: true}\n", "not a record's name")

    def test_only_the_last_rule_goes_without_a_condition(self):
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true}\n    - {keep: false, when: ' a=', why: noise}\n", "only the last rule")
        # A list whose every rule has a condition leaves the record's other forms unclassified.
        sessions.Table(yaml.safe_load("records:\n  HSTREAM_X:\n    - {keep: true, when: ' a='}\n"))

    def test_a_graph_is_a_json_record_and_says_why(self):
        self.refused("records:\n  HSTREAM_X: {keep: true, graph: true, why: because}\n", "a graph is a JSON record")
        self.refused("records:\n  HSTREAM_X: {keep: true, json: true, graph: true}\n", "says why")

    def test_nothing_is_taken_out_of_a_json_record(self):
        for taken in ("measured: {ms: duration}", "counted: [n]", "varies: [n]", "position: at, within_ns: 5", "lands: at"):
            self.refused(f"records:\n  HSTREAM_X: {{keep: true, json: true, {taken}, why: time}}\n", "compared by value")

    def test_a_dropped_record_has_nothing_else_to_say(self):
        for more in ("measured: {ms: duration}", "counted: [n]", "varies: [n]", "json: true", "lands: at",
                     "lane: other, from: '^a', until: '^x'", "adjacent_in_any_order: true"):
            self.refused(f"records:\n  HSTREAM_X: {{keep: false, when: ' a=', why: noise, {more}}}\n", "nothing else to say")

    def test_a_known_failure_says_what_tells_it(self):
        good = {"name": "a crash", "since": "2026-12-25", "end": "signal SIGSEGV", "step": "^wait ", "outcome": "the application ended first",
                "why": "because"}
        table = sessions.Table({"known_failures": [dict(good, after=["^HSTREAM_A "], never_after="^HSTREAM_B ")]})
        self.assertEqual(table.failures[0]["name"], "a crash")
        for key in good:
            with self.subTest(missing=key):
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.Table({"known_failures": [{name: value for name, value in good.items() if name != key}]})
                self.assertIn(f"a known failure says its {key}", str(refusal.exception))
        self.refused("known_failures: [x]\n", "a known failure is a mapping")
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.Table({"known_failures": [dict(good, after="^HSTREAM_A ")]})
        self.assertIn("after is a list of patterns", str(refusal.exception))
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.Table({"known_failures": [dict(good, always=True)]})
        self.assertIn("unknown key always", str(refusal.exception))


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
        text = "A ms=1.5 elapsed_ms=7 detail=x upload-bytes=10 bytes=3 value="
        self.assertEqual(sessions.field_values(text), {"ms": "1.5", "elapsed_ms": "7", "detail": "x", "upload-bytes": "10",
                                                       "bytes": "3", "value": ""})
        self.assertEqual(sessions.with_field(text, "ms", "*"), "A ms=* elapsed_ms=7 detail=x upload-bytes=10 bytes=3 value=")
        self.assertEqual(sessions.with_field(text, "bytes", "*"), "A ms=1.5 elapsed_ms=7 detail=x upload-bytes=10 bytes=* value=")
        self.assertEqual(sessions.with_field(text, "value", "*"), "A ms=1.5 elapsed_ms=7 detail=x upload-bytes=10 bytes=3 value=*")
        self.assertEqual(sessions.with_field(text, "other", "*"), text)
        self.assertEqual(sessions.with_field("A ms=1 ms=2", "ms", "*"), "A ms=* ms=*")

    def test_a_process_is_named_whatever_its_name_holds(self):
        # The kernel writes the program's name in parentheses, as it is: with a blank, with a parenthesis.
        for name in ("hstream-cli", "sd-pam)", "(sd-pam)", "my (odd) name", ") T 1 2", "a b"):
            said = f"4711 ({name}) T 4700 4711 4711 0 -1 4194304 100"
            self.assertEqual(sessions.stat_of(said), (name, ["T", "4700", "4711", "4711", "0", "-1", "4194304", "100"]))
        with self.assertRaises(ValueError):
            sessions.stat_of("")

    def test_listings_are_cut_to_two_levels(self):
        self.assertEqual(sessions.two_levels(["nvidia", "nvidia/GLCache", "nvidia/GLCache/0123", "nvidia/GLCache/0123/4567.bin",
                                              "hstream-ui/defaults.yaml", "x"]),
                         ["hstream-ui/defaults.yaml", "nvidia", "nvidia/GLCache", "x"])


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
            "HStream diagnostics: /work/run/state/hstream/diagnostics/*",
            "HSTREAM_TIMING scope=startup step=process ms=*",
            "HSTREAM_STARTUP stage=assets message=Checking pretrained assets",
            "HSTREAM_TIMING scope=startup step=assets ms=*",
            "HSTREAM_TIMING scope=startup step=roles ms=* detail=reused",
            "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10",
            "Bounded run: the cameras deliver 300 pairs",
            'HSTREAM_PIPELINE_INSPECTOR {"generation":1,"kind":"session","requestId":0,"stage":0,"status":"ok",'
            '"toneControlsVersion":1,"version":1}',
            "** INFO: <*>: Pipeline ready",
            "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.",
            "** INFO: <*>: Pipeline running",
            "App run successful",
        ])

    def test_what_no_rule_keeps_is_kept_aside_without_its_numbers(self):
        # Not compared. `compare` lists what only one of its two sides has of these.
        # What no rule matches, and what a rule drops: the progress between two waits and the terminal's display of it.
        self.assertEqual(form(START + "    plugin 7 loaded from /work/run/tmp/x in 12.5 ms\n", roots={"work": "/work"}).dropped, {
            "Auto: using the saved experiment optics snapshot.",
            "plugin # loaded from {work}/run/tmp/x in #.# ms",
            "**PERF: #.# (#.#) | Video #:#:#/#:#:# | Left #:#:# | ETA --:--:-- | warming up | [#] #.#%",
            "HSTREAM_PROGRESS processed_ns=# total_ns=# remaining_ns=# eta_ns=unknown speed_x=#.# fps=#.# fps_avg=#.# "
            "fraction=#.# stage=# instance=aggregate instances=# generation=# topology=#",
        })
        # A line that a rule keeps is not among them: where the diagnostics went, the state, the end.
        dropped = form("loaded 0x7f3a00 and 9f8e7d6c5b4a3f2e at 12 ms\n\x1b[1mbold\x1b[0m\n====\n\nApp run successful\n").dropped
        self.assertEqual(dropped, {"loaded # and # at # ms", "bold", "#"})
        # The one complaint a rule drops by name is among them, so that `compare` can say which side has it.
        clip = "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed\n"
        self.assertEqual(form(clip).dropped, {"(hstream-cli:#): GStreamer-CRITICAL **: #:#:#.#: gst_segment_clip: assertion "
                                              "'segment->format == format' failed"})

    def test_a_measured_field_stays_and_its_value_goes(self):
        kept = lane("HSTREAM_SEEK_TIMING generation=3 elapsed_ms=1529 source_pts_ns=0\n")
        self.assertEqual(kept, ["HSTREAM_SEEK_TIMING generation=3 elapsed_ms=* source_pts_ns=0"])
        # A record that loses the field is another record.
        self.assertNotEqual(lane("HSTREAM_SEEK_TIMING generation=3 source_pts_ns=0\n"), kept)

    def test_a_measured_value_that_is_not_of_its_kind_stays(self):
        # A duration is a number. Anything else in its field is said, and compared.
        self.assertEqual(lane("HSTREAM_SEEK_TIMING generation=3 elapsed_ms=unknown source_pts_ns=0\n"),
                         ["HSTREAM_SEEK_TIMING generation=3 elapsed_ms=unknown source_pts_ns=0"])
        self.assertEqual(lane("HSTREAM_TIMING scope=startup step=sync ms=-1\n"), ["HSTREAM_TIMING scope=startup step=sync ms=-1"])
        for said in ("FAILED", "Failed", "NaN", "N/A", "1e3", "0x10"):
            self.assertEqual(lane(f"HSTREAM_TIMING scope=startup step=sync ms={said}\n"),
                             [f"HSTREAM_TIMING scope=startup step=sync ms={said}"])
        self.assertEqual(lane("HSTREAM_TIMING scope=startup step=sync ms=12.5\n"), ["HSTREAM_TIMING scope=startup step=sync ms=*"])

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

    # --- Progress ---

    TOTAL = 5187457837505

    def progress(self, processed=567233334, total=TOTAL, generation=0, topology=1, speed=None, **said):
        """A progress record as the application prints it: what is left and the fraction follow from the position."""
        fields = {"remaining_ns": total - processed, "fraction": f"{processed / total:.6f}"}
        fields.update(said)
        speed = "eta_ns=unknown speed_x=0.000000" if speed is None else f"eta_ns={int(4e12 / speed)} speed_x={speed:.6f}"
        return (f"HSTREAM_PROGRESS processed_ns={processed} total_ns={total} remaining_ns={fields['remaining_ns']} {speed} "
                f"fps=7.764803 fps_avg=7.661361 fraction={fields['fraction']} stage=0 instance=aggregate instances=1 "
                f"generation={generation} topology={topology}\n")

    KEPT = ("HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1")

    def waited(self, output, *lines, **more):
        steps = tuple(("wait /^HSTREAM_PROGRESS processed_ns=[1-9]/ within 120 s", "matched", line) for line in lines)
        return lane(output, steps=steps + (("exit within 60 s", "ended"),), **more)

    def test_progress_is_dropped_and_a_reset_stays(self):
        output = (self.progress(1) + "HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1\n"
                  + self.progress(2, generation=4, speed=1.3)
                  + "HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1\n")
        self.assertEqual(lane(output), [
            "HSTREAM_PROGRESS status=reset generation=4 stage=0 instance=aggregate instances=1",
            "HSTREAM_PROGRESS status=stale-reset generation=3 active_generation=4 stage=0 instance=aggregate instances=1",
        ])

    def test_any_number_of_progress_records_is_the_same_run(self):
        once = START
        more = START.replace("**PERF:", self.progress(9).strip() + "\n    **PERF:")
        self.assertEqual(form(once).text(), form(more).text())

    def test_a_form_of_progress_that_no_recording_has_is_not_classified(self):
        # Only the form the recordings have is dropped between two waits, and only that form is kept at one.
        for other in ("HSTREAM_PROGRESS stalled=1 stage=0 instance=aggregate instances=1",
                      self.progress().strip() + " stalled=0",
                      self.progress().strip().replace(" fps_avg=7.661361", ""),
                      self.progress().strip().replace("eta_ns=unknown", "eta_ns=soon"),
                      "HSTREAM_PROGRESS status=paused generation=1 stage=0 instance=aggregate instances=1"):
            with self.subTest(record=other):
                found = form(other + "\n")
                self.assertEqual(found.unclassified, ["HSTREAM_PROGRESS"])
                self.assertEqual(found.sections[sessions.RECORDS], [other])
                waited = sessions.normal_form(*recording(other + "\n", steps=(("wait /^HSTREAM_PROGRESS / within 5 s", "matched", 1),
                                                                             ("exit within 60 s", "ended"))), TABLE)
                self.assertEqual(waited.unclassified, ["HSTREAM_PROGRESS"])

    def test_the_progress_record_a_wait_found_is_kept_with_where_and_how_fast_taken_out(self):
        output = self.progress(1) + self.progress(2) + self.progress(3)
        self.assertEqual(self.waited(output, 2), [self.KEPT])
        # Which of the progress records the wait found is the host's doing, while the run is near where it began.
        self.assertEqual(self.waited(output, 2), self.waited(output, 3))
        self.assertEqual(self.waited(output, 2), self.waited(self.progress(6500000000), 1))
        self.assertEqual(self.waited(output, 2), self.waited(self.progress(20000000000), 1))

    def test_the_waited_progress_holds_the_horizon_the_generation_and_the_topology(self):
        kept = self.waited(self.progress(), 1)
        self.assertNotEqual(kept, self.waited(self.progress(total=self.TOTAL + 1000000000), 1))
        self.assertNotEqual(kept, self.waited(self.progress(generation=1), 1))
        self.assertNotEqual(kept, self.waited(self.progress(topology=2), 1))
        self.assertNotEqual(kept, self.waited(self.progress().replace(" instances=1", " instances=2"), 1))
        self.assertNotEqual(kept, self.waited(self.progress().replace(" stage=0", " stage=1"), 1))

    def test_whether_the_run_has_a_speed_is_compared_and_the_speed_is_not(self):
        # The first record of a start has no speed yet. One that has is another record, by another rule.
        slow, fast = self.waited(self.progress(speed=1.2), 1), self.waited(self.progress(speed=1.4), 1)
        self.assertEqual(slow, [self.KEPT.replace("eta_ns=unknown speed_x=0.000000", "eta_ns=* speed_x=*")])
        self.assertEqual(slow, fast)
        self.assertNotEqual(slow, self.waited(self.progress(), 1))
        # A speed with no time left to give is neither form.
        other = self.progress().replace("speed_x=0.000000", "speed_x=1.987000")
        self.assertEqual(sessions.normal_form(*recording(other, steps=(
            ("wait /^HSTREAM_PROGRESS / within 5 s", "matched", 1), ("exit within 60 s", "ended"))), TABLE).unclassified,
            ["HSTREAM_PROGRESS"])
        self.assertEqual(form(other).unclassified, ["HSTREAM_PROGRESS"])

    def test_where_the_run_says_it_is_is_held_to_where_it_landed(self):
        # At a start the run is within twenty seconds of its beginning. Further on is another run.
        self.assertEqual(self.waited(self.progress(20000000001), 1),
                         [self.progress(20000000001).strip().replace("fps=7.764803 fps_avg=7.661361", "fps=* fps_avg=*")])
        # After a seek it is within twenty seconds past the seek's position, and not before it.
        seek = "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000\n"
        after = self.waited(self.progress(1) + seek + self.progress(20500000000, topology=2), 1, 3)
        self.assertEqual(after, [self.KEPT, seek.strip(), self.KEPT.replace("topology=1", "topology=2")])
        self.assertEqual(after, self.waited(self.progress(1) + seek + self.progress(40000000000, topology=2), 1, 3))
        for elsewhere in (500000000, 19999999999, 40000000001, 720000000000):
            with self.subTest(processed=elsewhere):
                found = self.waited(self.progress(1) + seek + self.progress(elsewhere, topology=2), 1, 3)
                self.assertNotEqual(found, after)
                self.assertIn(f"processed_ns={elsewhere} ", found[2])
        # A seek back to the start lands at the start.
        back = "HSTREAM_SEEK status=ok generation=2 position_ns=0\n"
        self.assertEqual(self.waited(seek + back + self.progress(400000000, topology=3), 3)[2],
                         self.KEPT.replace("topology=1", "topology=3"))
        # A seek that was refused lands nowhere: the run is still where it was.
        refused = "HSTREAM_SEEK status=rejected generation=3 reason=nonlocal-output-active\n"
        self.assertIn("processed_ns=20500000000 ", self.waited(refused + self.progress(20500000000), 2)[1])
        self.assertEqual(self.waited(seek + refused + self.progress(20500000000), 3)[2], self.KEPT)

    def test_a_run_that_went_on_is_held_to_forty_seconds_past_where_it_landed(self):
        # The record with a speed is the one a wait finds where the run went on as it was: how far it has come
        # follows how long the session's steps took.
        seek = "HSTREAM_SEEK status=ok generation=4 position_ns=720000000000\n"
        kept = self.KEPT.replace("eta_ns=unknown speed_x=0.000000", "eta_ns=* speed_x=*")
        for near in (720000000000, 732629283333, 760000000000):
            self.assertEqual(self.waited(seek + self.progress(near, speed=1.3), 2)[1], kept)
        for elsewhere in (719999999999, 760000000001, 840000000000, 12629283333):
            with self.subTest(processed=elsewhere):
                self.assertIn(f"processed_ns={elsewhere} ", self.waited(seek + self.progress(elsewhere, speed=1.3), 2)[1])
        # A run that went on from its start is within forty seconds of it. One that took a seek to five
        # minutes in, which `keys` asks for and its sink refuses, is not, whatever its answer said.
        self.assertEqual(self.waited(self.progress(8441766667, speed=1.3), 1)[0], kept)
        self.assertIn("processed_ns=300441766667 ", self.waited(self.progress(300441766667, speed=1.3), 1)[0])
        self.assertEqual({rule["within_ns"] for rule in TABLE.records["HSTREAM_PROGRESS"] if rule["position"]},
                         {20000000000, 40000000000})

    def test_what_follows_from_the_position_is_held_to_it(self):
        kept = self.waited(self.progress(), 1)
        # Half a second played, and a fraction that says the run is at its end.
        wrong = self.waited(self.progress(fraction="0.999999"), 1)
        self.assertNotEqual(kept, wrong)
        self.assertIn("processed_ns=* total_ns=5187457837505 remaining_ns=* ", wrong[0])
        self.assertIn(" fraction=0.999999 ", wrong[0])
        # What is left of the horizon is the horizon less the position.
        self.assertIn(" remaining_ns=1 ", self.waited(self.progress(remaining_ns=1), 1)[0])
        # The fraction is printed to six places, and is held to them.
        self.assertEqual(kept, self.waited(self.progress(fraction=f"{567233334 / self.TOTAL + 0.0000009:.6f}"), 1))
        self.assertNotEqual(kept, self.waited(self.progress(fraction=f"{567233334 / self.TOTAL + 0.000002:.6f}"), 1))
        # A position that is compared leaves what follows from it to be compared too.
        far = self.waited(self.progress(99000000000), 1)[0]
        self.assertIn(f" remaining_ns={self.TOTAL - 99000000000} ", far)
        self.assertIn(" fraction=0.019084 ", far)

    def test_a_step_names_a_line_that_the_output_has(self):
        # A recording whose two files do not agree is not one: its output was cut, or it is another run's.
        steps = (("wait /^HSTREAM_PROGRESS processed_ns=[1-9]/ within 120 s", "matched", 3), ("exit within 60 s", "ended"))
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.normal_form(*recording(self.progress(1), steps=steps), TABLE)
        self.assertIn("names line 3 of its output for step 1", str(refusal.exception))
        with self.assertRaises(sessions.Refused):
            sessions.normal_form(*recording("x\ny\nApp run successful\n", steps=steps), TABLE)
        sessions.normal_form(*recording("x\ny\n" + self.progress(1), steps=steps), TABLE)

    def test_a_json_record_is_compared_by_value(self):
        one = lane('HSTREAM_PREVIEW_ROUTE {"version":1,"channel":"stitched","status":"activated"}\n')
        other = lane('HSTREAM_PREVIEW_ROUTE {"status":"activated","version":1,"channel":"stitched"}\n')
        self.assertEqual(one, other)
        self.assertNotEqual(one, lane('HSTREAM_PREVIEW_ROUTE {"version":1,"channel":"program","status":"activated"}\n'))

    def test_a_record_that_should_be_json_and_is_not_is_kept_as_it_came(self):
        self.assertEqual(lane("HSTREAM_PREVIEW_ROUTE {broken\n"), ["HSTREAM_PREVIEW_ROUTE (not JSON) {broken"])

    # --- Lines ---

    def test_a_state_line_is_kept_whatever_function_prints_it(self):
        # The function and the line of the source that print are a cut's to move. What is printed is compared.
        self.assertEqual(lane("** INFO: <bus_callback:509>: Pipeline running\n"), ["** INFO: <*>: Pipeline running"])
        self.assertEqual(lane("** INFO: <bus_callback:509>: Pipeline running\n"),
                         lane("** INFO: <state_changed:1733>: Pipeline running\n"))
        for state in ("ready", "running", "paused", "stopped"):
            self.assertEqual(lane(f"** INFO: <any_function:7>: Pipeline {state}\n"), [f"** INFO: <*>: Pipeline {state}"])
        # Another state, and another line of the same kind, is not one of these.
        self.assertEqual(lane("** INFO: <bus_callback:509>: Pipeline flushing\n** INFO: <main:1>: Pipeline running soon\n"), [])
        self.assertEqual(lane("** ERROR: <handle_intr:4850>: User Interrupted.. \n"), ["** ERROR: <*>: User Interrupted.."])
        self.assertEqual(lane("** WARN: <watch_source_status:3351>: No data from source 1 since last 5 sec. \n"),
                         ["** WARN: <*>: No data from source 1 since last 5 sec."])
        self.assertNotEqual(lane("** ERROR: <main:1>: Failed to set pipeline to PAUSED\n"), lane("** ERROR: <main:1>: Quitting\n"))
        # A lambda's body is `operator()` to the compiler. What it prints is an error like any other, and compared.
        self.assertEqual(lane("** ERROR: <operator():77>: Failed to link the branch\n"), ["** ERROR: <*>: Failed to link the branch"])
        self.assertEqual(lane("** INFO: <operator():12>: Pipeline running\n"), ["** INFO: <*>: Pipeline running"])
        self.assertEqual(lane("** WARN: <~PipelineApplication:9>: Still running\n"), ["** WARN: <*>: Still running"])
        self.assertEqual(form("** ERROR: <operator():77>: Failed to link the branch\n").dropped, set())

    def test_a_kept_line_loses_only_the_values_its_rule_names(self):
        self.assertEqual(lane("ERROR from src_elem: Could not start the next camera chapter\n"),
                         ["ERROR from src_elem: Could not start the next camera chapter"])
        self.assertEqual(lane("URI-playlist source 0 selected chapter 0 at local position 0:01:00.017729161\n"),
                         ["URI-playlist source 0 selected chapter 0 at local position 0:01:00.017729161"])
        self.assertEqual(lane("  primary-gie\nEnabled bins: \nGPU memory profile: low (GPU 0, 24082 MiB)\n"),
                         ["  primary-gie", "Enabled bins:", "GPU memory profile: low (GPU 0, 24082 MiB)"])

    CRITICAL = "(hstream-cli:{pid}): {library}-CRITICAL **: {time}: {text}\n"

    def critical(self, text, library="GLib-GObject", pid=4711, time="20:14:51.123"):
        return self.CRITICAL.format(pid=pid, library=library, time=time, text=text)

    def test_a_complaint_of_glibs_is_kept_without_its_process_and_its_time(self):
        text = "g_object_unref: assertion 'G_IS_OBJECT (object)' failed"
        self.assertEqual(lane(self.critical(text)), ["(hstream-cli:*): GLib-GObject-CRITICAL **: *: " + text])
        self.assertEqual(lane(self.critical(text)), lane(self.critical(text, pid=99, time="08:00:00.001")))
        # None is not one, and one is not two.
        self.assertNotEqual(lane(self.critical(text)), [])
        self.assertNotEqual(lane(self.critical(text)), lane(self.critical(text) * 2))
        self.assertNotEqual(lane(self.critical(text)), lane(self.critical(text, library="GStreamer")))
        warning = "(hstream-cli:4711): GLib-GObject-WARNING **: 20:14:51.123: g_object_set_is_valid_property: no property 'low-latency-mode'\n"
        self.assertEqual(lane(warning), ["(hstream-cli:*): GLib-GObject-WARNING **: *: g_object_set_is_valid_property: no property "
                                         "'low-latency-mode'"])

    def test_the_one_complaint_that_comes_and_goes_is_dropped_and_no_other(self):
        clip = "gst_segment_clip: assertion 'segment->format == format' failed"
        self.assertEqual(lane(self.critical(clip, library="GStreamer")), [])
        # The same words from another library, with more behind them, or of another assertion, are kept.
        for other in (self.critical(clip), self.critical(clip + " again", library="GStreamer"),
                      self.critical("gst_segment_clip: assertion 'segment != NULL' failed", library="GStreamer"),
                      self.critical("gst_mini_object_unref: assertion 'mini_object != NULL' failed", library="GStreamer")):
            with self.subTest(line=other):
                self.assertEqual(len(lane(other)), 1)

    # --- Counts ---

    OVERLAY = "HSTREAM_PLAYER_OVERLAY renders={n} launches={n} upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0\n"

    def test_a_run_that_ends_by_itself_draws_the_same_pictures_every_time(self):
        for steps in (WAITS_FOR_THE_END,
                      (("wait /Pipeline running$/ within 300 s", "matched"), ("exit within 120 s", "ended")),
                      (('send "p"', "sent"), ("wait /Pipeline paused$/ within 5 s", "matched"), ("exit within 120 s", "ended"))):
            with self.subTest(steps=steps):
                self.assertEqual(lane(self.OVERLAY.format(n=300), steps=steps), [self.OVERLAY.format(n=300).strip()])
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), steps=steps), lane(self.OVERLAY.format(n=299), steps=steps))

    def test_a_run_that_the_session_ends_draws_as_many_as_the_host_got_to(self):
        for steps in (ENDS_THE_RUN, (("signal INT", "sent"), ("exit within 60 s", "ended")),
                      (("signal TERM", "sent"), ("exit within 60 s", "ended"))):
            with self.subTest(steps=steps):
                self.assertEqual(lane(self.OVERLAY.format(n=300), steps=steps), lane(self.OVERLAY.format(n=151), steps=steps))
                self.assertEqual(lane(self.OVERLAY.format(n=300), steps=steps)[0],
                                 "HSTREAM_PLAYER_OVERLAY renders=* launches=* upload-bytes=* device-bytes=6586368 suppressed=0 "
                                 "rejected-commands=0")
                # A run that drew nothing is another run.
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), steps=steps), lane(self.OVERLAY.format(n=0), steps=steps))
        # A bounded run whose last step is a key or a command that ends nothing ended by itself: its counts are compared.
        for last in ('send "p"', 'send "r"', 'send "h"', 'send "@set-render-audio-muted 1\\n"', 'send "@inspect-pipeline 9 0 1\\n"',
                     'send "@seek 20000000000 1\\n"', "signal STOP", "signal CONT", "idle 1 s", "close stdin", "remove GX010106.MP4"):
            steps = ((last, "sent"), ("exit within 60 s", "ended"))
            with self.subTest(last=last):
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), steps=steps), lane(self.OVERLAY.format(n=299), steps=steps))
                self.assertNotIn("=*", lane(self.OVERLAY.format(n=300), steps=steps)[0])

    def test_what_a_session_does_says_whether_it_ends_the_run_and_its_name_does_not(self):
        # A bounded run recorded from a file called keys.yaml is a bounded run.
        for name in ("keys", "seek", "browser-seek", "bounded-run", "a-new-session"):
            with self.subTest(session=name):
                self.assertNotEqual(lane(self.OVERLAY.format(n=300), name=name), lane(self.OVERLAY.format(n=299), name=name))
                self.assertEqual(lane(self.OVERLAY.format(n=300), name=name, steps=ENDS_THE_RUN),
                                 lane(self.OVERLAY.format(n=299), name=name, steps=ENDS_THE_RUN))
        said = sessions.ended_by_the_session
        self.assertTrue(said({"steps": [{"step": 'send "q"'}, {"step": "exit within 60 s"}]}))
        self.assertTrue(said({"steps": [{"step": "signal INT"}, {"step": "exit within 60 s"}]}))
        self.assertTrue(said({"steps": [{"step": "signal TERM"}, {"step": "exit within 60 s"}]}))
        for last in ('send "p"', 'send "@reset-progress-rate 1\\n"', 'send "q\\n"', 'send "@q"', "signal STOP", "signal CONT"):
            self.assertFalse(said({"steps": [{"step": last}, {"step": "exit within 60 s"}]}), last)
        self.assertFalse(said({"steps": [{"step": "exit within 60 s"}]}))
        self.assertFalse(said({"steps": [{"step": 'send "q"'}, {"step": "wait /x/ within 5 s"}, {"step": "exit within 60 s"}]}))
        self.assertFalse(said({"steps": [{"step": "close stdin"}, {"step": "exit within 60 s"}]}))
        self.assertFalse(said({"steps": [{"step": 'send "q"'}, {"step": "idle 1 s"}]}))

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
    RUNNING = "** INFO: <bus_callback:509>: Pipeline running"
    READY = "** INFO: <bus_callback:522>: Pipeline ready"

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
                self.RUNNING, "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000"]
        first = self.at(seek, (2, zero), (4, one))
        self.assertEqual(lane(first)[3:6], ["HSTREAM_SEEK_RECREATION status=published generation=1", zero, one])
        self.assertEqual(form(first).text(), form(self.at(seek, (3, one), (3, zero))).text())
        self.assertNotEqual(form(first).text(), form(self.at(seek, (2, zero), (5, one))).text())
        self.assertNotEqual(form(first).text(), form(self.at(seek, (1, zero), (4, one))).text())

    START_OF_PLAY = ["HSTREAM_TIMING scope=startup step=video ms=1.0",
                     "HSTREAM_TIMING scope=startup step=decoding ms=0.0",
                     'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":1}',
                     READY, RUNNING,
                     "HSTREAM_PROCESS_PAUSE status=prepared generation=1"]
    BATCH = "HSTREAM_TIMING scope=startup step=first-batch ms=779.6"

    def test_the_first_batch_comes_right_after_the_pipeline_runs_or_before_it(self):
        usual = self.at(self.START_OF_PLAY, (5, self.BATCH))
        self.assertEqual(lane(usual)[-3:], ["** INFO: <*>: Pipeline running", "HSTREAM_TIMING scope=startup step=first-batch ms=*",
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

    BROWSER_SEEK = [READY, RUNNING,
                    "HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-create",
                    "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271",
                    "HSTREAM_SEEK_RECREATION status=published generation=7",
                    RUNNING,
                    "HSTREAM_SEEK status=ok generation=7 position_ns=20000000000",
                    'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"completed"}', "App run successful"]
    ACCEPTED = 'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"accepted"}'

    def test_a_browsers_seek_is_accepted_while_the_pipeline_runs_and_before_it_is_published(self):
        usual = self.at(self.BROWSER_SEEK, (2, self.ACCEPTED))
        self.assertEqual(lane(usual)[4:7], ["HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*", self.ACCEPTED,
                                            "HSTREAM_SEEK_RECREATION status=published generation=7"])
        for index in (3, 4, 5):
            self.assertEqual(form(usual).text(), form(self.at(self.BROWSER_SEEK, (index, self.ACCEPTED))).text())

    def test_an_accepted_outside_its_bounds_stays_where_it_came(self):
        usual = self.at(self.BROWSER_SEEK, (2, self.ACCEPTED))
        # After what it accepted was published, and before the pipeline ever ran.
        for index in (0, 1, 6, 8, 9, 10):
            with self.subTest(before=self.BROWSER_SEEK[index] if index < 10 else "the end"):
                self.assertNotEqual(form(usual).text(), form(self.at(self.BROWSER_SEEK, (index, self.ACCEPTED))).text())
        self.assertEqual(lane(self.at(self.BROWSER_SEEK, (1, self.ACCEPTED)))[:2], ["** INFO: <*>: Pipeline ready", self.ACCEPTED])
        # The session's second seek is not the first one's.
        twice = self.BROWSER_SEEK[:9] + self.BROWSER_SEEK[2:]
        self.assertNotEqual(form(self.at(twice, (2, self.ACCEPTED), (9, self.ACCEPTED))).text(),
                            form(self.at(twice, (9, self.ACCEPTED), (9, self.ACCEPTED))).text())

    WARNING = "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'."
    POSITIONED = ["HSTREAM_SEEK_RECREATION status=published generation=4",
                  'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":5}',
                  "URI-playlist source 0 selected chapter 1 at local position 0:00:11.249729161",
                  "URI-playlist source 1 selected chapter 1 at local position 0:00:11.232000000",
                  RUNNING,
                  "HSTREAM_SEEK status=ok generation=4 position_ns=720000000000"]

    def test_an_elements_warning_comes_before_the_pipeline_runs_again(self):
        usual = self.at(self.POSITIONED, (2, self.WARNING), (2, self.WARNING))
        self.assertEqual(lane(usual)[3:7], [self.POSITIONED[3], self.WARNING, self.WARNING, "** INFO: <*>: Pipeline running"])
        # After the cameras' positions, as on the Jetson once, or between them.
        self.assertEqual(form(usual).text(), form(self.at(self.POSITIONED, (4, self.WARNING), (4, self.WARNING))).text())
        self.assertEqual(form(usual).text(), form(self.at(self.POSITIONED, (1, self.WARNING), (3, self.WARNING))).text())
        # One warning is not two, and one after the pipeline runs is not one before.
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING), (5, self.WARNING))).text())
        self.assertNotEqual(form(usual).text(), form(self.at(self.POSITIONED, (2, self.WARNING), (0, self.WARNING))).text())

    def test_a_warning_follows_a_ready_pipeline_and_a_chapters_handoff_too(self):
        start = [self.READY, self.WARNING, self.RUNNING]
        self.assertEqual(lane(self.at(start)), ["** INFO: <*>: Pipeline ready", self.WARNING, "** INFO: <*>: Pipeline running"])
        handoff = ["HSTREAM_URI_PLAYLIST_HANDOFF source=0 next_uri=1 drain_ms=26", self.WARNING, self.RUNNING]
        self.assertEqual(lane(self.at(handoff)), ["HSTREAM_URI_PLAYLIST_HANDOFF source=0 next_uri=1 drain_ms=*", self.WARNING,
                                                  "** INFO: <*>: Pipeline running"])

    def test_the_lanes_end_at_a_state_line_whatever_function_prints_it(self):
        # A handler under another name still ends the bounds.
        other = [line.replace("bus_callback:509", "state_changed:77") for line in self.POSITIONED]
        self.assertEqual(lane(self.at(self.POSITIONED, (4, self.WARNING), (4, self.WARNING))),
                         lane(self.at(other, (1, self.WARNING), (3, self.WARNING))))

    def test_two_lanes_that_end_at_one_record_come_in_the_tables_order(self):
        zero = self.CAPS.format(camera=0)
        seek = ["HSTREAM_SEEK_PHASE phase=sources-create", "HSTREAM_SEEK_RECREATION status=published generation=1", self.RUNNING]
        self.assertEqual(lane(self.at(seek, (2, self.WARNING), (2, zero))), lane(self.at(seek, (2, zero), (2, self.WARNING))))
        self.assertEqual(lane(self.at(seek, (2, self.WARNING), (2, zero)))[2:], [zero, self.WARNING, "** INFO: <*>: Pipeline running"])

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
        self.assertEqual(lane(self.at(other))[1:3], end[1:3])
        # One camera's end is not two, and an end after the run's last record is another run.
        self.assertNotEqual(lane(self.at(end)), lane(self.at(end[:2] + end[3:])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[0], end[1], end[3], end[4], end[2]])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[1], end[0], end[2], end[3], end[4]])))

    def test_which_cameras_ended_is_compared(self):
        end = ["nvstreammux: Successfully handled EOS for source_id=0", "nvstreammux: Successfully handled EOS for source_id=1"]
        # The end of one camera twice is not the end of both, and a camera the game has not is another camera.
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[0], end[0]])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[1], end[1]])))
        self.assertNotEqual(lane(self.at(end)), lane(self.at([end[0], end[1].replace("=1", "=7")])))
        # Only neighbours change places: with a record between them the order is compared.
        between = [end[0], "HSTREAM_PROCESS_PAUSE status=prepared generation=1", end[1]]
        self.assertNotEqual(lane(self.at(between)), lane(self.at(between[::-1])))

    def test_the_browsers_artifact_reports_keep_their_place(self):
        # The status timer and the commands share the main loop, and the session waits for each report.
        route = 'HSTREAM_PREVIEW_ROUTE {"requestId":"route-1","status":"activated"}'
        report = 'HSTREAM_PREVIEW_OVERLAY_ARTIFACT {"artifact":"rink-mini-map","operation":"2"}'
        layers = 'HSTREAM_PREVIEW_OVERLAY_STATE {"requestId":"overlay-1","status":"applied"}'
        self.assertNotEqual(lane(self.at([route, report, layers])), lane(self.at([route, layers, report])))
        self.assertNotEqual(lane(self.at([route, report, layers])), lane(self.at([report, route, layers])))

    def test_a_lanes_bounds_are_the_tables(self):
        # A lane that ends before a record, `until`, and one that may follow it, `past`, in a table of the test's own.
        table = sessions.Table({"records": {
            "HSTREAM_A": {"keep": True, "lane": "a {n}", "from": "^HSTREAM_OPEN", "until": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_B": {"keep": True, "lane": "b", "from": "^HSTREAM_OPEN", "until": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_C": {"keep": True, "lane": "c", "from": "^HSTREAM_OPEN", "past": "^HSTREAM_CLOSE", "why": "a thread"},
            "HSTREAM_D": {"keep": True, "adjacent_in_any_order": True, "why": "two threads"},
            "HSTREAM_OPEN": {"keep": True}, "HSTREAM_CLOSE": {"keep": True}, "HSTREAM_M": {"keep": True}}})

        def records(*names):
            return sessions.normal_form(*recording("".join(name + "\n" for name in names)), table).sections[sessions.RECORDS]

        open_, close, main = "HSTREAM_OPEN", "HSTREAM_CLOSE", "HSTREAM_M"
        a1, a2, b, c = "HSTREAM_A n=1", "HSTREAM_A n=2", "HSTREAM_B", "HSTREAM_C"
        # Inside its bounds a record is put at their end: before `until`, behind the other lanes by name.
        self.assertEqual(records(open_, a2, main, a1, close), [open_, main, a1, a2, close])
        self.assertEqual(records(open_, a1, a1, main, close), [open_, main, a1, a1, close])
        # A record before the bounds open stays where it came, and so does one after they end.
        self.assertEqual(records(a1, open_, main, close, a1), [a1, open_, main, close, a1])
        self.assertEqual(records(b, main, open_, close, b, main, close), [b, main, open_, close, b, main, close])
        # The bounds open again at each record they begin at.
        self.assertEqual(records(open_, b, main, close, open_, main, b, main, close), [open_, main, b, close, open_, main, main, b, close])
        # `past`: a record may come before the record that ends the bounds, and is put right behind it.
        self.assertEqual(records(open_, c, main, close, main), [open_, main, close, c, main])
        self.assertEqual(records(open_, main, close, c, main), [open_, main, close, c, main])
        self.assertEqual(records(open_, main, close, main, c), [open_, main, close, main, c])
        self.assertEqual(records(c, main, close, main), [c, main, close, main])
        # Bounds that never end leave their records where they came.
        self.assertEqual(records(open_, a1, main, b, main), [open_, a1, main, b, main])
        self.assertEqual(records(open_, main, c, main, c), [open_, main, c, main, c])
        # Two lanes that end at one record come in the table's order, and one lane's records by its name.
        self.assertEqual(records(open_, b, a2, a1, close), [open_, a1, a2, b, close])
        # Records that may come in any order next to each other are put in the order of their texts.
        self.assertEqual(records("HSTREAM_D n=2", "HSTREAM_D n=1", main, "HSTREAM_D n=3", "HSTREAM_D n=1"),
                         ["HSTREAM_D n=1", "HSTREAM_D n=2", main, "HSTREAM_D n=1", "HSTREAM_D n=3"])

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
                  "for XID 39845891\nHSTREAM_SEEK status=ok generation=1 position_ns=398458910\n"
                  " *** HStream: WebRTC preview signaling on http://0.0.0.0:38033/ ***\n")
        kept = lane(output, window_ids={"source7": "39845891"}, per_run={"port": "38033"})
        self.assertEqual(kept, [
            "HSTREAM_PREVIEW channel=source7 status=unavailable generation=1 message=no active camera source for XID "
            "{window source7}",
            "HSTREAM_SEEK status=ok generation=1 position_ns=398458910",
            " *** HStream: WebRTC preview signaling on http://0.0.0.0:{port}/ ***",
        ])

    ENGINE = ('TensorRT engine cache hit: "/var/tmp/trt/094091b5e6568e39-93ca4bea13c41bf7-NVIDIA_GeForce_RTX_4090/'
              'hm_roles-094091b5e6568e39_NVIDIA_GeForce_RTX_4090.onnx_b2_gpu0_fp32.engine"\n')

    def test_the_engine_is_compared_whole(self):
        kept = lane(self.ENGINE, roots={"tensorrt": "/var/tmp/trt"})
        self.assertEqual(kept, ['TensorRT engine cache hit: "{tensorrt}/094091b5e6568e39-93ca4bea13c41bf7-NVIDIA_GeForce_RTX_4090/'
                                'hm_roles-094091b5e6568e39_NVIDIA_GeForce_RTX_4090.onnx_b2_gpu0_fp32.engine"'])
        # The cache's own place is the run's. Everything else of the line is the application's.
        self.assertEqual(kept, lane(self.ENGINE.replace("/var/tmp/trt", "/scratch/cache"), roots={"tensorrt": "/scratch/cache"}))
        for other in (self.ENGINE.replace("cache hit", "cache miss"),
                      # The directory holds a digest of what the configurator resolved for the detector.
                      self.ENGINE.replace("93ca4bea13c41bf7", "468cc9a7003a933a"),
                      self.ENGINE.replace("094091b5e6568e39", "1111111111111111"),
                      self.ENGINE.replace("_b2_gpu0_fp32", "_b1_gpu0_fp16"),
                      self.ENGINE.replace("RTX_4090", "RTX_5090")):
            with self.subTest(line=other):
                self.assertNotEqual(kept, lane(other, roots={"tensorrt": "/var/tmp/trt"}))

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
        output = "HStream diagnostics: /x/run-1\ndeepstream-app version 9.2.0\nDeepStreamSDK 9.2.0\n"
        self.assertEqual(lane(output, lines=own), ["deepstream-app version 9.2.0", "DeepStreamSDK 9.2.0"])
        self.assertEqual(lane(output), [])

    def test_a_sessions_own_rule_comes_behind_the_tables_and_only_keeps(self):
        everything = [{"match": "^.+$", "why": "the launch's whole answer"}]
        # A line the table drops stays dropped, and one it takes a value out of stays without it.
        clip = "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed\n"
        self.assertEqual(lane(clip + "an answer\n** INFO: <bus_callback:509>: Pipeline running\n", lines=everything),
                         ["an answer", "** INFO: <*>: Pipeline running"])
        # A recording whose rules say more than a session's may is refused, as its session file would be.
        for own in ([{"match": "^App run ", "keep": False, "why": "this session does not want the line"}],
                    [{"match": "^answer {pid}$", "why": "a number taken out"}],
                    [{"match": "^answer$", "lane": "x", "from": "a", "until": "b", "why": "moved"}],
                    [{"match": "^answer$", "adjacent_in_any_order": True, "why": "in any order"}], [{"match": "^answer$"}], "x"):
            with self.subTest(lines=own):
                with self.assertRaises(sessions.Refused) as refusal:
                    lane("App run successful\n", lines=own)
                self.assertTrue(str(refusal.exception).startswith("session made-up: line"), str(refusal.exception))
        # A line a session's rule keeps is no bound of a lane, though a bound's pattern is found in it: the
        # warning's lane ends at the state line, as it does without the session's rule, and not at this line.
        printed = ("** INFO: <bus_callback:522>: Pipeline ready\nstarting. Pipeline running\n"
                   "WARNING from src_elem: No decoder available\n** INFO: <bus_callback:509>: Pipeline running\n")
        ordered = ["** INFO: <*>: Pipeline ready", "starting. Pipeline running", "WARNING from src_elem: No decoder available",
                   "** INFO: <*>: Pipeline running"]
        self.assertEqual(lane(printed, lines=everything), ordered)
        moved = printed.replace("starting. Pipeline running\nWARNING from src_elem: No decoder available\n",
                                "WARNING from src_elem: No decoder available\nstarting. Pipeline running\n")
        self.assertEqual(lane(moved, lines=everything), ordered)
        self.assertEqual(lane(moved), [line for line in ordered if not line.startswith("starting")])
        # It keeps its own place among the lines that are in no lane.
        self.assertNotEqual(lane("first answer\nApp run successful\n", lines=everything),
                            lane("App run successful\nfirst answer\n", lines=everything))

    def test_the_first_rule_that_fits_a_line_is_the_one(self):
        # `runtime ...` is kept by its own rule though it could be read as nothing else; a status line is one rule's.
        self.assertEqual(lane("INTERNAL: App run failed\nApp run failed\n"), ["INTERNAL: App run failed", "App run failed"])

    # --- The other sections ---

    def test_the_steps_the_end_and_what_the_run_left_are_sections(self):
        found = form(steps=(("wait /Pipeline running$/ within 300 s", "matched"), ('send "q"', "sent"),
                            ("exit within 120 s", "ended")), end="status 0",
                     game=["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml", "changed config.yaml"],
                     beside=["added left-in-the-game.txt", "removed GX010106.MP4"],
                     output=["session", "session/program_4k_output-with-audio.mkv"],
                     left={"settings": ["hstream-ui", "hstream-ui/defaults.yaml"],
                           "cache": ["nvidia", "nvidia/GLCache", "nvidia/GLCache/fedcba9876543210fedcba9876543210",
                                     "nvidia/GLCache/fedcba9876543210fedcba9876543210/fedcba9876543210.bin"],
                           "runtime": ["bus"], "processes": 0},
                     fixture=["changed state/config.yaml"])
        self.assertEqual(list(found.sections), ["session", "steps", "end", "game", "output", "left", "fixture"])
        self.assertEqual(found.sections["steps"], ["1 wait /Pipeline running$/ within 300 s: matched", '2 send "q": sent',
                                                   "3 exit within 120 s: ended"])
        self.assertEqual(found.sections["end"], ["status 0"])
        self.assertEqual(found.sections["game"], ["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml",
                                                  "changed config.yaml", "added left-in-the-game.txt beside the state",
                                                  "removed GX010106.MP4 beside the state"])
        self.assertEqual(found.sections["output"], ["session", "session/program_4k_output-with-audio.mkv"])
        # What a run left in its private directories, two levels deep: the names further down are their owner's.
        self.assertEqual(found.sections["left"], ["settings hstream-ui", "settings hstream-ui/defaults.yaml", "cache nvidia",
                                                  "cache nvidia/GLCache", "runtime bus"])
        self.assertEqual(found.sections["fixture"], ["changed state/config.yaml"])
        # A run that left nothing has no such sections.
        self.assertEqual(list(form().sections), ["session", "steps", "end"])

    def test_processes_the_recorder_had_to_end_are_part_of_how_the_run_ended(self):
        left = form(left={"settings": [], "cache": [], "runtime": [], "processes": 2})
        self.assertEqual(left.sections["end"], ["status 0", "left 2 processes for the recorder to end"])
        self.assertNotEqual(left.text(), form().text())

    def test_a_file_named_by_a_hash_of_what_the_application_resolved_is_a_result(self):
        # The tracker's settings are written under a hash of that document: another hash is another document.
        one = form(game=["added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml"])
        other = form(game=["added hstream-runtime/play_tracker_config-807787ec5bc7868.yaml"])
        self.assertNotEqual(one.text(), other.text())
        # Two files are not one.
        self.assertNotEqual(form(output=["session/config_infer.aaaaaaaaaaaaaaaa.runtime.yaml"]).text(),
                            form(output=["session/config_infer.aaaaaaaaaaaaaaaa.runtime.yaml",
                                         "session/config_infer.bbbbbbbbbbbbbbbb.runtime.yaml"]).text())

    def test_the_session_is_part_of_the_form_as_it_was_launched(self):
        launch = {"arguments": ["/work/build/hstream-cli", "-g", "session", "--enable-sinks=FAKE", "--ui-preview-windows=program:77",
                                "--options=pipeline.sink4.webrtc-port=38033"],
                  "environment": {"HSTREAM_UI_PARENT_PID": "4711", "HSTREAM_RENDER_AUDIO_MUTED": "0", "HOME": "/home/someone",
                                  "HSTREAM_UI_PREVIEW_OVERLAYS": ""},
                  "per_run": {"port": "38033", "windows": "program:77"}, "roots": {"work": "/work"},
                  "lines": [{"match": "^nvidia$", "why": "the answer"}]}
        self.assertEqual(form(name="keys", **launch).sections["session"], [
            "keys", "launched as the desktop launches", "argument -g", "argument session", "argument --enable-sinks=FAKE",
            "argument --ui-preview-windows={windows}", "argument --options=pipeline.sink4.webrtc-port={port}",
            "environment HSTREAM_RENDER_AUDIO_MUTED=0", "environment HSTREAM_UI_PREVIEW_OVERLAYS=", "line ^nvidia$"])
        self.assertEqual(form().sections["session"], ["made-up", "launched from a command line"])
        self.assertNotEqual(form(name="keys").text(), form(name="seek").text())
        # Where the application is, and what the recorder set, is not the session.
        self.assertEqual(form(arguments=["/a/hstream-cli", "--clean"]).text(), form(arguments=["/b/hstream-cli", "--clean"]).text())
        self.assertEqual(form(environment={"HOME": "/a"}).text(), form(environment={"HOME": "/b"}).text())
        # An argument, a preference or the kind of launch is.
        self.assertNotEqual(form(arguments=["/a/hstream-cli", "--clean"]).text(), form(arguments=["/a/hstream-cli"]).text())
        self.assertNotEqual(form(environment={"HSTREAM_UI_PREVIEW_RINK_MAP": "0"}).text(),
                            form(environment={"HSTREAM_UI_PREVIEW_RINK_MAP": "1"}).text())
        self.assertNotEqual(form(environment={"HSTREAM_UI_PARENT_PID": "1"}).text(), form().text())
        # The session file's own words are no part of the form. `compare` holds the file itself, by its hash:
        # recordings of two session files are not compared.
        other = recording()[0]
        other["session"].update(sha256="1" * 64, description="said otherwise")
        self.assertEqual(form().text(), sessions.normal_form(other, "", TABLE).text())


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

# rule: (what the application prints, what is kept or None when it is dropped, whether the session ends the run,
# whether a wait found the line). A rule is named as the table names it: a record's rule by the record and its
# place among the record's rules, a line rule by its pattern.
HELD = {}


def rule_of(record, index=0):
    """The name of one of a record's rules in the table, by its place among them.

    A rule the table has not is named as that, so that this file is read all the same and the cases below
    say what is missing.
    """
    rules = TABLE.records.get(record, [])
    return rules[index]["id"] if index < len(rules) else f"{record}: rule {index}, which the table has not"


def held(rule, printed, kept, ends=False, waited=False):
    HELD.setdefault(rule, []).append((printed, kept, ends, waited))


def same(rule, printed, **where):
    held(rule, printed, printed, **where)


same(rule_of("HSTREAM_STARTUP"), "HSTREAM_STARTUP stage=models message=Preparing TensorRT models and engine caches")
held(rule_of("HSTREAM_TIMING", 0), "HSTREAM_TIMING scope=startup step=first-batch ms=779.6",
     "HSTREAM_TIMING scope=startup step=first-batch ms=*")
held(rule_of("HSTREAM_TIMING", 1), "HSTREAM_TIMING scope=startup step=bit-depth ms=4450.6 detail=probed 14",
     "HSTREAM_TIMING scope=startup step=bit-depth ms=* detail=probed 14")
held(rule_of("HSTREAM_TIMING", 1), "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=4.5 detail=pinned files",
     "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=* detail=pinned files")
same(rule_of("HSTREAM_HIGH_BIT_DEPTH"), "HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10")
same(rule_of("HSTREAM_STITCHER"), "HSTREAM_STITCHER class=CudaStitchPano cameras=2")
held(rule_of("HSTREAM_PIPELINE_INSPECTOR"), 'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","generation":2}',
     'HSTREAM_PIPELINE_INSPECTOR {"generation":2,"kind":"session","version":1}')
same(rule_of("HSTREAM_TENSORRT_RUNTIME"), "HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid=0123 gpu_name=NVIDIA_GeForce_RTX_4090")
same(rule_of("HSTREAM_PROGRESS", 0), "HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1")
PROGRESS = ("HSTREAM_PROGRESS processed_ns=2002000000 total_ns=5005000000 remaining_ns=3003000000 eta_ns=unknown speed_x=0.000000 "
            "fps=119.400000 fps_avg=118.200000 fraction=0.400000 stage=0 instance=aggregate instances=1 generation=1 topology=2")
WITH_SPEED = PROGRESS.replace("eta_ns=unknown speed_x=0.000000", "eta_ns=2610000000 speed_x=1.987000")
held(rule_of("HSTREAM_PROGRESS", 1), PROGRESS,
     "HSTREAM_PROGRESS processed_ns=* total_ns=5005000000 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* fraction=* "
     "stage=0 instance=aggregate instances=1 generation=1 topology=2", waited=True)
held(rule_of("HSTREAM_PROGRESS", 2), WITH_SPEED,
     "HSTREAM_PROGRESS processed_ns=* total_ns=5005000000 remaining_ns=* eta_ns=* speed_x=* fps=* fps_avg=* fraction=* "
     "stage=0 instance=aggregate instances=1 generation=1 topology=2", waited=True)
held(rule_of("HSTREAM_PROGRESS", 3), PROGRESS, None)
held(rule_of("HSTREAM_PROGRESS", 3), WITH_SPEED, None)
OVERLAY = "HSTREAM_PLAYER_OVERLAY renders=300 launches=299 upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0"
held(rule_of("HSTREAM_PLAYER_OVERLAY", 0), OVERLAY,
     "HSTREAM_PLAYER_OVERLAY renders=* launches=* upload-bytes=* device-bytes=6586368 suppressed=0 rejected-commands=0", ends=True)
same(rule_of("HSTREAM_PLAYER_OVERLAY", 1), OVERLAY)
same(rule_of("HSTREAM_PROCESS_PAUSE"), "HSTREAM_PROCESS_PAUSE status=prepared generation=1")
same(rule_of("HSTREAM_RENDER_AUDIO"), "HSTREAM_RENDER_AUDIO muted=1 branches=1")
same(rule_of("HSTREAM_SEEK"), "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000")
held(rule_of("HSTREAM_SEEK_PHASE"), "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=271", "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*")
same(rule_of("HSTREAM_SEEK_TRACKER"), "HSTREAM_SEEK_TRACKER source=last-position")
same(rule_of("HSTREAM_SEEK_RECREATION"), "HSTREAM_SEEK_RECREATION status=published generation=1")
held(rule_of("HSTREAM_SEEK_INFERENCE", 0), "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok", None)
same(rule_of("HSTREAM_SEEK_INFERENCE", 1), "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=flushing")
held(rule_of("HSTREAM_SEEK_TIMING"), "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0",
     "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0")
same(rule_of("HSTREAM_PREVIEW_RUNTIME"), "HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=2")
same(rule_of("HSTREAM_PREVIEW"), "HSTREAM_PREVIEW channel=program status=ready generation=2 message=first GPU frame presented resolution=5792x3258")
same(rule_of("HSTREAM_PREVIEW"), "HSTREAM_PREVIEW channel=none status=deactivated generation=5 message=all GPU preview branches are inactive")
same(rule_of("HSTREAM_PREVIEW_MEMORY"), "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4")
same(rule_of("HSTREAM_PREVIEW_RESOLUTION"),
     "HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912")
same(rule_of("HSTREAM_PREVIEW_OVERLAYS"), "HSTREAM_PREVIEW_OVERLAYS status=applied generation=1 players=1 play=1 rink=1")
same(rule_of("HSTREAM_PREVIEW_OVERLAY"), "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/x/_hockeymon/rink_mask_0.png status=loaded")
same(rule_of("HSTREAM_PLAYER_DRAWING"), "HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=0")
held(rule_of("HSTREAM_PREVIEW_SEEK", 0),
     'HSTREAM_PREVIEW_SEEK {"version":1,"requestId":"7","status":"accepted","reason":"","positionNs":null}',
     'HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","status":"accepted","version":1}')
for _record, _index in (("HSTREAM_PREVIEW_PRESENTATION", 0), ("HSTREAM_PREVIEW_ROUTE", 0), ("HSTREAM_PREVIEW_OVERLAY_STATE", 0),
                        ("HSTREAM_PREVIEW_SEEK", 1), ("HSTREAM_PREVIEW_OVERLAY_ARTIFACT", 0), ("HSTREAM_WEB_ROTATION_CONTROLS", 0),
                        ("HSTREAM_WEB_PLAYER_DRAWING", 0), ("HSTREAM_WEB_CAMERA_CONTROLS", 0), ("HSTREAM_WEB_SCOREBOARD", 0)):
    held(rule_of(_record, _index), _record + ' {"version":1,"run":"5d0f","status":"state"}',
         _record + ' {"run":"5d0f","status":"state","version":1}')
same(rule_of("HSTREAM_ARCHIVE_BITRATE_REFERENCE"),
     "HSTREAM_ARCHIVE_BITRATE_REFERENCE route=program bitrate=118022000 width=7680 height=4320 ratio=295055/82944 source=/x/GX030107.MP4")
same(rule_of("HSTREAM_ARCHIVE_BITRATE"), "HSTREAM_ARCHIVE_BITRATE bitrate=29505500 width=3840 height=2160")
same(rule_of("HSTREAM_OUTPUT"), "HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/x/program_4k.mkv")
held(rule_of("HSTREAM_URI_PLAYLIST_HANDOFF"), "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=24",
     "HSTREAM_URI_PLAYLIST_HANDOFF source=1 next_uri=1 drain_ms=*")
PREVIEW = "HSTREAM_PLAYER_PREVIEW draws=46 uploads=45 upload-bytes=187680 suppressed=0"
held(rule_of("HSTREAM_PLAYER_PREVIEW", 0), PREVIEW, "HSTREAM_PLAYER_PREVIEW draws=* uploads=* upload-bytes=* suppressed=0", ends=True)
same(rule_of("HSTREAM_PLAYER_PREVIEW", 1), PREVIEW)
TRANSPORT = "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=62 encoded=59 packetized=59 presented=0 rejected-presented=0 probe-failures=0"
held(rule_of("HSTREAM_PREVIEW_TRANSPORT", 0), TRANSPORT,
     "HSTREAM_PREVIEW_TRANSPORT run=5d0f topology=1 admitted=* encoded=* packetized=* presented=0 rejected-presented=0 probe-failures=0",
     ends=True)
same(rule_of("HSTREAM_PREVIEW_TRANSPORT", 1), TRANSPORT)

# The lines the application prints outside a record: a rule's pattern as the table has it, a line, what is kept.
CLIP = r"^\(hstream-cli:{pid}\): GStreamer-CRITICAL \*\*: {time}: gst_segment_clip: assertion 'segment->format == format' failed$"
COMPLAINT = r"^\(hstream-cli:{pid}\): [\w-]+-(?:CRITICAL|WARNING) \*\*: {time}: "
SCANNER = r"^\(gst-plugin-scanner:{pid}\): [\w-]+-(?:CRITICAL|WARNING) \*\*: {time}: "
LINES = [
    (r"^HStream diagnostics: \S*/{run}$", "HStream diagnostics: /work/run/state/hstream/diagnostics/run-1798218692118477-hstream-cli-dgUu2p",
     "HStream diagnostics: /work/run/state/hstream/diagnostics/*"),
    (r"^\*\*PERF: ", "**PERF:  7.76 (7.66)\t | Video 00:00:00/00:00:05 | Left 00:00:04 | ETA --:--:-- | warming up | [===---] 11.3%", None),
    (r"^\*\* INFO: <{source}>: Pipeline (?:ready|running|paused|stopped)$",
     "** INFO: <bus_callback:515>: Pipeline paused", "** INFO: <*>: Pipeline paused"),
    (r"^\*\* ERROR: <{source}>: ", "** ERROR: <handle_intr:4850>: User Interrupted.. ", "** ERROR: <*>: User Interrupted.."),
    (r"^\*\* WARN: <{source}>: ", "** WARN: <parse_tiled_display:1851>: Unknown key 'rows' for group [tiled-display] ",
     "** WARN: <*>: Unknown key 'rows' for group [tiled-display]"),
    (r"^ERROR from ", "ERROR from src_elem: Resource not found.", "ERROR from src_elem: Resource not found."),
    (r"^WARNING from ", "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.",
     "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'."),
    (CLIP, "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed", None),
    (COMPLAINT,
     "(hstream-cli:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed",
     "(hstream-cli:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion 'G_IS_OBJECT (object)' failed"),
    (SCANNER, "(gst-plugin-scanner:975831): GStreamer-WARNING **: 23:59:13.103: Failed to load plugin "
     "'/opt/sdk/lib/gst-plugins/libnvdsgst_inferserver.so': libgrpcclient.so: cannot open shared object file: No such file or directory", None),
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
    (r"^TensorRT engine cache (?:hit|miss): ",
     'TensorRT engine cache miss: "/trt/0940-4d97-RTX_4090/roles.onnx_b1_gpu0_fp16.engine"',
     'TensorRT engine cache miss: "/trt/0940-4d97-RTX_4090/roles.onnx_b1_gpu0_fp16.engine"'),
    (r"^Enabled bins: $", "Enabled bins: ", "Enabled bins:"),
    (r"^  [a-z][a-z0-9-]*$", "  primary-gie", "  primary-gie"),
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
     "nvstreammux: Successfully handled EOS for source_id=1"),
    (r"^ \*\*\* HStream: WebRTC preview signaling on http://\S+/ \*\*\*$",
     " *** HStream: WebRTC preview signaling on http://0.0.0.0:38033/ ***",
     " *** HStream: WebRTC preview signaling on http://0.0.0.0:38033/ ***"),
]
for _pattern, _printed, _kept in LINES:
    held("line " + _pattern, _printed, _kept)

RUNNING = "Pipeline running$"
PUBLISHED = "^HSTREAM_SEEK_RECREATION status=published "
# The lanes: a lane's name, as the table has it, with its bounds: from, until, past.
LANES = {
    "first batch": ("^HSTREAM_TIMING scope=startup step=decoding ", None, RUNNING),
    "preview caps {name}": ("^(HSTREAM_STARTUP stage=video |HSTREAM_SEEK_PHASE phase=sources-create$)",
                            "(^HSTREAM_TIMING scope=startup step=video |Pipeline running$)", None),
    "preview seek accepted": (RUNNING, PUBLISHED, None),
    "warning": ("(Pipeline ready$|^HSTREAM_SEEK_RECREATION status=published |^HSTREAM_URI_PLAYLIST_HANDOFF )", RUNNING, None),
}
POSITION = {"position": "processed_ns",
            "derived": {"remaining_ns": ["difference", "total_ns", "processed_ns"], "fraction": ["ratio", "processed_ns", "total_ns"]}}
# What a rule of a record takes out, and how.
TAKEN_OUT = {
    rule_of("HSTREAM_TIMING", 0): {"measured": {"ms": "duration"}},
    rule_of("HSTREAM_TIMING", 1): {"measured": {"ms": "duration"}},
    # A run with no speed yet is within twenty seconds past where it landed. One that went on is within forty.
    rule_of("HSTREAM_PROGRESS", 1): dict(POSITION, within_ns=20000000000, varies=["fps", "fps_avg"]),
    rule_of("HSTREAM_PROGRESS", 2): dict(POSITION, within_ns=40000000000, varies=["fps", "fps_avg", "speed_x", "eta_ns"]),
    rule_of("HSTREAM_PLAYER_OVERLAY", 0): {"counted": ["renders", "launches", "upload-bytes"]},
    rule_of("HSTREAM_SEEK_PHASE"): {"measured": {"elapsed_ms": "duration"}},
    rule_of("HSTREAM_SEEK_TIMING"): {"measured": {"elapsed_ms": "duration"}},
    rule_of("HSTREAM_URI_PLAYLIST_HANDOFF"): {"measured": {"drain_ms": "duration"}},
    rule_of("HSTREAM_PLAYER_PREVIEW", 0): {"counted": ["draws", "uploads", "upload-bytes"]},
    rule_of("HSTREAM_PREVIEW_TRANSPORT", 0): {"counted": ["admitted", "encoded", "packetized"]},
}
# The kinds of value a line rule takes out, by its pattern. Every other line rule takes nothing out.
TAKEN_OUT_OF_LINES = {
    r"^HStream diagnostics: \S*/{run}$": ["run"],
    r"^\*\* INFO: <{source}>: Pipeline (?:ready|running|paused|stopped)$": ["source"],
    r"^\*\* ERROR: <{source}>: ": ["source"],
    r"^\*\* WARN: <{source}>: ": ["source"],
    CLIP: ["pid", "time"],
    COMPLAINT: ["pid", "time"],
    SCANNER: ["pid", "time"],
}
DROPPED = [rule_of("HSTREAM_PROGRESS", 3), rule_of("HSTREAM_SEEK_INFERENCE", 0), "line " + CLIP, "line " + SCANNER, r"line ^\*\*PERF: "]
CONDITIONAL = {
    rule_of("HSTREAM_PROGRESS", 1): "found_by_a_wait", rule_of("HSTREAM_PROGRESS", 2): "found_by_a_wait",
    rule_of("HSTREAM_PLAYER_OVERLAY", 0): "ended_by_the_session", rule_of("HSTREAM_PLAYER_PREVIEW", 0): "ended_by_the_session",
    rule_of("HSTREAM_PREVIEW_TRANSPORT", 0): "ended_by_the_session",
}


def exactly(printed, ends=False, waited=False):
    """The normal form of one line as the application printed it, its leading blanks included."""
    steps = [("wait /./ within 5 s", "matched", 1)] if waited else []
    steps += [('send "q"', "sent")] if ends else []
    return sessions.normal_form(recording(steps=steps + [("exit within 60 s", "ended")])[0], printed + "\n", TABLE)


class EveryRule(unittest.TestCase):
    """Each rule of the table has a line of the application's here, and keeps of it what this says."""

    def rules(self):
        return [rule for rules in TABLE.records.values() for rule in rules] + TABLE.lines

    def test_every_rule_has_a_case_and_every_case_a_rule(self):
        self.assertEqual(sorted(rule["id"] for rule in self.rules()), sorted(HELD))
        self.assertEqual(len({rule["id"] for rule in self.rules()}), len(self.rules()), "two rules have one name")

    def test_a_rule_keeps_what_its_case_says(self):
        for rule, cases in HELD.items():
            for printed, kept, ends, waited in cases:
                with self.subTest(rule=rule, printed=printed):
                    found = exactly(printed, ends, waited)
                    self.assertEqual(found.unclassified, [])
                    self.assertIn(rule, found.used, "another rule took the line")
                    self.assertEqual(found.sections.get(sessions.RECORDS, []), [] if kept is None else [kept])

    def test_what_a_rule_takes_out_of_a_record_is_this_and_nothing_else(self):
        # What the table takes out is this list: one more starred field is one more thing a comparison no
        # longer sees. Each has its reason: a kind told by its form, or a value the kept recordings show to
        # differ, which `Evidence` below finds there.
        document = yaml.safe_load(sessions.TABLE.read_text())
        found = {}
        for name, entry in document["records"].items():
            for index, rule in enumerate(entry if isinstance(entry, list) else [entry]):
                taken = {key: rule[key] for key in ("measured", "varies", "counted", "position", "within_ns", "derived") if key in rule}
                if taken:
                    found[rule_of(name, index)] = taken
        self.assertEqual(found, TAKEN_OUT)

    def test_what_a_rule_takes_out_of_a_line_is_this_and_nothing_else(self):
        found = {rule["id"][len("line "):]: re.findall(r"\{(" + "|".join(sessions.KINDS) + r")\}", rule["id"]) for rule in TABLE.lines}
        self.assertEqual({pattern: kinds for pattern, kinds in found.items() if kinds}, TAKEN_OUT_OF_LINES)
        # The function and the line of the source are taken out of the application's own log lines, between
        # their angle brackets, and nowhere else.
        for pattern, kinds in found.items():
            if "source" in kinds:
                self.assertRegex(pattern, r"^\^\\\*\\\* (INFO|ERROR|WARN): <\{source\}>: ")

    def test_every_field_a_rule_takes_out_is_in_its_case(self):
        for rule, taken in TAKEN_OUT.items():
            fields = list(taken.get("measured", {})) + taken.get("varies", []) + taken.get("counted", [])
            fields += [taken["position"]] + list(taken["derived"]) if "position" in taken else []
            for field in fields:
                with self.subTest(rule=rule, field=field):
                    self.assertTrue(any(f"{field}=*" in (kept or "") for _, kept, _, _ in HELD[rule]),
                                    "the case does not show the field")
                    self.assertTrue(any(re.search(rf"\b{re.escape(field)}=[^* ]", printed) for printed, _, _, _ in HELD[rule]))

    def test_the_lanes_and_their_bounds_are_these_and_no_others(self):
        # A lane is where two orders compare equal. Each is here with its bounds: one more lane, or a lane
        # with a wider bound, is more that a comparison lets through.
        found = {rule["lane"]: tuple(rule[key].pattern if rule[key] is not None else None for key in ("from", "until", "past"))
                 for rule in TABLE.lanes()}
        self.assertEqual(found, LANES)
        self.assertEqual(len(TABLE.lanes()), len(LANES))
        self.assertEqual([rule["id"] for rule in self.rules() if rule["adjacent"]],
                         [r"line ^nvstreammux: Successfully handled EOS for source_id=\d+$"])

    def test_what_is_dropped_is_this_and_nothing_else(self):
        self.assertEqual(sorted(rule["id"] for rule in self.rules() if not rule["keep"]), sorted(DROPPED))

    def test_the_rules_that_hold_for_some_recordings_only_are_these(self):
        found = {rule["id"]: condition for rule in self.rules() for condition in ("found_by_a_wait", "ended_by_the_session")
                 if rule[condition]}
        self.assertEqual(found, CONDITIONAL)

    def test_a_kept_line_differs_when_anything_it_keeps_does(self):
        # What a rule does not take out is compared: a case's line with one more character behind it is another
        # line, or no line of the rule's. A record whose last field is taken out, and JSON, are left out here.
        for rule, cases in HELD.items():
            for printed, kept, ends, waited in cases:
                if kept is None or kept.endswith("*") or kept.endswith("}"):
                    continue
                with self.subTest(rule=rule):
                    self.assertNotEqual(exactly(printed, ends, waited).text(), exactly(printed + "x", ends, waited).text())

    def test_a_conditional_rule_is_for_its_recordings_only(self):
        # The same record in a run that ends by itself, or between two waits, is another rule's.
        for rule, condition in CONDITIONAL.items():
            for printed, kept, ends, waited in HELD[rule]:
                with self.subTest(rule=rule):
                    other = exactly(printed)
                    self.assertNotIn(rule, other.used)
                    self.assertNotEqual(other.sections.get(sessions.RECORDS, []), [kept])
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


def summary(recordings, equal, differ=0, aside=0, known=None, sessions_=1):
    """The line a comparison ends with."""
    return (f"{recordings} recordings of {sessions_} sessions: {equal} ran to their end and are equal, {differ} differ, "
            f"{aside} set aside" + (f", {known} of them a known failure" if aside else ""))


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
        self.assertEqual(said.splitlines(), ["session made-up: 3 recordings equal (3 first)", summary(3, 3)])

    def test_a_head_like_its_base_is_equal(self):
        self.write("base/made-up/1")
        self.write("head/made-up/1")
        self.write("head/made-up/2")
        status, said = self.compare("base", "head")
        self.assertEqual((status, said.splitlines()), (0, ["session made-up: 3 recordings equal (1 base, 2 head)", summary(3, 3)]))

    def test_two_acknowledgements_in_the_other_order_are_named(self):
        self.write("base/made-up/1")
        timing = "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0"
        answer = "HSTREAM_SEEK status=ok generation=1 position_ns=20000000000"
        self.write("head/made-up/1", SEEK.replace(timing, "@").replace(answer, timing).replace("@", answer))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("session made-up: 1 of 2 recordings differ", said)
        self.assertIn("records: 10 in base, 10 in head", said)
        self.assertIn("after: ** INFO: <*>: Pipeline running", said)
        self.assertIn("these two come in the other order:", said)
        self.assertIn(f"base: {timing.replace('1529', '*')} ({sessions.OUTPUT} line 14)", said)
        self.assertIn(f"base: {answer} ({sessions.OUTPUT} line 16)", said)
        self.assertEqual(said.splitlines()[-1], summary(2, 1, differ=1))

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
        self.assertEqual(said.splitlines()[2:-1], [
            "    records: 10 in base, 10 in head",
            "      after: ** INFO: <*>: Pipeline running",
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

    def test_a_record_the_table_does_not_classify_on_both_sides_is_no_equal(self):
        added = SEEK.replace("    App run successful\n", "    HSTREAM_SEEK_RECOVERY status=ready generation=1\n    App run successful\n")
        self.write("base/made-up/1", added)
        self.write("head/made-up/1", added)
        self.assertEqual(self.compare("base", "head")[0], 2)

    # --- Recordings that did not run to their end ---

    STEPS = (("wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s", "matched"), ('send "q"', "sent"),
             ("exit within 120 s", "ended"))
    LATE = ((STEPS[0][0], "timed out"), (STEPS[1][0], "not reached"), (STEPS[2][0], "not reached"))

    def test_a_recording_that_did_not_run_to_its_end_is_set_aside_and_is_not_compared(self):
        self.write("base/made-up/1", steps=self.STEPS)
        late = self.write("base/made-up/2", steps=self.LATE, end="stopped by the recorder")
        self.write("base/made-up/3", steps=self.STEPS)
        status, said = self.compare("base")
        # Equal, but for the recording set aside: a status of its own.
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines(), [
            "session made-up: set aside, did not run to the session's end: 1 of 3 first",
            f"  {late}: stopped by the recorder; step 1 {self.STEPS[0][0]}: timed out; no known failure",
            "    steps:",
            "      1 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 30 s: matched in first, timed out in other",
            "      and 2 of the steps after it not reached on one side",
            "    end: status 0 in first, stopped by the recorder in other",
            "session made-up: 2 recordings equal (2 first)",
            summary(3, 2, aside=1, known=0),
        ])

    def test_a_head_that_stops_in_a_way_of_its_own_is_a_difference(self):
        # No base recording ended so, and the table knows no such failure: the head failed, and that is not "equal".
        self.write("base/made-up/1", steps=self.STEPS)
        self.write("base/made-up/2", steps=self.STEPS)
        late = self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        self.write("head/made-up/2", steps=self.STEPS)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[:2], [
            "session made-up: set aside, did not run to the session's end: 0 of 2 base, 1 of 2 head",
            f"  {late}: stopped by the recorder; step 1 {self.STEPS[0][0]}: timed out; no known failure, and no base recording "
            "ended this way"])
        self.assertEqual(said.splitlines()[-2:], ["session made-up: 3 recordings equal (2 base, 1 head)",
                                                  summary(4, 3, aside=1, known=0)])

    def test_a_head_that_stops_as_a_base_recording_did_is_set_aside(self):
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        whole = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        first = self.write("base/made-up/1", steps=crashed, end="signal SIGSEGV")
        for number in (2, 3):
            self.write(f"base/made-up/{number}", steps=whole)
        self.write("head/made-up/1", steps=whole)
        again = self.write("head/made-up/2", steps=crashed, end="signal SIGSEGV")
        status, said = self.compare("base", "head")
        # A crash as the first recording does not make the others differ, and the head's is the base's own way.
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 1 of 3 base, 1 of 2 head")
        self.assertIn(f"  {first}: signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first; no known failure",
                      said.splitlines())
        self.assertIn(f"  {again}: signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first; no known failure; "
                      "as the one before", said.splitlines())
        self.assertEqual(said.splitlines()[-2:], ["session made-up: 3 recordings equal (2 base, 1 head)",
                                                  summary(5, 3, aside=2, known=0)])
        # Another signal at the same step is another way.
        other = self.write("head/made-up/3", steps=crashed, end="signal SIGABRT")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn(f"  {other}: signal SIGABRT; step 1 wait /x/ within 1 s: the application ended first; "
                      "no known failure, and no base recording ended this way", said.splitlines())
        self.assertEqual(said.count("no base recording ended this way"), 1)

    def test_the_status_tells_equal_but_for_recordings_set_aside_from_different(self):
        whole = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        self.write("base/made-up/1", steps=whole)
        self.write("base/made-up/2", steps=crashed, end="signal SIGSEGV")
        self.write("head/made-up/1", steps=whole)
        self.assertEqual(self.compare("base", "head")[0], 3)
        # The same recording set aside, and a head that differs: different.
        self.write("head/made-up/2", SEEK.replace("position_ns=20000000000", "position_ns=1"), steps=whole)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[-1], summary(4, 2, differ=1, aside=1, known=0))

    def test_a_side_with_nothing_that_ran_to_its_end_is_not_equal(self):
        self.write("base/made-up/1", steps=self.STEPS)
        self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head")
        self.assertEqual(said.splitlines()[-2], "session made-up: no head recording ran to the session's end")
        self.assertNotIn("recordings equal", said)

    def test_two_recordings_that_stopped_alike_are_not_equal(self):
        # Both ended at their first step, alike: nothing of the session was run, and nothing is compared.
        self.write("base/made-up/1", steps=self.LATE, end="stopped by the recorder")
        self.write("head/made-up/1", steps=self.LATE, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[0], "session made-up: set aside, did not run to the session's end: 1 of 1 base, 1 of 1 head")
        self.assertIn("; as the one before", said)
        self.assertNotIn("no base recording ended this way", said)
        self.assertEqual(said.splitlines()[-3:-1], ["session made-up: no base recording ran to the session's end",
                                                    "session made-up: no head recording ran to the session's end"])
        self.assertNotIn("recordings equal", said)
        # In one directory too.
        status, said = self.compare("base")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[-2:], ["session made-up: no first recording ran to the session's end",
                                                  summary(1, 0, aside=1, known=0)])

    def test_two_recordings_that_crashed_alike_are_not_equal(self):
        crashed = (("wait /x/ within 1 s", "the application ended first"), ("exit within 1 s", "not reached"))
        for side in ("base", "head"):
            self.write(f"{side}/made-up/1", "*** SIGSEGV received\n", steps=crashed, end="signal SIGSEGV")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("signal SIGSEGV; step 1 wait /x/ within 1 s: the application ended first", said)
        self.assertNotIn("recordings equal", said)

    def test_a_run_that_a_signal_ended_after_its_last_step_is_set_aside(self):
        # Every step came out, and the application then died: it did not end by itself.
        self.write("base/made-up/1")
        died = self.write("base/made-up/2", end="signal SIGABRT")
        status, said = self.compare("base")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[:2], ["session made-up: set aside, did not run to the session's end: 1 of 2 first",
                                                 f"  {died}: signal SIGABRT; no known failure"])
        self.assertIn("end: status 0 in first, signal SIGABRT in other", said)

    def test_any_one_sign_says_that_a_recording_did_not_run_to_its_end(self):
        fine = (("wait /x/ within 1 s", "matched"), ('send "q"', "sent"), ("idle 1 s", "done"), ("exit within 1 s", "ended"))
        self.assertTrue(sessions.complete(recording(steps=fine)[0]))
        self.assertTrue(sessions.complete(recording(steps=fine, end="status 13")[0]))
        # How it ended.
        for end in ("stopped by the recorder", "signal SIGSEGV", "the application was not started", "the application could not be ended",
                    sessions.UNFINISHED, "ended"):
            self.assertFalse(sessions.complete(recording(steps=fine, end=end)[0]), end)
        # What a step came to: one of the four a step that ran has, or the recording did not run.
        self.assertEqual(sessions.RAN, ("matched", "sent", "done", "ended"))
        for outcome in ("timed out", "not reached", "the application ended first", "the application had closed its input",
                        "the application had ended", "the recorder was told to end", "skipped", "an outcome no recorder has", ""):
            with self.subTest(outcome=outcome):
                steps = (fine[0], (fine[1][0], outcome), fine[2], fine[3])
                self.assertFalse(sessions.complete(recording(steps=steps)[0]))
        # A run that changed the fixture it was given.
        self.assertFalse(sessions.complete(recording(steps=fine, fixture=["changed state/config.yaml"])[0]))

    def test_an_outcome_no_recorder_has_on_both_sides_is_not_equal(self):
        unknown = (("wait /x/ within 1 s", "matched"), ('send "q"', "skipped"), ("exit within 1 s", "ended"))
        for side in ("base", "head"):
            self.write(f"{side}/made-up/1", steps=unknown)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertNotIn("recordings equal", said)
        self.assertIn('step 2 send "q": skipped', said)

    def test_a_recording_without_its_recording_json_is_one_that_its_recorder_did_not_finish(self):
        # A recorder that is killed outright leaves an output and nothing else. That is no absent recording.
        self.write("base/made-up/1")
        self.write("base/made-up/2")
        unfinished = self.directory / "base/made-up/3"
        unfinished.mkdir()
        (unfinished / sessions.OUTPUT).write_text(textwrap.dedent(SEEK))
        (unfinished / sessions.TIMELINE).write_text("0.000 >> start\n")
        self.assertEqual([path.name for path in sessions.recordings_under(self.directory / "base")], ["1", "2", "3"])
        status, said = self.compare("base")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[:2], ["session made-up: set aside, did not run to the session's end: 1 of 3 first",
                                                 f"  {unfinished}: the recorder did not finish this recording; no known failure"])
        self.assertEqual(said.splitlines()[-1], summary(3, 2, aside=1, known=0))
        # As a head's it is the head's own failure.
        head = self.directory / "head/made-up/1"
        head.mkdir(parents=True)
        (head / sessions.OUTPUT).write_text("")
        self.write("head/made-up/2")
        self.assertEqual(self.compare("base", "head")[0], 3)
        (self.directory / "base/made-up/3" / sessions.OUTPUT).unlink()
        (self.directory / "base/made-up/3" / sessions.TIMELINE).unlink()
        (self.directory / "base/made-up/3").rmdir()
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn("the recorder did not finish this recording; no known failure, and no base recording ended this way", said)

    def test_a_recording_whose_output_was_cut_is_refused(self):
        steps = (("wait /^App run successful$/ within 5 s", "matched", 16), ("exit within 1 s", "ended"))
        self.write("base/made-up/1", steps=steps)
        self.write("head/made-up/1", "    ** INFO: <bus_callback:509>: Pipeline running\n", steps=steps)
        with self.assertRaises(sessions.Refused) as refusal:
            self.compare("base", "head")
        self.assertIn("names line 16 of its output for step 1", str(refusal.exception))
        # On both sides too: two cut outputs are not two equal recordings.
        with self.assertRaises(sessions.Refused):
            self.compare("head")
        with contextlib.redirect_stderr(io.StringIO()) as said:
            self.assertEqual(sessions.main(["compare", str(self.directory / "head")]), 2)
        self.assertIn("names line 16 of its output", said.getvalue())

    def test_a_signal_the_session_sent_itself_ends_a_run_that_is_compared(self):
        steps = (("signal INT", "sent"), ("exit within 5 s", "ended"))
        for number in (1, 2):
            self.write(f"base/made-up/{number}", steps=steps, end="signal SIGINT")
        self.assertEqual(self.compare("base"), (0, "session made-up: 2 recordings equal (2 first)\n" + summary(2, 2)))
        # Another signal than the one it sent is not its own doing.
        self.write("base/made-up/3", steps=steps, end="signal SIGTERM")
        self.assertEqual(self.compare("base")[0], 3)

    # --- A failure the table knows ---

    CRASH = """\
        ** INFO: <bus_callback:509>: Pipeline running
        HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"accepted"}
        HSTREAM_SEEK_PHASE phase=sources-stop
        HSTREAM_SEEK_RECREATION status=published generation=7
        ** INFO: <bus_callback:509>: Pipeline running
        *** SIGSEGV received
        """
    SEEKING = 'wait /^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")(?=.*"status":"(completed|failed)")/ within 120 s'
    CRASHED = ((SEEKING, "the application ended first"), ('send "q"', "not reached"), ("exit within 120 s", "not reached"))
    WHOLE = ((SEEKING, "matched"), ('send "q"', "sent"), ("exit within 120 s", "ended"))
    DONE = CRASH.replace("        *** SIGSEGV received\n", "        HSTREAM_SEEK_TIMING generation=7 elapsed_ms=900 source_pts_ns=0\n"
                         '        HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"completed"}\n')
    KNOWN = "known: the crash of a browser's seek at master (since 2026-12-25)"

    def known(self, printed=None, steps=None, end="signal SIGSEGV"):
        value, text = recording(self.CRASH if printed is None else printed, steps=self.CRASHED if steps is None else steps, end=end)
        return TABLE.known_failure(value, sessions.normal_form(value, text, TABLE))

    def test_masters_crash_in_a_browsers_seek_is_known_by_its_signature(self):
        self.assertEqual(self.known(), "the crash of a browser's seek at master (since 2026-12-25)")
        # Another signal, another step, another outcome of the step.
        self.assertIsNone(self.known(end="signal SIGABRT"))
        self.assertIsNone(self.known(end="status 1"))
        self.assertIsNone(self.known(end="stopped by the recorder"))
        self.assertIsNone(self.known(steps=((self.SEEKING, "timed out"),) + self.CRASHED[1:]))
        self.assertIsNone(self.known(steps=(("wait /^HSTREAM_PROGRESS processed_ns=[1-9]/ within 120 s", "the application ended first"),)
                                     + self.CRASHED[1:]))
        self.assertIsNone(self.known(steps=self.WHOLE))
        # Before the publication, before the pipeline runs again, and after the seek's timing, it is another crash.
        self.assertIsNone(self.known(self.CRASH.replace("        HSTREAM_SEEK_RECREATION status=published generation=7\n", "")))
        lines = self.CRASH.splitlines(True)
        self.assertIsNone(self.known("".join(lines[:4] + lines[5:])))
        self.assertIsNone(self.known(self.CRASH.replace("        *** SIGSEGV", "        HSTREAM_SEEK_TIMING generation=7 elapsed_ms=9 "
                                                        "source_pts_ns=0\n        *** SIGSEGV")))
        # A seek that was done, and then the crash in the next one's: known by the last publication.
        twice = self.DONE + self.CRASH
        self.assertIsNotNone(self.known(twice))

    def test_a_known_failure_is_set_aside_whatever_the_base_held(self):
        # The base's twenty may hold no crash. A head's recording that shows master's is still master's.
        for number in (1, 2):
            self.write(f"base/made-up/{number}", self.DONE, steps=self.WHOLE)
        self.write("head/made-up/1", self.DONE, steps=self.WHOLE)
        crashed = self.write("head/made-up/2", self.CRASH, steps=self.CRASHED, end="signal SIGSEGV")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 3)
        self.assertIn(f"  {crashed}: signal SIGSEGV; step 1 {self.SEEKING}: the application ended first; {self.KNOWN}", said.splitlines())
        self.assertNotIn("no base recording ended this way", said)
        self.assertEqual(said.splitlines()[-2:], ["session made-up: 3 recordings equal (2 base, 1 head)",
                                                  summary(4, 3, aside=1, known=1)])
        # A crash that is not that one is the head's own.
        other = self.write("head/made-up/3", self.CRASH, steps=self.CRASHED, end="signal SIGABRT")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertIn(f"  {other}: signal SIGABRT; step 1 {self.SEEKING}: the application ended first; no known failure, and no "
                      "base recording ended this way", said.splitlines())
        self.assertEqual(said.splitlines()[-1], summary(5, 3, aside=2, known=1))

    # --- What is said, and how much ---

    def test_what_the_table_does_not_classify_says_more_than_a_difference_and_that_more_than_a_recording_set_aside(self):
        self.write("base/made-up/1")
        self.write("base/made-up/2")
        self.assertEqual(self.compare("base")[0], 0)
        self.write("base/made-up/3", end="signal SIGSEGV")
        self.assertEqual(self.compare("base")[0], 3)
        self.write("base/made-up/4", SEEK.replace("position_ns=20000000000", "position_ns=1"))
        self.assertEqual(self.compare("base")[0], 1)
        self.write("base/made-up/5", "HSTREAM_NEW_RECORD value=1\n")
        self.assertEqual(self.compare("base")[0], 2)
        self.assertEqual([sessions.worse(one, other) for one, other in ((0, 3), (3, 1), (1, 2), (2, 0), (3, 0), (1, 3), (2, 1), (2, 3))],
                         [3, 1, 2, 2, 3, 1, 2, 2])

    def test_a_session_cut_short_shows_its_first_difference_and_names_the_rest(self):
        whole = "".join(f"HSTREAM_PROCESS_PAUSE status=prepared generation={n}\n"
                        f"HSTREAM_SEEK status=ok generation={n} position_ns=1\n" for n in range(1, 9))
        steps = (("wait /x/ within 1 s", "matched"), ("exit within 1 s", "ended"))
        short = ((steps[0][0], "timed out"), (steps[1][0], "not reached"))
        self.write("base/made-up/1", whole, steps=steps, game=["removed seam_file.png"], output=["session/telemetry.db"])
        cut = self.write("head/made-up/1", "", steps=short, end="stopped by the recorder")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines(), [
            "session made-up: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head",
            f"  {cut}: stopped by the recorder; step 1 wait /x/ within 1 s: timed out; no known failure, and no base recording ended this way",
            "    steps:",
            "      1 wait /x/ within 1 s: matched in base, timed out in head",
            "      and 1 of the steps after it not reached on one side",
            "    end: status 0 in base, stopped by the recorder in head",
            "    records: 16 in base, 0 in head",
            "      at the start",
            "        only base: HSTREAM_PROCESS_PAUSE status=prepared generation=1 (output.log line 1)",
            "        only base: HSTREAM_SEEK status=ok generation=1 position_ns=1 (output.log line 2)",
            "        only base: HSTREAM_PROCESS_PAUSE status=prepared generation=2 (output.log line 3)",
            "        only base: HSTREAM_SEEK status=ok generation=2 position_ns=1 (output.log line 4)",
            "        only base: HSTREAM_PROCESS_PAUSE status=prepared generation=3 (output.log line 5)",
            "        only base: HSTREAM_SEEK status=ok generation=3 position_ns=1 (output.log line 6)",
            "        and 10 more only base",
            "    and from there on: game, output",
            "session made-up: no head recording ran to the session's end",
            summary(2, 0, differ=1, aside=1, known=0),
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

    def test_what_a_run_left_behind_is_compared(self):
        nothing = {"settings": [], "cache": [], "runtime": [], "processes": 0}
        for name, change, said in (
                ("beside", {"beside": ["added left-in-the-game.txt"]}, "game: 0 in base, 1 in head"),
                ("link", {"beside": ["removed GX020107.MP4"]}, "only head: removed GX020107.MP4 beside the state"),
                ("settings", {"left": dict(nothing, settings=["hstream-ui", "hstream-ui/defaults.yaml"])},
                 "only head: settings hstream-ui/defaults.yaml"),
                ("cache", {"left": dict(nothing, cache=["hstream"])}, "only head: cache hstream"),
                ("runtime", {"left": dict(nothing, runtime=["bus"])}, "only head: runtime bus"),
                ("child", {"left": dict(nothing, processes=1)}, "only head: left 1 processes for the recorder to end")):
            with self.subTest(left=name):
                self.write(f"{name}-base/made-up/1")
                self.write(f"{name}-head/made-up/1", **change)
                status, told = self.compare(f"{name}-base", f"{name}-head")
                self.assertEqual(status, 1)
                self.assertIn(said, told)

    def test_a_run_that_changed_its_fixture_is_set_aside(self):
        self.write("base/made-up/1")
        wrote = self.write("base/made-up/2", fixture=["changed state/config.yaml"])
        status, said = self.compare("base")
        self.assertEqual(status, 3)
        self.assertIn(f"  {wrote}: status 0; no known failure", said.splitlines())
        self.assertIn("fixture: 0 in first, 1 in other", said)

    def test_a_record_of_a_lane_may_come_anywhere_inside_its_bounds_and_nowhere_else(self):
        accepted = 'HSTREAM_PREVIEW_SEEK {"version":1,"requestId":"7","status":"accepted"}\n'
        seek = textwrap.dedent(SEEK)
        stop, create = "HSTREAM_SEEK_PHASE phase=sources-stop\n", "HSTREAM_SEEK_PHASE phase=sources-create\n"
        self.write("base/made-up/1", seek.replace(stop, accepted + stop))
        self.write("base/made-up/2", seek.replace(create, create + accepted))
        self.assertEqual(self.compare("base"), (0, "session made-up: 2 recordings equal (2 first)\n" + summary(2, 2)))
        # Past what the lane ends at, the record is where it came, and that is another run.
        timing = "HSTREAM_SEEK_TIMING generation=1 elapsed_ms=1529 source_pts_ns=0\n"
        self.write("head/made-up/1", seek.replace(timing, timing + accepted))
        status, said = self.compare("base", "head")
        self.assertEqual(status, 1)
        kept = 'HSTREAM_PREVIEW_SEEK {"requestId":"7","status":"accepted","version":1}'
        self.assertEqual(said.splitlines()[2:-1], [
            "    records: 11 in base, 11 in head",
            "      after: HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=*",
            f"        only base: {kept} (output.log line 3)",
            "      after: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0",
            f"        only head: {kept} (output.log line 15)",
        ])
        # Before the pipeline first ran it is no answer to a seek of a running pipeline.
        self.write("early/made-up/1", seek.replace(stop, accepted + stop))
        self.write("early/made-up/2", accepted + seek)
        self.assertEqual(self.compare("early")[0], 1)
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
        self.assertEqual(said.splitlines()[-1], summary(3, 1, differ=2))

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
        self.assertEqual(said.splitlines()[-1], summary(3, 2, differ=1, sessions_=2))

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
        self.write("torn/made-up/1")
        (self.directory / "torn/made-up/1" / sessions.RECORDING).write_text("{")
        with self.assertRaises(sessions.Refused):
            self.compare("torn")

    # --- The lines no rule keeps ---

    OWN = "Auto: using the saved experiment optics snapshot.\nScoreboard overlay disabled by config reload\n"

    def test_the_lines_no_rule_keeps_that_only_one_side_prints_are_listed_and_change_no_status(self):
        seek = textwrap.dedent(SEEK)
        for number in (1, 2):
            self.write(f"base/made-up/{number}", self.OWN + f"loaded plugin {number} in 0x7f{number}a ms\n" + seek)
            self.write(f"head/made-up/{number}", f"Auto: using other optics.\nloaded plugin {number + 5} in 0x7f{number}b ms\n" + seek
                       + f"only the head's recording {number} says this\n")
        status, said = self.compare("base", "head")
        # Equal: the lines are not compared. They are shown, so that a line of the application's that changed is seen.
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [
            "session made-up: 4 recordings equal (2 base, 2 head)",
            "session made-up: lines that no rule keeps and only one side prints, which are not compared",
            "  only base: Auto: using the saved experiment optics snapshot.",
            "  only base: Scoreboard overlay disabled by config reload",
            "  only head: Auto: using other optics.",
            "  only head: only the head's recording # says this",
            summary(4, 4),
        ])
        # A line that only some recordings of a side print comes and goes there, and is not listed.
        self.write("head/made-up/3", self.OWN + seek)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines()[1:], [summary(5, 5)])

    CLIP_LINE = "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed\n"

    def test_a_line_a_rule_drops_is_listed_when_only_one_side_has_it(self):
        # The one complaint that comes and goes is dropped by name, however often it comes. A head that prints it
        # in every recording, against a base that never does, is equal, and is told.
        seek = textwrap.dedent(SEEK)
        scanner = ("(gst-plugin-scanner:975831): GStreamer-WARNING **: 23:59:13.103: Failed to load plugin '/opt/sdk/lib/x.so': "
                   "libgrpcclient.so: cannot open shared object file\n")
        other = "(stand-in-helper:4713): GLib-CRITICAL **: 20:14:51.123: g_strdup: assertion 'str != NULL' failed\n"
        for number in (1, 2):
            self.write(f"base/made-up/{number}", seek)
            self.write(f"head/made-up/{number}", self.CLIP_LINE * (4 * number) + scanner + other + seek)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [
            "session made-up: 4 recordings equal (2 base, 2 head)",
            "session made-up: lines that no rule keeps and only one side prints, which are not compared",
            "  only head: (gst-plugin-scanner:#): GStreamer-WARNING **: #:#:#.#: Failed to load plugin '/opt/sdk/lib/x.so': "
            "libgrpcclient.so: cannot open shared object file",
            "  only head: (hstream-cli:#): GStreamer-CRITICAL **: #:#:#.#: gst_segment_clip: assertion 'segment->format == format' failed",
            "  only head: (stand-in-helper:#): GLib-CRITICAL **: #:#:#.#: g_strdup: assertion 'str != NULL' failed",
            summary(4, 4),
        ])
        # In some recordings of the base it comes and goes there too, and nothing is listed.
        self.write("base/made-up/3", self.CLIP_LINE + scanner + other + seek)
        self.assertEqual(self.compare("base", "head"), (0, "session made-up: 5 recordings equal (3 base, 2 head)\n" + summary(5, 5)))
        # Any other complaint of the application's own process is kept, and differs.
        self.write("head/made-up/4", self.CLIP_LINE.replace("gst_segment_clip", "gst_segment_do_seek") + seek)
        self.assertEqual(self.compare("base", "head")[0], 1)

    def test_recordings_of_two_session_files_are_not_compared(self):
        # A session file that says something else is another session under the same name. What it says of the
        # launch and the steps would show; what it says in other words would not, so the file itself is held.
        self.write("base/made-up/1")
        self.write("base/made-up/2")
        self.write("head/made-up/1", session={"name": "made-up", "sha256": "1" * 64, "description": ""})
        self.write("base/other/1", name="other")
        self.write("head/other/1", name="other")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 2)
        self.assertEqual(said.splitlines(), [
            "session made-up: not compared: its recordings were made under 2 session files (000000000000 made 2 base; "
            "111111111111 made 1 head). Record every side under one session file",
            "session other: 2 recordings equal (1 base, 1 head)",
            "5 recordings of 2 sessions: 2 ran to their end and are equal, 0 differ, 0 set aside, 3 not compared",
        ])
        # In one directory too, and whatever else the recordings hold.
        self.write("mixed/made-up/1")
        self.write("mixed/made-up/2", session={"name": "made-up", "sha256": "1" * 64, "description": ""})
        status, said = self.compare("mixed")
        self.assertEqual(status, 2)
        self.assertIn("not compared: its recordings were made under 2 session files (000000000000 made 1 first; 111111111111 made 1 first)", said)
        # A recording its recorder did not finish names no file, and is set aside as it was.
        (self.write("base/other/2", name="other") / sessions.RECORDING).unlink()
        status, said = self.compare("base/other", "head/other")
        self.assertEqual(status, 3)
        self.assertNotIn("not compared", said)

    def test_the_list_of_such_lines_is_cut_and_one_directory_has_none(self):
        seek = textwrap.dedent(SEEK)
        self.write("base/made-up/1", seek)
        self.write("head/made-up/1", "".join(f"line {chr(97 + n)} of the head\n" for n in range(15)) + seek)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 0)
        self.assertEqual(said.count("only head: line "), 12)
        self.assertIn("  and 3 more only head", said.splitlines())
        self.assertEqual(self.compare("head"), (0, "session made-up: 1 recordings equal (1 first)\n" + summary(1, 1)))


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


def all_rules(table):
    return [rule for rules in table.records.values() for rule in rules] + table.lines


def let_through(table=TABLE):
    """Everything the table lets through, each with a table that does not: (the rule, what, the other table).

    A value a rule takes out, a record or a line it drops, a lane, neighbours whose order is left open, and the
    graph's own order and numbering. The other table is the same table with that one thing compared.
    """
    found = []

    def without(identifier, change):
        other = copy.deepcopy(table)
        for rule in all_rules(other):
            if rule["id"] == identifier:
                change(rule)
        return other

    for rule in all_rules(table):
        name = rule["id"]
        for field in rule["measured"]:
            found.append((name, f"the measured {field}", without(name, lambda r, f=field: r["measured"].pop(f))))
        for kind, how in (("varies", "varies"), ("counted", "is counted")):
            for field in rule[kind]:
                found.append((name, f"{field}, which {how}", without(name, lambda r, k=kind, f=field: r[k].remove(f))))
        if rule["position"] is not None:
            found.append((name, "where the run is", without(name, lambda r: r.update(position=None, derived={}))))
            for field in rule["derived"]:
                found.append((name, f"{field}, which follows from where the run is",
                              without(name, lambda r, f=field: r["derived"].pop(f))))
        if rule["lane"] is not None:
            found.append((name, f"the lane {rule['lane']}", without(name, lambda r: r.update(lane=None))))
        if rule["adjacent"]:
            found.append((name, "neighbours in any order", without(name, lambda r: r.update(adjacent=False))))
        if rule["graph"]:
            found.append((name, "the graph's order and numbering", without(name, lambda r: r.update(graph=False))))
        if not rule["keep"]:
            # Shown by two recordings in which the line comes another number of times: no other table is needed.
            found.append((name, "dropped", None))
        # A line that is dropped has nothing taken out of it.
        kinds = re.findall(r"\{(" + "|".join(sessions.KINDS) + r")\}", name) if name.startswith("line ") and rule["keep"] else []
        for group, kind in zip(list(rule["takes_out"]), kinds):
            found.append((name, f"the {kind} taken out", without(name, lambda r, g=group: r["takes_out"].remove(g))))
    return found


def builds(directory):
    """The builds whose recordings a directory holds: the hash of the binary that each recording names."""
    return {json.loads((path / sessions.RECORDING).read_text())["cli"]["sha256"]
            for path in sessions.recordings_under(directory) if (path / sessions.RECORDING).exists()}


def witnesses(directories, table=TABLE, wanted=None):
    """For each thing the table lets through: two recordings that show why, or None.

    The two are of one build and one session: neighbours in one directory whose recordings name one binary,
    by its hash, and one session file, by its hash. A recording of another build that stands beside them shows
    nothing of this one. Both ran to their end, they are equal by the table, and they differ by the table that
    does not let the thing through. For a record or a line that a rule drops, they hold another number of the
    lines the rule drops: it comes and goes.
    """
    groups = {}
    for directory in directories:
        for path in sessions.recordings_under(directory):
            value, output = sessions.read_recording(path)
            if sessions.complete(value):
                form = sessions.normal_form(value, output, table)
                one = (path.parent, value["cli"]["sha256"], value["session"]["sha256"])
                groups.setdefault(one, []).append((path, value, output, form))
    found = {}
    for name, what, other in let_through(table):
        if wanted is not None and (name, what) not in wanted:
            continue
        found[(name, what)] = None
        for members in groups.values():
            # Recordings in which the rule had a part, by the form they have with the whole table. A rule that
            # drops has a part in a recording of a session where it took a line in any recording.
            used = [member for member in members if name in member[3].used or (other is None and any(name in one[3].used for one in members))]
            by_form = {}
            for member in used:
                by_form.setdefault(member[3].identity(), []).append(member)
            for alike in by_form.values():
                if len(alike) < 2:
                    continue
                seen = {}
                for path, value, output, form in alike:
                    seen.setdefault(form.times.get(name, 0) if other is None
                                    else sessions.normal_form(value, output, other).identity(), path)
                    if len(seen) > 1:
                        break
                if len(seen) > 1:
                    found[(name, what)] = tuple(sorted(seen.values()))
                    break
            if found[(name, what)]:
                break
    return found


class Canned(unittest.TestCase):
    """Recordings the recorder made of master `de0d25c2f` on an RTX 4090 and on a Jetson Orin, and of scratch
    builds with one edit each, kept with the tool's own `keep`: the application's output and the recording as
    they were made, with the directories, the account, the host and the GPU's identifier replaced.

    `rtx-4090` holds recordings of the sessions as the repository has them, by the recorder as it is.
    `rtx-4090/seek/11` is the first recording that was made in a new work directory: its launch built
    GStreamer's registry of plugins. `jetson` holds the Jetson's recordings of the second review round, of three
    sessions whose steps are what they were then: what the recorder writes to the application for them did not
    change. `rtx-4090-round-1` and `jetson-round-1` hold recordings of the first review round, by the recorder
    as it was then, the three desktop sessions under a window among them: they are kept for what they show of
    the application, which a later session file does not change. `rtx-4090-NAME` is a scratch build with one
    edit, recorded under the sessions as they are; `b-drop` needs a window and is of the first round. Each
    directory holds the recordings of one build, by the hash of the binary they name.
    """

    maxDiff = None
    CURRENT = ("rtx-4090", "jetson")
    # What the table lets through with no two recordings to show for it: the place in the source that prints
    # a line of the application's own. Recordings of one build cannot differ in it. A cut moves it, and the
    # plan's cuts are what the comparison is for.
    NOT_SEEN_TO_VARY = [
        (r"line ^\*\* ERROR: <{source}>: ", "the source taken out"),
        (r"line ^\*\* INFO: <{source}>: Pipeline (?:ready|running|paused|stopped)$", "the source taken out"),
        (r"line ^\*\* WARN: <{source}>: ", "the source taken out"),
    ]
    PROGRESS_AT = ("HSTREAM_PROGRESS processed_ns=* total_ns={total} remaining_ns={remaining} {speed} fps=* fps_avg=* fraction={fraction} "
                   "stage=0 instance=aggregate instances=1 generation=0 topology={topology}")
    # (the edit, the base it is compared with, the session, the status, what the comparison says: lines, in their order)
    EDITS = [
        # The seek prints its answer before its timing record.
        ("a-swap", "rtx-4090", "seek", 1, """
            session seek: 1 of 4 recordings differ from rtx-4090/seek/1 (3 base, 1 head)
              rtx-4090-a-swap/seek/1:
                records: 143 in base, 143 in head
                  after: ** INFO: <*>: Pipeline running
                    these two come in the other order:
                    base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0 (output.log line 201)
                    base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000 (output.log line 203)
                    base: HSTREAM_SEEK_TIMING generation=4 elapsed_ms=* source_pts_ns=0 (output.log line 342)
                    base: HSTREAM_SEEK status=ok generation=4 position_ns=720000000000 (output.log line 344)
            4 recordings of 1 sessions: 3 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # A progress reset is not acknowledged: the session stops at its wait for it. No base recording ended so,
        # and the table knows no such failure: the head's own, and a difference. Recorded under a window, by the
        # recorder of round 1, of the session as it was then.
        ("b-drop", "rtx-4090-round-1", "desktop-play", 1, """
            session desktop-play: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head
              rtx-4090-b-drop/desktop-play/1: stopped by the recorder; step 11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: timed out; no known failure, and no base recording ended this way
                  11 wait /^HSTREAM_PROGRESS status=reset generation=1 / within 30 s: matched in base, timed out in head
                end: status 0 in base, stopped by the recorder in head
                    only base: HSTREAM_PROGRESS status=reset generation=1 stage=0 instance=aggregate instances=1 (output.log line 181)
            session desktop-play: no head recording ran to the session's end
            2 recordings of 1 sessions: 0 ran to their end and are equal, 1 differ, 1 set aside, 0 of them a known failure
            """),
        # The seek a discard sink refuses gives another reason.
        ("c-answer", "rtx-4090", "keys", 1, """
            session keys: 1 of 4 recordings differ from rtx-4090/keys/1 (3 base, 1 head)
              rtx-4090-c-answer/keys/1:
                records: 222 in base, 222 in head
                  after: ** INFO: <*>: Pipeline running
                    only base: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active (output.log line 168)
                    only head: HSTREAM_SEEK status=rejected generation=1 reason=local-render-required (output.log line 168)
            4 recordings of 1 sessions: 3 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # `p` acts only when a line end follows it: the session stops at its wait for the pause.
        ("d-key", "rtx-4090", "keys", 1, """
            session keys: set aside, did not run to the session's end: 0 of 3 base, 1 of 1 head
              rtx-4090-d-key/keys/1: stopped by the recorder; step 4 wait /Pipeline paused$/ within 30 s: timed out; no known failure, and no base recording ended this way
                  4 wait /Pipeline paused$/ within 30 s: matched in base, timed out in head
                  and 9 of the steps after it not reached on one side
                    only base: ** INFO: <*>: Pipeline paused (output.log line 161)
            session keys: no head recording ran to the session's end
            """),
        # A bounded run delivers one picture fewer.
        ("e-fewer", "rtx-4090", "bounded-run", 1, """
            session bounded-run: 1 of 3 recordings differ from rtx-4090/bounded-run/1 (2 base, 1 head)
              rtx-4090-e-fewer/bounded-run/1:
                records: 63 in base, 63 in head
                  after: nvstreammux: Successfully handled EOS for source_id=1
                    only base: HSTREAM_PLAYER_OVERLAY renders=300 launches=300 upload-bytes=1437312 device-bytes=6586368 suppressed=0 rejected-commands=0 (output.log line 163)
                    only head: HSTREAM_PLAYER_OVERLAY renders=299 launches=299 upload-bytes=1433504 device-bytes=6586368 suppressed=0 rejected-commands=0 (output.log line 163)
            3 recordings of 1 sessions: 2 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # The tracker's settings are another document: the file the configurator names by their hash is another.
        ("f-tracker", "rtx-4090", "bounded-run", 1, """
            session bounded-run: 1 of 3 recordings differ from rtx-4090/bounded-run/1 (2 base, 1 head)
              rtx-4090-f-tracker/bounded-run/1:
                game: 6 in base, 6 in head
                  after: changed config.yaml
                    only base: added hstream-runtime/play_tracker_config-e32c484523e4ee9.yaml
                    only head: added hstream-runtime/play_tracker_config-33b18023775f9298.yaml
            3 recordings of 1 sessions: 2 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # Progress reports a playback horizon one second longer: at the start, and where the run went on after
        # the seek that was refused. What is left of the horizon no longer follows from it, and stays.
        ("g-horizon", "rtx-4090", "keys", 1, f"""
            session keys: 1 of 4 recordings differ from rtx-4090/keys/1 (3 base, 1 head)
              rtx-4090-g-horizon/keys/1:
                records: 222 in base, 222 in head
                  after: HSTREAM_TIMING scope=startup step=first-batch ms=*
                    only base: {PROGRESS_AT.format(total=5187457837505, remaining="*", speed="eta_ns=unknown speed_x=0.000000", fraction="*", topology=1)} (output.log line 156)
                    only head: {PROGRESS_AT.format(total=5188457837505, remaining=5185072120838, speed="eta_ns=unknown speed_x=0.000000", fraction="*", topology=1)} (output.log line 156)
                  after: HSTREAM_SEEK status=rejected generation=1 reason=nonlocal-output-active
                    only base: {PROGRESS_AT.format(total=5187457837505, remaining="*", speed="eta_ns=* speed_x=*", fraction="*", topology=1)} (output.log line 170)
                    only head: {PROGRESS_AT.format(total=5188457837505, remaining=5178315370838, speed="eta_ns=* speed_x=*", fraction="*", topology=1)} (output.log line 170)
            4 recordings of 1 sessions: 3 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # A browser's seek is answered `accepted` after it is completed.
        ("h-late", "rtx-4090", "browser-seek", 1, """
            session browser-seek: 1 of 3 recordings differ from rtx-4090/browser-seek/1 (2 base, 1 head)
              rtx-4090-h-late/browser-seek/1:
                records: 101 in base, 101 in head
                  after:  *** HStream: WebRTC preview signaling on http://0.0.0.0:{port}/ ***
                    only base: HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","resultTopology":"1","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":null,"stage":0,"status":"accepted","topology":"1","version":1} (output.log line 189)
                  after: HSTREAM_PREVIEW_SEEK {"positionNs":"20000000000","reason":"","requestId":"7","resultTopology":"2","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":"0","stage":0,"status":"completed","topology":"1","version":1}
                    only head: HSTREAM_PREVIEW_SEEK {"positionNs":null,"reason":"","requestId":"7","resultTopology":"1","run":"5d0f2e0c-6a41-4a52-9d3b-0c1f8e7a9b10","sourcePtsNs":null,"stage":0,"status":"accepted","topology":"1","version":1} (output.log line 248)
            3 recordings of 1 sessions: 2 ran to their end and are equal, 1 differ, 0 set aside
            """),
        # After a seek, progress names the topology the run had before it, and a horizon one second longer.
        ("i-stale", "rtx-4090", "seek", 1, f"""
            session seek: 1 of 4 recordings differ from rtx-4090/seek/1 (3 base, 1 head)
              rtx-4090-i-stale/seek/1:
                records: 143 in base, 143 in head
                  after: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000
                    only base: {PROGRESS_AT.format(total=5187457837505, remaining="*", speed="eta_ns=unknown speed_x=0.000000", fraction="*", topology=2)} (output.log line 205)
                    only head: {PROGRESS_AT.format(total=5188457837505, remaining=5162452837505, speed="eta_ns=unknown speed_x=0.000000", fraction="*", topology=1)} (output.log line 205)
                  after: HSTREAM_SEEK status=ok generation=4 position_ns=720000000000
                    only base: {PROGRESS_AT.format(total=5187457837505, remaining="*", speed="eta_ns=unknown speed_x=0.000000", fraction="*", topology=5)} (output.log line 346)
                    only head: {PROGRESS_AT.format(total=5188457837505, remaining=4461718770838, speed="eta_ns=unknown speed_x=0.000000", fraction="0.139903", topology=4)} (output.log line 344)
            4 recordings of 1 sessions: 3 ran to their end and are equal, 1 differ, 0 set aside
            """),
    ]

    # How the lines begin that a rule drops because they come and go, as `compare` lists them.
    COME_AND_GO = ("(hstream-cli:#): GStreamer-CRITICAL **: #:#:#.#: gst_segment_clip: ",
                   "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok", "**PERF: ", "HSTREAM_PROGRESS processed_ns=# ",
                   "(gst-plugin-scanner:#): ")

    def recordings(self, *directories):
        return sorted(path.parent for directory in directories for path in (RECORDINGS / directory).rglob(sessions.RECORDING))

    def test_every_session_has_a_recording_of_the_session_as_it_is(self):
        # Under any of the directories: a session whose steps a later round did not change is the session as it is.
        every = self.recordings(*(path.name for path in RECORDINGS.iterdir()))
        for path in sorted((HERE / "sessions").glob("*.yaml")):
            with self.subTest(session=path.stem):
                steps = [sessions.shown(step) for step in sessions.load_session(path)["steps"]]
                found = [recording for recording in every if recording.parent.name == path.stem
                         and [step["step"] for step in json.loads((recording / sessions.RECORDING).read_text())["steps"]] == steps]
                self.assertTrue(found, "no kept recording has the session's steps")
        # The sessions without a window are all recorded on the RTX 4090 as they are.
        recorded = {path.parent.name for path in self.recordings("rtx-4090")}
        self.assertEqual(sorted(recorded), sorted(path.stem for path in (HERE / "sessions").glob("*.yaml")
                                                  if not sessions.load_session(path)["windows"]))

    def test_a_recording_of_a_session_as_it_is_has_that_sessions_steps_and_launch(self):
        for path in self.recordings(*self.CURRENT):
            with self.subTest(recording=str(path.relative_to(RECORDINGS))):
                value = json.loads((path / sessions.RECORDING).read_text())
                session = sessions.load_session(HERE / "sessions" / (path.parent.name + ".yaml"))
                self.assertEqual([step["step"] for step in value["steps"]], [sessions.shown(step) for step in session["steps"]])
                # The command line: the game first where the session plays one, then the session's own arguments,
                # with the recorder's windows and port in their places.
                given = (["-g", "session"] if session["game"] else []) + session["arguments"]
                self.assertEqual(len(value["arguments"]) - 1, len(given))
                for said, asked in zip(value["arguments"][1:], given):
                    pattern = re.escape(asked).replace(re.escape("{windows}"), r"[a-z0-9:,]+").replace(re.escape("{port}"), r"\d+")
                    self.assertRegex(said, "^" + pattern + "$")
                self.assertEqual({name: value["environment"].get(name) for name in session["environment"]}, session["environment"])
                self.assertEqual("HSTREAM_UI_PARENT_PID" in value["environment"], session["desktop"])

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
        rules = {rule["id"] for rule in all_rules(TABLE)}
        self.assertEqual(sorted(rules - used), sorted(self.UNSEEN))

    UNSEEN = [
        # The watchdog's line: a run that stalls is not one of the sessions.
        r"line ^Timed run saw no video-time progress for \d+ wall-clock seconds; stopping$",
        # No session made the application warn in its own words.
        r"line ^\*\* WARN: <{source}>: ",
        # The detector's recovery came in one text only, which is dropped.
        rule_of("HSTREAM_SEEK_INFERENCE", 1),
        # The browser's and the desktop's sessions end their runs themselves: the counts of a run of theirs
        # that ends by itself have no recording.
        rule_of("HSTREAM_PREVIEW_TRANSPORT", 1),
        rule_of("HSTREAM_PLAYER_PREVIEW", 1),
    ]

    def test_everything_the_table_lets_through_has_two_recordings_that_show_why(self):
        # A value taken out because it varies, a record or a line dropped because it comes and goes, a lane and
        # an order left open: each has two kept recordings of one build and one session that are equal with it
        # and differ without it. What has none is compared, or is named above with its other reason.
        found = witnesses(sorted(path for path in RECORDINGS.iterdir() if path.is_dir()))
        self.assertEqual(sorted(key for key, pair in found.items() if pair is None), sorted(self.NOT_SEEN_TO_VARY))
        self.assertGreaterEqual(len(found), 40)
        for (name, what), pair in found.items():
            if pair is not None:
                with self.subTest(rule=name, what=what):
                    self.assertEqual(pair[0].parent, pair[1].parent)
                    self.assertEqual(kept(pair[0]).text(), kept(pair[1]).text())
                    said = [json.loads((one / sessions.RECORDING).read_text()) for one in pair]
                    self.assertEqual(said[0]["cli"]["sha256"], said[1]["cli"]["sha256"])
                    self.assertEqual(said[0]["session"]["sha256"], said[1]["session"]["sha256"])

    def test_a_kept_directory_holds_the_recordings_of_one_build_and_each_session_of_one_file(self):
        for directory in sorted(path for path in RECORDINGS.iterdir() if path.is_dir()):
            with self.subTest(directory=directory.name):
                self.assertEqual(len(builds(directory)), 1)
                files = {}
                for path in sessions.recordings_under(directory):
                    files.setdefault(path.parent.name, set()).add(json.loads((path / sessions.RECORDING).read_text())["session"]["sha256"])
                self.assertEqual({name: len(hashes) for name, hashes in files.items()}, dict.fromkeys(files, 1))
        # A scratch build is another build than the base, each of them.
        every = [builds(path) for path in RECORDINGS.iterdir() if path.is_dir() and path.name.startswith("rtx-4090")]
        self.assertEqual(len(set.union(*every)), len([one for one in every if one != builds(BASE)]) + 1)

    def test_a_recording_of_another_build_beside_them_shows_nothing_of_this_one(self):
        # A reviewer's: the recording of the scratch build whose refused seek gives another reason, copied
        # beside the base's recordings of `keys`, and a table that lets the reason vary. The directory then holds
        # two recordings that are equal with that star and differ without it, and they are of two builds.
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        mixed = pathlib.Path(directory.name) / "rtx-4090"
        shutil.copytree(BASE / "keys", mixed / "keys")
        shutil.copytree(RECORDINGS / "rtx-4090-c-answer/keys/1", mixed / "keys/10")
        self.assertEqual(len(builds(mixed)), 2)
        starred = copy.deepcopy(TABLE)
        starred.records["HSTREAM_SEEK"][0]["varies"] = ["reason"]
        wanted = {("HSTREAM_SEEK", "reason, which varies")}
        self.assertEqual(witnesses([mixed], starred, wanted), {("HSTREAM_SEEK", "reason, which varies"): None})
        # By the table with the star the two are equal, and by the table as it is they differ: read as of one
        # build, they would be the evidence.
        forms = [sessions.normal_form(*sessions.read_recording(mixed / "keys" / number), table).text()
                 for table in (starred, TABLE) for number in ("1", "10")]
        self.assertEqual(forms[0], forms[1])
        self.assertNotEqual(forms[2], forms[3])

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
        for directory in ("rtx-4090/keys/1", "rtx-4090/bounded-run/1", "jetson-round-1/seek/1", "jetson/seek/1"):
            names |= {line for line in kept(RECORDINGS / directory).sections["game"] if "play_tracker_config-" in line}
        self.assertEqual(len(names), 1, names)
        self.assertRegex(names.pop(), r"^added hstream-runtime/play_tracker_config-[0-9a-f]{15}\.yaml$")

    def progress(self, directory):
        return [line for line in kept(RECORDINGS / directory).sections[sessions.RECORDS] if line.startswith("HSTREAM_PROGRESS processed_ns=")]

    PROGRESS = ("HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* {speed} fps=* fps_avg=* fraction=* "
                "stage=0 instance=aggregate instances=1 generation=0 topology={topology}")
    NO_SPEED, SPEED = "eta_ns=unknown speed_x=0.000000", "eta_ns=* speed_x=*"

    def test_the_progress_after_each_seek_is_kept_with_the_horizon_and_the_topology(self):
        # One record for each of a session's waits for progress: at the start, and after each seek in the
        # topology the seek made. Where the run is reads `*`: it was no further than the rule allows past
        # where the seek landed. After a seek the run has no speed to give yet; where it went on as it was, it has.
        def said(*records):
            return [self.PROGRESS.format(speed=speed, topology=topology) for speed, topology in records]

        self.assertEqual(self.progress("rtx-4090/browser-seek/1"), said((self.NO_SPEED, 1), (self.NO_SPEED, 2)))
        self.assertEqual(self.progress("rtx-4090/seek/1"), said((self.NO_SPEED, 1), (self.NO_SPEED, 2), (self.NO_SPEED, 3),
                                                              (self.NO_SPEED, 4), (self.NO_SPEED, 5), (self.SPEED, 5)))
        self.assertEqual(self.progress("rtx-4090/mute/1"), said((self.NO_SPEED, 1), (self.NO_SPEED, 2)))
        # The discard sink refuses the seek of `keys`: the run goes on in its first topology.
        self.assertEqual(self.progress("rtx-4090/keys/1"), said((self.NO_SPEED, 1), (self.SPEED, 1)))

    def test_masters_crash_in_a_browsers_seek_is_set_aside_as_the_failure_the_table_knows(self):
        said = []
        status = sessions.compare([RECORDINGS / "rtx-4090-round-1" / "browser-seek"], TABLE, said.append)
        self.assertEqual(status, 3)
        told = "\n".join(said).replace(str(RECORDINGS) + "/", "")
        self.assertIn('  rtx-4090-round-1/browser-seek/4: signal SIGSEGV; step 5 wait /^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"7")'
                      '(?=.*"status":"(completed|failed)")/ within 120 s: the application ended first; known: the crash of a '
                      "browser's seek at master (since 2026-12-25)", told.splitlines())
        self.assertEqual(told.splitlines()[-2:], ["session browser-seek: 2 recordings equal (2 first)",
                                                  summary(3, 2, aside=1, known=1)])

    def test_an_edit_of_the_application_is_caught_and_named(self):
        self.assertEqual(len(self.EDITS), 9)
        for edit, base, session, expected_status, expected in self.EDITS:
            with self.subTest(edit=edit):
                said = []
                status = sessions.compare([RECORDINGS / base / session, RECORDINGS / ("rtx-4090-" + edit) / session], TABLE, said.append)
                self.assertEqual(status, expected_status)
                told = "\n".join(said).replace(str(RECORDINGS) + "/", "").split("\n")
                # Each expected line is said, and in this order.
                at = 0
                for line in textwrap.dedent(expected).strip("\n").split("\n"):
                    self.assertIn(line, told[at:], f"not said, or not after the lines before it: {line}")
                    at = told.index(line, at) + 1
                # No line of the application's that no rule matches is listed for an edit: none here changed such
                # a line. A kept edit is one recording, so of the lines a rule drops because they come and go, the
                # one recording can have one that no base recording has, or lack one that all of them have.
                listed = [line.split(": ", 1)[1] for line in told if line.startswith("  only ")]
                self.assertEqual([line for line in listed if not line.startswith(self.COME_AND_GO)], [], told)

    def changed(self, directory, change):
        """The normal form of a kept recording whose output a case changed, and of the recording as it is.

        A change keeps every line where it is: the recording names its waits' lines by their numbers. What a
        case adds, it adds behind a carriage return, which begins a line as a line end does.
        """
        value, output = sessions.read_recording(RECORDINGS / directory)
        other = change(output)
        self.assertNotEqual(other, output, "the change changed nothing")
        return sessions.normal_form(value, other, TABLE), sessions.normal_form(value, output, TABLE)

    def test_what_a_reviewer_changed_in_a_recording_is_seen(self):
        after_the_first_seek = r"(HSTREAM_SEEK status=ok generation=1 position_ns=20000000000\n(?:.*\n)*?HSTREAM_PROGRESS processed_ns=)(\d+)( .* topology=)2\n"
        complaint = "\r(hstream-cli:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed"
        clip = "\r(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed"
        for what, directory, change, seen in (
                ("the progress after a local seek names the topology from before it", "rtx-4090/seek/1",
                 lambda text: re.sub(after_the_first_seek, r"\g<1>\g<2>\g<3>1\n", text, count=1), True),
                ("the progress after a local seek says the run is where it was before the seek", "rtx-4090/seek/1",
                 lambda text: re.sub(after_the_first_seek, r"\g<1>500000000\g<3>2\n", text, count=1), True),
                ("one camera's end reaches the mux twice", "rtx-4090/bounded-run/1",
                 lambda text: text.replace("handled EOS for source_id=1", "handled EOS for source_id=0"), True),
                ("a camera the game has not ends", "rtx-4090/bounded-run/1",
                 lambda text: text.replace("handled EOS for source_id=1", "handled EOS for source_id=7"), True),
                ("the detector's engine is under another digest of what the configurator resolved", "rtx-4090/keys/1",
                 lambda text: re.sub(r"(TensorRT engine cache hit: \"[^\"]*/[0-9a-f]{16}-)[0-9a-f]{16}(-)", r"\g<1>0000000000000000\g<2>", text), True),
                ("the engine cache misses", "rtx-4090/keys/1",
                 lambda text: text.replace("TensorRT engine cache hit:", "TensorRT engine cache miss:"), True),
                ("GLib complains at every seek", "rtx-4090/seek/1",
                 lambda text: text.replace("HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-stop" + complaint), True),
                ("the one complaint that comes and goes comes at every seek", "rtx-4090/seek/1",
                 lambda text: text.replace("HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-stop" + clip), False),
                ("a browser's seek is accepted before the launch has played", "rtx-4090/browser-seek/1",
                 lambda text: (lambda accepted: text.replace(accepted, "").replace("HSTREAM_STARTUP stage=video ",
                                                                                 accepted.strip("\n") + "\rHSTREAM_STARTUP stage=video ", 1))(
                     re.search(r'HSTREAM_PREVIEW_SEEK \{[^\n]*"status":"accepted"[^\n]*', text).group(0)), True),
                ("the pipeline's state is printed by another function", "rtx-4090/bounded-run/1",
                 lambda text: text.replace("<bus_callback:", "<on_bus_message:"), False),
                ("an error is reported in other words", "rtx-4090/source-error/1",
                 lambda text: text.replace("ERROR from ", "ERROR from the ", 1), True),
                ("where the run is at its start is half a minute in", "rtx-4090/keys/1",
                 lambda text: re.sub(r"HSTREAM_PROGRESS processed_ns=\d+ ", "HSTREAM_PROGRESS processed_ns=30000000000 ", text, count=1), True),
        ):
            with self.subTest(change=what):
                other, original = self.changed(directory, change)
                self.assertEqual(other.unclassified, [])
                (self.assertNotEqual if seen else self.assertEqual)(other.text(), original.text())

    def test_a_form_of_a_record_that_no_recording_has_is_not_classified_in_a_recording(self):
        for record in ("HSTREAM_PROGRESS stalled=1 stage=0 instance=aggregate instances=1", "HSTREAM_SEEK_RECOVERY status=ready generation=1",
                       "HSTREAM_SEEK: status=ok generation=9"):
            with self.subTest(record=record):
                other, original = self.changed("rtx-4090/seek/1", lambda text: text.replace(
                    "HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-stop\r" + record, 1))
                self.assertEqual(other.unclassified, [record.split()[0].rstrip(":")])
                self.assertEqual(original.unclassified, [])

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
        self.assertEqual(sessions.identifying(recording.replace('"/work"', '"/var/tmp/somebodys-work"'), HOSTS, GIVEN),
                         ["a path under /var/tmp, /var/tmp/somebodys-work"])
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
                # What a run left is kept as it is compared: two levels deep.
                for where, names in value.get("left", {}).items():
                    if isinstance(names, list):
                        self.assertEqual(names, sessions.two_levels(names))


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
        runtime device {GPU} at 0a:1b:2c:3d:4e:5f and 0A-1B-2C-3D-4E-5F for run {RUN}
        runtime settings of {HOME}/.config/hstream-ui and /run/user/1000/bus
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
                         "XAUTHORITY": "/run/user/1000/gdm/Xauthority",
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
            runtime device {sessions.NO_GPU} at {sessions.NO_HARDWARE_ADDRESS} and 02-00-00-00-00-00 for run {self.RUN}
            runtime settings of /home/user/.config/hstream-ui and /run/user/0/bus
            """))
        value = json.loads((self.directory / "kept" / sessions.RECORDING).read_text())
        self.assertEqual(value["host"], "host")
        self.assertEqual(value["cli"]["path"], "/build/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli")
        self.assertEqual(value["environment"], {
            "HOME": "/home/user", "USER": "user", "LOGNAME": "user", "TMPDIR": "/work/run/tmp",
            "XAUTHORITY": "/run/user/0/gdm/Xauthority",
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

    def test_what_a_run_left_is_kept_two_levels_deep(self):
        # The names further down are their owner's: the driver's shader cache names its files by digests.
        # Made-up names of that form: 32 and 16 hexadecimal digits, which `keep` would refuse where it kept them.
        digest = "fedcba9876543210fedcba9876543210"
        left = {"settings": [], "runtime": [], "processes": 0,
                "cache": ["nvidia", "nvidia/GLCache", f"nvidia/GLCache/{digest}", f"nvidia/GLCache/{digest}/fedcba9876543210.bin"]}
        source = self.recorded(left=left)
        form = sessions.keep_recording(source, self.directory / "kept", TABLE)
        value = json.loads((self.directory / "kept" / sessions.RECORDING).read_text())
        self.assertEqual(value["left"], {"settings": [], "runtime": [], "processes": 0, "cache": ["nvidia", "nvidia/GLCache"]})
        self.assertEqual(form.sections["left"], ["cache nvidia", "cache nvidia/GLCache"])
        # What is compared of what the run left is what was compared of the original.
        self.assertEqual(form.sections["left"], kept(source).sections["left"])
        self.assertNotIn(digest, (self.directory / "kept" / sessions.RECORDING).read_text())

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
        ("runtime device MIG-0a1b2c3d-0a1b-0a1b-0a1b-0a1b2c3d4e5f", "a GPU's identifier, MIG-0a1b2c3d-0a1b-0a1b-0a1b-0a1b2c3d4e5f"),
        ("runtime peer fe80::1ff:fe23:4567:890a connected", "a network address, fe80::1ff:fe23:4567:890a"),
        ("runtime card at 0000:01:00.0", "a PCI address, 0000:01:00.0"),
        ("runtime reads /root/.config", "a home directory, /root"),
        ("runtime reads /Users/another/Library", "a home directory, /Users/another"),
        ("runtime scratch /var/tmp/anothers-scratch/x", "a path under /var/tmp, /var/tmp/anothers-scratch"),
        ("runtime report to another@example.org", "a mail address, another@example.org"),
        ("runtime camera rtsp://viewer:secret@10.1.2.3/stream", "a password in a URL, rtsp://..."),
    ]

    def test_what_the_rewriting_cannot_replace_is_refused_and_named(self):
        for number, (line, expected) in enumerate(self.LEFT):
            with self.subTest(line=line):
                source = self.recorded(textwrap.dedent(self.PRINTED) + line + "\n", name=f"source-{number}")
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.keep_recording(source, self.directory / f"kept-{number}", TABLE)
                self.assertIn("still names a machine or a person after the rewriting: ", str(refusal.exception))
                self.assertIn(expected, str(refusal.exception))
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
        ("0A-1B-2C-3D-4E-5F", ["a hardware address, 0A-1B-2C-3D-4E-5F"]),
        ("02-00-00-00-00-00 on 2026-12-25", []),
        ("MIG-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0", ["a GPU's identifier, MIG-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0"]),
        ("MIG-GPU-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0/1/0", ["a GPU's identifier, MIG-GPU-9f8e7d6c-5b4a-3928-1706-f5e4d3c2b1a0"]),
        ("fe80::1ff:fe23:4567:890a", ["a network address, fe80::1ff:fe23:4567:890a"]),
        ("2001:0db8:85a3:0000:0000:8a2e:0370:7334", ["a network address, 2001:0db8:85a3:0000:0000:8a2e:0370:7334"]),
        # The loopback, a scope of C++ and a time are no address.
        ("::1 std::string hm::Status abc::def 20:27:03.123 0:00:01.500000000", []),
        ("0000:01:00.0", ["a PCI address, 0000:01:00.0"]),
        ("/root/.cache and /Users/another/x", ["a home directory, /Users/another", "a home directory, /root"]),
        ("/rootfs and /usr/home", []),
        ("/var/tmp/anothers-work/x", ["a path under /var/tmp, /var/tmp/anothers-work"]),
        ("/run/user/1000/gdm/Xauthority", ["a session's directory, /run/user/1000"]),
        ("/run/user/0/gdm/Xauthority", []),
        ("another@example.org", ["a mail address, another@example.org"]),
        ("texture@2x and git@host", []),
        ("rtsp://viewer:secret@camera/stream", ["a password in a URL, rtsp://..."]),
        ("http://0.0.0.0:38033/ and rtsp://camera:554/stream", []),
        # What has no form here passes: a serial number, a disk's name, a name in another case.
        ("serial 1ZX4T0A2 wwn 0x5000c500a1b2c3d4 read by Somebody on TOWER", []),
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


def left_of(directory):
    """The processes that run in a directory or under it, by their numbers."""
    found = []
    for entry in os.listdir("/proc"):
        try:
            if entry.isdigit() and os.readlink(f"/proc/{entry}/cwd").startswith(str(directory)):
                state = pathlib.Path("/proc", entry, "stat").read_text().rsplit(")", 1)[1].split()[0]
                if state != "Z":
                    found.append(int(entry))
        except OSError:
            continue
    return found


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
        self.cli = self.application()
        self.work = self.directory / "work"
        self.count = 0
        # A case that hangs is a failure, not a test that never ends. Its alarm is a signal the recorder does not
        # take for being told to end, as it takes SIGALRM: a recorder that runs in this process would note that
        # one and stop its recording.
        self.addCleanup(setattr, sessions.Told, "signal", None)
        self.addCleanup(signal.signal, signal.SIGVTALRM, signal.signal(signal.SIGVTALRM, self.hung))
        self.guard(120)

    def guard(self, seconds):
        """Fails the case that is still running after this many seconds."""
        if getattr(self, "alarm", None) is not None:
            self.alarm.cancel()
        self.alarm = threading.Timer(seconds, os.kill, (os.getpid(), signal.SIGVTALRM))
        self.alarm.daemon = True
        self.alarm.start()
        self.addCleanup(self.alarm.cancel)

    def hung(self, _number, _frame):
        raise AssertionError("the case did not end in time")

    def application(self, *behaviours):
        """The stand-in as a program to record: as the application is, or as one that a change broke.

        A broken application is another program, not another session: a session cannot ask for it.
        """
        cli = self.directory / ("hstream-cli" + "".join("-" + behaviour.replace("=", "-") for behaviour in behaviours))
        said = " ".join(f"--stand-in={behaviour}" for behaviour in behaviours)
        cli.write_text(f'#!/bin/sh\nexec "{sys.executable}" -B "{DATA / "stand_in_cli.py"}" {said} "$@"\n')
        cli.chmod(0o755)
        return cli

    def session(self, steps, arguments=("--enable-sinks=FAKE",), desktop=True, name="case", **launch):
        # What a case writes as `--stand-in=WHAT` is not the session's: it says which application is recorded.
        behaviours = [argument.split("=", 1)[1] for argument in arguments if argument.startswith("--stand-in=")]
        start = ["--enable-sources=URI-MULTIPLE", "--options=telemetry.enabled=0"]
        given = [argument for argument in arguments if not argument.startswith("--stand-in=")]
        document = {"description": "A case.",
                    "launch": dict({"desktop": desktop, "game": True, "arguments": [*start, *given]}, **launch),
                    "steps": steps}
        path = self.directory / f"{name}.yaml"
        path.write_text(yaml.safe_dump(document))
        session = sessions.load_session(path)
        session["application"] = self.application(*behaviours)
        return session

    def prepare(self, new=False):
        """The work directory, as a second recording finds it: the stand-in's registry of plugins is built there.

        `new` leaves it as a first recording finds it, where the stand-in prints what the plugin scanner complains of.
        """
        sessions.prepare_work(self.work)
        if not new:
            (self.work / "runtime-cache").mkdir(exist_ok=True)
            (self.work / "runtime-cache" / "stand-in-registry.bin").write_text("registry\n")

    def record(self, session, grace=2.0, new=False):
        self.count += 1
        target = self.directory / "recordings" / session["name"] / str(self.count)
        self.prepare(new)
        value = sessions.record_once(session, session.get("application", self.cli), self.work.resolve(), target, self.state,
                                     self.chapters, grace=grace)
        return value, target

    def outcomes(self, value):
        return [step["outcome"] for step in value["steps"]]

    def said(self, target):
        return (target / sessions.OUTPUT).read_text()

    def form(self, recorded):
        """The normal form of what `record` returned."""
        value, target = recorded
        return sessions.normal_form(value, self.said(target), TABLE)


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
        told = io.StringIO()
        with contextlib.redirect_stderr(told):
            value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual(value["end"], "status 0")
        self.assertNotIn("is in use", self.said(target))
        # The recorder says what it found, once: the recording after it finds no claim.
        self.assertIn("holds the claim of an earlier run that did not end by itself", told.getvalue())
        told = io.StringIO()
        with contextlib.redirect_stderr(told):
            self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual(told.getvalue(), "")

    def test_the_first_recording_in_a_new_work_directory_equals_the_next(self):
        # The first launch builds GStreamer's registry of plugins, and the scanner that does it complains of the
        # host's plugins that do not load. The scanner is another process: what it says is none of the application's.
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        first, second = self.record(session, new=True), self.record(session, new=True)
        self.assertEqual(self.said(first[1]).count("(gst-plugin-scanner:"), 2)
        self.assertNotIn("gst-plugin-scanner", self.said(second[1]))
        self.assertEqual(self.form(first).text(), self.form(second).text())
        self.assertEqual(self.form(first).times["line " + SCANNER], 2)
        # With a rule that takes any process's complaint for the application's, the first differs from the rest.
        document = yaml.safe_load(sessions.TABLE.read_text())
        document["lines"] = [dict(rule, match=rule["match"].replace(r"^\(hstream-cli:", r"^\([\w.-]+:")) for rule in document["lines"]
                             if "gst-plugin-scanner" not in rule["match"]]
        self.assertEqual(len(document["lines"]), len(TABLE.lines) - 1)
        any_process = sessions.Table(document)
        forms = [sessions.normal_form(value, self.said(target), any_process) for value, target in (first, second)]
        self.assertNotEqual(forms[0].text(), forms[1].text())
        self.assertEqual(len(forms[0].sections[sessions.RECORDS]) - len(forms[1].sections[sessions.RECORDS]), 2)

    def test_a_stopped_helper_is_let_run_to_take_its_interrupt(self):
        # A helper in a session of its own that was left stopped comes to the recorder when the application ends.
        # It can take the interrupt only once it runs again: it says that it did, and was not killed for it.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        began = time.monotonic()
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-stopped-child")), grace=20.0)
        self.assertLess(time.monotonic() - began, 10)
        self.assertEqual(value["end"], "status 0")
        helper = int((self.work / "run/state/stand-in-helper").read_text())
        self.assertFalse(pathlib.Path("/proc", str(helper)).exists(), "the helper outlived the recording")
        self.assertEqual((self.work / "run/state/stand-in-helper-said").read_text(), "interrupted")
        self.assertEqual(value["left"]["processes"], 1)

    def test_a_step_the_recorder_cannot_do_is_said_by_name_and_the_recording_is_written(self):
        # A session file cannot ask for these: it is refused when it is read. A recorder that came to one all
        # the same stops the application, writes the recording and says what stopped it.
        for name, step, at, outcome in (
                ("closed", {"kind": "send", "key": "p", "text": "p"}, {"close": "stdin"}, "the session had closed the application's input"),
                ("removed", {"kind": "remove", "name": "GX010107.MP4"}, {"remove": "GX010107.MP4"}, "the chapter was not there"),
                ("unknown", {"kind": "wait", "pattern": "(", "within": 1.0}, {"idle": 0.1}, "the recorder could not do this step: ")):
            with self.subTest(step=name):
                session = self.session(self.PLAY + [at, {"idle": 0.1}, {"exit": 20}], name=name)
                session["steps"].insert(len(self.PLAY) + 1, step)
                value, target = self.record(session)
                said = self.outcomes(value)[len(self.PLAY) + 1:]
                self.assertTrue(said[0].startswith(outcome), said)
                self.assertEqual(said[1:], ["not reached", "not reached"])
                self.assertEqual(value["end"], "stopped by the recorder")
                self.assertFalse(sessions.complete(value))
                self.assertEqual(json.loads((target / sessions.RECORDING).read_text()), value)
                self.assertEqual(left_of(self.directory), [])

    def test_a_key_is_sent_as_its_byte(self):
        keys = self.PLAY + [{"send": "p"}, {"wait": "Pipeline paused$", "within": 20}, {"send": "r"},
                            {"wait": "Pipeline running$", "within": 20}, {"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(keys))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "matched", "sent", "matched", "sent", "ended"])
        kept = sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS]
        self.assertEqual([line for line in kept if " Pipeline " in line],
                         ["** INFO: <*>: Pipeline ready", "** INFO: <*>: Pipeline running", "** INFO: <*>: Pipeline paused",
                          "** INFO: <*>: Pipeline running"])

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
        steps = self.PLAY + [{"send": "@process-pause 1"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=prepared generation=1$", "within": 20},
                             {"signal": "STOP"}, {"idle": 0.3}, {"signal": "CONT"}, {"send": "@process-resume 1"},
                             {"wait": "^HSTREAM_PROCESS_PAUSE status=resumed generation=1$", "within": 20},
                             {"send": "@reset-progress-rate 1"},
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
        self.assertIn("** ERROR: <*>: User Interrupted..", sessions.normal_form(value, self.said(target), TABLE).sections[sessions.RECORDS])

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
        session["lines"] = [{"match": "^(Scoreboard overlay|HStream diagnostics:) ", "why": "this session keeps it"}]
        value, target = self.record(session)
        self.assertEqual(value["lines"], session["lines"])
        kept = sessions.normal_form(*sessions.read_recording(target), TABLE).sections[sessions.RECORDS]
        # A line no rule of the table matches is kept, whole. One the table has a rule for is the table's.
        self.assertIn("Scoreboard overlay disabled by config reload", kept)
        self.assertEqual([line for line in kept if line.startswith("HStream diagnostics: ")],
                         ["HStream diagnostics: {state}/hstream/diagnostics/*"])
        self.assertNotIn("Scoreboard overlay disabled by config reload", self.form(self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))).sections[sessions.RECORDS])

    def test_remove_takes_one_of_the_games_links_and_nothing_else(self):
        value, _ = self.record(self.session(self.PLAY + [{"remove": "GX010107.MP4"}, {"send": "q"}, {"exit": 20}]))
        self.assertEqual(self.outcomes(value)[2], "done")
        self.assertFalse((self.work / "games/session/GX010107.MP4").exists())
        self.assertEqual(self.chapters[1].read_text(), "video\n")
        # What is not one of the game's chapters is refused before the application is started.
        for name in ("_hockeymon", "left-in-the-game.txt", "GX990106.MP4"):
            with self.assertRaises(sessions.Refused) as refusal:
                self.record(self.session(self.PLAY + [{"remove": name}, {"send": "q"}, {"exit": 20}]))
            self.assertIn("not one of the game's chapters", str(refusal.exception))
            self.assertEqual(json.loads((self.work / "run/state/stand-in-environment.json").read_text())["arguments"][-1],
                             "--enable-sinks=FAKE", "an application was started")
        self.assertTrue((self.work / "games/session/_hockeymon").is_dir())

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
        launched = sessions.normal_form(*sessions.read_recording(self.directory / "recordings/case/1"), TABLE)
        self.assertIn("argument --options=pipeline.sink4.webrtc-port={port}", launched.sections["session"])
        # In the output too: the port reads by its name, and another number of the run does not.
        made_up = dict(value, steps=[{"step": step["step"], "outcome": step["outcome"]} for step in value["steps"]])
        kept = sessions.normal_form(made_up, f"runtime preview listens on port {port}\nruntime other port 1{port}\n", TABLE)
        self.assertEqual(kept.sections[sessions.RECORDS], ["runtime preview listens on port {port}", f"runtime other port 1{port}"])

    def test_windows_need_a_display(self):
        display = os.environ.pop("DISPLAY", None)
        if display is not None:
            self.addCleanup(os.environ.__setitem__, "DISPLAY", display)
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], windows=["program", "stitched"],
                               arguments=("--enable-sinks=FAKE", "--ui-preview-windows={windows}"))
        with self.assertRaises(sessions.Refused) as refusal:
            self.record(session)
        self.assertIn("a session with preview windows needs ", str(refusal.exception))

    def test_recordings_of_one_session_are_equal(self):
        seek = self.PLAY + [{"send": "@seek 20000000000 1"}, {"wait": r"^HSTREAM_SEEK status=\w+ generation=1 ", "within": 20},
                            {"wait": "^HSTREAM_PROGRESS processed_ns=[1-9]", "within": 20},
                            {"send": "@set-render-audio-muted 1"}, {"wait": "^HSTREAM_RENDER_AUDIO ", "within": 20},
                            {"send": "p"}, {"wait": "Pipeline paused$", "within": 20}, {"send": "r"},
                            {"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_PROGRESS processed_ns=[1-9]", "within": 20},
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
        # Where the run says it is: at its start, after the seek in the topology the seek made, and after the resume.
        progress = [line for line in forms[0].sections[sessions.RECORDS] if line.startswith("HSTREAM_PROGRESS ")]
        self.assertEqual(progress, [
            "HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=1",
            "HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=2",
            "HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=* speed_x=* fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=2"])
        status = sessions.compare([self.directory / "recordings"], TABLE, lambda line: None)
        self.assertEqual(status, 0)


class TheGame(StandIn):
    """The recorder names the game, and it alone: its private copy. What a run does there, beside the state
    too, and what it leaves in its other directories is in the recording. The fixture is only read."""

    QUICK = StandIn.PLAY + [{"send": "q"}, {"exit": 20}]

    def test_the_recorder_puts_the_game_first_on_the_command_line(self):
        value, _ = self.record(self.session(self.QUICK))
        self.assertEqual(value["arguments"][1:3], ["-g", sessions.GAME])
        self.assertEqual(sessions.games_named(value["arguments"]), [sessions.GAME])
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        self.assertEqual(seen["environment"]["HM_GAME_DIR"], str(self.work.resolve() / "games"))
        # A launch that opens no game is given none.
        answer = self.session([{"exit": 20}], name="answer")
        answer.update(game=False, arguments=["--benchmark-backend"])
        value, _ = self.record(answer)
        self.assertEqual(value["arguments"][1:], ["--benchmark-backend"])

    def test_every_spelling_of_the_games_option_is_read_on_a_command_line(self):
        for arguments, named in ((["cli", "-g", "a"], ["a"]), (["cli", "--game-id", "a"], ["a"]), (["cli", "--game-id=a"], ["a"]),
                                 (["cli", "-ga"], ["a"]), (["cli", "-g=a"], ["a"]), (["cli", "-g"], [""]),
                                 (["cli", "--clean", "-g", "a", "--game-id=../b"], ["a", "../b"]),
                                 (["cli", "--enable-sinks=FAKE", "-t", "5", "--options=telemetry.enabled=0"], []),
                                 # The program's own name is no option.
                                 (["-g", "--clean"], [])):
            with self.subTest(arguments=arguments):
                self.assertEqual(sessions.games_named(arguments), named)

    def test_a_command_line_that_names_another_game_starts_nothing(self):
        # A session file cannot say this: the tool refuses it when it reads the file. Whatever builds a session
        # some other way meets the recorder's own check, before the application is started.
        outside = self.directory / "somebodys-games" / "real-game" / "_hockeymon"
        outside.mkdir(parents=True)
        (outside / "hm_project.pto").write_text("theirs\n")
        for arguments in (["--clean", "-g", str(outside.parent)], ["-g", "../../somebodys-games/real-game", "--clean"],
                          [f"--game-id={outside.parent}", "--clean"], ["--clean", "-g", sessions.GAME]):
            with self.subTest(arguments=arguments):
                session = self.session([{"exit": 20}], desktop=False, name="clean")
                session["arguments"] = arguments
                with self.assertRaises(sessions.Refused) as refusal:
                    self.record(session)
                self.assertIn("the command line names the game", str(refusal.exception))
                self.assertFalse((self.work / "run/state/stand-in-environment.json").exists(), "an application was started")
        without = self.session([{"exit": 20}], desktop=False, name="clean")
        without.update(game=False, arguments=["--clean", "-g", sessions.GAME])
        with self.assertRaises(sessions.Refused):
            self.record(without)
        # And one that moves the root the game's name is read under.
        astray = self.session([{"exit": 20}], arguments=("--clean",), desktop=False, name="clean")
        astray["environment"] = {"HM_GAME_DIR": str(outside.parent.parent)}
        with self.assertRaises(sessions.Refused) as refusal:
            self.record(astray)
        self.assertIn("the application's game root does not lead to", str(refusal.exception))
        self.assertFalse((self.work / "run/state/stand-in-environment.json").exists(), "an application was started")
        self.assertEqual((outside / "hm_project.pto").read_text(), "theirs\n")

    def test_told_between_two_steps_it_does_no_further_step(self):
        # The signal comes while the recorder writes a key: no wait and no idle is running that would see it.
        # The steps after that one are not done, whatever they are.
        real = os.write

        def told(descriptor, data):
            sessions.Told.signal = "SIGTERM"
            return real(descriptor, data)

        steps = self.PLAY + [{"send": "p"}, {"send": "r"}, {"signal": "STOP"}, {"remove": "GX010107.MP4"}, {"exit": 20}]
        with unittest.mock.patch.object(sessions.os, "write", told):
            value, target = self.record(self.session(steps))
        self.assertEqual(self.outcomes(value), ["matched", "matched", "sent", "not reached", "not reached", "not reached", "not reached"])
        self.assertEqual((value["told"], value["end"]), ("SIGTERM", "stopped by the recorder"))
        self.assertEqual(value["beside"], [])

    def test_a_recorder_that_was_already_told_to_end_starts_no_application(self):
        self.addCleanup(setattr, sessions.Told, "signal", None)
        sessions.Told.signal = "SIGTERM"
        value, target = self.record(self.session(self.QUICK))
        self.assertEqual((value["end"], value["told"]), ("the application was not started", "SIGTERM"))
        self.assertEqual(self.outcomes(value), ["not reached"] * 4)
        self.assertFalse((self.work / "run/state/stand-in-environment.json").exists(), "an application was started")
        self.assertFalse((target / sessions.OUTPUT).exists())
        self.assertFalse(sessions.complete(value))
        self.assertEqual(value["arguments"], [str(self.cli)])

    def test_the_private_game_is_inside_the_work_directory_whatever_a_link_there_says(self):
        outside = self.directory / "somebodys-games"
        (outside / sessions.GAME / "_hockeymon").mkdir(parents=True)
        (outside / sessions.GAME / "_hockeymon" / "hm_project.pto").write_text("theirs\n")
        sessions.prepare_work(self.work)
        (self.work / "games").symlink_to(outside)
        with self.assertRaises(sessions.Refused) as refusal:
            self.record(self.session([{"exit": 20}], arguments=("--clean",), desktop=False, name="clean"))
        self.assertIn("is not inside", str(refusal.exception))
        self.assertEqual((outside / sessions.GAME / "_hockeymon" / "hm_project.pto").read_text(), "theirs\n")
        self.assertEqual(sorted(path.name for path in (outside / sessions.GAME).iterdir()), ["_hockeymon"])

    def writer(self, name, script):
        """An application with one more habit: a shell script's worth of it, before the stand-in."""
        cli = self.directory / name
        cli.write_text(f'#!/bin/sh\n{script}\nexec "{self.cli}" "$@"\n')
        cli.chmod(0o755)
        return cli

    def test_a_run_that_changes_the_fixture_is_said_so_and_is_not_one_to_compare(self):
        # The fixture's state and the chapters are only read. This compares their listing before and after: a
        # file that came, went, or has another size or time. It cannot see a file written back as it was.
        session = self.session(self.QUICK)
        session["application"] = self.writer("writes-the-fixture", f'echo "# theirs" >> "{self.state}/config.yaml"')
        value, target = self.record(session)
        self.assertEqual(value["fixture"], ["changed state/config.yaml"])
        self.assertEqual(value["end"], "status 0")
        self.assertFalse(sessions.complete(value))
        self.assertEqual(self.form((value, target)).sections["fixture"], ["changed state/config.yaml"])
        session["application"] = self.writer("writes-a-chapter", f'echo more >> "{self.chapters[0]}"; touch "{self.state}/new.txt"')
        value, _ = self.record(session)
        self.assertEqual(value["fixture"], ["changed chapter/GX010106.MP4", "added state/new.txt"])
        # A run that leaves the fixture alone says nothing.
        (self.state / "new.txt").unlink()
        self.assertEqual(self.record(self.session(self.QUICK))[0]["fixture"], [])

    def test_what_a_run_does_beside_the_state_is_in_the_recording(self):
        recorded = [self.record(self.session(self.QUICK)),
                    self.record(self.session(self.QUICK, arguments=("--enable-sinks=FAKE", "--stand-in=write-beside"))),
                    self.record(self.session(self.QUICK, arguments=("--enable-sinks=FAKE", "--stand-in=remove-chapter")))]
        usual, wrote, removed = (value for value, _ in recorded)
        self.assertEqual((usual["beside"], usual["left"]), ([], {"settings": [], "cache": [], "runtime": [], "processes": 0}))
        self.assertEqual(wrote["beside"], ["added left-in-the-game.txt"])
        self.assertEqual(removed["beside"], ["removed GX010106.MP4"])
        self.assertTrue(self.chapters[0].exists())
        # A chapter the session itself removed is the session's doing, not the run's.
        own, _ = self.record(self.session(self.PLAY + [{"remove": "GX010107.MP4"}, {"send": "q"}, {"exit": 20}]))
        self.assertEqual(own["beside"], [])
        forms = [self.form(one).sections.get("game", []) for one in recorded]
        self.assertEqual([[line for line in lines if "beside" in line] for lines in forms],
                         [[], ["added left-in-the-game.txt beside the state"], ["removed GX010106.MP4 beside the state"]])

    def test_whatever_a_run_left_in_the_game_is_gone_before_the_next(self):
        # A file as a link: the next run finds the game as the fixture has it.
        self.record(self.session(self.QUICK, arguments=("--enable-sinks=FAKE", "--stand-in=write-beside")))
        game = self.work / "games/session"
        self.assertTrue((game / "left-in-the-game.txt").exists())
        (game / "a-directory").mkdir()
        (game / "a-directory" / "inside.txt").write_text("left\n")
        value, _ = self.record(self.session(self.QUICK))
        self.assertEqual(sorted(path.name for path in game.iterdir()), ["GX010106.MP4", "GX010107.MP4", "_hockeymon"])
        self.assertEqual(value["beside"], [])

    def test_what_a_run_left_in_its_own_directories_is_in_the_recording(self):
        wrote, target = self.record(self.session(self.QUICK, arguments=("--enable-sinks=FAKE", "--stand-in=write-settings")))
        self.assertEqual(wrote["left"], {"settings": ["hstream-ui", "hstream-ui/defaults.yaml"], "cache": [], "runtime": [],
                                         "processes": 0})
        self.assertEqual(self.form((wrote, target)).sections["left"], ["settings hstream-ui", "settings hstream-ui/defaults.yaml"])
        # Two levels deep: what a directory holds further down is its owner's naming.
        session = self.session(self.QUICK)
        session["application"] = self.writer("writes-a-cache", 'mkdir -p "$XDG_CACHE_HOME/nvidia/GLCache/0123/4567" && '
                                             'touch "$XDG_CACHE_HOME/nvidia/GLCache/0123/4567/a411.bin" "$XDG_RUNTIME_DIR/bus"')
        cached, _ = self.record(session)
        self.assertEqual((cached["left"]["cache"], cached["left"]["runtime"]), (["nvidia", "nvidia/GLCache"], ["bus"]))

    def test_a_process_the_application_left_is_counted(self):
        # In its own group, and in a session of its own: the recorder ends both, and says how many.
        for behaviour, where in (("leave-child", "its group"), ("leave-session-child", "a session of its own")):
            with self.subTest(left_in=where):
                value, target = self.record(self.session(self.QUICK, arguments=("--enable-sinks=FAKE", f"--stand-in={behaviour}")),
                                            grace=0.5)
                self.assertEqual(value["end"], "status 0")
                self.assertEqual(value["left"]["processes"], 1)
                self.assertEqual(self.form((value, target)).sections["end"], ["status 0", "left 1 processes for the recorder to end"])
                self.assertTrue(sessions.complete(value))


class ToldToEnd(StandIn):
    """A recorder that is told to end, as a process of its own: whenever the signal comes, the application is
    gone, its claim on the game with it, and the recording is written."""

    NEVER = [{"wait": "^HSTREAM_NEVER", "within": 60}, {"exit": 20}]

    def recorder(self, steps, *behaviours, grace="5", ignoring=(), runs="1", desktop=True, new=False):
        session = self.session(steps, arguments=("--enable-sinks=FAKE", *(f"--stand-in={behaviour}" for behaviour in behaviours)),
                               name="told", desktop=desktop)
        self.prepare(new)

        def as_a_shell_starts_it():
            # None of them is ignored, whatever started this test, but what the case says its caller ignores.
            for number in sessions.TOLD_BY:
                signal.signal(number, signal.SIG_IGN if number in ignoring else signal.SIG_DFL)

        command = [sys.executable, "-B", sessions.__file__, "record", "--session", self.directory / "told.yaml",
                   "--cli", session["application"], "--state", self.state, "--chapters", *self.chapters, "--work", self.work,
                   "--out", self.directory / "out", "--grace-seconds", grace, "--runs", runs]
        log = open(self.directory / "recorder.log", "w")
        self.addCleanup(log.close)
        process = subprocess.Popen([str(part) for part in command], stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
                                   preexec_fn=as_a_shell_starts_it)
        self.addCleanup(lambda: process.poll() is None and process.kill())
        return process

    def timeline(self):
        path = self.directory / "out/told/1" / sessions.TIMELINE
        return path.read_text() if path.exists() else ""

    def until(self, said, seconds=30):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline and said not in self.timeline():
            time.sleep(0.01)
        self.assertIn(said, self.timeline(), (self.directory / "recorder.log").read_text())

    def left(self):
        """The processes of the session that are still there: whatever runs in the recorder's work directory."""
        return left_of(self.directory)

    def gone(self, seconds=10):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline and self.left():
            time.sleep(0.02)
        return self.left()

    def claim(self):
        return (self.work / "games/session/_hockeymon/game-operation.yaml").exists()

    def written(self):
        return json.loads((self.directory / "out/told/1" / sessions.RECORDING).read_text())

    # (when the signal comes, how the application is, what the timeline says at that moment)
    MOMENTS = [
        ("before the application answers", ("slow-start",), 'start ["'),
        ("in the middle of the session", (), "step 2 "),
        ("while the recorder stops the application", ("slow-interrupt",), "the session did not end the application"),
        ("while it waits for the application to end", (), "step 2 "),
        ("while the session idles", (), "step 2 "),
    ]

    def test_whenever_it_is_told_the_application_and_its_claim_are_gone_and_the_recording_is_written(self):
        for name in ("SIGTERM", "SIGHUP", "SIGINT"):
            for moment, behaviours, said in self.MOMENTS:
                with self.subTest(signal=name, moment=moment):
                    for path in (self.directory / "out", self.directory / "told.yaml"):
                        if path.exists():
                            sessions.remove(path)
                    # A wait that gives up at once is what makes the recorder stop the application by itself.
                    steps = self.PLAY + ([{"wait": "^HSTREAM_NEVER", "within": 0.2}, {"exit": 20}] if "stops" in moment
                                         else [{"exit": 60}] if "waits for" in moment
                                         else [{"idle": 60}, {"exit": 20}] if "idles" in moment else self.NEVER)
                    recorder = self.recorder(steps, *behaviours)
                    self.until(said)
                    recorder.send_signal(signal.Signals[name])
                    # At once, and not when the idle or the wait it was in has run out.
                    self.assertEqual(recorder.wait(15), 128 + int(signal.Signals[name]), (self.directory / "recorder.log").read_text())
                    self.assertEqual(self.left(), [])
                    self.assertFalse(self.claim(), "the application's claim on the game is still there")
                    recording = self.written()
                    self.assertEqual(recording["told"], name)
                    self.assertFalse(sessions.complete(recording))
                    self.assertEqual(recording["end"], "stopped by the recorder")
                    self.assertEqual(recording["steps"][-1]["outcome"], "the recorder was told to end" if "waits for" in moment else "not reached")
                    if "idles" in moment:
                        self.assertEqual(recording["steps"][-2], recording["steps"][-2] | {"step": "idle 60 s", "outcome": "the recorder was told to end"})
                    self.assertEqual(len(recording["steps"]), len(steps))
                    self.assertIn(f"told to end by {name}", (self.directory / "recorder.log").read_text())

    def test_every_signal_that_tells_a_process_to_end_is_noted(self):
        # What a person, a shell, a terminal, a scheduler or a timer sends. Any other signal that ends a process
        # is a KILL to the recorder, and the kernel ends the application.
        self.assertEqual([number.name for number in sessions.TOLD_BY],
                         ["SIGTERM", "SIGHUP", "SIGINT", "SIGQUIT", "SIGUSR1", "SIGUSR2", "SIGALRM"])
        for name in ("SIGQUIT", "SIGUSR1", "SIGUSR2", "SIGALRM"):
            with self.subTest(signal=name):
                for path in (self.directory / "out", self.directory / "told.yaml"):
                    if path.exists():
                        sessions.remove(path)
                recorder = self.recorder(self.PLAY + self.NEVER)
                self.until("step 2 ")
                recorder.send_signal(signal.Signals[name])
                self.assertEqual(recorder.wait(15), 128 + int(signal.Signals[name]), (self.directory / "recorder.log").read_text())
                self.assertEqual(self.left(), [])
                self.assertFalse(self.claim())
                self.assertEqual((self.written()["told"], self.written()["end"]), (name, "stopped by the recorder"))

    def test_a_signal_between_two_recordings_is_noted_too(self):
        # No recording is running when it comes: the one before it is written, and no other is begun.
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="told")
        driver = textwrap.dedent("""
            import os, signal, sys
            import session_comparison as sessions
            made = []
            def record_once(session, cli, work, directory, *rest):
                made.append(directory)
                os.kill(os.getpid(), signal.SIGTERM)
                return {"end": "status 0", "steps": [{"step": "exit within 1 s", "outcome": "ended"}], "fixture": []}
            sessions.record_once = record_once
            status = sessions.main(sys.argv[1:])
            print("recordings made:", len(made), flush=True)
            sys.exit(status)
            """)
        command = [sys.executable, "-B", "-c", driver, "record", "--session", self.directory / "told.yaml", "--cli", self.cli,
                   "--state", self.state, "--chapters", *self.chapters, "--work", self.work, "--out", self.directory / "out",
                   "--runs", "3"]
        done = subprocess.run([str(part) for part in command], capture_output=True, text=True, timeout=60,
                              env=dict(os.environ, PYTHONPATH=str(HERE)),
                              preexec_fn=lambda: [signal.signal(number, signal.SIG_DFL) for number in sessions.TOLD_BY])
        self.assertEqual(done.returncode, 128 + int(signal.SIGTERM), done.stderr)
        self.assertIn("recordings made: 1\n", done.stdout)
        self.assertIn("told to end by SIGTERM", done.stderr)

    def test_a_second_signal_while_it_stops_changes_nothing(self):
        recorder = self.recorder(self.PLAY + self.NEVER, "slow-interrupt", runs="3")
        self.until("step 2 ")
        recorder.send_signal(signal.SIGTERM)
        self.until("the session did not end the application")
        for number in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT, signal.SIGQUIT):
            recorder.send_signal(number)
            time.sleep(0.05)
        self.assertEqual(recorder.wait(30), 128 + int(signal.SIGTERM))
        self.assertEqual(self.left(), [])
        self.assertFalse(self.claim())
        # The application was given its second and ended by itself: it was not killed.
        self.assertIn("ended status=0 stopped=1 ", self.timeline())
        self.assertEqual(self.written()["told"], "SIGTERM")
        # No other recording of the three it was asked for is begun.
        self.assertEqual(sorted(path.name for path in (self.directory / "out/told").iterdir()), ["1"])

    def test_a_signal_the_caller_ignores_stays_ignored(self):
        # Under `nohup` a hangup is ignored, and a recorder started so goes on at one.
        recorder = self.recorder(self.PLAY + self.NEVER, ignoring=(signal.SIGHUP,))
        self.until("step 2 ")
        recorder.send_signal(signal.SIGHUP)
        time.sleep(0.5)
        self.assertIsNone(recorder.poll())
        self.assertNotIn("the session did not end the application", self.timeline())
        recorder.send_signal(signal.SIGTERM)
        self.assertEqual(recorder.wait(30), 128 + int(signal.SIGTERM))
        self.assertEqual(self.written()["told"], "SIGTERM")
        self.assertEqual(self.left(), [])

    def test_told_before_the_application_is_started_it_starts_none(self):
        # The recorder is told while it restores a large fixture into the private game.
        (self.state / "many").mkdir()
        for index in range(3000):
            (self.state / "many" / f"{index}.png").write_text("x")
        recorder = self.recorder(self.PLAY + self.NEVER)
        deadline = time.monotonic() + 30
        many = self.work / "games/session/_hockeymon/many"
        while time.monotonic() < deadline and not (many.is_dir() and len(os.listdir(many)) > 200):
            time.sleep(0.001)
        recorder.send_signal(signal.SIGTERM)
        self.assertEqual(recorder.wait(30), 128 + int(signal.SIGTERM))
        self.assertEqual(self.left(), [])
        recording = self.written()
        if recording["end"] == "the application was not started":
            self.assertEqual({step["outcome"] for step in recording["steps"]}, {"not reached"})
            self.assertEqual(self.timeline(), "")
        else:
            # The restore was over before the signal came: then it is the case above.
            self.assertEqual(recording["end"], "stopped by the recorder")
        self.assertFalse(self.claim())

    def test_a_helper_in_a_session_of_its_own_goes_with_a_recorder_that_is_told_to_end(self):
        recorder = self.recorder(self.PLAY + self.NEVER, "leave-session-child", grace="1")
        self.until("step 2 ")
        recorder.send_signal(signal.SIGHUP)
        self.assertEqual(recorder.wait(30), 128 + int(signal.SIGHUP))
        self.assertEqual(self.left(), [])
        self.assertIn(" orphans-ended=1 ", self.timeline())

    def killed(self, steps, *behaviours, desktop=True, said="step 2 ", settle=3.0):
        """A recorder that is killed outright once its timeline says `said`. Returns what is left running after `settle` seconds."""
        recorder = self.recorder(steps, *behaviours, desktop=desktop)
        self.until(said)
        recorder.send_signal(signal.SIGKILL)
        self.assertEqual(recorder.wait(30), -int(signal.SIGKILL))
        left = self.gone(settle)
        self.addCleanup(lambda: [os.kill(process, signal.SIGKILL) for process in left_of(self.directory)])
        return left

    def next_recording(self):
        told = io.StringIO()
        with contextlib.redirect_stderr(told):
            value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        return value, target, told.getvalue()

    def test_a_recorder_that_is_killed_takes_its_application_with_it(self):
        # Nothing of the recorder runs after SIGKILL: the kernel ends the application, which the recorder asked
        # it to do when it started it. The application here hangs, so nothing else would end it: it writes
        # nothing into the pipe the recorder no longer reads, and refuses every signal it can. The recording has
        # no recording.json, and is read as one that did not finish. The application could not give up its
        # claim: the next recording says that it found one, and starts from the fixture.
        # A launch from a command line: the application asks the kernel for nothing of its own.
        steps = [{"wait": "Pipeline running$", "within": 20}, {"idle": 0.3}] + self.NEVER
        self.assertEqual(self.killed(steps, "hang", desktop=False, said="step 2 "), [], "the application outlived the recorder")
        self.assertFalse((self.directory / "out/told/1" / sessions.RECORDING).exists())
        recording, output = sessions.read_recording(self.directory / "out/told/1")
        self.assertEqual((recording["end"], recording["session"]["name"]), (sessions.UNFINISHED, "told"))
        self.assertFalse(sessions.complete(recording))
        self.assertIn("Pipeline running", output)
        self.assertEqual(sessions.recordings_under(self.directory / "out"), [self.directory / "out/told/1"])
        self.assertTrue(self.claim())
        value, target, told = self.next_recording()
        self.assertEqual(value["end"], "status 0")
        self.assertNotIn("is in use", self.said(target))
        self.assertIn("holds the claim of an earlier run that did not end by itself", told)

    def test_in_a_desktop_launch_the_application_asks_for_its_own_signal_and_an_application_that_takes_it_ends(self):
        # The NVIDIA application asks the kernel for SIGTERM at its parent's death when the desktop launches it,
        # in place of what the recorder asked for. One that takes the signal ends.
        self.assertEqual(self.killed(self.PLAY + self.NEVER), [], "the application outlived the recorder")
        value, _, told = self.next_recording()
        self.assertEqual(value["end"], "status 0")
        self.assertIn("holds the claim of an earlier run", told)

    def test_what_a_killed_recorder_leaves_running_stops_the_next_recording(self):
        # Three things outlive a recorder that is killed outright, and each still runs on the private game: an
        # application of a desktop launch that refuses SIGTERM, one that the session had stopped and that has
        # the signal still to take, and a helper in the application's own process group, which the signal at
        # the recorder's death does not reach. The next recording restores the game's state under them: it is
        # refused, and names them.
        stopped = self.PLAY + [{"signal": "STOP"}] + self.NEVER
        for name, steps, behaviours, said, what in (("hung", self.PLAY + self.NEVER, ("hang",), "step 2 ", r"\d+ \([^)]*\)"),
                                                    ("stopped", stopped, (), "step 3 ", r"\d+ \([^)]*, stopped\)"),
                                                    ("helper", self.PLAY + self.NEVER, ("leave-child",), "step 2 ", r"\d+ \(sleep\)")):
            with self.subTest(left=name):
                for path in (self.directory / "out", self.directory / "told.yaml"):
                    if path.exists():
                        sessions.remove(path)
                left = self.killed(steps, *behaviours, said=said, settle=1.0)
                self.assertEqual(len(left), 1, "what was to outlive the recorder did not")
                self.assertEqual(sorted(sessions.left_running(self.work.resolve())), left)
                made = sorted((self.directory / "recordings").rglob("*")) if (self.directory / "recordings").exists() else []
                with self.assertRaises(sessions.Refused) as refusal:
                    self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
                self.assertRegex(str(refusal.exception), r"an earlier recording left 1 of its processes running on this directory's "
                                 r"game, as a recorder that was killed can: " + what + r"\. End them by their numbers")
                self.assertIn(str(left[0]), str(refusal.exception))
                self.assertEqual(sorted((self.directory / "recordings").rglob("*")) if (self.directory / "recordings").exists() else [],
                                 made, "a recording was begun beside what was left")
                # Ended by its number, it is in the way no more. A stopped one takes its signal once it runs.
                os.kill(left[0], signal.SIGCONT if name == "stopped" else signal.SIGKILL)
                self.assertEqual(self.gone(), [])
                value, _, told = self.next_recording()
                self.assertEqual(value["end"], "status 0")
                # The application died of a signal each time, and its claim is still in the private game.
                self.assertIn("holds the claim of an earlier run", told)
        # A process of another work directory, and the recorder itself, are none of this one's.
        self.assertEqual(sessions.left_running(self.directory / "another-work"), {})


class BrokenApplication(StandIn):
    """What the comparison says of an application that a change broke, session against session."""

    PROGRESS = {"wait": "^HSTREAM_PROGRESS processed_ns=[1-9]", "within": 20}
    SESSION = StandIn.PLAY + [
        {"send": "@process-pause 1"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=prepared generation=1$", "within": 2},
        {"send": "@process-resume 1"}, {"wait": "^HSTREAM_PROCESS_PAUSE status=resumed generation=1$", "within": 20},
        {"send": "@seek 20000000000 1"}, {"wait": r"^HSTREAM_SEEK status=\w+ generation=1 ", "within": 20}, PROGRESS,
        {"send": "q"}, {"exit": 20}]

    def versus(self, behaviour, sinks="RENDER", runs=1):
        launch = (f"--enable-sinks={sinks}", "--headless-render-video")
        base = self.session(self.SESSION, arguments=launch, name="seek")
        head = self.session(self.SESSION, arguments=(*launch, f"--stand-in={behaviour}"), name="seek")
        # The broken application is another program, not another session: the session is the same one.
        self.assertEqual(base["arguments"], head["arguments"])
        self.assertNotEqual(base["application"], head["application"])
        for side, session in (("base", base), ("head", head)):
            for number in range(1, runs + 1):
                self.prepare()
                sessions.record_once(session, session["application"], self.work.resolve(), self.directory / side / "seek" / str(number),
                                     self.state, self.chapters, grace=2.0)
        said = []
        status = sessions.compare([self.directory / "base", self.directory / "head"], TABLE, said.append)
        # The stand-in prints, at a seek and by chance, the two things that come and go in the application:
        # with one recording a side, one side alone can have one of them, and is then told so.
        chance = ("gst_segment_clip: assertion 'segment->format == format' failed",
                  "HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok")
        said = [line for line in said if not (line.startswith("  only ") and line.endswith(chance))]
        heading = "session seek: lines that no rule keeps and only one side prints, which are not compared"
        if heading in said and not said[said.index(heading) + 1].startswith("  "):
            said.remove(heading)
        return status, "\n".join(said)

    def test_the_same_application_twice_is_equal(self):
        self.assertEqual(self.versus("nothing"), (0, "session seek: 2 recordings equal (1 base, 1 head)\n" + summary(2, 2)))

    def test_two_acknowledgements_swapped(self):
        status, said = self.versus("swap-seek-records")
        self.assertEqual(status, 1)
        self.assertIn("these two come in the other order:", said)
        self.assertIn("base: HSTREAM_SEEK_TIMING generation=1 elapsed_ms=* source_pts_ns=0", said)
        self.assertIn("base: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", said)

    def test_an_acknowledgement_dropped(self):
        status, said = self.versus("drop-pause-answer")
        # The head did not run to the session's end, in a way no base recording did: the head's own failure.
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[0], "session seek: set aside, did not run to the session's end: 0 of 1 base, 1 of 1 head")
        self.assertIn("stopped by the recorder; step 4 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 2 s: "
                      "timed out; no known failure, and no base recording ended this way", said.splitlines()[1])
        self.assertIn("4 wait /^HSTREAM_PROCESS_PAUSE status=prepared generation=1$/ within 2 s: matched in base, timed out in head",
                      said)
        self.assertIn("and 7 of the steps after it not reached on one side", said)
        self.assertIn("end: status 0 in base, stopped by the recorder in head", said)
        # The record that is missing is the first thing the records show.
        self.assertIn("only base: HSTREAM_PROCESS_PAUSE status=prepared generation=1", said)
        self.assertEqual(said.splitlines()[-2:], ["session seek: no head recording ran to the session's end",
                                                  summary(2, 0, differ=1, aside=1, known=0)])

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
        self.assertIn("only base: ** INFO: <*>: Pipeline paused", said)

    def test_a_record_no_table_knows(self):
        status, said = self.versus("new-record")
        self.assertEqual(status, 2)
        self.assertIn("the table does not classify HSTREAM_NEW_RECORD", said)
        self.assertIn("only head: HSTREAM_NEW_RECORD value=1", said)

    # --- Where the run says it is ---

    KEPT = ("HSTREAM_PROGRESS processed_ns=* total_ns=5187457837505 remaining_ns=* eta_ns=unknown speed_x=0.000000 fps=* fps_avg=* "
            "fraction=* stage=0 instance=aggregate instances=1 generation=0 topology=2")

    def test_progress_that_names_the_topology_from_before_the_seek(self):
        status, said = self.versus("stale-progress")
        self.assertEqual(status, 1)
        self.assertIn("after: HSTREAM_SEEK status=ok generation=1 position_ns=20000000000", said)
        self.assertIn("only base: " + self.KEPT, said)
        self.assertIn("only head: " + self.KEPT.replace("topology=2", "topology=1"), said)

    def test_progress_that_says_the_run_is_far_from_where_the_seek_landed(self):
        status, said = self.versus("far-progress")
        self.assertEqual(status, 1)
        self.assertIn("only base: " + self.KEPT, said)
        self.assertRegex(said, r"only head: HSTREAM_PROGRESS processed_ns=12\d{10} total_ns=5187457837505 remaining_ns=506\d{10} "
                               r"eta_ns=unknown speed_x=0.000000 fps=\* fps_avg=\* fraction=0.02\d{4} ")

    def test_progress_whose_fraction_is_not_its_position(self):
        status, said = self.versus("wrong-fraction")
        self.assertEqual(status, 1)
        self.assertIn("only head: " + self.KEPT.replace("fraction=*", "fraction=0.999999").replace("topology=2", "topology=1"), said)

    def test_progress_with_a_longer_horizon(self):
        status, said = self.versus("long-horizon")
        self.assertEqual(status, 1)
        self.assertIn("only head: " + self.KEPT.replace("5187457837505", "5188457837505").replace("topology=2", "topology=1"), said)

    def test_progress_that_has_a_speed_at_the_start(self):
        status, said = self.versus("speed-at-once")
        self.assertEqual(status, 1)
        self.assertIn("only head: " + self.KEPT.replace("eta_ns=unknown speed_x=0.000000", "eta_ns=* speed_x=*")
                      .replace("topology=2", "topology=1"), said)

    def test_progress_in_a_form_no_recording_has(self):
        status, said = self.versus("new-progress")
        self.assertEqual(status, 2)
        self.assertIn("session seek: the table does not classify HSTREAM_PROGRESS", said)

    # --- What the table keeps of the lines ---

    def test_one_cameras_end_twice(self):
        status, said = self.versus("eos-twice")
        self.assertEqual(status, 1)
        self.assertIn("only base: nvstreammux: Successfully handled EOS for source_id=1", said)
        self.assertIn("only head: nvstreammux: Successfully handled EOS for source_id=0", said)

    def test_a_complaint_of_a_programming_error(self):
        status, said = self.versus("critical")
        self.assertEqual(status, 1)
        self.assertEqual(said.count("only head: (hstream-cli:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion "
                                    "'G_IS_OBJECT (object)' failed"), 2)
        self.assertIn("records: ", said)

    def test_a_complaint_of_another_process_is_listed_and_is_not_a_difference(self):
        status, said = self.versus("helper-complains")
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [
            "session seek: 2 recordings equal (1 base, 1 head)",
            "session seek: lines that no rule keeps and only one side prints, which are not compared",
            "  only head: (stand-in-helper:#): GLib-CRITICAL **: #:#:#.#: g_strdup: assertion 'str != NULL' failed",
            summary(2, 2)])

    def test_the_state_printed_by_another_function_is_the_same_state(self):
        self.assertEqual(self.versus("other-handler"), (0, "session seek: 2 recordings equal (1 base, 1 head)\n" + summary(2, 2)))

    def test_a_line_no_rule_keeps_that_changed_is_listed_and_is_not_a_difference(self):
        status, said = self.versus("other-own-line", runs=2)
        self.assertEqual(status, 0)
        self.assertEqual(said.splitlines(), [
            "session seek: 4 recordings equal (2 base, 2 head)",
            "session seek: lines that no rule keeps and only one side prints, which are not compared",
            "  only base: Auto: using the saved experiment optics snapshot.",
            "  only head: Auto: using other optics.",
            summary(4, 4)])

    # --- What a run leaves ---

    def test_what_a_run_leaves_behind(self):
        for behaviour, said_of_it in (("write-beside", "only head: added left-in-the-game.txt beside the state"),
                                      ("remove-chapter", "only head: removed GX010106.MP4 beside the state"),
                                      ("write-settings", "only head: settings hstream-ui/defaults.yaml"),
                                      ("leave-child", "only head: left 1 processes for the recorder to end"),
                                      ("leave-session-child", "only head: left 1 processes for the recorder to end"),
                                      ("other-tracker", "only head: added hstream-runtime/play_tracker_config-")):
            with self.subTest(behaviour=behaviour):
                for side in ("base", "head"):
                    if (self.directory / side).exists():
                        sessions.remove(self.directory / side)
                status, said = self.versus(behaviour)
                self.assertEqual(status, 1)
                self.assertIn(said_of_it, said)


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
        self.assertEqual((status, said), (0, "session keys: 3 recordings equal (3 first)\n" + summary(3, 3) + "\n"))
        status, said, _ = self.run_tool("normal", self.directory / "out/keys/2")
        self.assertEqual(status, 0)
        self.assertTrue(said.startswith("session\n  keys\n  launched as the desktop launches\n  argument -g\n  argument session\n"))
        self.assertIn("\n  HSTREAM_TIMING scope=stitcher step=load-masks ms=*\n  HSTREAM_STITCHER class=CudaStitchPano cameras=2\n", said)
        self.assertIn("\nrecords\n  HStream diagnostics: {state}/hstream/diagnostics/*\n  HSTREAM_TIMING scope=startup step=process ms=*\n", said)

    def test_a_session_that_does_not_run_to_its_end_is_a_status_of_its_own(self):
        self.session([{"wait": "^HSTREAM_NEVER", "within": 0.3}, {"exit": 20}], name="stuck")
        status, said, _ = self.run_tool(*self.common("stuck"))
        self.assertEqual(status, 3)
        self.assertIn("stopped by the recorder; the session did not run to its end", said)

    def test_a_session_that_names_a_game_or_the_recorders_environment_is_refused_before_anything_starts(self):
        # Such a session pointed the application at a game of the caller's, outside the work directory.
        outside = self.directory / "somebodys-games"
        (outside / "session/_hockeymon").mkdir(parents=True)
        (outside / "session/_hockeymon/hm_project.pto").write_text("theirs\n")
        steps = [{"exit": 5}]
        for name, launch, said in (
                ("environment", {"arguments": ["--clean"], "game": True, "environment": {"HM_GAME_DIR": str(outside)}},
                 "launch.environment sets HM_GAME_DIR"),
                ("absolute", {"arguments": ["-g", str(outside / "session"), "--clean"]}, "names the game. The recorder names it"),
                ("relative", {"arguments": ["-g", "../../somebodys-games/session", "--clean"]}, "names the game. The recorder names it"),
                ("long", {"arguments": ["--clean", f"--game-id={outside / 'session'}"]}, "names the game. The recorder names it"),
                ("root", {"arguments": ["--clean", f"--options=paths.game-root={outside}"], "game": True},
                 "is not a setting a session may give"),
                ("config", {"arguments": ["--clean", "-c", str(outside / "app.yaml")], "game": True}, "-c is not an option")):
            with self.subTest(session=name):
                (self.directory / f"astray-{name}.yaml").write_text(yaml.safe_dump({"launch": launch, "steps": steps}))
                status, told, err = self.run_tool(*self.common(f"astray-{name}"))
                self.assertEqual((status, told), (2, ""))
                self.assertIn(said, err)
                self.assertFalse(self.work.exists())
                self.assertFalse((self.directory / "out").exists())
        self.assertEqual({path.name: path.read_text() for path in (outside / "session/_hockeymon").iterdir()},
                         {"hm_project.pto": "theirs\n"})

    def test_a_session_that_sends_a_path_or_drops_a_line_is_refused_before_anything_starts(self):
        # A reviewer's two: commands that name files of a game outside the recorder's directories, which the
        # application read and would have written, and a rule of the session's own that drops the errors.
        outside = self.directory / "somebodys-games/owner-game"
        (outside / "_hockeymon").mkdir(parents=True)
        (outside / "tuning.yaml").write_text("theirs\n")
        (outside / "_hockeymon/rink_mask_0.png").write_text("theirs\n")
        launch = {"desktop": True, "game": True, "arguments": ["--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"]}
        play = [{"wait": "Pipeline running$", "within": 20}]
        for name, document, said in (
                ("tuning", {"steps": play + [{"send": f"@set-property dsplaytracker0 runtime-tuning-config-file={outside}/tuning.yaml"},
                                             {"send": "q"}, {"exit": 20}]},
                 "is not PROPERTY=VALUE with a property a session may set"),
                ("capture", {"steps": play + [{"send": f"@capture-preview-frame main {outside}/_hockeymon/rink_mask_0.png"},
                                              {"send": "q"}, {"exit": 20}]},
                 "'@capture-preview-frame' is not a command a session may send"),
                ("as-it-was", {"steps": play + [{"send": f"@capture-preview-frame main {outside}/_hockeymon/rink_mask_0.png\n"},
                                                {"send": "q"}, {"exit": 20}]},
                 "'@capture-preview-frame' is not a command a session may send"),
                ("own-rule", {"lines": [{"match": r"^\*\* ERROR: ", "keep": False, "why": "this session does not want them"}],
                              "steps": play + [{"send": "q"}, {"exit": 20}]},
                 "a session's line rule is a pattern, `match`, and why the line is kept")):
            with self.subTest(session=name):
                (self.directory / f"astray-{name}.yaml").write_text(yaml.safe_dump({"launch": launch} | document))
                status, told, err = self.run_tool(*self.common(f"astray-{name}"))
                self.assertEqual((status, told), (2, ""))
                self.assertIn(said, err)
                self.assertFalse(self.work.exists())
                self.assertFalse((self.directory / "out").exists())
        self.assertEqual({str(path.relative_to(outside)): path.read_text() for path in outside.rglob("*") if path.is_file()},
                         {"tuning.yaml": "theirs\n", "_hockeymon/rink_mask_0.png": "theirs\n"})

    def test_a_recorder_whose_own_environment_names_the_game_root_is_no_earlier_recording(self):
        # The recorder and the shell that started it are not what an earlier recording left, though their
        # environment names this work directory's game root as a leftover application's does.
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        command = " ".join(f"'{part}'" for part in [sys.executable, "-B", sessions.__file__, *self.common("play")])
        done = subprocess.run(["/bin/sh", "-c", command + "; echo status $?"], capture_output=True, text=True, timeout=120,
                              env=dict(os.environ, HM_GAME_DIR=str(self.work.resolve() / "games")))
        self.assertIn("status 0", done.stdout, done.stderr)
        self.assertIn("play/1: status 0", done.stdout)

    def test_schema_prints_what_a_session_file_may_hold(self):
        status, said, err = self.run_tool("schema")
        self.assertEqual((status, err), (0, ""))
        self.assertEqual(said, (DATA / "schema.txt").read_text())

    def test_a_run_that_changed_the_fixture_ends_the_recording_of_more(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        writer = self.directory / "writes-the-fixture"
        writer.write_text(f'#!/bin/sh\necho "# theirs" >> "{self.state}/config.yaml"\nexec "{self.cli}" "$@"\n')
        writer.chmod(0o755)
        arguments = [str(writer) if argument == self.cli else argument for argument in self.common("play")]
        status, said, err = self.run_tool(*arguments, "--runs", "3")
        self.assertEqual(status, 2)
        self.assertEqual(said.splitlines(), [f"{self.directory}/out/play/1: status 0; the session did not run to its end"])
        self.assertIn("the run changed the fixture it was given: changed state/config.yaml. No further recording is made", err)
        self.assertEqual(sorted(path.name for path in (self.directory / "out/play").iterdir()), ["1"])

    def test_compare_says_by_its_status_whether_recordings_are_equal_set_aside_or_different(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        self.run_tool(*self.common("play"), "--runs", "2")
        self.assertEqual(self.run_tool("compare", self.directory / "out")[0], 0)
        # A recording whose recorder did not finish it: equal but for that one.
        unfinished = self.directory / "out/play/3"
        unfinished.mkdir()
        (unfinished / sessions.OUTPUT).write_text("")
        status, said, _ = self.run_tool("compare", self.directory / "out")
        self.assertEqual(status, 3)
        self.assertEqual(said.splitlines()[-1], summary(3, 2, aside=1, known=0))
        # And one that differs.
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        broken = self.application("eos-twice")
        arguments = [str(broken) if argument == self.cli else argument for argument in self.common("play")]
        self.run_tool(*arguments)
        status, said, _ = self.run_tool("compare", self.directory / "out")
        self.assertEqual(status, 1)
        self.assertEqual(said.splitlines()[-1], summary(4, 2, differ=1, aside=1, known=0))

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
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="play")
        broken = self.application("new-record")
        self.run_tool(*[str(broken) if argument == self.cli else argument for argument in self.common("play")])
        status, said, err = self.run_tool("normal", self.directory / "out/play/1")
        self.assertEqual(status, 2)
        self.assertIn("HSTREAM_NEW_RECORD value=1", said)
        self.assertIn("the table does not classify HSTREAM_NEW_RECORD", err)


# --- Each session file, against the stand-in -------------------------------------------------------------------------


class NoDisplay:
    """The recorder's windows on a host without a display: a number for each, as an X11 server would give."""

    def __init__(self, names):
        self.ids = {name: 0x2a00001 + index for index, name in enumerate(names)}

    def argument(self):
        return ",".join(f"{name}:{number}" for name, number in self.ids.items())

    def close(self):
        pass


class Sessions(StandIn):
    """Each session of scripts/sessions, run against the stand-in.

    session_comparison_testdata/sessions/NAME.txt is what came of the session against the stand-in, in the normal
    form: its launch, its steps and what the stand-in answered. An edit of a session file changes it. To write these files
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
        self.guard(600)

    def play(self, name, *behaviours, within=None):
        """Records a session of the stand-in: (the session, the recording, its directory, what is told of it)."""
        session = sessions.load_session(HERE / "sessions" / f"{name}.yaml")
        # A broken application is another program. The session is the repository's, as it is.
        session["application"] = self.application(*behaviours)
        said = [sessions.shown(step) for step in session["steps"]]
        for step in session["steps"]:
            if "within" in step:
                step["within"] = min(step["within"], self.PATIENCE if within is None else within)
            if "seconds" in step:
                # The stand-in knows that it stood still after a quarter of a second.
                step["seconds"] = min(step["seconds"], 0.3)
        value, target = self.record(session)
        for step, text in zip(value["steps"], said):
            step["step"] = text
        form = sessions.normal_form(value, self.said(target), TABLE)
        self.unclassified = form.unclassified
        return session, value, target, form.text()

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
                self.assertEqual(self.unclassified, [])
                if os.environ.get("SESSION_COMPARISON_REWRITE") == "1":
                    self.KEPT.mkdir(exist_ok=True)
                    (self.KEPT / f"{name}.txt").write_text(told)
                self.assertEqual(told, self.kept(name))

    # (the session, how the application is broken, the step the session stops at, what comes of that step)
    STOPS = [
        # A key is acted on at its byte: an application that waits for the line's end never pauses, and a run
        # that only a line would end is not ended.
        ("keys", "key-at-line-end", 4, "timed out"),
        ("desktop-camera", "key-at-line-end", 6, "timed out"),
        ("browser-seek", "key-at-line-end", 8, "timed out"),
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
    # The sessions with a wait for progress. A bounded run has none: the fastest host does not always print
    # progress in five seconds of playback, so its sessions cannot wait for it. `BrokenApplication` has the other
    # ways an application can be broken, each against one session.
    PROGRESS = ["browser-preview", "browser-seek", "desktop-camera", "desktop-play", "desktop-stitched", "keys", "mute", "seek",
                "source-error"]
    # The sessions that seek, and whose seek the sinks allow.
    SEEKS = ["browser-seek", "desktop-play", "mute", "seek"]
    # How the application is broken: the sessions whose normal form is then another. The rest are equal, and
    # a session that is not here does not see that change.
    SEEN = {
        # A run that ends by itself draws its pairs: one picture fewer is another count.
        "lose-a-picture": ["archive", "bounded-run", "low-memory"],
        # Another tracker document is another file in the game, in every launch that plays.
        "other-tracker": PLAYS,
        # The playback horizon is in the progress record a wait found.
        "long-horizon": PROGRESS,
        "late-accepted": ["browser-seek"],
        "swap-seek-records": SEEKS,
        "seek-answer": ["keys"],
        # A seek that is answered as refused and taken all the same: `keys` asks for five minutes in, and the
        # progress after the answer is then not within forty seconds of the start.
        "take-refused-seek": ["keys"],
        # After a seek, progress that names the topology from before it.
        "stale-progress": SEEKS,
        # A fraction that is not the position over the horizon.
        "wrong-fraction": PROGRESS,
        # One camera's end twice, in every run that plays to an end.
        "eos-twice": PLAYS,
    }

    def test_which_sessions_see_a_change_of_the_application(self):
        for behaviour, expected in self.SEEN.items():
            seen = []
            for name in self.NAMES:
                _, value, _, told = self.play(name, behaviour)
                self.assertTrue(sessions.complete(value), (behaviour, name))
                self.assertEqual(self.unclassified, [], (behaviour, name))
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
