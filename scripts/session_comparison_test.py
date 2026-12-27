#!/usr/bin/env python3
"""The session comparison on made-up and recorded output and against a stand-in application: no GPU, no hstream-cli.

docs/session-comparison.md describes the tool. The cases here are in groups: what a session file and the table
may say; what the normal form keeps of a recording; each rule of the table with a line it is for; where a
comparison says two recordings differ, which it sets aside and what its status is; the recordings of the real
application that are kept beside this test, with the two recordings that show why for everything the table lets
through; `keep`; and the recorder against session_comparison_testdata/stand_in_cli.py: what it gives the
application, how it ends it whatever tells the recorder to end, what a broken application comes to, and each
session file of scripts/sessions.

The cases that start a recorder, a guard or a sweep end processes, and run only where this test is in a process
namespace of its own; anywhere else they are skipped, and the test says so in a line. To run them all:

    bwrap --unshare-pid --dev-bind / / --proc /proc python3 scripts/session_comparison_test.py
"""
import ast
import contextlib
import copy
import errno
import inspect
import io
import json
import os
import pathlib
import re
import resource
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
import warnings

import yaml

import session_comparison as sessions

HERE = pathlib.Path(__file__).absolute().parent
DATA = HERE / "session_comparison_testdata"
TABLE = sessions.load_table()

# The recorder, its guard and a sweep end processes by lists the tool makes from `/proc`: the processes that
# hold a recording's mark, those of a group, the recorder's children. In a tool that a change has broken such a
# list can name any process of the account on the machine, the other tests of one `bazel test //...` among
# them. So the cases that start a recorder, a guard or a sweep run only where this test is in a process
# namespace of its own, where `/proc` holds the test and what it started and nothing else, and are skipped
# anywhere else with a line that says how to run them. The machine's first namespace is told by its number,
# which the kernel fixes.
FIRST_NAMESPACE = 0xEFFFFFFC


def own_namespace():
    """Whether this process is in a process namespace other than the machine's first, with that namespace's `/proc`."""
    try:
        return os.stat("/proc/self/ns/pid").st_ino != FIRST_NAMESPACE and os.readlink("/proc/self") == str(os.getpid())
    except OSError:
        return False


OWN_NAMESPACE = own_namespace()
IN_A_NAMESPACE = ("bwrap --unshare-pid --dev-bind / / --proc /proc python3 scripts/session_comparison_test.py, or, where an "
                  "account may make no namespace, sudo unshare --pid --fork --mount-proc sudo -u \"$USER\" python3 "
                  "scripts/session_comparison_test.py")
ELSEWHERE = ("this case ends processes by lists made from /proc, and runs only in a process namespace of its own: " + IN_A_NAMESPACE)
# Marks a class of cases that start a recorder, a guard or a sweep. A class that inherits from one is marked too.
contained = unittest.skipUnless(OWN_NAMESPACE, ELSEWHERE)


def marked_classes():
    """The names of this file's classes of cases that are marked `contained`, or inherit from one that is, and of
    all its classes of cases: (marked, all), each sorted. Read from the file, where the mark is written."""
    decorated = {node.name for node in ast.parse(pathlib.Path(__file__).read_text()).body if isinstance(node, ast.ClassDef)
                 and any(ast.unparse(decorator) == "contained" for decorator in node.decorator_list)}
    cases = {name: value for name, value in vars(sys.modules[__name__]).items()
             if isinstance(value, type) and issubclass(value, unittest.TestCase)}
    return sorted(name for name, value in cases.items() if any(base.__name__ in decorated for base in value.__mro__)), sorted(cases)


def setUpModule():  # pylint: disable=invalid-name
    if not OWN_NAMESPACE:
        print("session_comparison_test: not in a process namespace of its own, so the cases that start a recorder, a "
              f"guard or a sweep are skipped. To run them: {IN_A_NAMESPACE}", file=sys.stderr)


def recording(printed="", name="made-up", steps=(("exit within 60 s", "ended"),), end="status 0", **more):
    """A recording as `record` leaves it, from what a case wants to say about it."""
    value = {
        "format": sessions.FORMATS[-1],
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


class Raw:
    """Text put into a session file as it is: what a case wants to say in a way the file's language has not."""

    def __init__(self, text):
        self.text = text


def written(value, indent=0):
    """A value as a session file writes it: a mapping and a list in block style, a string in single quotes.

    A string with a sign that is not printable ASCII cannot be written in the file's language at all: it is
    written in double quotes with JSON's escapes, which the reader refuses for the escape or for the byte.
    """
    pad = "  " * indent
    if isinstance(value, Raw):
        return value.text
    if isinstance(value, dict):
        lines = []
        for key, member in value.items():
            name = key.text if isinstance(key, Raw) else str(key)
            if isinstance(member, (dict, list)) and member:
                lines.append(f"{pad}{name}:\n{written(member, indent + 1)}")
            else:
                lines.append(f"{pad}{name}: {written(member, indent + 1)}")
        return "\n".join(lines)
    if isinstance(value, list):
        if not value:
            return "[]"
        lines = []
        for member in value:
            if isinstance(member, dict) and member:
                lines.append(f"{pad}- {written(member, indent + 1).lstrip()}")
            elif isinstance(member, list) and member:
                lines.append(f"{pad}-\n{written(member, indent + 1)}")
            else:
                lines.append(f"{pad}- {written(member, indent + 1)}")
        return "\n".join(lines)
    if isinstance(value, bool):
        return "true" if value else "false"
    if value is None:
        return "null"
    if isinstance(value, (int, float)):
        return repr(value)
    if isinstance(value, dict):
        return "{}"
    if all(" " <= sign <= "~" for sign in value):
        return "'" + value.replace("'", "''") + "'"
    return json.dumps(value)


def unwritable(text):
    """Whether a string holds a sign the file's language has no way to write."""
    return not all(" " <= sign <= "~" for sign in text)


class Files(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def session(self, text):
        path = self.directory / "case.yaml"
        if isinstance(text, bytes):
            path.write_bytes(text)
        else:
            path.write_text(textwrap.dedent(text) if isinstance(text, str) else written(text) + "\n")
        return sessions.load_session(path)

    def refused(self, text, said):
        with self.assertRaises(sessions.Refused) as refusal:
            self.session(text)
        self.assertIn(said, str(refusal.exception))
        # A refusal is one line, and it says where: the line and the column, or how long the file is.
        self.assertNotIn("\n", str(refusal.exception))
        self.assertRegex(str(refusal.exception), r"case\.yaml: (line \d+, column \d+: |a session file is at most )")
        return str(refusal.exception)


LAUNCH = "launch:\n  arguments: []\n"
# A program that is not there. A case outside the classes that record gives the `record` command this one: the
# command reads its session file and starts nothing, whatever it makes of the file.
NOWHERE = "/nowhere/hstream-cli"


class SessionFile(Files):
    GOOD = """\
        description: A case.
        launch:
          desktop: true
          game: true
          arguments: ["--enable-sources=URI-MULTIPLE"]
          environment:
            HSTREAM_RENDER_AUDIO_MUTED: "1"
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
        self.assertEqual(session["environment"], {"HSTREAM_RENDER_AUDIO_MUTED": "1"})
        self.assertEqual([step["kind"] for step in session["steps"]],
                         ["wait", "send", "signal", "idle", "remove", "close", "exit"])
        self.assertEqual(len(session["sha256"]), 64)
        self.assertFalse(self.session(self.launch([]))["game"])
        self.refused("launch:\n  arguments: []\n  game: 1\nsteps:\n  - exit: 1\n", "launch.game is true or false")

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
        self.refused(LAUNCH + "steps:\n  - wait: 'x'\n  - exit: 1\n", "a deadline")

    def test_a_wait_is_a_pattern_that_compiles(self):
        self.refused(LAUNCH + "steps:\n  - wait: '('\n    within: 1\n  - exit: 1\n", "step 1")

    def test_a_session_ends_with_its_one_exit(self):
        self.refused(LAUNCH + "steps:\n  - send: q\n", "ends with its one exit")
        self.refused(LAUNCH + "steps:\n  - exit: 1\n  - exit: 1\n", "ends with its one exit")

    def test_an_unknown_step_or_key_is_refused(self):
        self.refused(LAUNCH + "steps:\n  - sleep: 1\n  - exit: 1\n", "a step is one of")
        self.refused(LAUNCH + "steps:\n  - exit: 1\ntimeout: 3\n", "unknown key timeout")
        self.refused("launch:\n  arguments: []\n  shell: true\nsteps:\n  - exit: 1\n", "unknown key shell")
        self.refused(LAUNCH + "steps:\n  - send: q\n    within: 3\n  - exit: 1\n", "unknown key within")
        # Many unknown keys are named by the first few of them.
        said = self.refused(LAUNCH + "steps:\n  - exit: 1\n" + "".join(f"k{number}: v\n" for number in range(50)),
                            "a session: unknown key k0, k1, k2, k3 and 46 more")
        self.assertLess(len(said), 200)
        # Four are all named, and nothing more is said to follow them.
        said = self.refused(LAUNCH + "steps:\n  - exit: 1\n" + "".join(f"k{number}: v\n" for number in range(4)),
                            "a session: unknown key k0, k1, k2, k3")
        self.assertTrue(said.endswith("unknown key k0, k1, k2, k3"), said)
        self.refused(LAUNCH + "steps:\n  - exit: 1\n" + "".join(f"k{number}: v\n" for number in range(5)),
                     "a session: unknown key k0, k1, k2, k3 and 1 more")

    def test_a_signal_is_one_the_desktop_sends(self):
        self.refused(LAUNCH + "steps:\n  - signal: KILL\n  - exit: 1\n", "signal is one of")

    def test_remove_names_a_chapter_and_no_path(self):
        self.refused(LAUNCH + "steps:\n  - remove: ../state\n  - exit: 1\n", "name of a chapter")

    def test_a_session_sets_only_the_environment_the_recorder_allows(self):
        # Where the game, the output, the settings, the caches and the home are is the recorder's to say: a
        # session that named one of these ran its application on a game outside the work directory.
        for name in ("HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HM_CONFIG_ROOT", "HOME", "PATH", "USER", "LOGNAME", "LANG",
                     "LC_ALL", "TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "XDG_DATA_HOME",
                     "HSTREAM_USER_CONFIG_SNAPSHOT", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR",
                     "HSTREAM_SCOREBOARD_BROWSER", "HSTREAM_UI_PARENT_PID", "ALSA_CONFIG_PATH", "DISPLAY", "XAUTHORITY",
                     "LD_LIBRARY_PATH", "LD_PRELOAD", "GST_PLUGIN_PATH", "GST_REGISTRY", "HSTREAM_GST_REGISTRY_DIR",
                     "HSTREAM_JOB_MANAGED_RUNTIME", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_WINDOWS",
                     "CUDA_CACHE_PATH", "CUDA_VISIBLE_DEVICES", "HSTREAM_ASSET_ROOTS", sessions.MARK, "ANOTHER_NAME"):
            with self.subTest(name=name):
                self.refused(self.launch([], f"  environment:\n    {name}: '1'\n"), f"launch.environment sets {name}")

    def test_the_environment_a_session_may_set_is_three_flags_by_name(self):
        # The list is held here by name: a fourth name is a change of what a session may do to its application.
        self.assertEqual(sorted(sessions.SESSION_ENVIRONMENT),
                         ["HSTREAM_RENDER_AUDIO_MUTED", "HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_UI_PREVIEW_RINK_MAP"])
        for name, good, bad in (("HSTREAM_RENDER_AUDIO_MUTED", ("0", "1"), ("2", "", "/somewhere", "yes", "01", " 1", "$X", "~")),
                                ("HSTREAM_UI_PREVIEW_OVERLAYS", ("", "players", "players,play,rink", ",".join(["rink"] * 8)),
                                 ("/somewhere", "players,", ",players", "a b", "Players", "../x", "$HOME", "x1", "a" * 17,
                                  ",".join(["rink"] * 9))),
                                ("HSTREAM_UI_PREVIEW_RINK_MAP", ("0", "1"), ("2", "", "/somewhere", "-1", "1.0"))):
            for value in good:
                with self.subTest(name=name, value=value):
                    session = self.session(self.launch([], f"  environment:\n    {name}: {written(value)}\n"))
                    self.assertEqual(session["environment"], {name: value})
            for value in bad:
                with self.subTest(name=name, value=value):
                    self.refused(self.launch([], f"  environment:\n    {name}: {written(value)}\n"),
                                 f"launch.environment gives {name} the value")

    def test_the_game_is_the_recorders_to_name_in_every_spelling(self):
        # Every way the applications' option tables take the game, and the forms that were tried: a relative
        # path out of the recorder's directory, an absolute one, and a clean of a game elsewhere.
        for arguments in (["-g", "../../Videos/real-game", "--clean"],
                          ["-g", "/somewhere/Videos/real-game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "-t", "1"],
                          ["--clean", "-g", "/somewhere/Videos/owner-game"],
                          ["-g", "session"], ["-g", "{game}"], ["-gsession"], ["-g=session"], ["-g"],
                          ["--game-id=session"], ["--game-id", "session"], ["--game-id"], ["--game=session"],
                          ["--clean", "--game-id=/somewhere/Videos/owner-game"]):
            with self.subTest(arguments=arguments):
                self.refused(self.launch(arguments), "names the game. The recorder names it")
        # What is refused is said whole, as it was written.
        self.refused(self.launch(["--game-id=session"]), "launch.arguments: --game-id=session names the game. The recorder names it")
        self.refused(self.launch(["--enable-sinks={game}"]), "launch.arguments: --enable-sinks={game} holds {game}. The recorder names the game")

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
                (["--options=telemetry.enabled"], "launch.arguments: --options=telemetry.enabled is not a setting a session may give"),
                (["--options=telemetry.enabled=0,paths.game-root=/somewhere"], "--options=telemetry.enabled takes 0 or 1"),
                (["--options=pipeline.sink4.webrtc-port=8080"], "takes the recorder's port, {port}"),
                (["--options=runtime.gpu_memory_profile=/somewhere"], "takes a memory profile"),
                (["--no-such-option"], "--no-such-option is not an option a session may give"),
                (["--stand-in=crash"], "is not an option a session may give"),
                (["session"], "session is not an option a session may give"),
                (["--enable-sources=URI"], "--enable-sources takes"),
                (["--enable-sinks=FILE"], "--enable-sinks takes one to four sinks of"),
                (["--enable-sinks=FAKE,/somewhere"], "--enable-sinks takes one to four sinks of"),
                (["--enable-sinks=FAKE,RENDER,WEBRTC,FAKE,RENDER"], "--enable-sinks takes one to four sinks of"),
                (["--start-time=/somewhere"], "--start-time takes a time"),
                (["--start-time=" + "1" * 8], "--start-time takes a time"),
                (["--start-time=1.2345"], "--start-time takes a time"),
                (["--start-time=007"], "--start-time takes a time"),
                (["--ui-preview-windows=program:77"], "takes the recorder's windows, {windows}"),
                (["--ui-preview-active=../x"], "--ui-preview-active takes a channel"),
                (["--ui-preview-active=overview"], "--ui-preview-active takes a channel"),
                (["--ui-preview-active=source128"], "--ui-preview-active takes a channel"),
                (["--web-preview-run-id=/somewhere"], "--web-preview-run-id takes a run's identifier"),
                (["--web-preview-run-id=5D0F2E0C-6A41-4A52-9D3B-0C1F8E7A9B10"], "--web-preview-run-id takes a run's identifier, in small letters"),
                (["-t", "soon"], "-t takes whole seconds"), (["-t", "0"], "-t takes whole seconds"),
                (["-t", "05"], "-t takes whole seconds"), (["-t", "1234567"], "-t takes whole seconds"),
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
        for one in ("--enable-sinks=FAKE", "--enable-sinks=WEBRTC", "--start-time=60", "--start-time=60.25", "--start-time=0",
                    "--start-time=1:02:03.5", "--ui-preview-active=none", "--ui-preview-active=source127"):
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
        # A digit of another script is a digit to a pattern that is not held to ASCII, and no number to the
        # application. A file cannot hold one at all, and the kinds are held to ASCII by themselves too.
        for text in ("٥", "٦٠", "１", "é"):
            with self.subTest(text=text):
                self.refused(self.launch(["-t", "5"]).replace('"5"', f'"{text}"'), "a byte that is not ASCII")
                self.refused(self.launch(["-t", text]), "an escape other than")
                for _, pattern in list(sessions.VALUED.values()) + list(sessions.SEPARATE.values()) + list(sessions.SETTINGS.values()):
                    self.assertFalse(sessions.of_kind(pattern, text))
        self.assertTrue(sessions.of_kind(r"\d", "5"))
        self.assertFalse(sessions.of_kind(r"\d", "٥"))
        self.assertFalse(sessions.of_kind(r"\d", 5))
        self.assertFalse(sessions.of_kind(r"\d", None))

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
        for kind, pattern in (list(sessions.VALUED.values()) + list(sessions.SEPARATE.values()) + list(sessions.SETTINGS.values())
                              + list(sessions.SESSION_ENVIRONMENT.values())):
            for path in ("/somewhere", "../x", "file:///x", "a/b", "~"):
                self.assertIsNone(re.fullmatch(pattern, path), f"{kind} takes {path}")
            # Every value has a longest length: no argument can outgrow a command line.
            for long in ("1" * 200, "a" * 200, "FAKE," * 60 + "FAKE", "1:" + "00:" * 60 + "00", "players," * 40 + "rink"):
                self.assertIsNone(re.fullmatch(pattern, long), f"{kind} takes {len(long)} characters")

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
        return {"launch": {"arguments": []}, "steps": list(steps) + [{"exit": 1}]} | more

    def test_a_step_that_changes_where_the_run_is_is_followed_by_its_answer_and_a_wait_for_progress(self):
        progress, key = self.PROGRESS, {"send": "q"}
        for seek, pattern in self.SEEKS:
            send, answer = {"send": seek}, {"wait": pattern, "within": 5}
            with self.subTest(seek=seek):
                self.assertEqual(sessions.answer_of(self.session(self.steps(send, answer, progress))["steps"][0]), pattern)
                self.session(self.steps(send, answer, progress, key))
                # The answer alone, or a wait for another record, is not where the run says it is.
                said = self.refused(self.steps(send, answer, key),
                                    "step 1 changes where the run is, and no wait for the next progress record")
                # The refusal is at the step that moved the run: the line it names is the file's first step.
                lines = (self.directory / "case.yaml").read_text().splitlines()
                at = int(re.search(r"case\.yaml: line (\d+), column 5: step 1 changes", said).group(1))
                self.assertEqual((lines[at - 2].strip(), lines[at - 1][:9]), ("steps:", "  - send:"))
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

    def test_a_value_sent_to_be_refused_is_followed_by_the_wait_for_the_refusal(self):
        # The mute takes 0 or 1. A session may send it 2, which the application refuses, and then says so itself:
        # the step after it is the wait for the refusal, in its one spelling.
        send, refusal = {"send": "@set-render-audio-muted 2"}, {"wait": "^runtime command failed: set-render-audio-muted", "within": 5}
        step = self.session(self.steps(send, refusal))["steps"][0]
        self.assertEqual((step["text"], step["refusal"]), ("@set-render-audio-muted 2\n", refusal["wait"]))
        said = "sends a value the application refuses, and the step after it is not the wait for the refusal"
        for after in ([], [{"send": "q"}], [{"wait": "^runtime command failed", "within": 5}], [{"idle": 1}, refusal],
                      [{"wait": refusal["wait"] + "|.", "within": 5}], [{"wait": " " + refusal["wait"], "within": 5}]):
            with self.subTest(after=after):
                self.refused(self.steps(send, *after), "step 1 " + said)
        self.refused(self.steps({"send": "q"}, send), "step 2 " + said)
        # The flag's own two values need no such wait, and no other value is one a session may send.
        for value in ("0", "1"):
            self.assertNotIn("refusal", self.session(self.steps({"send": "@set-render-audio-muted " + value}))["steps"][0])
        for value in ("3", "02", "-1", "true", "22"):
            self.refused(self.steps({"send": "@set-render-audio-muted " + value}, refusal), "muted is 0 or 1")
        self.assertEqual({name: command["refused"] for name, command in sessions.COMMANDS.items() if "refused" in command},
                         {"set-render-audio-muted": {"muted": ("2", "^runtime command failed: set-render-audio-muted")}})
        # The session of the repository that does this says so.
        mute = sessions.load_session(HERE / "sessions" / "mute.yaml")["steps"]
        self.assertEqual([step["text"] for step in mute if step.get("refusal")], ["@set-render-audio-muted 2\n"])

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
        self.refused(self.launch([], "  port: true\n"), "launch.port and {port} in an argument go together: the recorder makes a port for")
        self.refused(self.launch([port]), "launch.port and {port} in an argument go together")
        self.refused(self.launch([], "  windows: [program]\n"),
                     "launch.windows and {windows} in an argument go together: the recorder makes windows for")
        self.refused(self.launch([windows]), "launch.windows and {windows} in an argument go together")
        session = self.session(self.launch([port, windows], "  port: true\n  windows: [program, stitched]\n"))
        self.assertEqual((session["port"], session["windows"]), (True, ["program", "stitched"]))

    def test_a_sessions_own_line_rule_keeps_a_line_and_says_nothing_else(self):
        # What drops a line, takes a value out of one or lets one move is the table's to say, where the kept
        # recordings are asked for its evidence. A session's rule has a pattern and a reason.
        def lines(*rules):
            return {"launch": {"arguments": []}, "lines": list(rules), "steps": [{"exit": 1}]}

        good = {"match": "^nvidia$", "why": "the answer"}
        self.assertEqual(self.session(lines(good))["lines"], [good])
        self.assertEqual(self.session(lines(good, {"match": "^x{2,3}$", "why": "braces that are no kind"}))["lines"][1]["match"], "^x{2,3}$")
        for more in ({"keep": False}, {"keep": True}, {"lane": "x", "from": "a", "until": "b"}, {"from": "a"}, {"until": "a"},
                     {"past": "a"}, {"adjacent_in_any_order": True}, {"when": "x"}, {"measured": "x"}, {"anything": 1}):
            with self.subTest(more=more):
                self.refused(lines(good | more), "line rule 1: a session's line rule is a pattern, `match`, and why the line is kept")
        for less in ({"match": "^nvidia$"}, {"why": "the answer"}, {"match": "", "why": "x"}, {"match": "x", "why": ""}):
            with self.subTest(less=less):
                self.refused(lines(less), "a session's line rule is a pattern, `match`, and why the line is kept")
        self.refused(lines({"match": 7, "why": "x"}), "line rule 1: match is a string, and '7' written plain is a number")
        self.refused(lines({"match": "x", "why": 7}), "line rule 1: why is a string, and '7' written plain is a number")
        self.refused(lines({"match": "x", "why": True}), "line rule 1: why is a string")
        for kind in sessions.KINDS:
            self.refused(lines({"match": "^x {" + kind + "}$", "why": "x"}), "is taken out of the line, which only the table")
        # A name in braces that is no kind is one the comparison could not apply: it is refused where it is read.
        for name in ("port", "windows", "foo_bar", "game"):
            self.refused(lines(good, {"match": "^listening on {" + name + "}$", "why": "x"}),
                         f"line rule 2: {{{name}}} is not a kind of value a line rule may take out")
        self.refused(lines({"match": "(", "why": "x"}), "line rule 1")
        self.refused(lines("^nvidia$"), "line rule 1: a session's line rule is a pattern")
        self.refused({"launch": {"arguments": []}, "lines": {"match": "x"}, "steps": [{"exit": 1}]}, "lines is a list in block style")
        self.refused(LAUNCH + "lines: []\nsteps:\n  - exit: 1\n", "lines is a list in block style")
        # Every session of the repository that has rules of its own has them in this form.
        own = {path.stem: sessions.load_session(path)["lines"] for path in (HERE / "sessions").glob("*.yaml")}
        self.assertEqual(sorted(name for name, rules in own.items() if rules), ["backend", "runtime-info", "version"])
        for rules in own.values():
            for rule in rules:
                self.assertEqual(sorted(rule), ["match", "why"])
        # What a recording says of its session's rules is held to the same, when the recording is read.
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.session_lines([good, {"match": "{port}", "why": "x"}], "a recording")
        self.assertIn("a recording: line rule 2: {port} is not a kind", str(refusal.exception))
        with self.assertRaises(sessions.Refused):
            sessions.session_lines([good] * 33, "a recording")
        self.assertEqual(sessions.session_lines([good] * 32, "a recording"), [good] * 32)
        with self.assertRaises(sessions.Refused):
            sessions.session_lines("x", "a recording")

    def test_a_send_is_one_key_or_one_command_of_the_list(self):
        for key in sessions.KEYS:
            self.assertEqual(self.session(self.steps({"send": key}))["steps"][0], {"kind": "send", "key": key, "text": key})
        # Each command of the list in its one spelling: what is written is that text and a line end.
        good = ["@process-pause 1", "@process-resume 1", "@reset-progress-rate 1",
                "@set-render-audio-muted 1", "@set-preview-active stitched 3", "@set-preview-active none 5",
                "@set-preview-active source0 4", "@set-preview-overlays 1 1 0 1",
                "@set-player-drawing 1 0", "@set-player-drawing 2 31", "@inspect-pipeline 9 -1 2", "@inspect-pipeline 9 0 1",
                "@set-property playcropper0 exposure=0.1",
                "@set-property nosuch0 exposure=-1", "@set-property playcropper0 scoreboard-position=upper-center",
                "@set-property dsplaytracker0 fixed-edge-rotation-angle=12.5",
                "@preview-route " + self.REQUEST.replace('"7"', '"route-1"') + ',"operation":"2","channel":"stitched"}',
                "@preview-overlays " + self.REQUEST.replace('"7"', '"overlay-1"') + ',"generation":"1","players":true,"play":false,"rink":true}',
                "@preview-overlays-query " + self.REQUEST.replace('"7"', '"query-1"') + "}"]
        for text in good:
            with self.subTest(send=text):
                step = self.session(self.steps({"send": text}))["steps"][0]
                self.assertEqual(step["text"], text + "\n")
                self.assertEqual(sessions.shown(step), "send " + json.dumps(text + "\n"))
        # The three that change where the run is are read with their waits, in the case above.
        self.assertEqual({text.split()[0][1:] for text in good} | {"seek", "seek-relative", "preview-seek"}, set(sessions.COMMANDS))
        # Every spelling a seek was once sent in, each read then without a wait for progress: a blank
        # or a tab after the `@`, a key or a line end before it, a line end after it, another command before
        # it in one send, and the command in two sends. A line end, a tab or any other sign that is not
        # printable ASCII cannot be written in a session file at all.
        seek = "@seek 20000000000 1"
        for text in ("seek 20000000000 1", "p" + seek, "\n" + seek, "pq", "q\n", "x", " ", "\n", "P", " " + seek, "c", "z", "0", "\x03"):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}),
                             "an escape other than" if unwritable(text) else f"`@NAME ARGUMENT...`, and {text!r} is neither")
        for text in ("@ seek 20000000000 1", "@\tseek 20000000000 1", "p" + seek, "\n" + seek, seek + "\n", seek + "\r",
                     "@set-render-audio-muted 1\n" + seek, "@seek 20000000000", " 1", "@seek", "@", seek + " ", " " + seek,
                     "@seek  20000000000 1", "@seek\t20000000000 1", "@seek 20000000000\t1", "@SEEK 20000000000 1",
                     "seek 20000000000 1", "@seek 20000000000 1 1", "@seek 2e10 1", "@seek +20000000000 1",
                     "@seek 20000000000 -1", "@seek ٢ 1", "@seek {port} 1", "@seek-relative 1.5 2", "pq", "q\n",
                     "x", "", " ", "\n", "P", "@seek 020000000000 1", "@seek 20000000000 0", "@seek 20000000000 01",
                     "@seek 1234567890123456789 1", "@seek-relative 0 2", "@seek-relative -0 2", "@seek-relative 05 2",
                     "@process-pause 0", "@process-resume 00", "@reset-progress-rate 0", "@set-preview-active a 1",
                     "@set-preview-active overview 1", "@set-preview-active source128 1", "@set-preview-active source01 1",
                     "@set-preview-active stitched 0", "@set-preview-overlays 0 1 1 1", "@set-preview-overlays 1 2 0 0",
                     "@set-preview-overlays 1 1 1 7", "@set-player-drawing 0 1", "@set-player-drawing 1 32",
                     "@set-player-drawing 1 07", "@inspect-pipeline 0 0 1", "@inspect-pipeline 9 0 0", "@inspect-pipeline 9 -0 1",
                     "@inspect-pipeline 9 00 1", "@inspect-pipeline 9 1234567890 1"):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), "an escape other than" if unwritable(text) else "step 1: ")
        for other, said in ((7, "step 1: send takes one key of"), (None, "step 1: send takes one key of"),
                            (True, "step 1: send takes one key of"), (["q"], "a mapping or a list inside a step's"),
                            ({"key": "q"}, "a mapping or a list inside a step's")):
            with self.subTest(send=other):
                self.refused(self.steps({"send": other}), said)

    def test_no_command_takes_a_path_or_free_text(self):
        # The two commands of the application's that take a path, as they were once sent, and the rest of its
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
                ("@set-tone-controls 1 0.1 0.1 0.1", "'@set-tone-controls' is not a command"),
                ("@query-tone-controls 1", "'@query-tone-controls' is not a command"),
                ("@scoreboard-presented 1 2 3 4", "'@scoreboard-presented' is not a command"),
                ("@shell id", "'@shell' is not a command"), ("@seekx 1 1", "'@seekx' is not a command"),
                ("@quit", "'@quit' is not a command")):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), said)
        # Each argument of each command, in turn, as something that is not of its kind: a path, a home, a
        # variable, a command of a shell, a blank, a quote.
        samples = {"position": "1", "delta": "-1", "generation": "1", "flag": "1", "layers": "1", "stage": "0",
                   "channel": "stitched", "element": "playcropper0", "assignment": "exposure=0.1"}
        strays = ("/somewhere/x", "../x", "..", "a/b", "~", "~/x", "file:///x", "x.yaml", "", "a b", "{port}", "{windows}", "$HOME",
                  "${HOME}", "$(id)", "`id`", "-", "1;2", "a|b", "a&b", "a>b", "a<b", "a'b", 'a"b', "a\\b")
        self.assertEqual(set(samples), set(sessions.ARGUMENT_KINDS))
        for name, command in sessions.COMMANDS.items():
            for index, (argument, kind) in enumerate(command.get("arguments", ())):
                for stray in strays:
                    words = [samples[of] for _, of in command["arguments"]]
                    words[index] = stray
                    with self.subTest(command=name, argument=argument, stray=stray):
                        self.refused(self.steps({"send": " ".join(["@" + name] + words)}), f"step 1: @{name}")
        for name, (what, pattern) in sessions.PROPERTIES.items():
            for stray in strays + ("true", "upper", "1e3", "0x10", ".5", "1.", "+1", "01", "1234567890", "1.1234567890", "nan", "inf", "--1"):
                with self.subTest(property=name, stray=stray):
                    self.refused(self.steps({"send": f"@set-property playcropper0 {name}={stray}"}), "step 1: @set-property")
        # What is said names the argument and its kind in words.
        self.refused(self.steps({"send": "@set-property playcropper0 exposure=/x"}), "exposure takes a decimal number, and '/x' is not that")
        self.refused(self.steps({"send": "@set-preview-active ../x 3"}),
                     "channel is a channel: program, stitched, none, or source and a number below 128, and '../x' is not that")
        self.refused(self.steps({"send": "@inspect-pipeline 9 x 1"}), "stage is a whole number, with a minus sign or without, and 'x' is not that")
        self.refused(self.steps({"send": "@seek 5 0"}), "generation is a whole number above 0, and '0' is not that")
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
                # A value of another kind, each as the application would refuse it too.
                (request(channel="/somewhere/x"), "channel is a channel"), (request(channel="../x"), "channel is a channel"),
                (request(channel=["stitched"]), "channel is a channel"), (request(channel={"a": 1}), "channel is a channel"),
                (request(channel="Program"), "channel is a channel"), (request(channel="source128"), "channel is a channel"),
                (request(run="/somewhere/x"), "run is a run's identifier"), (request(run=7), "run is a run's identifier"),
                (request(run=self.RUN.upper()), "run is a run's identifier, in small letters"),
                (request(version=2), "@preview-route: version is the number 1, and 2 is not that"), (request(version="1"), "version is the number 1"),
                (request(version=True), "version is the number 1"), (request(version=1.0), "version is the number 1"),
                (request(stage="0"), "stage is a whole number"), (request(stage=0.5), "stage is a whole number"),
                (request(stage=False), "stage is a whole number"), (request(stage=None), "stage is a whole number"),
                (request(stage=1234567890), "stage is a whole number"),
                (request(topology=1), "topology is a whole number above 0 as a string"),
                (request(topology="x"), "topology is a whole number above 0 as a string"),
                (request(topology="0"), "topology is a whole number above 0 as a string"),
                (request(topology="01"), "topology is a whole number above 0 as a string"),
                (request(requestId="a b"), "requestId is a request's name"), (request(requestId="../x"), "requestId is a request's name"),
                (request(requestId="a" * 33), "requestId is a request's name"),
                (request(operation="-2"), "operation is a whole number above 0 as a string"),
                (request(operation="0"), "operation is a whole number above 0 as a string")):
            with self.subTest(send=text):
                self.refused(self.steps({"send": text}), said)
        overlays = "@preview-overlays " + self.REQUEST + ',"generation":"1","players":true,"play":false,"rink":true}'
        for value in ("1", '"true"', "null", "0"):
            self.refused(self.steps({"send": overlays.replace('"players":true', '"players":' + value)}), "players is true or false")
        # A seek's request is a number, as the application takes it, and its position may be 0: a name there
        # would be read here and never answered.
        seek, answer = self.SEEKS[2]
        for change, said in ((('"requestId":"7"', '"requestId":"seek-A"'), "requestId is a whole number above 0 as a string"),
                             (('"requestId":"7"', '"requestId":"07"'), "requestId is a whole number above 0 as a string"),
                             (('"requestId":"7"', '"requestId":"0"'), "requestId is a whole number above 0 as a string"),
                             (('"positionNs":"20000000000"', '"positionNs":"020"'), "positionNs is a whole number, 0 or above, as a string"),
                             (('"positionNs":"20000000000"', '"positionNs":"-5"'), "positionNs is a whole number, 0 or above, as a string"),
                             ((self.RUN, self.RUN.upper()), "run is a run's identifier, in small letters")):
            with self.subTest(change=change):
                self.refused(self.steps({"send": seek.replace(*change)}, {"wait": answer, "within": 5}, self.PROGRESS), said)
        self.session(self.steps({"send": seek.replace('"positionNs":"20000000000"', '"positionNs":"0"')},
                                {"wait": answer, "within": 5}, self.PROGRESS))

    # What stands for a text that is not of a place's kind, in every place of a session file that holds one: a
    # path, a way out of a directory, a home, a variable and a command of a shell, a blank, a line end, a tab, a
    # control character, a digit that is not ASCII's, and nothing.
    STRAYS = ("/somewhere/x", "../x", "..", "a/b", "~", "~/x", "$HOME", "${HOME}", "$(id)", "`id`", "a b", "a\nb", "a\rb", "a\tb",
              "a\x00b", "\x1b[0m", "١", "７", "")

    def test_no_place_of_a_session_file_takes_a_path_or_a_stray_text(self):
        # Each field of each request of the browser's.
        samples = {"version": 1, "stage": 0, "run": self.RUN, "digits": "1", "position": "0", "request": "a",
                   "channel": "stitched", "boolean": True}
        self.assertEqual(set(samples), set(sessions.FIELD_KINDS))
        places = 0
        for name, command in sessions.COMMANDS.items():
            for field, _ in command.get("fields", ()):
                values = {of: samples[kind] for of, kind in command["fields"]}
                good = {"send": f"@{name} " + json.dumps(values, separators=(",", ":"))}
                # The request with a value of each field's kind is read.
                if "answer" in command:
                    self.session(self.steps(good, {"wait": command["answer"].replace("{requestId}", "1"), "within": 5}, self.PROGRESS))
                else:
                    self.session(self.steps(good))
                places += 1
                for stray in self.STRAYS + (["x"], {"a": 1}, None, 1.5):
                    send = f"@{name} " + json.dumps(values | {field: stray}, separators=(",", ":"), ensure_ascii=False)
                    with self.subTest(command=name, field=field, stray=stray):
                        self.refused(self.steps({"send": send}), "")
        self.assertEqual(places, 27)
        # Each value of the launch: an option's, a setting's, the time limit's, an environment variable's, a window's.
        for option, (_, pattern) in sessions.VALUED.items():
            for stray in self.STRAYS:
                with self.subTest(option=option, stray=stray):
                    self.refused({"launch": {"arguments": [f"{option}={stray}"]}, "steps": [{"exit": 1}]}, "")
        for setting in sessions.SETTINGS:
            for stray in self.STRAYS:
                with self.subTest(setting=setting, stray=stray):
                    self.refused({"launch": {"arguments": [f"--options={setting}={stray}"]}, "steps": [{"exit": 1}]}, "")
        for stray in self.STRAYS:
            with self.subTest(stray=stray):
                self.refused({"launch": {"arguments": ["-t", stray]}, "steps": [{"exit": 1}]}, "")
                self.refused({"launch": {"arguments": [stray]}, "steps": [{"exit": 1}]}, "")
                self.refused({"launch": {"arguments": [], "windows": [stray]}, "steps": [{"exit": 1}]}, "")
                self.refused({"launch": {"arguments": [], "environment": {stray or "X": "1"}}, "steps": [{"exit": 1}]}, "")
                for variable in sessions.SESSION_ENVIRONMENT:
                    if not (stray == "" and variable == "HSTREAM_UI_PREVIEW_OVERLAYS"):
                        self.refused({"launch": {"arguments": [], "environment": {variable: stray}}, "steps": [{"exit": 1}]}, "")
                # And each step that names something: a signal, a chapter, what is closed.
                for kind in ("signal", "remove", "close"):
                    if stray:
                        self.refused({"launch": {"arguments": []}, "steps": [{kind: stray}, {"exit": 1}]}, "")

    def test_a_session_has_a_launch_and_a_rule_of_its_own_is_a_mapping(self):
        self.refused("steps:\n  - exit: 1\n", "line 1, column 1: a session has a launch")
        self.refused("description: A case.\nsteps:\n  - exit: 1\n", "a session has a launch")
        # A rule of a recording's, which a hand can write in any shape, is held to the same.
        for entry in (5, None, "match", ["match", "why"]):
            with self.subTest(entry=entry):
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.session_line(entry, "here")
                self.assertEqual(str(refusal.exception), "here: a rule is a mapping")
        self.assertEqual(sessions.session_line({"match": "^x", "why": "y"}, "here"), {"match": "^x", "why": "y"})

    def test_a_value_a_refusal_shows_is_clipped_at_sixty_characters(self):
        self.assertEqual(sessions.clipped("x" * 58), "'" + "x" * 58 + "'")
        self.assertEqual(sessions.clipped("x" * 59), "'" + "x" * 59 + "...")
        self.assertEqual(sessions.clipped("x" * 500, 10), "'xxxxxxxxx...")
        self.assertEqual(sessions.clipped(5), "5")
        said = self.refused(LAUNCH.replace("[]", "[--start-time=" + "9" * 300 + "]") + "steps:\n  - exit: 1\n", "--start-time takes")
        self.assertIn("and '" + "9" * 59 + "... is not that", said)
        self.assertNotIn("9" * 60, said)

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
        self.assertEqual(sorted(sessions.ARGUMENT_KINDS), ["assignment", "channel", "delta", "element", "flag", "generation",
                                                           "layers", "position", "stage"])
        self.assertEqual(sorted(sessions.FIELD_KINDS), ["boolean", "channel", "digits", "position", "request", "run", "stage", "version"])
        self.assertEqual(sessions.ENDS_THE_RUN, ('send "q"', "signal INT", "signal TERM"))
        patterns = ([pattern for _, pattern in sessions.ARGUMENT_KINDS.values() if pattern]
                    + [pattern for _, pattern in sessions.PROPERTIES.values()]
                    + [pattern for _, _, pattern in sessions.FIELD_KINDS.values() if pattern])
        self.assertEqual(len(patterns), 28)
        for pattern in patterns:
            for path in ("/somewhere", "../x", "file:///x", "a/b", "~", "x.yaml", "a b", "", "١"):
                self.assertFalse(sessions.of_kind(pattern, path), f"{pattern} takes {path!r}")
            # Whole, and to its end: a line end after a value is no part of it. And none takes a value of any length.
            self.assertFalse(any(sessions.of_kind(pattern, good + "\n") for good in ("1", "x", "upper-left")))
            self.assertFalse(any(sessions.of_kind(pattern, long) for long in ("1" * 70, "a" * 70, "-" + "1" * 70, "1." + "1" * 70)))
        # A number is written in one way: no leading zero, and no sign it does not need.
        for kind in ("position", "delta", "generation", "layers", "stage"):
            for other in ("01", "+1", "1.0", " 1", "1 ", "0x1", "1e3", "1_0"):
                self.assertFalse(sessions.of_kind(sessions.ARGUMENT_KINDS[kind][1], other), f"{kind} takes {other!r}")
        # Each kind takes what the application takes for it and its sessions send, at the ends of its range.
        for kind, good, bad in (("position", ("0", "1", "999999999999999999"), ("1" * 19, "-1")),
                                ("delta", ("1", "-1", "-999999999999999999"), ("0", "-0", "1" * 19)),
                                ("generation", ("1", "999999999999999999"), ("0", "1" * 19)),
                                ("flag", ("0", "1"), ("2", "00", "true")), ("layers", ("0", "9", "10", "29", "31"), ("32", "00", "100")),
                                ("stage", ("0", "-1", "999999999", "-999999999"), ("-0", "1234567890")),
                                ("channel", ("program", "stitched", "none", "source0", "source9", "source10", "source99", "source127"),
                                 ("source", "source128", "source00", "source1000", "Program", "nones")),
                                ("element", ("a", "playcropper0", "program_gpu_preview_sink", "a" * 64), ("a" * 65, "0x", "_x", "A"))):
            for value in good:
                self.assertTrue(sessions.of_kind(sessions.ARGUMENT_KINDS[kind][1], value), f"{kind} does not take {value!r}")
            for value in bad:
                self.assertFalse(sessions.of_kind(sessions.ARGUMENT_KINDS[kind][1], value), f"{kind} takes {value!r}")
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
        # Seconds are written in one way: decimal digits, and a point with up to three more. Whatever else YAML
        # reads as a number is not that: an octal, a hexadecimal or a binary one, sixties, an underscore, a sign,
        # an exponent, a point without digits on both sides.
        other = [Raw(text) for text in ("0300", "0o300", "0x12C", "0b100101100", "5:00", "1:00:00", "3_00", "+300", "3e2", "3.0e2",
                                        "300.", ".5", "1__0", "0_0", "00.5", "1.2345", "12345", ".inf", "-.inf", ".nan", "0.0", "-0.0",
                                        "!!int 5", "!!float 5", "~", "yes")]
        for step, said in (("wait", "a deadline in seconds"), ("idle", "idle takes seconds, at most 60"),
                           ("exit", "exit takes the seconds")):
            for value in [0, -1, True, False, "5", None, float("inf"), float("nan"), 3601 if step != "idle" else 60.5] + other:
                with self.subTest(step=step, value=value.text if isinstance(value, Raw) else value):
                    if step == "wait":
                        steps = [{"wait": "x", "within": value}, {"exit": 1}]
                    elif step == "idle":
                        steps = [{"idle": value}, {"exit": 1}]
                    else:
                        steps = [{"exit": value}]
                    self.refused({"launch": {"arguments": []}, "steps": steps},
                                 "a tag" if isinstance(value, Raw) and value.text.startswith("!!") else said)
        session = self.session({"launch": {"arguments": []}, "steps": [{"wait": "x", "within": 3600}, {"idle": 60}, {"idle": 0.5},
                                                                     {"wait": "x", "within": 0.001}, {"idle": Raw("60.0")},
                                                                     {"wait": "x", "within": Raw("59.5")}, {"exit": Raw("3600.000")}]})
        self.assertEqual([step.get("within", step.get("seconds")) for step in session["steps"]], [3600, 60, 0.5, 0.001, 60, 59.5, 3600])
        self.refused(self.steps({"wait": "", "within": 5}), "a wait is a pattern")
        self.refused(self.steps({"wait": 7, "within": 5}), "a wait is a pattern")
        self.refused(self.steps({"wait": "x" * 501, "within": 5}), "a wait is a pattern of at most 500 characters")
        self.session(self.steps({"wait": "x" * 500, "within": 5}))

    def test_the_input_is_closed_once_and_a_chapter_removed_once(self):
        close, remove, key = {"close": "stdin"}, {"remove": "GX010106.MP4"}, {"send": "q"}
        self.session(self.steps(key, close, remove, {"remove": "GX020106.MP4"}))
        self.refused(self.steps(close, key), "step 2 sends to the application's input, which step 1 has closed")
        self.refused(self.steps(close, {"idle": 1}, {"send": "@reset-progress-rate 1"}), "step 3 sends to the application's input")
        self.refused(self.steps(close, close), "step 2 closes the application's input, which step 1 has closed")
        self.refused(self.steps(remove, key, remove), "step 3 removes GX010106.MP4, which step 1 has removed")
        for other in ("stdout", "stderr", "STDIN", "stdin ", " stdin", "", "/dev/stdin", "0", True, None, 0):
            with self.subTest(close=other):
                self.refused(self.steps({"close": other}), "close takes stdin")
        # A chapter is a file's name: letters, digits, a dot, a dash, an underscore. No path, no home, no variable.
        for name in ("../state", "a/b", "/somewhere/x", "", ".", "..", ".hidden", "~", "$HOME", "${HOME}", "$(id)", "`id`", "a b",
                     "a;b", "x" * 129, 7, None, True):
            with self.subTest(remove=name):
                self.refused(self.steps({"remove": name}), "name of a chapter")
        self.session(self.steps({"remove": "x" * 128}, {"remove": "GX010106.MP4"}, {"remove": "chapter_1-b.mp4"}))

    def test_a_key_given_twice_is_refused_and_so_is_what_is_no_session_file(self):
        # The second of two keys would win, unseen by a reader of the file.
        self.refused(LAUNCH + "steps:\n  - exit: 1\nsteps:\n  - send: q\n  - exit: 1\n", "line 5, column 1: the key steps is given twice")
        self.refused("launch:\n  arguments: []\n  game: false\n  game: true\nsteps:\n  - exit: 1\n", "the key game is given twice")
        self.refused(LAUNCH + "steps:\n  - send: q\n    send: p\n  - exit: 1\n", "the key send is given twice")
        self.refused(LAUNCH + "steps:\n  - wait: x\n    within: 1\n    within: 2\n  - exit: 1\n", "the key within is given twice")
        self.refused(LAUNCH + "steps:\n  - exit: 1\nlines:\n  - match: a\n    why: b\n    match: c\n", "the key match is given twice")
        self.refused("launch:\n  arguments: []\n  environment:\n    HSTREAM_RENDER_AUDIO_MUTED: '0'\n    HSTREAM_RENDER_AUDIO_MUTED: '1'\n"
                     "steps:\n  - exit: 1\n", "the key HSTREAM_RENDER_AUDIO_MUTED is given twice")
        # A key thrice, and the same key in two mappings, which is each mapping's own.
        self.refused(LAUNCH + "steps:\n  - exit: 1\ndescription: a\ndescription: b\ndescription: c\n", "the key description is given twice")
        self.session(LAUNCH + "steps:\n  - wait: x\n    within: 1\n  - wait: y\n    within: 1\n  - exit: 1\n")
        self.refused("- exit: 1\n", "a session is a mapping")
        self.refused("", "a session is a mapping, and the file holds none")
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.load_session(self.directory / "none.yaml")
        self.assertIn("is not a session file", str(refusal.exception))

    def test_every_key_takes_a_value_of_its_form(self):
        good = {"description": "A case.", "launch": {"arguments": []}, "steps": [{"exit": 1}]}
        self.session(good)
        windows = "--ui-preview-windows={windows}"
        for change, said in (
                ({"description": 7}, "description is a string, and '7' written plain is a number"),
                ({"description": ["a"]}, "description is a string"), ({"description": True}, "description is a string"),
                ({"description": "x" * 2001}, "description has at most 2000 characters"),
                ({"launch": []}, "launch is a mapping"), ({"launch": None}, "launch is a mapping"),
                ({"launch": {"desktop": True}}, "launch.arguments is a list of strings"),
                ({"launch": {"arguments": "--clean"}}, "launch.arguments is a list of strings"),
                ({"launch": {"arguments": [7]}}, "an argument is a string, and '7' written plain is a number"),
                ({"launch": {"arguments": ["--clean"] * 33}}, "launch.arguments has at most 32 entries"),
                ({"launch": {"arguments": [], "desktop": "yes"}}, "launch.desktop is true or false"),
                ({"launch": {"arguments": [], "desktop": "true"}}, "launch.desktop is true or false"),
                ({"launch": {"arguments": [], "port": 1}}, "launch.port is true or false"),
                ({"launch": {"arguments": [], "game": None}}, "launch.game is true or false"),
                ({"launch": {"arguments": [], "environment": []}}, "launch.environment maps names to strings"),
                ({"launch": {"arguments": [], "environment": None}}, "launch.environment maps names to strings"),
                ({"launch": {"arguments": [], "environment": {"HSTREAM_RENDER_AUDIO_MUTED": 1}}},
                 "launch.environment: HSTREAM_RENDER_AUDIO_MUTED is a string, and '1' written plain is a number"),
                ({"launch": {"arguments": [], "windows": "program"}}, "launch.windows is a list of strings"),
                ({"launch": {"arguments": [], "windows": None}}, "launch.windows is a list of strings"),
                ({"launch": {"arguments": [windows], "windows": ["program", "program"]}}, "each once"),
                ({"launch": {"arguments": [windows], "windows": ["../x"]}}, "launch.windows is a list of channels that have a window"),
                ({"launch": {"arguments": [windows], "windows": [1]}}, "launch.windows is a list of channels that have a window"),
                ({"launch": {"arguments": [windows], "windows": ["Program"]}}, "launch.windows is a list of channels that have a window"),
                ({"launch": {"arguments": [windows], "windows": ["none"]}}, "launch.windows is a list of channels that have a window"),
                ({"launch": {"arguments": [windows], "windows": ["overview"]}}, "launch.windows is a list of channels that have a window"),
                ({"launch": {"arguments": [windows], "windows": [f"source{number}" for number in range(9)]}}, "launch.windows has at most 8 entries"),
                ({"steps": []}, "a session has steps"), ({"steps": {"exit": 1}}, "a session has steps"),
                ({"steps": ["exit"]}, "a step is a mapping"), ({"steps": [{"exit": 1, "idle": 1}]}, "a step is one of"),
                ({"steps": [{"send": "h"}] * 200 + [{"exit": 1}]}, "steps has at most 200 entries"),
                ({"steps": [{"signal": "int"}, {"exit": 1}]}, "signal is one of"),
                ({"steps": [{"signal": 2}, {"exit": 1}]}, "signal is one of"),
                ({"lines": "x"}, "lines is a list in block style"),
                ({"lines": [{"match": "x", "why": "y"}] * 33}, "lines has at most 32 entries"),
                ({"lines": [{"match": "x" * 501, "why": "y"}]}, "a pattern has at most 500 characters and a reason 1000"),
                ({"lines": [{"match": "x", "why": "y" * 1001}]}, "a pattern has at most 500 characters and a reason 1000")):
            with self.subTest(change=str(change)[:80]):
                self.refused(good | change, said)
        # At their bounds, each is read.
        self.session(good | {"description": "x" * 2000, "steps": [{"send": "h"}] * 199 + [{"exit": 1}],
                             "lines": [{"match": "x" * 500, "why": "y" * 1000}] * 32,
                             "launch": {"arguments": [windows], "windows": [f"source{number}" for number in range(8)]}})

    def test_a_step_is_shown_as_the_session_wrote_it(self):
        shown = [sessions.shown(step) for step in self.session(self.GOOD)["steps"]]
        self.assertEqual(shown, ["wait /Pipeline running$/ within 5 s", 'send "p"', "signal INT", "idle 0.5 s",
                                 "remove GX010106.MP4", "close stdin", "exit within 10 s"])


class Language(Files):
    """The language a session file is written in: a small part of YAML, and nothing of YAML beyond it.

    Each case here is a kind of file that a generator of such files wrote: what YAML can spell and a session
    file cannot. The reader takes the parser's events one by one, so each is refused where it stands, with its line
    and column, and none is followed, obeyed or built first.
    """

    BASE = textwrap.dedent("""\
        description: A session of this case's.
        launch:
          desktop: true
          game: true
          arguments:
            - --enable-sources=URI-MULTIPLE
            - --enable-sinks=RENDER
          environment:
            HSTREAM_RENDER_AUDIO_MUTED: "0"
        lines:
          - match: "^Something kept: "
            why: "A reason."
        steps:
          - wait: 'Pipeline running$'
            within: 300
          - send: "p"
          - idle: 1
          - exit: 120
        """)

    def changed(self, old, new):
        self.assertEqual(self.BASE.count(old), 1, old)
        return self.BASE.replace(old, new)

    def test_the_base_of_these_cases_is_read(self):
        session = self.session(self.BASE)
        self.assertEqual((session["desktop"], session["game"], len(session["steps"]), len(session["lines"])), (True, True, 4, 1))
        # A comment, an empty line and a blank at a line's end are YAML's, and change nothing.
        commented = "# A comment.\n\n" + self.BASE.replace("launch:\n", "launch:  # the launch\n").replace("within: 300\n", "within: 300 # s\n")
        self.assertEqual({key: value for key, value in self.session(commented).items() if key != "sha256"},
                         {key: value for key, value in session.items() if key != "sha256"})

    def test_a_file_is_one_mapping_and_one_document(self):
        for text, said in (("", "a session is a mapping, and the file holds none"), ("# nothing\n", "the file holds none"),
                           ("text\n", "a session is a mapping"), ("- a\n- b\n", "a session is a mapping"), ("null\n", "a session is a mapping"),
                           ("[a, b]\n", "a session is a mapping"),
                           (self.BASE + "---\n" + self.BASE, "a second document"), (self.BASE + "---\n", "a second document"),
                           ("---\n" + self.BASE, "a directive or a `---`"), (self.BASE + "...\n", "a `...`"),
                           (self.BASE + "...\n---\nx: 1\n", "a `...`"),
                           ("%YAML 1.1\n---\n" + self.BASE, "a directive or a `---`"),
                           ("%TAG !e! tag:example.com,2000:\n---\n" + self.BASE, "a directive or a `---`")):
            with self.subTest(text=text[:40]):
                self.refused(text, said)

    def test_a_file_is_ascii_text_of_bounded_length(self):
        for data, said in ((b"\xef\xbb\xbf" + self.BASE.encode(), "line 1, column 1: a byte that is not ASCII"),
                           (self.BASE.replace("\n", "\r\n").encode(), "line 1, column 39: a carriage return"),
                           (self.BASE.replace("  desktop", "\tdesktop").encode(), "line 3, column 1: a tab"),
                           (self.BASE.encode().replace(b"A session", b"A \xff\xfe session"), "line 1, column 16: a byte that is not ASCII"),
                           (self.BASE.encode("utf-16"), "a byte that is not ASCII"),
                           (self.BASE.replace("A session", "A\x00session").encode(), "line 1, column 15: a NUL"),
                           (self.BASE.replace("A session", "A\x01session").encode(), "line 1, column 15: a control character"),
                           (self.BASE.replace("A session", "A\x7fsession").encode(), "line 1, column 15: a control character"),
                           (self.BASE.replace("A session", "A\u2028session").encode(), "a byte that is not ASCII"),
                           (self.BASE.replace("A session", "Une séance").encode(), "a byte that is not ASCII"),
                           (self.BASE.replace('"0"', '"\u0660"').encode(), "a byte that is not ASCII")):
            with self.subTest(said=said):
                self.refused(data, said)
        self.assertEqual(sessions.FILE_BYTES, 65536)
        self.refused(self.BASE + "\n" * (sessions.FILE_BYTES + 1 - len(self.BASE)), "a session file is at most 65536 bytes, and this one has 65537")
        self.session(self.BASE + "\n" * (sessions.FILE_BYTES - len(self.BASE)))
        self.refused(self.BASE + "\n" * 1_000_000, "a session file is at most 65536 bytes")
        self.refused(self.changed('description: A session', "description: " + "a" * 1_000_000), "a session file is at most 65536 bytes")

    def test_an_anchor_an_alias_and_a_merge_key_are_refused_where_they_stand(self):
        for text, said in (
                (self.changed('  - send: "p"\n', '  - &pause\n    send: "p"\n  - *pause\n'), "line 16, column 5: an anchor, `&pause`"),
                (self.changed("description: ", "description: &d "), "line 1, column 14: an anchor, `&d`"),
                (self.changed('why: "A reason."', "why: *d"), "an alias, `*d`"),
                (self.changed("launch:\n  desktop: true\n  game: true\n", "launch:\n  <<: {desktop: true, game: true}\n"), "line 3, column 3: a key that is not a plain word"),
                (self.changed("launch:\n  desktop: true\n  game: true\n", "launch:\n  <<: {game: false}\n  desktop: true\n  game: true\n"), "a key that is not a plain word"),
                (self.changed("launch:\n  desktop: true\n  game: true\n", "launch:\n  desktop: true\n  <<: {game: true}\n"), "a key that is not a plain word"),
                (self.changed("launch:\n  desktop: true\n  game: true\n", "launch:\n  <<: [{desktop: true}, {game: true}, {game: false}]\n"), "a key that is not a plain word"),
                (self.changed('  - send: "p"\n', '  - <<: {send: "p"}\n'), "a key that is not a plain word"),
                ("<<: {description: x}\n" + self.BASE, "line 1, column 1: a key that is not a plain word"),
                (self.changed('    HSTREAM_RENDER_AUDIO_MUTED: "0"\n', '    <<: {HSTREAM_RENDER_AUDIO_MUTED: "0"}\n'), "a key that is not a plain word"),
                (self.changed('  - match: "^Something kept: "\n', '  - <<: {match: "^Something kept: "}\n'), "a key that is not a plain word"),
                (self.changed("steps:\n", "steps: &s\n  - *s\n"), "an anchor, `&s`"),
                (self.changed("launch:\n  desktop: true\n", "launch: &l\n  desktop: *l\n"), "an anchor, `&l`")):
            with self.subTest(said=said, text=text[:60]):
                self.refused(text, said)
        # Aliases that multiply: a file of a few hundred bytes that a loader makes hundreds of megabytes of. Here
        # the first anchor ends the reading.
        laughs = LAUNCH + "steps:\n  - exit: 1\nlines:\n  - &l0 {match: a, why: b}\n" + "".join(
            f"  - &l{level} {{<<: [{', '.join(['*l' + str(level - 1)] * 10)}]}}\n" for level in range(1, 10))
        self.assertLess(len(laughs), 800)
        began = time.monotonic()
        self.refused(laughs, "line 6, column 5: an anchor, `&l0`")
        self.assertLess(time.monotonic() - began, 1.0)

    def test_a_tag_is_refused(self):
        for tag in ("!!python/object/apply:os.system [id]", "!!python/object/new:os.system [id]", "!!python/name:os.system",
                    "!!python/module:os", "!!python/tuple [a, b]", "!!python/str x", "!!python/object:pathlib.Path {}", "!custom x",
                    "!!binary aGVsbG8=", "!!timestamp 2026-12-26", "!!set {a, b}", "!!omap [a: 1]", "!!pairs [a: 1]", "!!map {a: b}",
                    "!!seq [a]", "!!null x", "!!int 5", "!!float 5", '!!str "A session"'):
            with self.subTest(tag=tag):
                self.refused(self.changed("description: A session of this case's.", "description: " + tag), "line 1, column 14: a tag, `")
        for text in (self.changed('- send: "p"', "- send: !!str p"), self.changed("game: true", 'game: !!bool "true"'),
                     self.changed("game: true", 'game: !!bool "yes"'), self.changed("within: 300", 'within: !!float "300"'),
                     self.changed("within: 300", 'within: !!int "300"'), self.changed('- send: "p"', '- send: !!python/object/apply:os.system ["id"]'),
                     "!!map\n" + self.BASE, self.changed("launch:\n", "launch: !launch\n"), self.changed("steps:\n", "steps: !!seq\n")):
            with self.subTest(text=text[:50]):
                self.refused(text, "a tag, `")

    def test_a_flag_is_true_or_false_in_one_spelling(self):
        # YAML 1.1 has twenty-two words for the two.
        for word in ("yes", "no", "on", "off", "Yes", "NO", "On", "OFF", "y", "n", "True", "TRUE", "False", "FALSE", "~", "Null", "null",
                     "1", "0", "'true'", '"true"', "!!bool true"):
            for flag in ("game", "desktop"):
                with self.subTest(flag=flag, word=word):
                    self.refused(self.changed(f"{flag}: true", f"{flag}: {word}"),
                                 "a tag" if word.startswith("!!") else f"launch.{flag} is true or false, written plain and in small letters")
        self.refused(self.changed("game: true", "game:"), "launch.game is true or false")
        self.assertFalse(self.session(self.changed("game: true", "game: false"))["game"])

    def test_a_key_is_a_plain_word_written_once(self):
        for text, said in ((self.BASE + 'description: "another"\n', "the key description is given twice"),
                           (self.BASE + "steps:\n  - exit: 5\n", "the key steps is given twice"),
                           (self.changed("game: true\n", "game: true\n  game: false\n"), "line 5, column 3: the key game is given twice"),
                           (self.changed("game: true\n", 'game: true\n  "game": false\n'), "line 5, column 3: a key that is not a plain word"),
                           (self.changed("game: true\n", "'game': true\n"), "a key that is not a plain word"),
                           (self.changed('- send: "p"\n', '- {send: "p", send: "q"}\n'), "a mapping in braces"),
                           (self.changed("launch:\n", "? [a, b]\n: c\nlaunch:\n"), "line 2, column 3: a key that is not a plain word"),
                           (self.changed("launch:\n", "? a\n: c\nlaunch:\n"),
                            "line 2, column 3: the key a does not have its colon at once behind it"),
                           (self.changed("launch:\n", "~: c\nlaunch:\n"), "a key that is not a plain word"),
                           (self.changed("launch:\n", "1: c\nlaunch:\n"), "a key that is not a plain word"),
                           (self.changed("launch:\n", "true: c\nlaunch:\n"), "a key that is not a plain word"),
                           (self.changed("launch:\n", "2026-12-26: c\nlaunch:\n"), "a key that is not a plain word"),
                           (self.changed("launch:\n", "=: c\nlaunch:\n"), "a key that is not a plain word"),
                           (self.changed("launch:\n", ">-\n  folded\n: c\nlaunch:\n"), "line 2, column 1: expected <block end>")):
            with self.subTest(said=said, text=text[:60]):
                self.refused(text, said)

    def test_a_key_has_its_colon_at_once_behind_it_wherever_a_key_stands(self):
        # YAML also writes a key as `? key`, with its value behind a colon on a line of its own, and its parser
        # tells the reader the same of both. The file's own text says which was written: at each place a key
        # stands, the key so written is refused where it stands, and so is one with a blank before its colon.
        places = (("description: A session of this case's.\n", "description", "? description\n: A session of this case's.\n"),
                  ("launch:\n", "launch", "? launch\n:\n"),
                  ("  desktop: true\n", "desktop", "  ? desktop\n  : true\n"),
                  ("  arguments:\n", "arguments", "  ? arguments\n  :\n"),
                  ('    HSTREAM_RENDER_AUDIO_MUTED: "0"\n', "HSTREAM_RENDER_AUDIO_MUTED", '    ? HSTREAM_RENDER_AUDIO_MUTED\n    : "0"\n'),
                  ("lines:\n", "lines", "? lines\n:\n"),
                  ('  - match: "^Something kept: "\n', "match", '  - ? match\n    : "^Something kept: "\n'),
                  ('    why: "A reason."\n', "why", '    ? why\n    : "A reason."\n'),
                  ("  - wait: 'Pipeline running$'\n", "wait", "  - ? wait\n    : 'Pipeline running$'\n"),
                  ("    within: 300\n", "within", "    ? within\n    : 300\n"),
                  ('  - send: "p"\n', "send", '  - ? send\n    : "p"\n'),
                  ("  - exit: 120\n", "exit", "  - ? exit\n    : 120\n"))
        for old, key, new in places:
            with self.subTest(key=key):
                text = self.changed(old, new)
                # The loader this tool is built on reads the file as it reads the base: nothing but the text tells.
                self.assertEqual(yaml.safe_load(text), yaml.safe_load(self.BASE))
                before = text[:text.index("? " + key) + 2]
                where = f"line {before.count(chr(10)) + 1}, column {len(before) - before.rfind(chr(10))}"
                self.refused(text, f"{where}: the key {key} does not have its colon at once behind it. A mapping is written "
                                   "a key a line, `key: value`: no `? key` with its value on a line of its own, and no blank "
                                   "before the colon")
                spaced = self.changed(old, old.replace(key + ":", key + " :", 1))
                self.assertEqual(yaml.safe_load(spaced), yaml.safe_load(self.BASE))
                self.refused(spaced, f"the key {key} does not have its colon at once behind it")
        # A file that writes every key so is refused at its first.
        every = self.BASE
        for old, _, new in places:
            every = every.replace(old, new)
        self.assertEqual(yaml.safe_load(every), yaml.safe_load(self.BASE))
        self.refused(every, "line 1, column 3: the key description does not have its colon at once behind it")
        # A key that is a mapping, a list or nothing behind a `?` is no plain word, as before.
        for new in ("? {a: b}\n: c\n", "? [a]\n: c\n", "?\n: c\n", "? a: b\n: c\n", "? - a\n: c\n"):
            with self.subTest(new=new):
                self.refused(self.changed("launch:\n", new + "launch:\n"), "line 2, column ")

    def test_a_value_begins_on_its_keys_line_and_an_item_on_the_line_of_its_dash(self):
        # YAML lets a value stand on the line after its key, and an item on the line after its `-`. A session file
        # is written a key a line and an item a line: the loader reads each of these as it reads the base.
        for old, new, said in (
                ("description: A session of this case's.\n", "description:\n  A session of this case's.\n",
                 "line 2, column 3: a value on a line after its key. A string, a flag, a number and a list in brackets begin on "
                 "the line of their key"),
                ("  game: true\n", "  game:\n    true\n", "line 5, column 5: a value on a line after its key"),
                ("    within: 300\n", "    within:\n      300\n", "a value on a line after its key"),
                ('  - send: "p"\n', '  - send:\n      "p"\n', "a value on a line after its key"),
                ('    HSTREAM_RENDER_AUDIO_MUTED: "0"\n', '    HSTREAM_RENDER_AUDIO_MUTED:\n      "0"\n', "a value on a line after its key"),
                ("    - --enable-sinks=RENDER\n", "    -\n      --enable-sinks=RENDER\n",
                 "line 8, column 7: an item on a line after its `-`. A list is written an item a line, `- item`"),
                ('  - send: "p"\n', '  -\n    send: "p"\n', "line 17, column 5: an item on a line after its `-`"),
                ('  - match: "^Something kept: "\n', '  -\n    match: "^Something kept: "\n', "an item on a line after its `-`"),
                ('  - send: "p"\n', '  - # a pause\n    send: "p"\n', "an item on a line after its `-`")):
            with self.subTest(new=new):
                text = self.changed(old, new)
                self.assertEqual(yaml.safe_load(text), yaml.safe_load(self.BASE))
                self.refused(text, said)
        folded = self.changed("description: A session of this case's.\n", "description:\n  >-\n  A session of this case's.\n")
        self.refused(folded, "line 2, column 3: a value on a line after its key")
        self.refused("launch:\n  arguments:\n    [--show]\nsteps:\n  - exit: 1\n", "line 3, column 5: a value on a line after its key")
        # What stays: blanks behind a dash and behind a colon, and a comment behind a value.
        roomy = self.BASE.replace('  - send: "p"\n', '  -   send:   "p"   # a pause\n').replace("  game: true\n", "  game:    true\n")
        self.assertEqual({key: value for key, value in self.session(roomy).items() if key != "sha256"},
                         {key: value for key, value in self.session(self.BASE).items() if key != "sha256"})

    def test_brackets_hold_words_on_one_line_with_no_comma_behind_the_last(self):
        tail = "steps:\n  - exit: 1\n"
        for arguments, said in (("[--show,\n    --clean]", "line 3, column 12: a list in brackets over more than one line. Brackets hold words, on one line"),
                                ("[\n    --show]", "line 3, column 11: a list in brackets over more than one line"),
                                ("[--show\n  ]", "line 3, column 3: a list in brackets over more than one line"),
                                ("[--show, # shown\n    --clean]", "a list in brackets over more than one line"),
                                ("[--show,]", "line 2, column 22: a comma before the closing bracket. A comma stands between two words"),
                                ("[--show, --clean, ]", "line 2, column 32: a comma before the closing bracket"),
                                ("[--show ,  ]", "a comma before the closing bracket")):
            with self.subTest(arguments=arguments):
                text = f"launch:\n  arguments: {arguments}\n{tail}"
                self.assertEqual(yaml.safe_load(text)["launch"]["arguments"], ["--show"] + (["--clean"] if "clean" in arguments else []))
                self.refused(text, said)
        windows = "launch:\n  arguments: ['--ui-preview-windows={windows}']\n  windows: [program,\n    stitched]\n" + tail
        self.refused(windows, "a list in brackets over more than one line")
        session = self.session(f"launch:\n  arguments: [ --show ,   --clean ]\n{tail}")
        self.assertEqual(session["arguments"], ["--show", "--clean"])
        self.assertEqual(self.session(f"launch:\n  arguments: [  ]\n{tail}")["arguments"], [])

    def test_what_a_reader_of_either_yaml_takes_for_a_number_is_no_plain_string(self):
        # The loader this tool is built on reads YAML 1.1, where `1e3` and `0o17` are strings; to a reader of
        # YAML 1.2 they are numbers. Written plain where a string is meant, each is refused, as what both read as
        # a number is: no file of the language reads one way to the one and another way to the other.
        for word in ("1e3", "1E3", "1.5e3", "1e-3", "1e+3", ".5e3", "+1e3", "-.5E-3", "0o17", "0o0"):
            with self.subTest(word=word):
                self.assertIsInstance(yaml.safe_load(word), str)
                self.assertFalse(sessions.plain_string(word))
                self.refused(self.changed("- --enable-sinks=RENDER", f"- {word}"), f"an argument is a string, and '{word}' written plain is a number")
                self.refused(self.changed("description: A session of this case's.", f"description: {word}"), "description is a string, and ")
                self.refused(self.changed('why: "A reason."', f"why: {word}"), "why is a string, and ")
                self.refused(self.changed("launch:\n", f"{word}: c\nlaunch:\n"), "line 2, column 1: a key that is not a plain word")
                self.assertEqual(self.session(self.changed("description: A session of this case's.", f"description: '{word}'"))["description"], word)
        for word in ("5", "5.0", "0x10", "1_000", "1:30", ".5", "5.", "+5", "true", "yes", "null", "~", ".inf", ".nan", "2026-12-26", "="):
            self.assertFalse(sessions.plain_string(word), word)
        for word in ("e3", "1e", "1e3x", "0o8", "0o", "o17", "1e3.5", "a1e3", "--show", "x", "1.2.3", "0b2"):
            self.assertTrue(sessions.plain_string(word), word)

    def test_a_pattern_the_compiler_does_not_take_is_refused_in_one_line(self):
        # A wait's pattern and a line rule's are compiled when the file is read, by the one function that
        # compiles every pattern this tool is given. Whatever the compiler makes of one is a refusal in one line:
        # an error of its own, an error of another kind, and what it only warns of.
        overflow = "a{99999999999999999999}"
        with self.assertRaises(OverflowError):
            re.compile(overflow)
        for pattern, said in (
                ("(", "the pattern '(' does not compile: missing ), unterminated subpattern at position 0"),
                ("a**", "does not compile: multiple repeat at position 2"),
                (overflow, f"the pattern '{overflow}' does not compile: OverflowError: the repetition number is too large"),
                ("x{2,99999999999999999999}", "does not compile: OverflowError: "),
                ("[[a]", "does not compile: FutureWarning: Possible nested set at position 1"),
                ("(?i)a|(?s)b", "does not compile: "),
                ("\\u0041", "names a character by `\\u`, `\\U` or `\\N`. A pattern names a character by itself, or by a number of at "
                              "most 255 as `\\xHH`"),
                ("[\\0-\\U0010ffff]", "names a character by `\\u`, `\\U` or `\\N`"),
                ("\\N{BULLET}", "names a character by `\\u`, `\\U` or `\\N`"),
                ("x\\\\\\u0041", "names a character by `\\u`, `\\U` or `\\N`")):
            with self.subTest(pattern=pattern):
                wait = self.refused(LAUNCH + f"steps:\n  - wait: '{pattern}'\n    within: 5\n  - exit: 1\n", said)
                self.assertRegex(wait, r"case\.yaml: line 4, column 11: step 1: the pattern ")
                rule = self.refused(LAUNCH + f"lines:\n  - match: '{pattern}'\n    why: a reason\nsteps:\n  - exit: 1\n", said)
                self.assertRegex(rule, r"case\.yaml: line 4, column 5: line rule 1: the pattern ")
        # A backslash before the letter that is itself escaped names no character, and a number of at most 255 does.
        for pattern in ("x\\\\u0041", "\\x41\\xff[\\0-\\377]", "\\w\\W\\d\\s\\b", "(?i)running$", "(?:a|b){2,5}"):
            with self.subTest(pattern=pattern):
                self.session(LAUNCH + f"lines:\n  - match: '{pattern}'\n    why: a reason\nsteps:\n  - wait: '{pattern}'\n    within: 5\n  - exit: 1\n")
        # The one function, asked directly: a pattern is printable ASCII text of at most 500 characters.
        for pattern, said in ((7, "here: a pattern is a text"), (None, "here: a pattern is a text"), (b"x", "here: a pattern is a text"),
                              ("x" * 501, "here: a pattern has at most 500 characters, and this one has 501"),
                              ("caf\u00e9", "here: a pattern is printable ASCII, and 'caf\u00e9' is not"),
                              ("a\tb", "here: a pattern is printable ASCII"), ("a\nb", "here: a pattern is printable ASCII")):
            with self.subTest(pattern=pattern), self.assertRaises(sessions.Refused) as refusal:
                sessions.compiled(pattern, "here")
            self.assertIn(said, str(refusal.exception))
        self.assertEqual(sessions.compiled("x" * 500, "here").pattern, "x" * 500)
        # The first and the last printable sign are a pattern's as any between them.
        self.assertEqual(sessions.compiled("a ~b", "here").pattern, "a ~b")
        # Where a rule's `{kind}` was filled in, the text as the file has it and the text that is compiled are
        # both held to be texts, and the bounds are the file's text's.
        for pattern, written in (("x", 7), (7, "x"), ("x", b"x")):
            with self.subTest(pattern=pattern, written=written), self.assertRaisesRegex(sessions.Refused, "here: a pattern is a text"):
                sessions.compiled(pattern, "here", written)
        self.assertEqual(sessions.compiled("x" * 600, "here", "x{duration}").pattern, "x" * 600)
        with self.assertRaisesRegex(sessions.Refused, "has at most 500 characters, and this one has 501"):
            sessions.compiled("x", "here", "y" * 501)
        # An error of the compiler's that says nothing is told by its name alone.
        with unittest.mock.patch.object(sessions.re, "compile", side_effect=MemoryError()), self.assertRaises(sessions.Refused) as refusal:
            sessions.compiled("x", "here")
        self.assertEqual(str(refusal.exception), "here: the pattern 'x' does not compile: MemoryError")
        # No other place of the tool compiles a pattern it was given: what is compiled elsewhere is the tool's own.
        tree = ast.parse(pathlib.Path(sessions.__file__).read_text())
        elsewhere = []
        for function in ast.walk(tree):
            if isinstance(function, (ast.FunctionDef, ast.ClassDef)) and function.name != "compiled":
                for node in ast.walk(function):
                    if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and node.func.attr == "compile":
                        elsewhere.append((function.name, ast.unparse(node)))
        self.assertEqual(sorted(set(elsewhere)), [("Table", "re.compile(KINDS[kind])"), ("_rule", "re.compile(KINDS[kind])")])

    def test_a_mapping_and_a_list_are_written_in_block_style(self):
        flow = json.dumps({"launch": {"arguments": []}, "steps": [{"exit": 1}]})
        for text, said in ((flow + "\n", "line 1, column 1: a mapping in braces"),
                           (self.changed('environment:\n    HSTREAM_RENDER_AUDIO_MUTED: "0"\n', "environment: {}\n"), "a mapping in braces"),
                           (self.changed("launch:\n", "launch: {}\n"), "a mapping in braces"),
                           (self.changed('  - send: "p"\n', '  - {send: "p"}\n'), "a mapping in braces"),
                           (self.changed('  - send: "p"\n', "  - {}\n"), "a mapping in braces"),
                           ("launch:\n  arguments: []\nsteps: [exit]\n", "steps is a list in block style"),
                           ("launch:\n  arguments: []\nsteps: []\n", "a session has steps"),
                           ("launch:\n  arguments: [[--clean]]\nsteps:\n  - exit: 1\n", "a mapping or a list in brackets. Brackets hold words"),
                           ("launch:\n  arguments:\n    - - --clean\nsteps:\n  - exit: 1\n", "a list in a list"),
                           ("launch:\n  arguments:\n    - --clean:\n        x\nsteps:\n  - exit: 1\n", "a mapping or a list inside a step's or a rule's"),
                           (self.changed('  - send: "p"\n', "  - send:\n      key: p\n"), "a mapping or a list inside a step's or a rule's"),
                           (self.changed('  - send: "p"\n', "  - send:\n      - p\n"), "a mapping or a list inside a step's or a rule's"),
                           (self.changed("description: A session", "description:\n  text: A session"), "description is a string"),
                           (self.changed("  desktop: true\n", "  desktop:\n"), "launch.desktop is true or false")):
            with self.subTest(said=said, text=text[:60]):
                self.refused(text, said)
        # The two lists of words may stand in brackets, plain or in quotes.
        session = self.session("launch:\n  arguments: [--show, \"--enable-sinks=RENDER\", '--ui-preview-windows={windows}']\n"
                               "  windows: [program, 'stitched', \"source0\"]\nsteps:\n  - exit: 1\n")
        self.assertEqual((session["arguments"], session["windows"]),
                         (["--show", "--enable-sinks=RENDER", "--ui-preview-windows={windows}"], ["program", "stitched", "source0"]))
        self.assertEqual(sessions.DEPTH, 3)

    def test_a_string_is_written_on_one_line_in_one_of_three_ways(self):
        # Plain, in single quotes with a quote written twice, in double quotes with `\\` and `\"` and no other escape.
        session = self.session("launch:\n  arguments: []\nlines:\n  - match: 'it''s \\d'\n    why: \"a \\\"reason\\\" with \\\\d\"\n"
                               "  - match: plain text\n    why: a reason\nsteps:\n  - exit: 1\n")
        self.assertEqual(session["lines"], [{"match": "it's \\d", "why": 'a "reason" with \\d'}, {"match": "plain text", "why": "a reason"}])
        for text, said in (
                (self.changed("description: A session", "description: A session\n  of two lines,"), "line 1, column 14: a value over more than one line"),
                (self.changed("description: A session of this case's.", "description: 'A session\n  of two lines'"), "a string in single quotes over more than one line"),
                (self.changed("description: A session of this case's.", 'description: "A session\n  of two lines"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "A\\nsession"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "A\\u0001session"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "A\\tsession"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "\\x41 session"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "A\\/session"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", 'description: "A\\\n  session"'), "a string in double quotes with an escape other than"),
                (self.changed('- send: "p"', '- send: "\\x70"'), "a string in double quotes with an escape other than"),
                (self.changed("description: A session of this case's.", "description: |\n  A session"), "a literal block, `|`"),
                (self.changed("description: A session of this case's.", "description: |-\n  A session"), "a literal block, `|`"),
                (self.changed("description: A session of this case's.", "description: >\n  A session"), "a folded block that is not written `>-`"),
                (self.changed("description: A session of this case's.", "description: >+\n  A session"), "a folded block that is not written `>-`"),
                (self.changed("description: A session of this case's.", "description: >2-\n   A session"), "a folded block that is not written `>-`"),
                (self.changed("description: A session of this case's.", "description: >-\n  A session\n\n  of two paragraphs."), "description is one paragraph"),
                (self.changed("description: A session of this case's.", "description: >-\n  A session\n    indented more"), "description is one paragraph"),
                (self.changed('- send: "p"', "- send: >-\n      p"), "send takes one key of"),
                (self.changed("why: \"A reason.\"", "why: >-\n      A reason."), "why is plain or in quotes, on one line: only the description may be a folded block"),
                (self.changed("- --enable-sinks=RENDER", "- >-\n      --enable-sinks=RENDER"), "only the description may be a folded block"),
                (self.changed("description: A session of this case's.", "description: 'unclosed"), "line "),
                (self.changed("description: A session of this case's.", 'description: "unclosed'), "line ")):
            with self.subTest(said=said, text=text[:70]):
                self.refused(text, said)
        folded = self.session(self.changed("description: A session of this case's.", "description: >-\n  A session\n  over two lines."))
        self.assertEqual(folded["description"], "A session over two lines.")
        # What YAML reads as something other than a string is written in quotes where a string is meant.
        for word in ("5", "5.0", "yes", "true", "null", "~", "2026-12-26", "0x10", "1:30", ""):
            with self.subTest(word=word):
                self.refused(self.changed("- --enable-sinks=RENDER", f"- {word}"), "an argument is a string, and ")
                self.refused(self.changed("description: A session of this case's.", f"description: {word}"), "description is a string, and ")
        self.assertEqual(self.session(self.changed("description: A session of this case's.", "description: '5'"))["description"], "5")

    def test_the_four_free_texts_take_printable_text_and_no_more(self):
        # The description, a wait's pattern, a line rule's pattern and its reason are text that reaches nothing
        # but the recorder's own reading of the output: a path there names no file to anything.
        texts = ("/etc/passwd", "../x", "..", "~", "~/x", "$HOME", "${HOME}", "`id`", "a b", "a;b", "a|b", "a&b", "a>b", "a<b",
                 "a'b", 'a"b', "file:///etc/passwd")
        for text in texts:
            with self.subTest(text=text):
                pattern = "x" + re.escape(text)
                session = self.session({"description": text, "launch": {"arguments": []},
                                        "lines": [{"match": pattern, "why": text}], "steps": [{"wait": pattern, "within": 5}, {"exit": 1}]})
                self.assertEqual((session["description"], session["lines"][0], session["steps"][0]["pattern"]),
                                 (" ".join(text.split()), {"match": pattern, "why": text}, pattern))
        for text in ("a\nb", "a\rb", "a\tb", "a\x00b", "a\x01b", "a\x1bb", "１", "é"):
            for where in ("description", "wait", "match", "why"):
                with self.subTest(text=text, where=where):
                    document = {"description": "x", "launch": {"arguments": []}, "lines": [{"match": "x", "why": "y"}],
                                "steps": [{"wait": "x", "within": 5}, {"exit": 1}]}
                    if where == "description":
                        document["description"] = text
                    elif where == "wait":
                        document["steps"][0]["wait"] = "x" + text
                    else:
                        document["lines"][0][where] = "x" + text
                    self.refused(document, "an escape other than")

    def test_what_is_refused_is_refused_without_being_followed_or_built(self):
        # Nothing here takes more than a moment or more memory than the file: the reader stops at the first
        # thing that is not of the language. Each is run as the command line runs it, under a limit on its memory.
        files = {
            "brackets": b"launch:\n  arguments: " + b"[" * 3000 + b"\n",
            "braces": b"launch: " + b"{a: " * 3000 + b"\n",
            "dashes": b"steps:\n  " + b"- " * 3000 + b"x\n",
            "nested": b"".join(b" " * level + b"a:\n" for level in range(300)),
            "steps": LAUNCH.encode() + b"steps:\n" + b"  - send: h\n" * 4000 + b"  - exit: 1\n",
            "keys": b"".join(b"k%d: v\n" % number for number in range(4000)),
            "arguments": b"launch:\n  arguments: [" + b"--show, " * 4000 + b"--show]\nsteps:\n  - exit: 1\n",
            "start-time": b"launch:\n  arguments:\n    - --start-time=" + b"1" * 60000 + b"\nsteps:\n  - exit: 1\n",
            "megabyte": LAUNCH.encode() + b"steps:\n  - exit: 1\n" + b"\n" * 1_000_000,
            "pattern": LAUNCH.encode() + b"steps:\n  - wait: '" + b"(" * 90 + b"a{60000}" + b"){60000}" * 90 + b"'\n    within: 5\n  - exit: 1\n",
            "quote": b"description: '" + b"x" * 60000 + b"\n",
            "laughs": (LAUNCH + "steps:\n  - exit: 1\nlines:\n  - &l0 {match: a, why: b}\n" + "".join(
                f"  - &l{level} {{<<: [{', '.join(['*l' + str(level - 1)] * 10)}]}}\n" for level in range(1, 10))).encode(),
        }
        for name, data in files.items():
            with self.subTest(file=name):
                path = self.directory / f"{name}.yaml"
                path.write_bytes(data)
                began = time.monotonic()
                done = subprocess.run(["prlimit", "--as=536870912", "--", sys.executable, "-B", str(HERE / "session_comparison.py"), "record",
                                       "--session", str(path), "--cli", NOWHERE, "--state", str(self.directory),
                                       "--chapters", str(path), "--work", str(self.directory / "work"), "--out", str(self.directory / "out")],
                                      capture_output=True, text=True, timeout=60, check=False)
                self.assertEqual(done.returncode, 2, done.stderr[:300])
                self.assertEqual(done.stdout, "")
                self.assertRegex(done.stderr, r"\Asession_comparison: \S+\.yaml: (line \d+, column \d+: |a session file is at most )[^\n]*\n\Z")
                self.assertLess(len(done.stderr), 400)
                self.assertLess(time.monotonic() - began, 10.0)
                self.assertFalse((self.directory / "work").exists())
                self.assertFalse((self.directory / "out").exists())


PAGE = HERE.parent / "docs" / "session-comparison.md"


class Page(unittest.TestCase):
    """What docs/session-comparison.md copies from the tool's lists: the page fails here when a list has changed
    and the page has not."""

    maxDiff = None

    def setUp(self):
        self.text = PAGE.read_text()

    def table(self, heading):
        """The rows of the page's table whose heading row is `heading`, each a list of its cells."""
        lines = self.text.splitlines()
        start = lines.index(heading)
        rows = []
        for line in lines[start + 2:]:
            if not line.strip().startswith("|"):
                break
            rows.append([cell.strip() for cell in line.strip().strip("|").split("|")])
        return rows

    def test_the_pages_copy_of_the_schema_is_the_schema(self):
        heading = "### The schema: everything a session file may hold\n"
        start = self.text.index("```text\n", self.text.index(heading)) + len("```text\n")
        self.assertEqual(self.text[start:self.text.index("```\n", start)], sessions.schema())
        self.assertEqual(self.text.count(sessions.schema()), 1)

    def test_the_pages_table_of_options_names_every_option_and_no_other(self):
        rows = self.table("  | Option | Value |")
        named = []
        for option, _ in rows:
            named += [name.rstrip("=") for name in re.findall(r"`([^`]+)`", option)]
        settings = ["--options=" + name for name in sessions.SETTINGS]
        self.assertEqual(sorted(named), sorted([*sessions.FLAGS, *sessions.VALUED, *sessions.SEPARATE, *settings]))
        # Each row's value says the option's own: the words the schema has for it are a list of the same things.
        said = {name.rstrip("="): value for option, value in rows for name in re.findall(r"`([^`]+)`", option)}
        self.assertEqual(said["--enable-sinks"], "one to four of " + ", ".join(f"`{sink}`" for sink in sessions.SINKS))
        self.assertIn("{windows}", said["--ui-preview-windows"])
        self.assertIn("{port}", said["--options=pipeline.sink4.webrtc-port"])
        self.assertEqual(said["--options=runtime.gpu_memory_profile"], "`auto`, `low` or `standard`")
        self.assertEqual(sessions.SETTINGS["runtime.gpu_memory_profile"][1], "auto|low|standard")

    def test_what_the_page_says_is_not_on_the_lists_is_not(self):
        rows = self.table("| Not on the lists | Why |")
        self.assertEqual(len(rows), 8)
        commands = [name for what, _ in rows for name in re.findall(r"`@([a-z-]+)", what)]
        properties = [name for what, _ in rows if what.startswith("The propert") for name in re.findall(r"`([a-z-]+)`", what)]
        keys = [name for what, _ in rows if what.startswith("The keys") for name in re.findall(r"`([a-z0-9])`", what)]
        self.assertEqual(len(commands), 12)
        self.assertEqual(sorted(properties), ["runtime-tuning-config-file", "scoreboard-perspective-polygon", "scoreboard-reselect",
                                              "stitched-output-epoch"])
        self.assertEqual(keys, ["c", "z"])
        for name in commands:
            self.assertNotIn(name, sessions.COMMANDS)
        for name in properties:
            self.assertNotIn(name, sessions.PROPERTIES)
        for name in keys + list("0123456789"):
            self.assertNotIn(name, sessions.KEYS)
        # And what the page's own examples of a refused value name is what the tool has.
        self.assertIn("`@set-render-audio-muted 2`, which `mute` sends", " ".join(self.text.split()))
        self.assertEqual(sessions.COMMANDS["set-render-audio-muted"]["refused"]["muted"][0], "2")

    def test_the_page_says_what_runs_in_a_namespace_only_and_how_to_run_it(self):
        # In one place the page says how many of this test's cases start a recorder, a guard or a sweep, which
        # are skipped where the test is in no process namespace of its own, and the two commands that give it
        # one. The numbers are counted here, and the commands are the ones the skipped cases name.
        def flat(tests):
            for test in tests:
                if isinstance(test, unittest.TestSuite):
                    yield from flat(test)
                else:
                    yield test
        marked, _ = marked_classes()
        cases = list(flat(unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])))
        only = [case for case in cases if type(case).__name__ in marked]
        said = re.search(r"a guard or a sweep, (\d+) of its (\d+) cases", " ".join(self.text.split()))
        self.assertIsNotNone(said)
        self.assertEqual((int(said.group(1)), int(said.group(2))), (len(only), len(cases)))
        for command in ("bwrap --unshare-pid --dev-bind / / --proc /proc python3 scripts/session_comparison_test.py",
                        'sudo unshare --pid --fork --mount-proc sudo -u "$USER" python3 scripts/session_comparison_test.py'):
            self.assertIn(command, self.text)
            self.assertIn(command, ELSEWHERE)
        # The status of an error the tool did not foresee, and the option that prints where.
        self.assertEqual(self.text.count(f"| {sessions.UNFORESEEN} | The tool met an error of its own that it did not foresee."), 2)
        self.assertIn("`--traceback` before the command", self.text)
        # How many looks a sweep makes, and what a mark is.
        self.assertIn("when three looks in a row, each a twentieth of a second after the one before", " ".join(self.text.split()))
        self.assertEqual((sessions.LOOKS, sessions.LOOK_AGAIN), (3, 0.05))
        self.assertIn(f"`{sessions.MARK}=N.T`", self.text)


class TableFile(unittest.TestCase):
    def refused(self, document, said):
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.Table(yaml.safe_load(textwrap.dedent(document)))
        self.assertIn(said, str(refusal.exception))

    def test_a_file_that_is_no_table_is_refused_in_one_line(self):
        # The table is the repository's, and `--table` names any file. Whatever the file holds, what is said of
        # it is one line, and nothing of it is built first: no alias, no nesting beyond a table's, no megabyte.
        with tempfile.TemporaryDirectory() as directory:
            directory = pathlib.Path(directory)
            ring = directory / "ring"
            ring.symlink_to(ring)
            (directory / "a-directory").mkdir()
            laugh = "a: &a [x, x, x, x, x, x, x, x, x]\n" + "".join(
                f"{chr(98 + n)}: &{chr(98 + n)} [{', '.join(['*' + chr(97 + n)] * 9)}]\n" for n in range(9))
            for name, content, said in (
                    ("not there", None, "the table cannot be read: "),
                    ("a ring", ring, "the table cannot be read: "),
                    ("a directory", directory / "a-directory", "the table cannot be read: "),
                    ("bytes", bytes(range(256)), "the table is not YAML: "),
                    ("half", b"{", "the table is not YAML: "),
                    ("a tab", b"records:\n\t- x\n", "the table is not YAML: "),
                    ("an alias", laugh.encode(), "line 1: a table uses no anchor and no alias"),
                    ("an anchor", b"records: &all {}\nlines: []\n", "line 1: a table uses no anchor and no alias"),
                    ("deep", b"[" * 100000, f"a table nests at most {sessions.TABLE_DEPTH} deep"),
                    ("deep in blocks", "".join("  " * n + "a:\n" for n in range(40)).encode(), "line 13: a table nests at most 12 deep"),
                    # How deep is counted from where a table is, whatever closed before: thirteen is too deep, twelve is not.
                    ("deep after what closed", b"a: [x]\nb: " + b"[" * 12 + b"x" + b"]" * 12 + b"\n", "line 2: a table nests at most 12 deep"),
                    ("as deep as a table may be", b"a: [x]\nb: " + b"[" * 11 + b"x" + b"]" * 11 + b"\n", "unknown key a, b"),
                    ("long", b"# " + b"x" * sessions.TABLE_BYTES + b"\n", f"a table is at most {sessions.TABLE_BYTES} bytes, and this is "),
                    ("a list", b"[]\n", "a table is a mapping"), ("a number", b"5\n", "a table is a mapping"),
                    ("nothing", b"", "a table is a mapping"), ("null", b"null\n", "a table is a mapping"),
                    ("records a number", b"records: 5\n", ""), ("lines a number", b"records: {}\nlines: 7\n", ""),
                    ("a rule a number", b"records:\n  HSTREAM_X: 5\n", ""), ("a line a number", b"records: {}\nlines:\n  - 5\n", ""),
                    ("a pattern that does not compile", b"records:\n  HSTREAM_X:\n    - {when: '(', keep: true}\n", "")):
                with self.subTest(table=name):
                    where = content if isinstance(content, pathlib.Path) else directory / "table.yaml"
                    if isinstance(content, bytes):
                        where.write_bytes(content)
                    elif content is None:
                        where = directory / "none.yaml"
                    began = time.monotonic()
                    with self.assertRaises(sessions.Refused) as refusal:
                        sessions.load_table(where)
                    self.assertLess(time.monotonic() - began, 2.0)
                    self.assertIn(said, str(refusal.exception))
                    self.assertNotIn("\n", str(refusal.exception))
                    self.assertTrue(str(refusal.exception).startswith(str(where) + ": "), str(refusal.exception))
                    self.assertLess(len(str(refusal.exception)), 600)
            # A table of the longest length is read, and one byte more is not.
            whole = sessions.TABLE.read_bytes()
            (directory / "longest.yaml").write_bytes(whole + b"#" * (sessions.TABLE_BYTES - len(whole) - 1) + b"\n")
            self.assertEqual(len((directory / "longest.yaml").read_bytes()), sessions.TABLE_BYTES)
            self.assertIsInstance(sessions.load_table(directory / "longest.yaml"), sessions.Table)
            (directory / "longer.yaml").write_bytes(whole + b"#" * (sessions.TABLE_BYTES - len(whole)) + b"\n")
            with self.assertRaises(sessions.Refused) as refusal:
                sessions.load_table(directory / "longer.yaml")
            self.assertIn(f"a table is at most {sessions.TABLE_BYTES} bytes, and this is {sessions.TABLE_BYTES + 1}", str(refusal.exception))
        # The repository's own is well inside the two bounds.
        self.assertLess(len(sessions.TABLE.read_bytes()) * 7, sessions.TABLE_BYTES)
        self.assertEqual((sessions.TABLE_BYTES, sessions.TABLE_DEPTH), (1 << 18, 12))
        self.assertIsInstance(sessions.load_table(), sessions.Table)

    def test_a_dropped_record_says_why_and_which_form_it_drops(self):
        self.refused("records:\n  HSTREAM_X: {keep: false, when: '^HSTREAM_X a=1$'}\n", "says why")
        # Another form of the record is not dropped with it.
        self.refused("records:\n  HSTREAM_X: {keep: false, why: noise}\n", "says in `when` which form of the record it drops")
        table = sessions.Table(yaml.safe_load("records:\n  HSTREAM_X:\n    - {keep: false, when: '^HSTREAM_X a=1$', why: noise}\n"))
        self.assertFalse(table.records["HSTREAM_X"][0]["keep"])

    def test_a_rule_that_drops_says_the_whole_line_it_drops(self):
        # A rule that drops is for the lines it was written for. One that says how such a line begins, or what
        # is found in it, drops whatever else begins so: it is refused when the table is read.
        for when in (" a=", "^HSTREAM_X a=", "HSTREAM_X a=1$", r"^HSTREAM_X a=1\$", "a=1"):
            with self.subTest(when=when):
                self.refused(yaml.safe_dump({"records": {"HSTREAM_X": [{"keep": False, "when": when, "why": "noise"}]}}),
                             "a rule that drops says the whole record it drops, from `^` to `$`")
        for match in ("^noise", "noise$", "noise", r"^noise \$", r"^noise \\\$", "$noise^"):
            with self.subTest(match=match):
                self.refused(yaml.safe_dump({"lines": [{"match": match, "keep": False, "why": "noise"}]}),
                             "a rule that drops says the whole line it drops, from `^` to `$`")
        # A rule that keeps may say how a line begins: what it lets through is compared.
        sessions.Table(yaml.safe_load("lines:\n  - {match: '^kept', why: because}\nrecords:\n  HSTREAM_X: {keep: true, when: ' a='}\n"))
        for pattern, whole in (("^a$", True), (r"^a\\$", True), ("^$", True), ("^a", False), ("a$", False), ("a", False), ("", False),
                               (r"^a\$", False), (r"^a\\\$", False), ("$a^", False)):
            self.assertEqual(sessions.whole_line(pattern), whole, pattern)
        # And it is applied to the whole line, whatever its pattern would find in a part of one.
        table = sessions.Table(yaml.safe_load(
            "lines:\n  - {match: '^noise$|^hum$', keep: false, why: noise}\n"
            "records:\n  HSTREAM_X:\n    - {keep: false, when: '^HSTREAM_X a=1$|^HSTREAM_X a=2$', why: noise}\n    - {keep: true}\n"))
        kept = sessions.normal_form(*recording("noise\nhum\nnoise and more\nHSTREAM_X a=1\nHSTREAM_X a=2\nHSTREAM_X a=12\nHSTREAM_X a=1 b=2\n"), table)
        self.assertEqual(kept.sections[sessions.RECORDS], ["HSTREAM_X a=12", "HSTREAM_X a=1 b=2"])
        self.assertEqual(kept.dropped, {"noise", "hum", "noise and more", "HSTREAM_X a=#"})
        self.assertEqual(kept.times, {"line ^noise$|^hum$": 2, "HSTREAM_X when ^HSTREAM_X a=1$|^HSTREAM_X a=2$": 2, "HSTREAM_X": 2})
        for rule in [rule for rules in TABLE.records.values() for rule in rules] + TABLE.lines:
            self.assertEqual(rule["whole"], not rule["keep"], rule["id"])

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
        self.assertEqual(sorted(sessions.KINDS), ["date", "duration", "pid", "run", "source", "time"])
        for kind, good, bad in (("duration", ("7", "12.5"), ("fast", "1e3", "-1", "")),
                                ("time", ("20:14:51.123",), ("20:14:51", "8:14:51.123", "noon")),
                                ("date", ("2026-12-25 22:10:11",), ("2026-12-25", "22:10:11", "2026-12-25T22:10:11", "26-12-25 22:10:11",
                                                                    "2026-12-25 22:10", "2026-12-25 22:10:11.5", "today")),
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
        self.refused("records:\n  HSTREAM_X:\n    - {keep: true}\n    - {keep: false, when: '^HSTREAM_X a=1$', why: noise}\n", "only the last rule")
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

    def test_a_recorder_that_was_not_handed_orphans_is_part_of_how_the_run_ended(self):
        # Such a recorder ended nothing of what the application left in a session of its own: its count of what
        # was left says less than it would, and the form says why. A recording of before has no word of it.
        without = form(orphans_adopted=False)
        self.assertEqual(without.sections["end"], ["status 0", "the recorder was not handed the orphans of what it started, and ended none"])
        self.assertEqual((form(orphans_adopted=True).text(), without.text() == form().text()), (form().text(), False))
        value, _ = recording()
        self.assertIsNone(sessions.misshapen(value | {"orphans_adopted": False}))
        for other in ("yes", 0, 1, None, []):
            self.assertEqual(sessions.misshapen(value | {"orphans_adopted": other}), "its orphans_adopted is not true or false")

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
COMPLAINT = r"^(?:\*\* )?\([^()]+:{pid}\): (?:[\w.-]+-)?(?:ERROR|CRITICAL|WARNING) \*\*: {time}: "
SCANNER = (r"^\(gst-plugin-scanner:{pid}\): GStreamer-WARNING \*\*: {time}: Failed to load plugin "
           r"'(?:/opt/nvidia/deepstream/deepstream/lib/gst-plugins|/usr/lib/(?:x86_64|aarch64)-linux-gnu/gstreamer-1\.0/deepstream)/libnvdsgst_inferserver\.so': "
           r"libgrpcclient\.so: cannot open shared object file: No such file or directory$")
PERF = (r"^\*\*PERF:  (?:Output FPS \(Avg\)\tProgress\tRemaining\tETA\tSpeed\t|\d+\.\d\d \(\d+\.\d\d\)\t(?: \| Video \d+:\d\d:\d\d/(?:--:--:--|\d+:\d\d:\d\d) "
        r"\| Left (?:--:--:--|\d+:\d\d:\d\d) \| ETA (?:--:--:--|\d+:\d\d:\d\d) \| (?:warming up|\d+\.\d\dx)(?: \| \[=*-*\] +\d+\.\d%)?)?)$")
# The lines of the plugin scanner that the table drops, as a first launch in a new work directory prints them:
# the first two on the RTX 4090's host, the first and the third on the Jetson.
SCANNED = [f"(gst-plugin-scanner:975831): GStreamer-WARNING **: 23:59:13.103: Failed to load plugin '{where}/libnvdsgst_inferserver.so': "
           "libgrpcclient.so: cannot open shared object file: No such file or directory"
           for where in ("/opt/nvidia/deepstream/deepstream/lib/gst-plugins", "/usr/lib/x86_64-linux-gnu/gstreamer-1.0/deepstream",
                         "/usr/lib/aarch64-linux-gnu/gstreamer-1.0/deepstream")]
LINES = [
    (r"^HStream diagnostics: \S*/{run}$", "HStream diagnostics: /work/run/state/hstream/diagnostics/run-1798218692118477-hstream-cli-dgUu2p",
     "HStream diagnostics: /work/run/state/hstream/diagnostics/*"),
    (PERF, "**PERF:  7.76 (7.66)\t | Video 00:00:00/00:00:05 | Left 00:00:04 | ETA --:--:-- | warming up | [===---] 11.3%", None),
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
    (SCANNER, SCANNED[0], None),
    (r"^(?:ERROR|WARNING): ", "ERROR: [TRT]: [scopedCudaResources.cpp::~ScopedCudaEvent::24] Error Code 1: Cuda Runtime (In ~ScopedCudaEvent)",
     "ERROR: [TRT]: [scopedCudaResources.cpp::~ScopedCudaEvent::24] Error Code 1: Cuda Runtime (In ~ScopedCudaEvent)"),
    (r"^\[(?:ERROR|WARN )\] {date} ", "[WARN ] 2026-12-25 22:10:11 (:cudaErrorLaunchTimeout)", "[WARN ] * (:cudaErrorLaunchTimeout)"),
    (r"^terminate called ", "terminate called after throwing an instance of 'nv::cuda::RuntimeException'",
     "terminate called after throwing an instance of 'nv::cuda::RuntimeException'"),
    (r"^=={pid}==(?:ERROR|WARNING): [A-Za-z]+Sanitizer: ", "==4711==ERROR: AddressSanitizer: heap-use-after-free on address 0x602000000010",
     "==*==ERROR: AddressSanitizer: heap-use-after-free on address 0x602000000010"),
    (r"^SUMMARY: [A-Za-z]+Sanitizer: ", "SUMMARY: AddressSanitizer: heap-use-after-free PipelineApp.cpp:77 in main",
     "SUMMARY: AddressSanitizer: heap-use-after-free PipelineApp.cpp:77 in main"),
    (r"^(?:Segmentation fault|Aborted|Bus error|Illegal instruction|Floating point exception)(?: \(core dumped\))?$",
     "Segmentation fault (core dumped)", "Segmentation fault (core dumped)"),
    (r"^Traceback \(most recent call last\):$", "Traceback (most recent call last):", "Traceback (most recent call last):"),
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
    r"^\[(?:ERROR|WARN )\] {date} ": ["date"],
    r"^=={pid}==(?:ERROR|WARNING): [A-Za-z]+Sanitizer: ": ["pid"],
}
DROPPED = [rule_of("HSTREAM_PROGRESS", 3), rule_of("HSTREAM_SEEK_INFERENCE", 0), "line " + CLIP, "line " + SCANNER, "line " + PERF]
# What a comparison has to see when only one side prints it: no rule that drops may take one of these lines, and
# each is kept. A complaint of GLib's or GStreamer's is one under every name a process has: `process` is what
# GLib calls the application until the application has set its program's name.
MUST_KEEP = [
    "(hstream-cli:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed",
    "(process:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed",
    "(player-model-builder:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed",
    "(hstream-cli:4711): GLib-WARNING **: 20:14:51.123: something is not right",
    "(process:4711): GLib-GObject-WARNING **: 20:14:51.123: invalid cast from 'GstElement' to 'GstBin'",
    "(hstream-process-guard:4711): GLib-CRITICAL **: 20:14:51.123: g_main_loop_run: assertion 'loop != NULL' failed",
    "** (process:4711): CRITICAL **: 20:14:51.123: a complaint under no library's name",
    "(hstream-cli:4711): GLib-ERROR **: 20:14:51.123: failed to allocate 8 bytes",
    "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_element_set_state: assertion 'GST_IS_ELEMENT (element)' failed",
    "(hstream-cli:4711): GStreamer-WARNING **: 20:14:51.123: Element 'src' already has parent",
    "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == GST_FORMAT_TIME' failed",
    # What the plugin scanner says beyond its two lines: a plugin of the build itself that does not load, and a
    # programming error.
    "(gst-plugin-scanner:4711): GStreamer-WARNING **: 20:14:51.123: Failed to load plugin '/build/execroot/_main/bazel-out/k8-opt/bin/"
    "src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so': undefined symbol: _ZN2hm9fieldmask4LoadEv",
    "(gst-plugin-scanner:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_class_install_property: assertion "
    "'class->set_property != NULL' failed",
    "(gst-plugin-scanner:4711): GStreamer-WARNING **: 20:14:51.123: Failed to load plugin "
    "'/opt/nvidia/deepstream/deepstream/lib/gst-plugins/libnvdsgst_infer.so': libnvinfer.so.10: cannot open shared object file: "
    "No such file or directory",
    "ERROR from src_elem: Resource not found.",
    "WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.",
    "** ERROR: <handle_intr:4850>: User Interrupted.. ",
    "** ERROR: <operator():77>: Failed to set pipeline to PAUSED",
    "** WARN: <parse_tiled_display:1851>: Unknown key 'rows' for group [tiled-display] ",
    "ERROR: [TRT]: [scopedCudaResources.cpp::~ScopedCudaEvent::24] Error Code 1: Cuda Runtime (In ~ScopedCudaEvent)",
    "ERROR: [TRT]: 1: [cudaDriverHelpers.cpp::operator()::110] Error Code 1: Cuda Driver (In operator())",
    "WARNING: [TRT]: Using an engine plan file across different models of devices is not recommended",
    "ERROR: cudaEventDestroy failed, cuda err_no:702, err_str:cudaErrorLaunchTimeout",
    "ERROR: Failed to synchronize on cuda copy-coplete-event, cuda err_no:702, err_str:cudaErrorLaunchTimeout",
    "[WARN ] 2026-12-25 22:10:11 (:cudaErrorLaunchTimeout)",
    "[ERROR] 2026-12-25 22:10:11 Error destroying cuda device: VPI_ERROR_INTERNAL: (:cudaErrorLaunchTimeout)",
    "terminate called after throwing an instance of 'nv::cuda::RuntimeException'",
    "==4711==ERROR: AddressSanitizer: heap-use-after-free on address 0x602000000010 at pc 0x55d5 bp 0x7ffd sp 0x7ffd",
    "==4711==WARNING: MemorySanitizer: use-of-uninitialized-value",
    "==4711==ERROR: LeakSanitizer: detected memory leaks",
    "SUMMARY: AddressSanitizer: heap-use-after-free PipelineApp.cpp:77 in main",
    "SUMMARY: ThreadSanitizer: data race PipelineApp.cpp:77 in run",
    "Segmentation fault", "Segmentation fault (core dumped)", "Aborted (core dumped)", "Bus error",
    "Traceback (most recent call last):",
]
# A line that begins as one the table drops, and is another: no rule drops it. No rule keeps it either, so it is
# not compared, and a comparison lists it when one side alone has it.
BEGINS_AS_DROPPED = [
    "**PERF:  the application is out of memory",
    "**PERF: ",
    "**PERF:  7.76 (7.66)\t | Video 00:00:00/00:00:05 | Left 00:00:04 | ETA --:--:-- | warming up | [===---] 11.3% and an error",
    "**PERF:  7.76 (7.66)\t | Video 00:00:00/00:00:05 | Left 00:00:04 | ETA --:--:-- | on fire | [===---] 11.3%",
    "**PERF:  Output FPS (Avg)\tProgress\tRemaining\tETA\tSpeed\tErrors\t",
]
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
        # Each rule that drops is written for whole lines, and its case is such a line.
        for rule in self.rules():
            if not rule["keep"]:
                self.assertTrue(sessions.whole_line(rule["when"].pattern if "when" in rule else rule["id"][len("line "):]), rule["id"])
        # The plugin scanner's rule is for two lines, and both are here.
        for line in SCANNED:
            form = exactly(line)
            self.assertEqual((form.sections.get(sessions.RECORDS, []), form.times), ([], {"line " + SCANNER: 1}))

    def test_no_rule_that_drops_takes_a_line_a_comparison_has_to_see(self):
        drops = [rule for rule in self.rules() if not rule["keep"]]
        self.assertEqual(len(drops), 5)
        for line in MUST_KEEP:
            with self.subTest(line=line[:70]):
                for rule in drops:
                    expression = rule["when"] if "when" in rule else rule["match"]
                    self.assertIsNone(sessions.found_in(rule, expression, line), rule["id"])
                # And a rule keeps it: a recording that has the line differs from one that has not.
                form = exactly(line)
                self.assertEqual(len(form.sections.get(sessions.RECORDS, [])), 1)
                self.assertEqual(form.dropped, set())
                self.assertNotEqual(form.text(), exactly("").text())
        for line in BEGINS_AS_DROPPED:
            with self.subTest(line=line[:70]):
                form = exactly(line)
                self.assertEqual((form.sections.get(sessions.RECORDS, []), form.times, len(form.dropped)), ([], {}, 1))
        # A complaint is kept by what it is, under any name its process has, and reads the same under each
        # but for the name.
        forms = {name: exactly(f"({name}:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion failed").sections[sessions.RECORDS]
                 for name in ("hstream-cli", "process", "gst-plugin-scanner", "player-model-builder", "exe", "a.out", "python3.12")}
        self.assertEqual(forms["process"], ["(process:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion failed"])
        self.assertEqual(len({str(form) for form in forms.values()}), len(forms))
        # The one complaint that comes and goes is dropped as it is printed, and in no other form.
        clip = "(hstream-cli:4711): GStreamer-CRITICAL **: 20:14:51.123: gst_segment_clip: assertion 'segment->format == format' failed"
        self.assertEqual(exactly(clip).sections.get(sessions.RECORDS, []), [])
        for other in (clip + " ", clip.replace("hstream-cli", "process"), clip.replace("CRITICAL", "WARNING"), clip + " again"):
            self.assertEqual(len(exactly(other).sections.get(sessions.RECORDS, [])), 1, other)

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
        # The command takes the two directories, and says the same with the same status.
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            self.assertEqual(sessions.main(["compare", str(self.directory / "base"), str(self.directory / "head")]), 0)
        self.assertEqual(printed.getvalue().splitlines(), said.splitlines())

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
    KNOWN = "known: the crash of a browser's seek, at master before 883f9d28d (since 2026-12-25)"

    def known(self, printed=None, steps=None, end="signal SIGSEGV"):
        value, text = recording(self.CRASH if printed is None else printed, steps=self.CRASHED if steps is None else steps, end=end)
        return TABLE.known_failure(value, sessions.normal_form(value, text, TABLE))

    def test_masters_crash_in_a_browsers_seek_is_known_by_its_signature(self):
        self.assertEqual(self.known(), "the crash of a browser's seek, at master before 883f9d28d (since 2026-12-25)")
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

    # What a hand can make of a recording.json: (what is changed, the value), each refused as no recording.
    MISSHAPEN = (
        ("session", 5), ("session", []), ("session", {}), ("session", {"name": 5}), ("session", {"name": "../x"}), ("session", {"name": ""}),
        ("session", {"name": "made-up", "description": 5}), ("lines", 5), ("lines", [5]), ("lines", [{"match": 5, "why": "x"}]),
        ("lines", [{"match": "x"}]), ("steps", 5), ("steps", "x"), ("steps", [5]), ("steps", [{}]), ("steps", [{"step": 5, "outcome": "x"}]),
        ("steps", [{"step": "x", "outcome": 5}]), ("steps", [{"step": "wait /x/ within 5 s", "outcome": "matched", "line": "x"}]),
        ("steps", [{"step": "wait /x/ within 5 s", "outcome": "matched", "line": True}]), ("end", 5), ("end", None), ("end", []),
        ("arguments", 5), ("arguments", [5]), ("arguments", "x"), ("environment", 5), ("environment", []), ("environment", {"a": 5}),
        ("environment", {"HOME": None}), ("roots", 5), ("roots", {"work": 5}), ("cli", 5), ("cli", {}), ("cli", {"path": 5, "sha256": "x"}),
        ("cli", {"path": "x"}), ("per_run", 5), ("per_run", {"port": 5}), ("window_ids", 5), ("window_ids", {"a": 5}), ("left", 5),
        ("left", {"home": 5.5}), ("left", {"home": [5]}), ("left", {"home": "x"}), ("left", {"processes": "x"}), ("left", {"processes": True}),
        ("game", 5), ("game", [5]), ("beside", 5), ("beside", [5]), ("output", 5), ("output", [5]), ("fixture", 5), ("fixture", [5]),
        ("seeds", 5), ("seeds", {"state": 5}), ("seeds", {"chapters": 5}), ("seeds", {"chapters": [5]}), ("host", 5), ("started", 5),
    )

    def test_a_recording_a_hand_has_changed_into_another_shape_is_no_recording(self):
        # The recorder writes recording.json, and a hand can edit it. What the comparison reads of it is held to
        # its kind: a file of another shape is said to be no recording, in one line, and nothing of it is read half.
        wrote = self.write("good/made-up/1")
        good = json.loads((wrote / sessions.RECORDING).read_text())
        self.assertIsNone(sessions.misshapen(good))
        for number, (key, value) in enumerate(self.MISSHAPEN + (("session", None), ("steps", None), ("end", None))):
            with self.subTest(key=key, value=value):
                changed = self.write(f"shape{number}/made-up/1")
                shape = {name: given for name, given in good.items() if name != key} if value is None and number >= len(self.MISSHAPEN) \
                    else good | {key: value}
                (changed / sessions.RECORDING).write_text(json.dumps(shape))
                for command in (lambda: self.compare(f"shape{number}"), lambda: self.compare("good", f"shape{number}"),
                                lambda: sessions.read_recording(changed)):
                    with self.assertRaises(sessions.Refused) as refusal:
                        command()
                    self.assertIn(f"{changed} is not a recording: ", str(refusal.exception))
                    self.assertNotIn("\n", str(refusal.exception))
        # What is said names the key and the kind it is to be of.
        for key, value, said in (("session", 5, "its session is not a mapping"), ("steps", "x", "its steps is not a list"),
                                 ("end", [], "its end is not a text")):
            self.assertEqual(sessions.misshapen(good | {key: value}), said)
        for number, whole in enumerate(([], 5, "x", None, {})):
            changed = self.write(f"whole{number}/made-up/1")
            (changed / sessions.RECORDING).write_text(json.dumps(whole))
            with self.assertRaises(sessions.Refused) as refusal:
                self.compare(f"whole{number}")
            self.assertRegex(str(refusal.exception), r"is not a recording: it (holds no mapping|has no session)")
        # Nesting no parser follows is no recording either.
        (changed / sessions.RECORDING).write_text("[" * 100000)
        with self.assertRaises(sessions.Refused) as refusal:
            self.compare(f"whole{number}")
        self.assertIn("is not a recording: ", str(refusal.exception))
        self.assertLess(len(str(refusal.exception)), 600)
        # What an earlier recorder did not write may be missing, and a key this tool does not read may be anything.
        for name, shape in (("less", {key: value for key, value in good.items() if key in ("format", "session", "steps", "end", "lines")}),
                            ("more", good | {"told": 5, "process": "x", "something": [5]})):
            changed = self.write(f"{name}/made-up/1")
            (changed / sessions.RECORDING).write_text(json.dumps(shape))
            self.assertEqual(self.compare("good", name)[0], 0)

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
        # The one complaint that comes and goes and the plugin scanner's two lines are dropped whole, however often
        # they come. A head that prints them in every recording, against a base that never does, is equal, and is told.
        seek = textwrap.dedent(SEEK)
        scanned = "".join(line + "\n" for line in SCANNED)
        for number in (1, 2):
            self.write(f"base/made-up/{number}", seek)
            self.write(f"head/made-up/{number}", self.CLIP_LINE * (4 * number) + scanned + seek)
        status, said = self.compare("base", "head")
        self.assertEqual(status, 0)
        failed = ("(gst-plugin-scanner:#): GStreamer-WARNING **: #:#:#.#: Failed to load plugin '{}/libnvdsgst_inferserver.so': "
                  "libgrpcclient.so: cannot open shared object file: No such file or directory")
        self.assertEqual(said.splitlines(), [
            "session made-up: 4 recordings equal (2 base, 2 head)",
            "session made-up: lines that no rule keeps and only one side prints, which are not compared",
            "  only head: " + failed.format("/opt/nvidia/deepstream/deepstream/lib/gst-plugins"),
            "  only head: " + failed.format("/usr/lib/aarch#-linux-gnu/gstreamer-#.#/deepstream"),
            "  only head: " + failed.format("/usr/lib/x#_#-linux-gnu/gstreamer-#.#/deepstream"),
            "  only head: (hstream-cli:#): GStreamer-CRITICAL **: #:#:#.#: gst_segment_clip: assertion 'segment->format == format' failed",
            summary(4, 4),
        ])
        # In some recordings of the base they come and go there too, and nothing is listed.
        self.write("base/made-up/3", self.CLIP_LINE + scanned + seek)
        self.assertEqual(self.compare("base", "head"), (0, "session made-up: 5 recordings equal (3 base, 2 head)\n" + summary(5, 5)))

    def test_what_else_a_process_complains_of_is_kept_whatever_the_process_is_called(self):
        # A rule drops the lines it was written for and no other. The application's own complaint under the name
        # GLib gives a process before the program has set its own, a helper's, and what else the plugin scanner
        # says, in one recording of the head: each is a difference, and is shown.
        seek = textwrap.dedent(SEEK)
        self.write("base/made-up/1", seek)
        self.write("base/made-up/2", self.CLIP_LINE + "".join(line + "\n" for line in SCANNED) + seek)
        self.assertEqual(self.compare("base")[0], 0)
        for name, line, kept in (
                ("another", self.CLIP_LINE.replace("gst_segment_clip", "gst_segment_do_seek"),
                 "(hstream-cli:*): GStreamer-CRITICAL **: *: gst_segment_do_seek: assertion 'segment->format == format' failed"),
                ("early", "(process:4711): GLib-GObject-CRITICAL **: 20:14:51.123: g_object_unref: assertion 'G_IS_OBJECT (object)' failed\n",
                 "(process:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion 'G_IS_OBJECT (object)' failed"),
                ("helper", "(stand-in-helper:4713): GLib-CRITICAL **: 20:14:51.123: g_strdup: assertion 'str != NULL' failed\n",
                 "(stand-in-helper:*): GLib-CRITICAL **: *: g_strdup: assertion 'str != NULL' failed"),
                ("plugin", "(gst-plugin-scanner:975831): GStreamer-WARNING **: 23:59:13.103: Failed to load plugin '/build/libnvdsgst_dsfieldmask.so': "
                 "undefined symbol: _ZN2hm9fieldmask4LoadEv\n",
                 "(gst-plugin-scanner:*): GStreamer-WARNING **: *: Failed to load plugin '/build/libnvdsgst_dsfieldmask.so': "
                 "undefined symbol: _ZN2hm9fieldmask4LoadEv"),
                ("scanner", "(gst-plugin-scanner:975831): GLib-GObject-CRITICAL **: 23:59:13.103: g_object_class_install_property: assertion "
                 "'class->set_property != NULL' failed\n",
                 "(gst-plugin-scanner:*): GLib-GObject-CRITICAL **: *: g_object_class_install_property: assertion 'class->set_property != NULL' failed"),
                ("longer", SCANNED[0] + " and more\n", SCANNED[0].replace("975831", "*").replace("23:59:13.103", "*") + " and more")):
            with self.subTest(complaint=name):
                self.write(f"{name}/made-up/1", seek)
                # In a work directory's first recording alone, as the scanner's lines are.
                self.write(f"{name}/made-up/2", line + seek)
                status, said = self.compare("base", name)
                self.assertEqual(status, 1)
                self.assertIn(f"        only head: {kept} (output.log line 1)", said.splitlines())
                self.assertEqual(self.compare(name)[0], 1)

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
            "session made-up: not compared: its recordings were made under 2 session files or formats of the recorder "
            "(000000000000, format 3 made 2 base; 111111111111, format 3 made 1 head). Record every side under one session "
            "file, with one recorder",
            "session other: 2 recordings equal (1 base, 1 head)",
            "5 recordings of 2 sessions: 2 ran to their end and are equal, 0 differ, 0 set aside, 3 not compared",
        ])
        # In one directory too, and whatever else the recordings hold.
        self.write("mixed/made-up/1")
        self.write("mixed/made-up/2", session={"name": "made-up", "sha256": "1" * 64, "description": ""})
        status, said = self.compare("mixed")
        self.assertEqual(status, 2)
        self.assertIn("not compared: its recordings were made under 2 session files or formats of the recorder "
                      "(000000000000, format 3 made 1 first; 111111111111, format 3 made 1 first)", said)
        # A recording its recorder did not finish names no file, and is set aside as it was.
        (self.write("base/other/2", name="other") / sessions.RECORDING).unlink()
        status, said = self.compare("base/other", "head/other")
        self.assertEqual(status, 3)
        self.assertNotIn("not compared", said)

    def test_recordings_of_two_recorders_are_not_compared(self):
        # A recorder of an earlier format gave its application the caller's home, and other directories: what the
        # application then prints and leaves is another session's, under one session file too.
        self.write("base/made-up/1", format=2)
        self.write("head/made-up/1")
        status, said = self.compare("base", "head")
        self.assertEqual(status, 2)
        self.assertEqual(said.splitlines(), [
            "session made-up: not compared: its recordings were made under 2 session files or formats of the recorder "
            "(000000000000, format 2 made 1 base; 000000000000, format 3 made 1 head). Record every side under one session "
            "file, with one recorder",
            "2 recordings of 1 sessions: 0 ran to their end and are equal, 0 differ, 0 set aside, 2 not compared",
        ])
        # Recordings of one earlier recorder are compared as they were.
        for format_ in (1, 2):
            self.write(f"old{format_}-base/made-up/1", format=format_)
            self.write(f"old{format_}-head/made-up/1", format=format_)
            self.assertEqual(self.compare(f"old{format_}-base", f"old{format_}-head")[0], 0)

    def test_a_recording_that_names_no_session_file_is_not_compared(self):
        # Every recorder wrote its session file's hash. A recording without one cannot be told to be of the session
        # its directory is named for: it is not taken for one of the other side's file.
        for name, session in (("none", {"name": "made-up", "description": ""}),
                              ("empty", {"name": "made-up", "sha256": "", "description": ""}),
                              ("null", {"name": "made-up", "sha256": None, "description": ""}),
                              ("short", {"name": "made-up", "sha256": "0" * 63, "description": ""}),
                              ("capitals", {"name": "made-up", "sha256": "A" * 64, "description": ""}),
                              ("a number", {"name": "made-up", "sha256": 0, "description": ""})):
            with self.subTest(named=name):
                self.write(f"{name}-base/made-up/1")
                self.write(f"{name}-head/made-up/1", session=session)
                status, said = self.compare(f"{name}-base", f"{name}-head")
                self.assertEqual(status, 2)
                self.assertEqual(said.splitlines(), [
                    "session made-up: not compared: its recordings were made under 2 session files or formats of the recorder "
                    "(no session file named, format 3 made 1 head; 000000000000, format 3 made 1 base). Record every side "
                    "under one session file, with one recorder",
                    "2 recordings of 1 sessions: 0 ran to their end and are equal, 0 differ, 0 set aside, 2 not compared",
                ])
                # Both sides without one: nothing says that they are one session.
                self.write(f"{name}-other/made-up/1", session=session)
                status, said = self.compare(f"{name}-other", f"{name}-head")
                self.assertEqual(status, 2)
                self.assertEqual(said.splitlines()[0], "session made-up: not compared: its recordings name no session file "
                                 "(no session file named, format 3 made 1 base, 1 head). A recording names the session file it "
                                 "was made under by the file's hash")
                # And one directory of such recordings.
                self.assertEqual(self.compare(f"{name}-head")[0], 2)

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

    They are fixtures of the comparison: what the table's rules, the lanes and the statuses are held to. They
    are not a description of today's application, which has moved on from that master.

    `rtx-4090` and `jetson` hold recordings of the sessions by the recorder of round 3, whose
    application had its caller's home: on the RTX 4090 the thirteen sessions without a window, on the Jetson
    three of those and the three desktop sessions under the Jetson's own display. `rtx-4090/seek/11` is the
    first recording that was made in a new work directory: its launch built GStreamer's registry of plugins.
    `jetson-first-launch` holds two recordings of `keys` by the recorder as it is, whose application has a home
    of its own: the first launch in a new work directory on the Jetson, and the next. `rtx-4090-round-1` and
    `jetson-round-1` hold recordings of round 1, by the recorder as it was then, the three
    desktop sessions under a window among them: they are kept for what they show of the application, which a
    later session file does not change. `rtx-4090-NAME` is a scratch build with one edit, recorded under the
    sessions as they were in the third round; `b-drop` needs a window and is of the first round. Each directory
    holds the recordings of one build, by the hash of the binary they name.
    """

    maxDiff = None
    CURRENT = ("rtx-4090", "jetson")
    # What the table lets through with no two recordings to show for it: the place in the source that prints
    # a line of the application's own. Recordings of one build cannot differ in it. A cut moves it, and the
    # plan's cuts are what the comparison is for. And a sanitizer's process number and the date before a line
    # of the SDK's vision library: no kept recording has either line, and each value is one of a kind that is
    # told by its form alone.
    NOT_SEEN_TO_VARY = [
        (r"line ^\*\* ERROR: <{source}>: ", "the source taken out"),
        (r"line ^\*\* INFO: <{source}>: Pipeline (?:ready|running|paused|stopped)$", "the source taken out"),
        (r"line ^\*\* WARN: <{source}>: ", "the source taken out"),
        (r"line ^=={pid}==(?:ERROR|WARNING): [A-Za-z]+Sanitizer: ", "the pid taken out"),
        (r"line ^\[(?:ERROR|WARN )\] {date} ", "the date taken out"),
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

    def test_the_first_launch_in_a_new_work_directory_equals_the_next_on_the_jetson_too(self):
        # The plugin scanner runs in the launch that builds GStreamer's registry, and says its two lines there.
        # The second names the place the Jetson has the plugin at. With the rule as it stood before that place
        # was in it, the line is a complaint like any other, and the two recordings differ.
        where = RECORDINGS / "jetson-first-launch/keys"
        first, second = kept(where / "1"), kept(where / "2")
        self.assertEqual(first.text(), second.text())
        said = [(where / number / sessions.OUTPUT).read_text() for number in "12"]
        self.assertEqual([text.count("(gst-plugin-scanner:") for text in said], [2, 0])
        self.assertIn("'/usr/lib/aarch64-linux-gnu/gstreamer-1.0/deepstream/libnvdsgst_inferserver.so'", said[0])
        document = yaml.safe_load(sessions.TABLE.read_text())
        rule = [line for line in document["lines"] if "gst-plugin-scanner" in line["match"]]
        self.assertEqual(len(rule), 1)
        self.assertIn("(?:x86_64|aarch64)", rule[0]["match"])
        rule[0]["match"] = rule[0]["match"].replace("(?:x86_64|aarch64)", "x86_64")
        narrower = sessions.Table(document)
        self.assertNotEqual(kept(where / "1", narrower).text(), kept(where / "2", narrower).text())
        self.assertEqual(kept(RECORDINGS / "rtx-4090/seek/11", narrower).text(), kept(RECORDINGS / "rtx-4090/seek/11").text())
        # The two are of the recorder as it is: the application's home is its own, and it left nothing there.
        for number in "12":
            value = json.loads((where / number / sessions.RECORDING).read_text())
            self.assertEqual((value["format"], value["environment"]["HOME"], value["roots"]["home"], value["left"]["home"], value["fixture"]),
                             (3, "/home/user", "/home/user", [], []))
            self.assertEqual({name: given for name, given in value["seeds"].items() if name != "chapters"},
                             {"state": "/given/state", "models": "/given/models", "engines": "/given/engines"})
        # The kept recordings of the earlier rounds are of the recorders before.
        formats = {path.parent.parent.parent.name: json.loads(path.read_text())["format"] for path in RECORDINGS.rglob(sessions.RECORDING)}
        self.assertEqual({name for name, format_ in formats.items() if format_ == 3}, {"jetson-first-launch"})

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
        # What a crash, a sanitizer and a helper's interpreter print, and the errors and warnings of CUDA, of
        # TensorRT and of the SDK's vision library in their own words: no kept recording is of a run that
        # printed one. Each is kept so that a head that prints one differs from a base that does not.
        r"line ^(?:ERROR|WARNING): ",
        r"line ^\[(?:ERROR|WARN )\] {date} ",
        r"line ^terminate called ",
        r"line ^=={pid}==(?:ERROR|WARNING): [A-Za-z]+Sanitizer: ",
        r"line ^SUMMARY: [A-Za-z]+Sanitizer: ",
        r"line ^(?:Segmentation fault|Aborted|Bus error|Illegal instruction|Floating point exception)(?: \(core dumped\))?$",
        r"line ^Traceback \(most recent call last\):$",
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
        # Tried once: the recording of the scratch build whose refused seek gives another reason, copied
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
                      "browser's seek, at master before 883f9d28d (since 2026-12-25)", told.splitlines())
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

    def test_what_a_hand_changed_in_a_recording_is_seen(self):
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
    # What the recording was given from outside its work directory: in the account's home and beside the work directory.
    STATE = HOME + "/games/golden/_hockeymon"
    CHAPTERS = HOME + "/Videos/seed"
    MODELS = "/var/tmp/somebodys-work/models"
    ENGINES = HOME + "/.hstream/tensorrt"
    COMMON = f"""\
        HStream diagnostics: {WORK}/run/state/hstream/diagnostics/run-1-hstream-cli-2
        HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid={DEVICE} gpu_name=NVIDIA_GeForce_RTX_4090
        TensorRT engine cache hit: "{{engines}}/0940-93ca-RTX/roles.onnx_b2_gpu0_fp32.engine"
        HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path={WORK}/run/output/session/program.mkv
        Removed 15 control-point-dependent stitch artifact file(s) from "{WORK}/games/session"
        runtime plugins of {BUILD}/execroot/_main/bazel-out/k8-opt/bin/src/gst-plugins read by somebody on tower
        runtime device {GPU} at 0a:1b:2c:3d:4e:5f and 0A-1B-2C-3D-4E-5F for run {RUN}
        runtime settings of {{home}}/.config/hstream-ui and /run/user/1000/bus
        """
    PRINTED = COMMON.format(engines=WORK + "/tensorrt", home=WORK + "/run/home") + f"""\
        runtime model {MODELS}/roles.onnx, the state of {STATE} and the chapter {CHAPTERS}/GX010106.MP4
        """
    # As an application of the recorders before the third printed it: its home was the caller's.
    PRINTED_BEFORE = COMMON.format(engines="/var/tmp/somebodys-work/trt", home=HOME)

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)

    def written(self, value, output, name):
        source = self.directory / name
        source.mkdir()
        (source / sessions.RECORDING).write_text(json.dumps(value))
        (source / sessions.OUTPUT).write_text(output)
        return source

    def recorded(self, printed=PRINTED, name="source", seeds=None, **more):
        """A recording as the recorder leaves it on somebody's machine."""
        cli = self.BUILD + "/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli"
        work = self.WORK
        seeds = seeds or {"state": self.STATE, "chapters": [self.CHAPTERS + "/GX010106.MP4", self.CHAPTERS + "/GX010107.MP4"],
                          "models": self.MODELS, "engines": self.ENGINES}
        said = {
            "host": "tower", "cli": {"path": cli, "sha256": "1" * 64},
            "arguments": [cli, "-g", "session", "--web-preview-run-id=" + self.RUN],
            "environment": {"HOME": work + "/run/home", "USER": "somebody", "LOGNAME": "somebody", "TMPDIR": work + "/run/tmp",
                            "DISPLAY": ":1", "XAUTHORITY": work + "/run/home/.Xauthority", "CUDA_CACHE_PATH": work + "/cuda-cache",
                            "HSTREAM_USER_CONFIG_SNAPSHOT": work + "/run/given/reference_run_user_config.yaml",
                            "ALSA_CONFIG_PATH": work + "/run/given/silent-sound.conf",
                            "HSTREAM_TENSORRT_CACHE_DIR": work + "/tensorrt", sessions.MARK: "4711.1798218692118477123"},
            "roots": {"game": work + "/games/session", "home": work + "/run/home", "output": work + "/run/output",
                      "state": work + "/run/state", "tmp": work + "/run/tmp", "given": work + "/run/given",
                      "cuda-cache": work + "/cuda-cache", "tensorrt": work + "/tensorrt", "work": work},
            "seeds": seeds,
        }
        value, output = recording(printed, **(said | more))
        return self.written(value, output, name)

    def recorded_before(self, format_, name="source", printed=PRINTED_BEFORE):
        """A recording as a recorder before the third left it: the application had the caller's home, the tool's
        two files where they lay, and the engine cache it was given itself."""
        cli = self.BUILD + "/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli"
        scripts = self.HOME + "/src/hstream/scripts"
        value, output = recording(
            printed, host="tower", cli={"path": cli, "sha256": "1" * 64}, format=format_,
            arguments=[cli, "-g", "session", "--web-preview-run-id=" + self.RUN],
            environment={"HOME": self.HOME, "USER": "somebody", "LOGNAME": "somebody", "TMPDIR": self.WORK + "/run/tmp",
                         "XAUTHORITY": "/run/user/1000/gdm/Xauthority",
                         "HSTREAM_USER_CONFIG_SNAPSHOT": scripts + "/reference_run_user_config.yaml",
                         "ALSA_CONFIG_PATH": scripts + "/sessions/silent-sound.conf",
                         "HSTREAM_TENSORRT_CACHE_DIR": "/var/tmp/somebodys-work/trt"},
            roots={"game": self.WORK + "/games/session", "output": self.WORK + "/run/output", "state": self.WORK + "/run/state",
                   "tmp": self.WORK + "/run/tmp", "tensorrt": "/var/tmp/somebodys-work/trt", "work": self.WORK, "home": self.HOME})
        return self.written(value, output, name)

    KEPT = f"""\
        HStream diagnostics: /work/run/state/hstream/diagnostics/run-1-hstream-cli-2
        HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid={sessions.NO_DEVICE} gpu_name=NVIDIA_GeForce_RTX_4090
        TensorRT engine cache hit: "{{engines}}/0940-93ca-RTX/roles.onnx_b2_gpu0_fp32.engine"
        HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path=/work/run/output/session/program.mkv
        Removed 15 control-point-dependent stitch artifact file(s) from "/work/games/session"
        runtime plugins of /build/execroot/_main/bazel-out/k8-opt/bin/src/gst-plugins read by user on host
        runtime device {sessions.NO_GPU} at {sessions.NO_HARDWARE_ADDRESS} and 02-00-00-00-00-00 for run {RUN}
        runtime settings of {{home}}/.config/hstream-ui and /run/user/0/bus
        """

    def held(self, source, form):
        """What holds of every kept recording: nothing names the machine or the person, and what is compared of
        the copy is what was compared of the original."""
        for name in (sessions.OUTPUT, sessions.RECORDING, sessions.KEPT_FORM):
            left = (self.directory / "kept" / name).read_text()
            self.assertEqual(sessions.identifying(left, ["somebody", "tower"], [self.RUN]), [], name)
            self.assertNotIn("somebodys-work", left)
            self.assertNotIn(self.HOME, left)
        self.assertEqual((self.directory / "kept" / sessions.KEPT_FORM).read_text(), form.text())
        self.assertEqual(form.text(), kept(self.directory / "kept").text())
        original = kept(source).sections[sessions.RECORDS]
        self.assertEqual(form.sections[sessions.RECORDS][2:4], original[2:4])
        self.assertEqual(original[2], 'HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc '
                                      'path={output}/session/program.mkv')
        self.assertEqual(original[3], 'Removed 15 control-point-dependent stitch artifact file(s) from "{game}"')

    def test_what_names_the_machine_and_the_person_is_replaced(self):
        source = self.recorded()
        form = sessions.keep_recording(source, self.directory / "kept", TABLE)
        output = (self.directory / "kept" / sessions.OUTPUT).read_text()
        # The copies of the tool's two files and the engine cache are the work directory's, and the application's
        # home there is nobody's. What it was given from outside is named for what it is, wherever it lay.
        self.assertEqual(output, textwrap.dedent(self.KEPT.format(engines="/work/tensorrt", home="/home/user")
                                                 + "        runtime model /given/models/roles.onnx, the state of /given/state "
                                                 "and the chapter /given/chapters/GX010106.MP4\n"))
        value = json.loads((self.directory / "kept" / sessions.RECORDING).read_text())
        self.assertEqual(value["host"], "host")
        self.assertEqual(value["cli"]["path"], "/build/execroot/_main/bazel-out/k8-opt/bin/src/apps/hstream-cli/hstream-cli")
        self.assertEqual(value["environment"], {
            "HOME": "/home/user", "USER": "user", "LOGNAME": "user", "TMPDIR": "/work/run/tmp",
            "DISPLAY": ":1", "XAUTHORITY": "/home/user/.Xauthority", "CUDA_CACHE_PATH": "/work/cuda-cache",
            "HSTREAM_USER_CONFIG_SNAPSHOT": "/work/run/given/reference_run_user_config.yaml",
            "ALSA_CONFIG_PATH": "/work/run/given/silent-sound.conf", "HSTREAM_TENSORRT_CACHE_DIR": "/work/tensorrt",
            # The recording's own mark is a process number and a time of the recorder's.
            sessions.MARK: "0.0"})
        self.assertEqual(value["roots"], {"game": "/work/games/session", "home": "/home/user", "output": "/work/run/output",
                                          "state": "/work/run/state", "tmp": "/work/run/tmp", "given": "/work/run/given",
                                          "cuda-cache": "/work/cuda-cache", "tensorrt": "/work/tensorrt", "work": "/work"})
        self.assertEqual(value["seeds"], {"state": "/given/state", "chapters": ["/given/chapters/GX010106.MP4", "/given/chapters/GX010107.MP4"],
                                          "models": "/given/models", "engines": "/given/engines"})
        self.held(source, form)

    def test_a_recording_without_seeds_and_one_whose_seeds_lie_inside_each_other_are_kept(self):
        # A recording that was given no models and no engine cache names none. Seeds that lie inside each other
        # are each named whole: the longest directory is replaced first.
        source = self.recorded(seeds={"state": self.STATE, "chapters": [self.CHAPTERS + "/GX010106.MP4"], "models": None, "engines": None},
                               printed=self.COMMON.format(engines=self.WORK + "/tensorrt", home=self.WORK + "/run/home"))
        sessions.keep_recording(source, self.directory / "kept-none", TABLE)
        value = json.loads((self.directory / "kept-none" / sessions.RECORDING).read_text())
        self.assertEqual(value["seeds"], {"state": "/given/state", "chapters": ["/given/chapters/GX010106.MP4"], "models": None, "engines": None})
        inside = self.recorded(name="inside", seeds={"state": self.HOME + "/seeds/state", "chapters": [self.HOME + "/seeds/GX010106.MP4"],
                                                     "models": self.HOME + "/seeds/state/models", "engines": self.HOME + "/seeds/engines"},
                               printed=f"runtime model {self.HOME}/seeds/state/models/roles.onnx beside {self.HOME}/seeds/state/config.yaml, "
                                       f"{self.HOME}/seeds/GX010106.MP4 and {self.HOME}/seeds/engines/roles.engine\n")
        sessions.keep_recording(inside, self.directory / "kept-inside", TABLE)
        self.assertEqual((self.directory / "kept-inside" / sessions.OUTPUT).read_text(),
                         "runtime model /given/models/roles.onnx beside /given/state/config.yaml, /given/chapters/GX010106.MP4 and "
                         "/given/engines/roles.engine\n")

    def test_a_recording_that_names_another_home_than_the_applications_is_refused(self):
        # The application's home is the work directory's. A recording whose output names the account's home all
        # the same was given something of it: the recording is not kept, where a recording of an earlier recorder
        # had its caller's home rewritten. A home under /home is found by its form, the account's name in it or
        # another. One that lies elsewhere is found as the home of the account that keeps the recording, which
        # is as a rule the account that made it.
        why = "names a home that is not the application's own: {}. The recorder gives the application a home in the work directory"
        for number, (home, line) in enumerate((("/home/somebody", "runtime cache of /home/somebody/.nv/ComputeCache"),
                                               ("/home/another", "runtime reads /home/another/.config"),
                                               ("/root", "runtime reads /root/.cache"),
                                               ("/Users/somebody", "runtime reads /Users/somebody/Library"))):
            with self.subTest(home=home):
                source = self.recorded(textwrap.dedent(self.PRINTED) + line + "\n", name=f"named-{number}")
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.keep_recording(source, self.directory / "kept", TABLE)
                self.assertIn(why.format(home), str(refusal.exception))
                self.assertFalse((self.directory / "kept").exists())
        # In what the recording says of itself too: an environment the session gave, an argument.
        source = self.recorded(name="argument", arguments=["/x/hstream-cli", "--config=/home/somebody/x.yaml"])
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.keep_recording(source, self.directory / "kept", TABLE)
        self.assertIn(why.format("/home/somebody"), str(refusal.exception))
        elsewhere = self.recorded(textwrap.dedent(self.PRINTED) + f"runtime cache of {self.HOME}/.nv/ComputeCache\n", name="elsewhere")
        for home, refused in ((self.HOME, True), (self.HOME + "/", True), ("/srv/people/s", False), ("/srv/people/sbx", False),
                              ("/", False), ("/home/user", False)):
            with self.subTest(home=home), unittest.mock.patch.object(pathlib.Path, "home", return_value=pathlib.Path(home)):
                if (self.directory / "kept").exists():
                    sessions.remove(self.directory / "kept")
                if refused:
                    with self.assertRaises(sessions.Refused) as refusal:
                        sessions.keep_recording(elsewhere, self.directory / "kept", TABLE)
                    self.assertIn(why.format(self.HOME), str(refusal.exception))
                    self.assertFalse((self.directory / "kept").exists())
                else:
                    sessions.keep_recording(elsewhere, self.directory / "kept", TABLE)
        # A home is a path with a name in it: two slashes are enough.
        short = self.recorded(textwrap.dedent(self.PRINTED) + "runtime cache of /export/sb/.nv/ComputeCache\n", name="short")
        with unittest.mock.patch.object(pathlib.Path, "home", return_value=pathlib.Path("/export/sb")):
            with self.assertRaises(sessions.Refused) as refusal:
                sessions.keep_recording(short, self.directory / "kept-short", TABLE)
            self.assertIn(why.format("/export/sb"), str(refusal.exception))
        # A seed, the build and the work directory in that home are named for what they are, and are no reason to refuse.
        with unittest.mock.patch.object(pathlib.Path, "home", return_value=pathlib.Path(self.HOME)):
            sessions.keep_recording(self.recorded(name="seeded"), self.directory / "kept-seeded", TABLE)
        # The home of nobody is the application's own in a kept recording, and one that is kept again is kept.
        sessions.keep_recording(self.directory / "kept-seeded", self.directory / "kept-again", TABLE)
        self.assertEqual((self.directory / "kept-again" / sessions.OUTPUT).read_text(), (self.directory / "kept-seeded" / sessions.OUTPUT).read_text())

    def test_a_recording_that_does_not_say_which_program_it_is_of_is_not_kept(self):
        # What `keep` replaces in a recording it finds by what the recording says of itself: its program's path
        # is where the build lies. A recording.json that a hand took that out of is refused, in one line.
        source = self.recorded(name="no-program")
        document = json.loads((source / sessions.RECORDING).read_text())
        del document["cli"]
        (source / sessions.RECORDING).write_text(json.dumps(document))
        with self.assertRaises(sessions.Refused) as refusal:
            sessions.keep_recording(source, self.directory / "kept", TABLE)
        self.assertIn("does not say which program it is a recording of, and is not kept", str(refusal.exception))
        self.assertNotIn("\n", str(refusal.exception))
        self.assertFalse((self.directory / "kept").exists())

    def test_a_recording_of_an_earlier_recorder_is_kept_as_it_was(self):
        for format_ in (1, 2):
            with self.subTest(format=format_):
                if (self.directory / "kept").exists():
                    sessions.remove(self.directory / "kept")
                source = self.recorded_before(format_, name=f"source-{format_}")
                form = sessions.keep_recording(source, self.directory / "kept", TABLE)
                output = (self.directory / "kept" / sessions.OUTPUT).read_text()
                self.assertEqual(output, textwrap.dedent(self.KEPT.format(engines="/tensorrt", home="/home/user")))
                value = json.loads((self.directory / "kept" / sessions.RECORDING).read_text())
                self.assertEqual(value["environment"], {
                    "HOME": "/home/user", "USER": "user", "LOGNAME": "user", "TMPDIR": "/work/run/tmp",
                    "XAUTHORITY": "/run/user/0/gdm/Xauthority",
                    "HSTREAM_USER_CONFIG_SNAPSHOT": "/scripts/reference_run_user_config.yaml",
                    "ALSA_CONFIG_PATH": "/scripts/sessions/silent-sound.conf", "HSTREAM_TENSORRT_CACHE_DIR": "/tensorrt"})
                self.assertEqual(value["roots"], {"game": "/work/games/session", "output": "/work/run/output", "state": "/work/run/state",
                                                  "tmp": "/work/run/tmp", "tensorrt": "/tensorrt", "work": "/work", "home": "/home/user"})
                self.assertEqual(value["format"], format_)
                self.held(source, form)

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
        ("runtime card at 00000000:01:00.0", "a PCI address, 00000000:01:00.0"),
        ("runtime reads /root/.config", "a home directory, /root"),
        ("runtime reads /Users/another/Library", "a home directory, /Users/another"),
        ("runtime scratch /var/tmp/anothers-scratch/x", "a path under /var/tmp, /var/tmp/anothers-scratch"),
        ("runtime report to another@example.org", "a mail address, another@example.org"),
        ("runtime camera rtsp://viewer:secret@10.1.2.3/stream", "a password in a URL, rtsp://..."),
    ]

    def test_what_the_rewriting_cannot_replace_is_refused_and_named(self):
        for number, (line, expected) in enumerate(self.LEFT):
            with self.subTest(line=line):
                # A recording of an earlier recorder, whose application had the caller's home: another home is
                # one more thing the rewriting cannot replace.
                source = self.recorded_before(2, f"source-{number}", textwrap.dedent(self.PRINTED_BEFORE) + line + "\n")
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.keep_recording(source, self.directory / f"kept-{number}", TABLE)
                self.assertIn("still names a machine or a person after the rewriting: ", str(refusal.exception))
                self.assertIn(expected, str(refusal.exception))
                self.assertFalse((self.directory / f"kept-{number}").exists())
                # A recording of this recorder: a home is refused as one the application was not given.
                source = self.recorded(textwrap.dedent(self.PRINTED) + line + "\n", name=f"now-{number}")
                with self.assertRaises(sessions.Refused) as refusal:
                    sessions.keep_recording(source, self.directory / f"kept-{number}", TABLE)
                if expected.startswith("a home directory, "):
                    self.assertIn("names a home that is not the application's own: " + expected.split(", ")[1], str(refusal.exception))
                else:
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
        # The domain as NVML prints it, of eight digits, and in capitals.
        ("00000000:01:00.0", ["a PCI address, 00000000:01:00.0"]),
        ("pci.bus_id 00000000:0A:00.0 and 0001:0a:00.1", ["a PCI address, 00000000:0A:00.0", "a PCI address, 0001:0a:00.1"]),
        # Twelve digits are no domain, and a time with a fraction is no address.
        ("000000000000:01:00.0 at 0000:01:00.123 and 1:00:00.0", []),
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


def of_the_games_under(directory):
    """The processes whose environment names a game root under a directory: what a recording there started.

    One whose first thread has ended is among them: its environment and whether it is there are read as the
    tool reads them, from its tasks.
    """
    wanted = b"HM_GAME_DIR=" + os.fsencode(str(directory))
    found = []
    for entry in os.listdir("/proc"):
        if entry.isdigit() and int(entry) != os.getpid() and any(one.startswith(wanted) for one in sessions.environment_of(entry)):
            if sessions.there(entry) is not None:
                found.append(int(entry))
    return found


def of_the_case(directory, since):
    """The processes of a case that are there: those that run in its directory or on one of its games, and
    started no earlier than `since`, which is when the case began."""
    return sessions.not_older(set(left_of(directory)) | set(of_the_games_under(directory)), since)


def mark_of(process):
    """The recording's mark a process holds in its environment, or None: what a recording started holds one."""
    for entry in sessions.environment_of(process):
        text = entry.decode("ascii", "replace")
        if re.fullmatch(sessions.MARK_FORM, text):
            return text
    return None


def end_what_runs(directory, since, seconds=10.0):
    """Kills every process of a case, until as many looks in a row as the tool makes find none.

    A case's processes are those of `of_the_case`: what the case started and nothing older. Each signal goes
    through the tool's one place for signals. That refuses this process, what started it and a process older
    than the case, and it sends nothing to a process that neither descends from this one nor holds a
    recording's mark.
    """
    deadline = time.monotonic() + seconds
    nothing = 0
    while time.monotonic() < deadline:
        left = of_the_case(directory, since)
        nothing = 0 if left else nothing + 1
        if nothing == sessions.LOOKS:
            return
        for process in left:
            with contextlib.suppress(OSError):
                sessions.send(signal.SIGKILL, since, process=process, mark=mark_of(process))
        time.sleep(sessions.LOOK_AGAIN)


def watch_a_case(descriptor, directory):
    """What a case's watch does: it reads from the test until the case is done or the test is gone.

    A pipe that closes without `done` is a test that was killed and ran no cleanup: what the case started is
    ended here, as the case's own cleanup would have ended it. Nothing older than this process is.
    """
    since = sessions.started(os.getpid())
    said = b""
    while True:
        block = os.read(descriptor, 64)
        if not block:
            break
        said += block
    if b"done" not in said:
        end_what_runs(directory, since, 30.0)


class Alarm:
    """Sends this process SIGVTALRM when a case has run for `seconds`, and again every `seconds` after that until
    it is cancelled.

    A case whose handler raises at the alarm fails where it hangs. One alarm is not enough: a case goes on
    after a part of it that failed, and what swallows an error where the alarm falls goes on too.
    """

    def __init__(self, seconds):
        self._over = threading.Event()
        self._thread = threading.Thread(target=self._run, args=(seconds,), daemon=True)
        self._thread.start()

    def _run(self, seconds):
        while not self._over.wait(seconds):
            os.kill(os.getpid(), signal.SIGVTALRM)

    def cancel(self):
        self._over.set()


class Watch:
    """A process of this test's beside one case, for a test that is itself killed in the middle of the case.

    It is started before the case starts anything, so what the case starts is no older than it: `since` is
    that moment, for the case's own cleanup. It runs the functions above in an interpreter of its own.
    """

    def __init__(self, directory):
        source = ("import contextlib, os, pathlib, re, signal, sys, time\nsys.path.insert(0, sys.argv[1])\n"
                  "import session_comparison as sessions\n\n\n")
        source += "\n\n".join(inspect.getsource(function) for function in (left_of, of_the_games_under, of_the_case, mark_of,
                                                                             end_what_runs, watch_a_case))
        source += "\n\nwatch_a_case(int(sys.argv[2]), pathlib.Path(sys.argv[3]))\n"
        read, self._write = os.pipe()
        try:
            self._process = subprocess.Popen([sys.executable, "-B", "-c", source, str(HERE), str(read), str(directory)], pass_fds=(read,),
                                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                             start_new_session=True)
        finally:
            os.close(read)
        self.since = sessions.started(self._process.pid)

    def done(self):
        try:
            with contextlib.suppress(OSError):
                os.write(self._write, b"done\n")
        finally:
            os.close(self._write)
        self._process.wait(30)


def guards(recorder):
    """The guards of one recorder's recordings that run now, by their numbers: each runs the tool's `watch`.

    A guard is told its recording's mark, which begins with its recorder's process number. Guards of other
    recorders, of another test that runs on this machine among them, are none of the caller's.
    """
    found = []
    wanted = f"{sessions.MARK}={recorder}.".encode()
    for entry in os.listdir("/proc"):
        try:
            if not entry.isdigit():
                continue
            arguments = pathlib.Path("/proc", entry, "cmdline").read_bytes().split(b"\0")
            if any(b"watch(int(sys.argv[1])" in argument for argument in arguments) and any(
                    argument.startswith(wanted) for argument in arguments):
                found.append(int(entry))
        except OSError:
            continue
    return found


class OneWayOut(unittest.TestCase):
    """The one place where the tool sends a signal, what it refuses, and what a recording's mark is.

    Nothing here ends a process but the stand-ins a case starts and holds itself: what is asked of `send` is
    signal 0, which the kernel checks and delivers to nobody, and each refusal comes before a list is made or
    a process started. These cases run everywhere.
    """

    def setUp(self):
        self.addCleanup(sessions.MADE.clear)
        self.child = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], start_new_session=True)
        self.addCleanup(lambda: (self.child.kill(), self.child.wait()))
        self.since = sessions.started(self.child.pid)
        self.assertIsInstance(self.since, int)

    def test_no_signal_leaves_the_tool_but_through_one_function(self):
        # The file is read for it: `os.kill` and `os.killpg` are called in `send` and nowhere else, and no other
        # call that sends a signal is in the file at all, by any name the standard library has for one.
        tree = ast.parse(pathlib.Path(sessions.__file__).read_text())
        sending = {"kill", "killpg", "terminate", "send_signal", "pthread_kill", "raise_signal", "pidfd_send_signal", "tgkill",
                   "sigqueue", "abort"}
        calls = {}
        for function in tree.body:
            for node in ast.walk(function):
                if isinstance(node, ast.Call):
                    name = node.func.attr if isinstance(node.func, ast.Attribute) else getattr(node.func, "id", "")
                    if name in sending:
                        calls.setdefault(getattr(function, "name", "the module"), []).append(ast.unparse(node.func))
        self.assertEqual(calls, {"send": ["os.kill", "os.killpg"]})
        # No other name for the two either: nothing takes them from `os` under another name, or builds a call.
        source = pathlib.Path(sessions.__file__).read_text()
        self.assertNotRegex(source, r"from os import|import os as|getattr\(os\b|__import__|import_module|\bexec\(|\beval\(")
        # The guard's own program is made of the tool's functions, `send` among them, and of nothing else.
        self.assertIn(sessions.send, sessions.GUARD_RUNS)
        program = "\n".join(inspect.getsource(function) for function in sessions.GUARD_RUNS)
        self.assertEqual(len(re.findall(r"\bos\.kill(?:pg)?\(", program)), 2)

    def test_what_can_be_no_recordings_is_refused_before_anything_is_sent(self):
        child, since = self.child.pid, self.since
        own = {"this process": os.getpid(), "its group": os.getpgrp(), "its session": os.getsid(0), "its parent": os.getppid(),
               "its parent's group": os.getpgid(os.getppid())}
        with unittest.mock.patch.object(sessions.os, "kill") as kill, unittest.mock.patch.object(sessions.os, "killpg") as killpg:
            for target in (0, 1, -1, -child, -os.getpgrp(), None, True, 1.5, str(child)):
                with self.subTest(target=target):
                    for how in ("process", "group"):
                        with self.assertRaisesRegex(ValueError, "no signal is sent to .*: a signal goes to one process or to one group, by "
                                                                "a whole number of 2 or more"):
                            sessions.send(0, since, **{how: target})
            # 2 is the first number that can be a recording's. Where it is none of this test's own, a process of
            # that number is read as any other is, and is none of a recording's; as a group it is none a
            # recording made. Neither is refused for its number.
            if 2 not in own.values():
                self.assertIs(sessions.send(0, since, process=2), False)
                with self.assertRaisesRegex(ValueError, "no signal is sent to the process group 2: no recording of this process made it"):
                    sessions.send(0, since, group=2)
            for what, target in own.items():
                with self.subTest(own=what):
                    sessions.MADE.add(target)
                    # In a namespace of its own this test's parent can be the first process there, and that
                    # one's group a number the namespace does not have: each is refused for its number.
                    said = (f"no signal is sent to {target}: it is this process, its group, its session, its parent or its "
                            "parent's group") if target >= 2 else "by a whole number of 2 or more"
                    for how in ("process", "group"):
                        with self.assertRaisesRegex(ValueError, said):
                            sessions.send(0, since, **{how: target})
            with self.assertRaisesRegex(ValueError, "a signal goes to one process or to one group"):
                sessions.send(0, since)
            with self.assertRaisesRegex(ValueError, "a signal goes to one process or to one group"):
                sessions.send(0, since, process=child, group=child)
            # Without the moment the recording's guard started, nothing is of the recording.
            for moment in (None, True, 1.5, str(since)):
                with self.subTest(since=moment), self.assertRaisesRegex(ValueError, "no signal is sent without the moment"):
                    sessions.send(0, moment, process=child)
            # A process that started before that moment, and a group that holds one.
            with self.assertRaisesRegex(ValueError, f"no signal is sent to the process {child}: it started before the recording's guard"):
                sessions.send(0, since + 1, process=child)
            # A group no recording of this process made, and one it made that holds an older process.
            with self.assertRaisesRegex(ValueError, f"no signal is sent to the process group {child}: no recording of this process made it"):
                sessions.send(0, since, group=child)
            sessions.MADE.add(child)
            with self.assertRaisesRegex(ValueError, f"no signal is sent to the process group {child}: the process {child} of it started "
                                                    "before the recording's guard"):
                sessions.send(0, since + 1, group=child)
            self.assertEqual((kill.call_count, killpg.call_count), (0, 0))
        # What is of the recording is sent its signal, here the one that is delivered to nobody; a process and a
        # group that are gone are sent none, and say so.
        self.assertIs(sessions.send(0, since, process=child), True)
        self.assertIs(sessions.send(0, since, group=child), True)
        self.assertIs(sessions.send(0, since, process=4194303), False)
        sessions.MADE.add(4194303)
        self.assertIs(sessions.send(0, since, group=4194303), False)
        self.assertIsNone(self.child.poll())
        # What the kernel is asked is the number the function was given, a process as a process and a group as
        # a group. It is read here from stand-ins for the kernel's two calls, so nothing is sent: a function that
        # asks the kernel for another number, as -1 or 0, is seen here before it reaches anything.
        with unittest.mock.patch.object(sessions.os, "kill") as kill, unittest.mock.patch.object(sessions.os, "killpg") as killpg:
            self.assertIs(sessions.send(0, since, process=child), True)
            self.assertIs(sessions.send(0, since, group=child), True)
        self.assertEqual((kill.call_args_list, killpg.call_args_list), ([unittest.mock.call(child, 0)], [unittest.mock.call(child, 0)]))

    def test_the_group_of_what_started_the_tool_is_refused_where_it_is_a_number_of_its_own(self):
        # A shell starts a program in its own process group, and that program starts the tool in a session of its
        # own: the tool's parent is then a process whose group has another number than the process, and the
        # tool's own group is a third. The group of the parent is refused as the parent is.
        asks = ("import os, sys\nsys.path.insert(0, sys.argv[1])\nimport session_comparison as tool\n"
                "parent = os.getppid()\ngroup = os.getpgid(parent)\n"
                "print(len({os.getpid(), os.getpgrp(), os.getsid(0), parent, group}) == 3 and group >= 2)\n"
                "for how in ('process', 'group'):\n"
                "    try:\n        print(tool.send(0, tool.started(os.getpid()), **{how: group}))\n"
                "    except ValueError as error:\n        print(str(error).replace(str(group), 'G'))\n")
        between = ("import subprocess, sys\n"
                   "sys.exit(subprocess.run([sys.executable, '-B', '-c', sys.argv[1], sys.argv[2]], start_new_session=True).returncode)\n")
        done = subprocess.run(["/bin/sh", "-c", '"$0" -B -c "$1" "$2" "$3"; exit $?', sys.executable, between, asks, str(HERE)],
                              capture_output=True, text=True, timeout=60, start_new_session=True)
        refusal = "no signal is sent to G: it is this process, its group, its session, its parent or its parent's group"
        self.assertEqual((done.returncode, done.stdout.splitlines(), done.stderr), (0, ["True", refusal, refusal], ""))

    def test_the_tools_session_is_refused_where_it_is_a_number_of_its_own(self):
        # A session's leader starts a program in a process group of its own, and that program starts the tool in
        # another: the tool's session is then a number that is neither the tool's, nor its group's, nor its
        # parent's, nor its parent's group's. It is refused as a process and as a group.
        asks = ("import os, sys\nsys.path.insert(0, sys.argv[1])\nimport session_comparison as tool\n"
                "session = os.getsid(0)\n"
                "print(session not in {os.getpid(), os.getpgrp(), os.getppid(), os.getpgid(os.getppid())} and session >= 2)\n"
                "for how in ('process', 'group'):\n"
                "    try:\n        print(tool.send(0, tool.started(os.getpid()), **{how: session}))\n"
                "    except ValueError as error:\n        print(str(error).replace(str(session), 'S'))\n")
        between = ("import subprocess, sys\n"
                   "sys.exit(subprocess.run([sys.executable, '-B', '-c', *sys.argv[1:]], process_group=0).returncode)\n")
        done = subprocess.run([sys.executable, "-B", "-c", between, between, asks, str(HERE)], capture_output=True, text=True, timeout=60,
                              start_new_session=True)
        refusal = "no signal is sent to S: it is this process, its group, its session, its parent or its parent's group"
        self.assertEqual((done.returncode, done.stdout.splitlines(), done.stderr), (0, ["True", refusal, refusal], ""))

    def test_a_list_says_where_to_look_and_the_function_reads_the_target_itself(self):
        # A process is signalled when it descends from this one, when its group is one of a running recording's,
        # or when its environment holds the recording's mark, whole. One that is none of the three is sent
        # nothing, whatever list named it, and that is no error. The stand-in here descends from the test, as
        # everything a test starts does: what the function is told of that is a stand-in's word.
        good = f"{sessions.MARK}={os.getpid()}.{time.time_ns()}"
        name, _, value = good.partition("=")
        marked = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], env={"PATH": "/usr/bin:/bin", name: value}, start_new_session=True)
        nearly = [subprocess.Popen(["/bin/sh", "-c", "exec sleep 60", "decoy", *arguments], env={"PATH": "/usr/bin:/bin"} | environment,
                                   start_new_session=True)
                  for environment, arguments in (({name: value + "0"}, ()), ({name: value[:-1]}, ()), ({"X" + name: value}, ()),
                                                 ({"OTHER": good}, ()), ({}, (good,)))]
        self.addCleanup(lambda: [(process.kill(), process.wait()) for process in [marked, *nearly]])
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and not all(
                pathlib.Path(f"/proc/{process.pid}/cmdline").read_bytes().startswith(b"sleep") for process in [marked, *nearly]):
            time.sleep(0.01)
        child, since = self.child.pid, self.since
        self.assertTrue(sessions.descends(child))
        for other in (os.getpid(), os.getppid(), 1, 4194303):
            self.assertFalse(sessions.descends(other), other)
        # What descends from a process that descends, does: here the child of a shell the test starts.
        deeper = subprocess.Popen(["/bin/sh", "-c", "sleep 60 & echo $!; wait"], stdout=subprocess.PIPE, text=True, start_new_session=True)
        # The shell and its child are a group of this case's own making, and are ended as one.
        self.addCleanup(lambda: (os.killpg(deeper.pid, signal.SIGKILL), deeper.wait(), deeper.stdout.close()))
        grandchild = int(deeper.stdout.readline())
        self.assertTrue(sessions.descends(grandchild))
        # A chain of parents that came back to a process it had passed, which the kernel does not make, is
        # followed once round and is no descent: here the stand-in is said to be its own parent.
        round_again = [("sleep", ["S", str(child), str(child)])] * 2 + [AssertionError("the chain was followed round again")]
        with unittest.mock.patch.object(sessions, "stat_of", side_effect=round_again) as read:
            self.assertIs(sessions.descends(child), False)
        self.assertEqual(read.call_count, 1)
        # A stand-in in a process group of its own inside this test's session: its group has a number that its
        # session does not.
        member = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], process_group=0)
        self.addCleanup(lambda: (member.kill(), member.wait()))
        self.assertEqual((os.getpgid(member.pid), os.getsid(member.pid)), (member.pid, os.getsid(0)))
        with unittest.mock.patch.object(sessions, "descends", return_value=False) as asked:
            # Nothing says that it is the recording's: nothing is sent, and nothing is raised.
            self.assertIs(sessions.send(0, since, process=child), False)
            self.assertIs(sessions.send(0, since, process=child, mark=good), False)
            # Its group is a running recording's.
            sessions.MADE.add(child)
            self.assertIs(sessions.send(0, since, process=child), True)
            sessions.MADE.clear()
            # It is of that group by its process group, whatever its session is. And a group is held to the age
            # of the processes of that group: this one's started before the moment after it.
            self.assertIs(sessions.send(0, since, process=member.pid), False)
            sessions.MADE.add(member.pid)
            self.assertIs(sessions.send(0, since, process=member.pid), True)
            with self.assertRaisesRegex(ValueError, f"no signal is sent to the process group {member.pid}: the process {member.pid} of it "
                                                    "started before the recording's guard"):
                sessions.send(0, sessions.started(member.pid) + 1, group=member.pid)
            self.assertIs(sessions.send(0, since, group=member.pid), True)
            sessions.MADE.clear()
            # It holds the mark, whole: one that holds nearly the mark does not.
            self.assertIs(sessions.send(0, since, process=marked.pid, mark=good), True)
            self.assertIs(sessions.send(0, since, process=marked.pid), False)
            for process in nearly:
                self.assertIs(sessions.send(0, since, process=process.pid, mark=good), False)
            # What is given for a mark is a mark, or an error.
            with self.assertRaisesRegex(ValueError, "not a recording's mark"):
                sessions.send(0, since, process=marked.pid, mark="")
            # Older than the guard, a process of the recording is an error; one that is none of it is sent nothing.
            with self.assertRaisesRegex(ValueError, "started before the recording's guard"):
                sessions.send(0, sessions.started(marked.pid) + 1, process=marked.pid, mark=good)
            self.assertIs(sessions.send(0, since + 1, process=child), False)
            self.assertGreater(asked.call_count, 6)
        # The lists hand the function the recording's mark where they go by it, and the group where they go by that.
        source = inspect.getsource(sessions.sweep)
        self.assertEqual(source.count("mark=mark)"), 3)
        self.assertEqual(len(re.findall(r"\bsend\(", source)), 3)

    def test_a_mark_is_one_the_tool_made_and_nothing_else_names_a_recordings_processes(self):
        # The recorder's process number, a point and the time in nanoseconds, behind the variable's name. The
        # empty text is in every environment, and so every process would hold it: no list is made by anything
        # but a mark, no sweep is begun and no guard started.
        good = f"{sessions.MARK}={os.getpid()}.{time.time_ns()}"
        self.assertEqual(sessions.a_mark(good), good)
        self.assertRegex(good, sessions.MARK_FORM + "$")
        for value in ("1.1000000000000000000", "4194304.9999999999999999999"):
            self.assertEqual(sessions.a_mark(f"{sessions.MARK}={value}"), f"{sessions.MARK}={value}")
        name, _, value = good.partition("=")
        bad = ["", name, name + "=", value, "=" + value, "X" + good, good + "0", good[:-1], good + "\n", " " + good, good.replace(".", ""),
               good.replace(".", ".."), good.replace("=", "=0"), good.replace(".", ".0", 1)[:len(good)], f"{name}=1.2", f"{name}=12345678.{value.split('.')[1]}",
               f"{name}=-1.{value.split('.')[1]}", f"{name}={value}e", f"HM_GAME_DIR=/somewhere/games", good.encode(), None, 7]
        read, write = os.pipe()
        os.write(write, b"done\n")
        os.close(write)
        self.addCleanup(os.close, read)
        for mark in bad:
            with self.subTest(mark=mark):
                for refused in (lambda: sessions.a_mark(mark), lambda: sessions.marked(mark), lambda: sessions.sweep(mark, None, 0.1, self.since),
                                lambda: sessions.watch(read, mark, 0.1)):
                    with self.assertRaisesRegex(ValueError, "not a recording's mark"):
                        refused()
                # A sweep refuses it itself, before it asks for a list: here the list would take anything.
                with unittest.mock.patch.object(sessions, "marked", return_value=set()) as listed, \
                        self.assertRaisesRegex(ValueError, "not a recording's mark"):
                    sessions.sweep(mark, None, 0.1, self.since)
                self.assertEqual(listed.call_count, 0)
                guard = None
                try:
                    with self.assertRaisesRegex(ValueError, "not a recording's mark"):
                        guard = sessions.Guard(mark, 0.1)
                finally:
                    if guard is not None:
                        guard.done()
        # The pipe was not read: a guard given something that is no mark does nothing at all.
        self.assertEqual(os.read(read, 16), b"done\n")
        # The recorder makes its marks so. (The text is read as its syntax, whichever quotes it is written in.)
        def syntax(text):
            return ast.unparse(ast.parse(textwrap.dedent(text)))
        source = syntax(inspect.getsource(sessions._record_once))  # pylint: disable=protected-access
        self.assertIn(syntax('mark = f"{os.getpid()}.{time.time_ns()}"'), source)
        self.assertIn(syntax('guard = Guard(f"{MARK}={mark}", min(grace, 5.0))'), source)

    def test_the_cases_that_start_a_recorder_a_guard_or_a_sweep_run_in_a_namespace_only(self):
        # Which classes of this file are marked is read from the file. A class that starts a recorder, a guard or
        # a sweep, or ends a process it found in a list, is marked or inherits from one that is; the others do
        # none of it.
        source = pathlib.Path(__file__).read_text()
        classes = {node.name: node for node in ast.parse(source).body if isinstance(node, ast.ClassDef)}
        decorated = {name for name, node in classes.items() if any(ast.unparse(decorator) == "contained" for decorator in node.decorator_list)}
        self.assertEqual(sorted(decorated), ["Guarding", "Killed", "StandIn"])
        marked, every = marked_classes()
        cases = {name: getattr(sys.modules[__name__], name) for name in every}
        self.assertEqual(marked, ["BrokenApplication", "CommandLine", "Guarding", "Killed", "Recorder", "Sessions", "StandIn", "TheGame",
                                  "ToldToEnd"])
        ending = re.compile(r"record_once\(|\.record\(|self\.recorder\(|self\.killed\(|self\.play\(|Guard\(|\.sweep\(|\.end_orphans\(|"
                            r"\.end_group\(|\.watch\(|\.send\(signal\.|Watch\(|os\.kill\(|\.kill\(\)")
        for name in sorted(set(cases) - set(marked) - {type(self).__name__}):
            with self.subTest(cls=name):
                text = ast.get_source_segment(source, classes[name])
                self.assertIsNone(ending.search(text), "a class that is not marked starts a recorder, a guard or a sweep, or ends a process")
                # The `record` command is given a program that is not there: it reads its session and starts nothing.
                self.assertEqual(text.count('"record"'), len(re.findall(r'"record",\s+"--session", str\(path\), "--cli", NOWHERE,', text)))
        self.assertFalse(pathlib.Path(NOWHERE).exists() or pathlib.Path(NOWHERE).parent.exists())
        # This class asks the one function for signal 0 alone, and gives a guard, a sweep and a watch nothing
        # that is a mark.
        mine = ast.get_source_segment(source, classes[type(self).__name__])
        self.assertEqual(sorted(set(re.findall(r"sessions\.send\((\w+)", mine))), ["0"])
        self.assertEqual(sorted(set(re.findall(r"sessions\.(?:Guard|sweep|watch|marked)\((?:read, )?(\w+)", mine))), ["mark"])
        # Where this test is in a namespace of its own, they run; elsewhere each is skipped, with the line that
        # says how to run it.
        self.assertEqual(OWN_NAMESPACE, os.stat("/proc/self/ns/pid").st_ino != 0xEFFFFFFC)
        for name in marked:
            self.assertEqual(getattr(cases[name], "__unittest_skip__", False), not OWN_NAMESPACE, name)
            if not OWN_NAMESPACE:
                self.assertIn("bwrap --unshare-pid --dev-bind / / --proc /proc", cases[name].__unittest_skip_why__)
        self.assertIn('sudo unshare --pid --fork --mount-proc sudo -u "$USER" python3', ELSEWHERE)


class EntryPoint(Files):
    """What the tool's entry point makes of what the tool did not foresee, and of a recording that cannot be read."""

    def run_tool(self, *arguments):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = sessions.main([str(argument) for argument in arguments])
        return status, out.getvalue(), err.getvalue()

    def made_up(self, step):
        directory = self.directory / "made-up" / "1"
        directory.mkdir(parents=True)
        (directory / sessions.OUTPUT).write_text("a line\n")
        (directory / sessions.RECORDING).write_text(json.dumps(
            {"format": 3, "session": {"name": "made-up", "sha256": "0" * 64, "description": ""}, "lines": [],
             "steps": [{"step": step, "outcome": "matched", "line": 1}, {"step": "exit within 60 s", "outcome": "ended"}],
             "end": "status 0", "arguments": ["/build/hstream-cli"], "environment": {}}))
        return directory

    def test_a_command_line_without_what_a_command_needs_is_the_parsers_refusal(self):
        # No command at all, and a `record` without one of the six things it has to be given: each is the
        # command line parser's usage and status 2, before a file is read, and none is an error the tool did not
        # foresee.
        path = self.directory / "case.yaml"
        whole = ["record", "--session", str(path), "--cli", NOWHERE, "--state", str(self.directory / "state"),
                 "--chapters", str(self.directory / "chapter.MP4"), "--work", str(self.directory / "work"), "--out", str(self.directory / "out")]
        lines = {"a command": []}
        for needed in ("--session", "--cli", "--state", "--chapters", "--work", "--out"):
            at = whole.index(needed)
            lines[needed] = whole[:at] + whole[at + 2:]
        for missing, line in lines.items():
            with self.subTest(missing=missing):
                with contextlib.redirect_stderr(io.StringIO()) as said, self.assertRaises(SystemExit) as stopped:
                    sessions.main(line)
                self.assertEqual(stopped.exception.code, 2)
                self.assertRegex(said.getvalue(), r"\Ausage: .*\n(?:.*\n)*.*: error: the following arguments are required: "
                                 + ("command" if not line else missing) + r"\n\Z")
        self.assertEqual(os.listdir(self.directory), [])
        # The tool's help names each command with what it does.
        with contextlib.redirect_stdout(io.StringIO()) as printed, self.assertRaises(SystemExit) as stopped:
            sessions.main(["--help"])
        self.assertEqual(stopped.exception.code, 0)
        said = " ".join(printed.getvalue().split())
        for does in ("record record a session", "normal print a recording's normal form",
                     "compare compare the recordings under one directory or two", "schema print what a session file may hold",
                     "keep keep a recording for the repository, without what names the machine"):
            self.assertIn(f" {does}", said)

    def test_an_error_the_tool_did_not_foresee_is_one_line_and_a_status_of_its_own(self):
        directory = self.made_up("wait /a line/ within 5 s")
        self.assertEqual(self.run_tool("normal", directory)[0], 0)
        for error, said in ((RuntimeError("can't start new thread"), "RuntimeError: can't start new thread"),
                            (ZeroDivisionError("division by zero"), "ZeroDivisionError: division by zero"),
                            (AssertionError("a mapping ended at a key"), "AssertionError: a mapping ended at a key"),
                            (MemoryError(), "MemoryError:"), (RecursionError("maximum recursion depth exceeded"), "RecursionError: maximum"),
                            (ValueError("no signal is sent to 1: a signal goes\nto one process"), "ValueError: no signal is sent to 1: a signal goes to one")):
            with self.subTest(error=error), unittest.mock.patch.object(sessions, "normal_form", side_effect=error):
                status, out, err = self.run_tool("normal", directory)
                self.assertEqual((status, out), (70, ""))
                self.assertEqual(err.count("\n"), 1, err)
                self.assertTrue(err.startswith("session_comparison: an error this tool did not foresee: " + said), err)
                self.assertTrue(err.endswith(". Run it with --traceback before the command to see where\n"), err)
                # Asked for, where it was met is printed above the line.
                status, out, err = self.run_tool("--traceback", "normal", directory)
                self.assertEqual((status, out), (70, ""))
                self.assertTrue(err.startswith("Traceback (most recent call last):\n"), err)
                self.assertIn("session_comparison: an error this tool did not foresee: " + said, err.strip().split("\n")[-1])
                self.assertNotIn("--traceback", err.strip().split("\n")[-1])
        self.assertEqual(sessions.UNFORESEEN, 70)
        # A long one is cut, and stays one line: what it says is whole up to a thousand characters.
        with unittest.mock.patch.object(sessions, "normal_form", side_effect=RuntimeError("x" * 5000)):
            status, _, err = self.run_tool("normal", directory)
        self.assertEqual((status, err.count("\n")), (70, 1))
        self.assertLess(len(err), 1200)
        begins, ends = "session_comparison: an error this tool did not foresee: ", ". Run it with --traceback before the command to see where\n"
        for length, said in ((1000, "RuntimeError: " + "x" * 986), (1001, "RuntimeError: " + "x" * 986 + "...")):
            with unittest.mock.patch.object(sessions, "normal_form", side_effect=RuntimeError("x" * (length - 14))):
                self.assertEqual(self.run_tool("normal", directory), (70, "", begins + said + ends))
        for length, said in ((1000, "y" * 1000), (1001, "y" * 1000 + "...")):
            with unittest.mock.patch.object(sessions, "normal_form", side_effect=sessions.Refused("y" * length)):
                self.assertEqual(self.run_tool("normal", directory), (2, "", "session_comparison: " + said + "\n"))
        # An interrupt from the keyboard where no recording runs ends the tool as the signal would, in one line.
        with unittest.mock.patch.object(sessions, "normal_form", side_effect=KeyboardInterrupt()):
            self.assertEqual(self.run_tool("normal", directory), (130, "", "session_comparison: interrupted\n"))
        # A refusal and a file that cannot be read stay what they were: one line, status 2.
        with unittest.mock.patch.object(sessions, "normal_form", side_effect=sessions.Refused("this is refused")):
            self.assertEqual(self.run_tool("normal", directory), (2, "", "session_comparison: this is refused\n"))
        with unittest.mock.patch.object(sessions, "normal_form", side_effect=OSError(28, "No space left on device")):
            self.assertEqual(self.run_tool("normal", directory), (2, "", "session_comparison: [Errno 28] No space left on device\n"))

    def test_a_recording_whose_pattern_does_not_compile_is_no_recording(self):
        # A recording is the recorder's own file, and a hand can change it. The pattern of a wait it names is
        # held to what a session's pattern is held to: `normal` and `compare` say in one line that it is no
        # recording, with the status of a recording that cannot be read, which is not the status of a difference.
        for step, said in (("wait /(/ within 5 s", "the pattern '(' does not compile: missing ), unterminated subpattern at position 0"),
                           ("wait /a{99999999999999999999}/ within 5 s", "does not compile: OverflowError: the repetition number is too large"),
                           ("wait /[\\0-\\U0010ffff]/ within 5 s", "names a character by `\\u`, `\\U` or `\\N`"),
                           ("wait /caf\u00e9/ within 5 s", "a pattern is printable ASCII"),
                           ("wait /" + "x" * 501 + "/ within 5 s", "a pattern has at most 500 characters, and this one has 501")):
            with self.subTest(step=step[:40]):
                shutil.rmtree(self.directory / "made-up", ignore_errors=True)
                directory = self.made_up(step)
                for command, where in (("normal", directory), ("compare", directory.parent)):
                    status, out, err = self.run_tool(command, where)
                    self.assertEqual((status, out, err.count("\n")), (2, "", 1), err)
                    self.assertTrue(err.startswith("session_comparison: the recording of made-up: step 1: "), err)
                    self.assertIn(said, err)
        # And a rule of its own that it names.
        shutil.rmtree(self.directory / "made-up", ignore_errors=True)
        directory = self.made_up("wait /a line/ within 5 s")
        recording = json.loads((directory / sessions.RECORDING).read_text())
        recording["lines"] = [{"match": "a{99999999999999999999}", "why": "a reason"}]
        (directory / sessions.RECORDING).write_text(json.dumps(recording))
        status, out, err = self.run_tool("normal", directory)
        self.assertEqual((status, out, err.count("\n")), (2, "", 1), err)
        self.assertIn("does not compile: OverflowError: the repetition number is too large", err)

    def test_a_table_whose_pattern_does_not_compile_is_no_table(self):
        directory = self.made_up("wait /a line/ within 5 s")
        for document, said in (("lines:\n  - {match: 'a{99999999999999999999}', why: because}\n", "line rule 1: the pattern 'a{99999999999999999999}' does not compile: OverflowError"),
                               ("records:\n  HSTREAM_X: {keep: true, when: '('}\n", "HSTREAM_X: when: the pattern '(' does not compile: missing )"),
                               ("records:\n  HSTREAM_X: {keep: true, when: 7}\n", "HSTREAM_X: when: a pattern is a text"),
                               ("records:\n  HSTREAM_X: {keep: true, lane: a, from: '[[a]', until: b, why: because}\n", "from: the pattern '[[a]' does not compile: FutureWarning"),
                               ("known_failures:\n  - {name: a, since: b, end: c, step: 'x{9,99999999999999999999}', outcome: d, why: e}\n",
                                "known failure 1: step: the pattern 'x{9,99999999999999999999}' does not compile: OverflowError"),
                               ("known_failures:\n  - {name: a, since: b, end: c, step: x, outcome: d, why: e, after: ['\\u0041']}\n", "known failure 1: after: the pattern"),
                               ("known_failures:\n  - {name: a, since: b, end: c, step: x, outcome: d, why: e, never_after: '('}\n", "known failure 1: never_after: the pattern")):
            with self.subTest(document=document[:50]):
                table = self.directory / "table.yaml"
                table.write_text(document)
                status, out, err = self.run_tool("normal", directory, "--table", table)
                self.assertEqual((status, out, err.count("\n")), (2, "", 1), err)
                self.assertIn(said, err)


@contained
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
        # What a recorder of this case leaves when it dies comes to this process, as the kernel hands orphans to
        # the nearest process that asked for them: what the case started stays what descends from the test.
        sessions.adopt_orphans()
        # When the test itself is killed, which runs no cleanup: a watch holds a pipe from this process, and ends
        # what runs in this case's directory or on its games when the pipe closes without a word. It is started
        # before the case starts anything: what the case starts is no older than it.
        watch = Watch(self.directory.resolve())
        self.since = watch.since
        # Whatever a case started and left, when it fails as when it passes, is stopped before its directory goes.
        self.addCleanup(self.stop_what_is_left)
        self.addCleanup(watch.done)
        self.guard(120)

    def stop_what_is_left(self):
        """Ends every process this case started that still runs in its directory or on one of its games."""
        end_what_runs(self.directory.resolve(), self.since)

    def guard(self, seconds):
        """Fails the case that is still running after this many seconds."""
        if getattr(self, "alarm", None) is not None:
            self.alarm.cancel()
        self.alarm = Alarm(seconds)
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
        path.write_text(written(document) + "\n")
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
        # Where the caller's shell looks for libraries and plugins is the caller's: the application is given none
        # of it, so it loads the same libraries whatever shell its recorder was started from.
        callers = {"LD_LIBRARY_PATH": "/a/callers/libraries", "GST_PLUGIN_PATH": "/a/callers/plugins", "PYTHONPATH": "/a/callers/modules"}
        patched = unittest.mock.patch.dict(os.environ, callers)
        patched.start()
        self.addCleanup(patched.stop)
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], environment={"HSTREAM_RENDER_AUDIO_MUTED": "0"})
        value, _ = self.record(session)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        environment = seen["environment"]
        work = str(self.work.resolve())
        # PWD is the shell's that starts the stand-in, and LC_CTYPE its interpreter's, which says so in its own
        # environment when it is started without a locale. Who runs it and in which language are the caller's.
        self.assertEqual(sessions.INHERITED, ("USER", "LOGNAME", "LANG", "LC_ALL"))
        self.assertEqual(set(environment) - {"USER", "LOGNAME", "LANG", "LC_ALL", "PWD", "LC_CTYPE"}, {
            "HOME", "PATH", "TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "CUDA_CACHE_PATH",
            "HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HSTREAM_USER_CONFIG_SNAPSHOT", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR",
            "HSTREAM_SCOREBOARD_BROWSER", "ALSA_CONFIG_PATH", "HSTREAM_UI_PARENT_PID", "HSTREAM_RENDER_AUDIO_MUTED",
            "SESSION_COMPARISON_RECORDING"})
        for name in ("HOME", "TMPDIR", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "CUDA_CACHE_PATH",
                     "HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HSTREAM_RUNTIME_CACHE_DIR", "HSTREAM_TENSORRT_CACHE_DIR"):
            self.assertTrue(environment[name].startswith(work + "/"), name)
            self.assertTrue(os.path.isdir(environment[name]), name)
        self.assertEqual(stat.S_IMODE(os.stat(environment["XDG_RUNTIME_DIR"]).st_mode), 0o700)
        # The search path is the system's, whatever the caller's holds.
        self.assertEqual(environment["PATH"], "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin")
        self.assertEqual(sessions.SEARCH_PATH, environment["PATH"])
        # The user configuration is the repository's empty one, and the sound device plays nothing: each is
        # given as a copy in the work directory, so that where the tool lies is named to nothing.
        for name, original in (("HSTREAM_USER_CONFIG_SNAPSHOT", sessions.USER_CONFIGURATION), ("ALSA_CONFIG_PATH", sessions.SILENT_SOUND)):
            self.assertEqual(pathlib.Path(environment[name]).parent, self.work.resolve() / "run/given")
            self.assertEqual(pathlib.Path(environment[name]).read_bytes(), original.read_bytes())
            self.assertFalse(pathlib.Path(environment[name]).is_symlink())
        self.assertEqual(yaml.safe_load(pathlib.Path(environment["HSTREAM_USER_CONFIG_SNAPSHOT"]).read_text())["values"], {})
        self.assertIn("type null", pathlib.Path(environment["ALSA_CONFIG_PATH"]).read_text())
        self.assertEqual(seen["arguments"], ["-g", "session", "--enable-sources=URI-MULTIPLE", "--options=telemetry.enabled=0",
                                             "--enable-sinks=FAKE"])
        self.assertEqual(seen["directory"], work)
        # Nothing the application is given names the caller's home or where the tool lies: every path is the
        # work directory's, but the program that is recorded and the two programs the recorder names itself.
        home, tool = os.path.expanduser("~"), str(HERE)
        for name, given in environment.items():
            if name not in ("PWD",):
                self.assertNotIn(home + "/", given + "/", name)
                self.assertNotIn(tool, given, name)
        self.assertEqual(value["environment"], {name: given for name, given in environment.items() if name not in ("PWD", "LC_CTYPE")})
        # The recording holds the application's whole environment, name by name: the caller's library path is
        # not in it, and nothing in it holds a word of the caller's three.
        for name, given in callers.items():
            self.assertNotIn(name, environment)
            self.assertNotIn(name, value["environment"])
            self.assertNotIn(given, json.dumps(value["environment"]))

    def test_an_application_whose_recorder_is_gone_before_the_kernel_was_asked_is_not_started(self):
        # What runs before the application asks the kernel to kill the process when its recorder dies. A
        # recorder that died before the kernel was asked shows in the parent the process has by then: the
        # application is not started, and the process ends with 127.
        ran = self.directory / "ran"
        for recorder, status, started in ((os.getpid(), 0, True), (1, 127, False)):
            with self.subTest(recorder=recorder):
                ran.unlink(missing_ok=True)
                process = subprocess.Popen(["/bin/sh", "-c", f'echo ran > "{ran}"'], preexec_fn=sessions.before_the_application(recorder))
                self.assertEqual((process.wait(10), ran.exists()), (status, started))

    def test_the_application_has_a_home_of_its_own_that_is_new_for_every_recording(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", "--stand-in=write-home"))
        first, target = self.record(session)
        home = self.work.resolve() / "run/home"
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        self.assertEqual((seen["environment"]["HOME"], first["roots"]["home"]), (str(home), str(home)))
        # It finds the directory its storage goes into and nothing else: no preferences, no cache, no models.
        self.assertEqual((seen["home"], seen["models"]), ([".hstream"], None))
        # What a first launch in a new home makes there is in the recording, two levels deep, and is compared.
        self.assertEqual(first["left"]["home"], [".hstream/hstream.yaml", ".nv", ".nv/ComputeCache"])
        self.assertEqual(self.form((first, target)).sections["left"],
                         ["home .hstream/hstream.yaml", "home .nv", "home .nv/ComputeCache"])
        # Every recording is a first launch in a new home: the second finds what the first found, and they are equal.
        (home / "left-by-hand.txt").write_text("left\n")
        second = self.record(session)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        self.assertEqual(seen["home"], [".hstream"])
        self.assertEqual(self.form((first, target)).text(), self.form(second).text())
        # An application that leaves nothing there has nothing listed.
        plain, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual(plain["left"]["home"], [])
        self.assertNotIn("left", self.form((plain, target)).sections)
        self.assertNotEqual(self.form((plain, target)).text(), self.form(second).text())
        # CUDA's cache of compiled kernels is the work directory's and is kept from one recording to the next.
        self.assertEqual(seen["environment"]["CUDA_CACHE_PATH"], str(self.work.resolve() / "cuda-cache"))
        self.assertEqual(first["roots"]["cuda-cache"], str(self.work.resolve() / "cuda-cache"))
        self.assertEqual(first["format"], 3)

    def seeds(self):
        models, engines = self.directory / "models", self.directory / "engines"
        (models / "labels").mkdir(parents=True)
        (engines / "0940-4d97-GPU").mkdir(parents=True)
        (models / "detector.onnx").write_text("a model\n")
        (models / "labels/roles.txt").write_text("player\n")
        (engines / "0940-4d97-GPU/detector.engine").write_text("an engine\n")
        return models, engines

    def record_with(self, session, models=None, engines=None):
        self.count += 1
        target = self.directory / "recordings" / session["name"] / str(self.count)
        self.prepare()
        return sessions.record_once(session, session.get("application", self.cli), self.work.resolve(), target, self.state,
                                    self.chapters, tensorrt_cache=engines, grace=2.0, models=models), target

    def test_what_the_application_needs_from_outside_is_given_as_seeds_and_only_read(self):
        models, engines = self.seeds()
        before = sessions.fixture_listing(self.state, self.chapters, models, engines)
        self.assertEqual(sorted(name for name in before if not name.startswith(("state/", "chapter/"))),
                         ["engines/0940-4d97-GPU", "engines/0940-4d97-GPU/detector.engine", "models/detector.onnx", "models/labels",
                          "models/labels/roles.txt"])
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        value, _ = self.record_with(session, models, engines)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        # The models are where the application looks for them in its home, by the alias it takes for a private
        # home, and the engine cache is the work directory's own, with the seed's engines in it.
        self.assertEqual((seen["models"], seen["engines"]), (["detector.onnx", "labels"], ["0940-4d97-GPU"]))
        alias = self.work / "run/home/.hstream/models"
        self.assertTrue(alias.is_symlink())
        self.assertEqual(alias.resolve(), models.resolve())
        self.assertEqual(seen["environment"]["HSTREAM_TENSORRT_CACHE_DIR"], str(self.work.resolve() / "tensorrt"))
        copy = self.work / "tensorrt/0940-4d97-GPU/detector.engine"
        self.assertFalse(copy.is_symlink())
        self.assertEqual((copy.read_text(), copy.stat().st_mtime_ns), ("an engine\n", (engines / "0940-4d97-GPU/detector.engine").stat().st_mtime_ns))
        self.assertEqual(value["seeds"], {"state": str(self.state), "chapters": [str(chapter) for chapter in self.chapters],
                                          "models": str(models), "engines": str(engines)})
        self.assertEqual((value["fixture"], value["left"]["home"]), ([], []))
        self.assertTrue(sessions.complete(value))
        self.assertEqual(sessions.fixture_listing(self.state, self.chapters, models, engines), before)
        # What the application adds to its engine cache stays in the work directory for the next recording, and
        # the seed is as it was. A file of the seed that changed is copied again; one the copy has more is left.
        adds = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", "--stand-in=add-engine"))
        added, _ = self.record_with(adds, models, engines)
        self.assertEqual(added["fixture"], [])
        built = sorted(path.name for path in (self.work / "tensorrt").iterdir())
        self.assertEqual(len(built), 2)
        self.assertEqual(sorted(path.name for path in engines.iterdir()), ["0940-4d97-GPU"])
        copy.write_text("spoiled by a run\n")
        (engines / "another.engine").write_text("another\n")
        self.record_with(session, models, engines)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        self.assertEqual(seen["engines"], sorted(built + ["another.engine"]))
        self.assertEqual(copy.read_text(), "an engine\n")
        # A run that left a link, or a directory, where the seed has a file: the file is the seed's again, and
        # nothing is written where the link led. One that left the file so that it cannot be written: the same.
        elsewhere, another = self.directory / "where-a-link-led", self.work / "tensorrt/another.engine"
        copy.unlink()
        copy.symlink_to(elsewhere)
        another.unlink()
        another.mkdir()
        (another / "inside").write_text("left by a run\n")
        # The third is as long as the seed's and of another time, and is another file for that.
        (engines / "third.engine").write_text("a third\n")
        third = self.work / "tensorrt/third.engine"
        third.write_text("spoiled\n")
        third.chmod(0o444)
        later = (engines / "third.engine").stat().st_mtime_ns + 10 ** 9
        os.utime(third, ns=(later, later))
        self.assertEqual(third.stat().st_size, (engines / "third.engine").stat().st_size)
        sessions.supply(engines, self.work / "tensorrt")
        self.assertEqual((copy.is_symlink(), copy.read_text(), another.is_file(), another.read_text(), third.read_text()),
                         (False, "an engine\n", True, "another\n", "a third\n"))
        self.assertFalse(elsewhere.exists())
        # A file that is the seed's by its size and its time is left as it is: it is not written again.
        written = {path.name: path.stat().st_ctime_ns for path in (copy, another, third)}
        time.sleep(0.05)
        sessions.supply(engines, self.work / "tensorrt")
        self.assertEqual({path.name: path.stat().st_ctime_ns for path in (copy, another, third)}, written)
        # Without seeds the application finds no models in its home and an engine cache of the work directory's.
        plain, _ = self.record(session)
        seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())
        self.assertEqual((seen["models"], plain["seeds"]["models"], plain["seeds"]["engines"]), (None, None, None))

    def test_a_run_that_writes_into_a_seed_is_said_so_and_is_not_one_to_compare(self):
        models, engines = self.seeds()
        writes = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", "--stand-in=write-model"))
        value, target = self.record_with(writes, models, engines)
        self.assertEqual(value["fixture"], ["added models/detector.onnx.lock"])
        self.assertEqual(value["end"], "status 0")
        self.assertFalse(sessions.complete(value))
        self.assertEqual(self.form((value, target)).sections["fixture"], ["added models/detector.onnx.lock"])
        # A seed that a recording finds changed by someone else while it runs is said the same way.
        (models / "detector.onnx.lock").unlink()
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        session["application"] = self.writer("touches-the-engine-seed", f'echo more >> "{engines}/0940-4d97-GPU/detector.engine"')
        changed, _ = self.record_with(session, models, engines)
        self.assertEqual(changed["fixture"], ["changed engines/0940-4d97-GPU/detector.engine"])

    def writer(self, name, script):
        cli = self.directory / name
        cli.write_text(f'#!/bin/sh\n{script}\nexec "{self.cli}" "$@"\n')
        cli.chmod(0o755)
        return cli

    def test_a_seed_is_a_directory_outside_the_work_directory_that_holds_ordinary_files(self):
        models, engines = self.seeds()
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        self.prepare()
        inside = self.work / "seed-inside"
        inside.mkdir()
        for given, said in ((dict(models=inside), "the models given"), (dict(models=self.work), "the models given"),
                            (dict(engines=inside), "the engine cache given"), (dict(models=models / "detector.onnx"), "the models given"),
                            (dict(engines=self.directory / "none"), "the engine cache given")):
            with self.subTest(given=str(given)[:60]):
                with self.assertRaises(sessions.Refused) as refusal:
                    self.record_with(session, **given)
                self.assertIn(said, str(refusal.exception))
                self.assertIn("is a directory outside the work directory", str(refusal.exception))
        (engines / "linked.engine").symlink_to(engines / "0940-4d97-GPU/detector.engine")
        with self.assertRaises(sessions.Refused) as refusal:
            self.record_with(session, models, engines)
        self.assertIn("the seed holds something that is not an ordinary file", str(refusal.exception))
        (engines / "linked.engine").unlink()
        (engines / "linked").symlink_to(engines / "0940-4d97-GPU")
        with self.assertRaises(sessions.Refused) as refusal:
            self.record_with(session, models, engines)
        self.assertIn("the seed holds a link", str(refusal.exception))

    def test_a_program_that_cannot_be_started_starts_nothing_and_records_nothing(self):
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        for name, make in (("not-there", lambda cli: None), ("no-program", lambda cli: (cli.write_text("not a program\n"), cli.chmod(0o755))),
                           ("not-executable", lambda cli: cli.write_text("#!/bin/sh\n"))):
            with self.subTest(cli=name):
                session["application"] = self.directory / name
                make(session["application"])
                before = guards(os.getpid())
                with self.assertRaises(sessions.Refused) as refusal:
                    self.record(session)
                self.assertIn(f"{name} could not be started: ", str(refusal.exception))
                self.assertNotIn("\n", str(refusal.exception))
                self.assertFalse((self.directory / "recordings" / "case" / str(self.count)).exists())
                self.assertEqual(guards(os.getpid()), before)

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
        # two copies of the SDK's inference-server plugin, which do not load on the host. The table drops those
        # two lines, whole, and nothing else the scanner says.
        session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        first, second = self.record(session, new=True), self.record(session, new=True)
        self.assertEqual(self.said(first[1]).count("(gst-plugin-scanner:"), 2)
        self.assertNotIn("gst-plugin-scanner", self.said(second[1]))
        self.assertEqual(self.form(first).text(), self.form(second).text())
        self.assertEqual(self.form(first).times["line " + SCANNER], 2)
        # Without that rule the two lines are complaints as any other, and the first differs from the rest.
        document = yaml.safe_load(sessions.TABLE.read_text())
        document["lines"] = [rule for rule in document["lines"] if "gst-plugin-scanner" not in rule["match"]]
        self.assertEqual(len(document["lines"]), len(TABLE.lines) - 1)
        without = sessions.Table(document)
        forms = [sessions.normal_form(value, self.said(target), without) for value, target in (first, second)]
        self.assertNotEqual(forms[0].text(), forms[1].text())
        self.assertEqual(len(forms[0].sections[sessions.RECORDS]) - len(forms[1].sections[sessions.RECORDS]), 2)

    def test_what_else_the_plugin_scanner_says_makes_the_first_recording_differ(self):
        # A plugin of the build itself that does not load, and a programming error in the scanner: each is one
        # line more in the launch that builds the registry, and that line is compared.
        for behaviour, said in (("scanner-plugin", "(gst-plugin-scanner:*): GStreamer-WARNING **: *: Failed to load plugin "
                                 "'/build/bin/src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so': undefined symbol: _ZN2hm9fieldmask4LoadEv"),
                                ("scanner-critical", "(gst-plugin-scanner:*): GLib-GObject-CRITICAL **: *: g_object_class_install_property: "
                                 "assertion 'class->set_property != NULL' failed")):
            with self.subTest(behaviour=behaviour):
                sessions.remove(self.work) if self.work.exists() else None
                session = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", f"--stand-in={behaviour}"))
                first, second = self.record(session, new=True), self.record(session, new=True)
                self.assertEqual(self.said(first[1]).count("(gst-plugin-scanner:"), 3)
                records = [self.form(one).sections[sessions.RECORDS] for one in (first, second)]
                self.assertEqual([line for line in records[0] if line not in records[1]], [said])
                self.assertEqual(len(records[0]), len(records[1]) + 1)

    def test_a_complaint_before_the_program_has_its_name_is_kept(self):
        # GLib calls a process `process` until the program has set its name: a complaint that early is one all the same.
        plain = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        early = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], arguments=("--enable-sinks=FAKE", "--stand-in=early-critical")))
        records = [self.form(one).sections[sessions.RECORDS] for one in (plain, early)]
        self.assertEqual([line for line in records[1] if line not in records[0]],
                         ["(process:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion 'G_IS_OBJECT (object)' failed"])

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
        said = self.work / "run/state/stand-in-helper-said"
        self.assertTrue(said.exists(), "the helper did not say that an interrupt ended it")
        self.assertEqual(said.read_text(), "interrupted")
        self.assertEqual(value["left"]["processes"], 1)

    def test_a_helper_that_takes_a_moment_to_end_is_given_the_grace(self):
        # What the application left in a session of its own is interrupted, and killed only after the grace. A
        # helper that takes a third of a second from the interrupt to its end says that it ended by it.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        value, _ = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-slow-child")), grace=5.0)
        self.assertEqual((value["end"], value["left"]["processes"]), ("status 0", 1))
        helper = int((self.work / "run/state/stand-in-helper").read_text())
        self.assertFalse(pathlib.Path("/proc", str(helper)).exists(), "the helper outlived the recording")
        said = self.work / "run/state/stand-in-helper-said"
        self.assertTrue(said.exists(), "the helper did not say that an interrupt ended it")
        self.assertEqual(said.read_text(), "interrupted")

    def test_a_helper_whose_first_thread_has_ended_is_counted_and_ended(self):
        # A helper in the application's process group whose first thread has ended while another runs reads in
        # `/proc` as a process that has ended, and is none. It is of the group: it is counted as what the
        # application left, and the interrupt to the group ends it.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps, arguments=("--enable-sinks=FAKE", "--stand-in=leave-threaded-child")), grace=5.0)
        helper = int((self.work / "run/state/stand-in-helper").read_text())
        self.assertEqual((value["end"], value["left"]["processes"]), ("status 0", 1))
        self.assertIsNone(sessions.there(helper), "the helper outlived the recording")
        self.assertEqual(of_the_games_under(self.directory), [])
        self.assertEqual(self.form((value, target)).sections["end"], ["status 0", "left 1 processes for the recorder to end"])
        self.assertRegex((target / sessions.TIMELINE).read_text(), r" >> ended status=0 stopped=0 orphans-ended=0 output-complete=1\n\Z")

    def test_what_the_pipe_still_holds_is_waited_for_when_the_application_has_been_ended(self):
        # A thread of the recorder's reads what the application writes. When the application has been ended the
        # recorder waits for that thread, so that what the pipe still held is in the recording. Here the pipe is
        # the case's own, and its last bytes come a moment after the wait began.
        read, write = os.pipe()
        self.addCleanup(os.close, read)
        kept = self.directory / "kept"
        kept.mkdir()
        output = sessions.Output(read, kept)
        self.addCleanup(output.close)
        os.write(write, b"first\n")
        self.assertEqual(output.find("^first$", 0, time.monotonic() + 5, lambda: True), (0, None))
        # An application that has ended may have left lines in the pipe. A wait goes on for a second after the
        # application was seen to be gone: it finds a line that comes in that second, and says that the
        # application ended first when the second is over.
        soon = threading.Timer(0.3, os.write, (write, b"second\n"))
        soon.start()
        self.addCleanup(soon.join)
        self.assertEqual(output.find("^second$", 1, time.monotonic() + 30, lambda: False), (1, None))
        began = time.monotonic()
        self.assertEqual(output.find("^never$", 2, time.monotonic() + 30, lambda: False), (None, "ended"))
        self.assertTrue(1.0 <= time.monotonic() - began < 20, time.monotonic() - began)
        # Nothing has closed the pipe: the thread reads on, and a wait of no time says so.
        self.assertIs(output.finish(0.0), False)
        later = threading.Timer(0.3, lambda: (os.write(write, b"last"), os.close(write)))
        later.start()
        self.addCleanup(later.join)
        began = time.monotonic()
        self.assertIs(output.finish(5.0), True)
        self.assertLess(time.monotonic() - began, 4)
        self.assertIsNone(output.failed)
        # When the wait is over the timeline's file holds every line that was read, before anything closes it.
        self.assertRegex((kept / sessions.TIMELINE).read_text(), r" << first\n\d+\.\d{6} << second\n\d+\.\d{6} << last\n\Z")
        output.close()
        self.assertEqual((kept / sessions.OUTPUT).read_bytes(), b"first\nsecond\nlast")
        self.assertRegex((kept / sessions.TIMELINE).read_text(),
                         r"\A\d+\.\d{6} << first\n\d+\.\d{6} << second\n\d+\.\d{6} << last\n\Z")

    def test_the_thread_that_reads_the_output_does_not_keep_the_recorders_process(self):
        # A process that ends while something still holds the application's output, as what a recorder could not
        # end does, ends: the thread that reads is not waited for. Here the case holds the pipe.
        read, write = os.pipe()
        self.addCleanup(os.close, read)
        self.addCleanup(os.close, write)
        held = self.directory / "held"
        held.mkdir()
        reads = ("import pathlib, sys\nsys.path.insert(0, sys.argv[1])\nimport session_comparison as tool\n"
                 "tool.Output(int(sys.argv[2]), pathlib.Path(sys.argv[3]))\n")
        reader = subprocess.Popen([sys.executable, "-B", "-c", reads, str(HERE), str(read), str(held)], pass_fds=(read,))
        self.addCleanup(lambda: (reader.poll() is None and reader.kill(), reader.wait()))
        self.assertEqual(reader.wait(30), 0)

    def test_the_recorders_last_steps_do_not_rest_on_the_recordings_own_files(self):
        # A recording's own files can fail: a full disk refuses the output's file, or a line of the timeline.
        # Whatever failed, the application is ended, what it left is ended and the guard is told, each whatever
        # the step before came to; and then the failure is said. The application here hangs once it plays, and
        # has a helper in a session of its own.
        steps = self.PLAY + [{"wait": "^HSTREAM_NEVER", "within": 60}, {"exit": 20}]
        arguments = ("--enable-sinks=FAKE", "--stand-in=hang", "--stand-in=leave-session-child")

        def full():
            return OSError(errno.ENOSPC, "No space left on device")

        def refusing(name):
            def opened(path, *rest, **more):
                if str(path).endswith(name):
                    raise full()
                return open(path, *rest, **more)
            return opened

        note, keep, broken = sessions.Output.note, sessions.Output._keep, []  # pylint: disable=protected-access

        def no_note_from_step_2(output, text):
            if broken or text.startswith("step 2 "):
                broken.append(text)
                raise full()
            return note(output, text)

        def no_line_once_it_plays(output, line):
            if b"Pipeline running" in line:
                raise full()
            return keep(output, line)

        failures = (
            ("the output's file cannot be opened", unittest.mock.patch.object(sessions, "open", refusing(sessions.OUTPUT), create=True),
             OSError, "No space left on device"),
            ("the timeline's file cannot be opened", unittest.mock.patch.object(sessions, "open", refusing(sessions.TIMELINE), create=True),
             OSError, "No space left on device"),
            ("a line of the timeline cannot be written", unittest.mock.patch.object(sessions.Output, "note", no_note_from_step_2),
             OSError, "No space left on device"),
            ("the output cannot be kept as it is read", unittest.mock.patch.object(sessions.Output, "_keep", no_line_once_it_plays),
             sessions.Refused, "the application's output could not be written: OSError: [Errno 28] No space left on device"))
        for name, patch, error, said in failures:
            with self.subTest(failed=name):
                del broken[:]
                began = time.monotonic()
                with warnings.catch_warnings(record=True) as warned:
                    warnings.simplefilter("always")
                    with patch, unittest.mock.patch.object(sessions.Windows, "close", autospec=True) as closed, \
                            self.assertRaises(error) as raised:
                        self.record(self.session(steps, arguments=arguments), grace=1.0)
                self.assertIn(said, str(raised.exception))
                # The recorder's windows are closed, last of all, whatever failed before.
                self.assertEqual(closed.call_count, 1)
                # And the recorder lets go of no file of the recording that it did not close: the one it had opened
                # before the other could not be is closed where that failed.
                self.assertEqual([str(warning.message) for warning in warned if "unclosed file" in str(warning.message)], [])
                # When the recorder returns nothing of the recording runs: not the application, not its helper,
                # and no guard; and the application's group is no longer one a signal may go to.
                self.assertEqual(of_the_case(self.directory.resolve(), self.since), set())
                self.assertEqual((guards(os.getpid()), sessions.MADE), ([], set()))
                self.assertLess(time.monotonic() - began, 30)
                self.assertFalse((self.directory / "recordings/case" / str(self.count) / sessions.RECORDING).exists())
        # The line of the timeline that could not be written was the first of several: each later one failed too,
        # and the steps after it were taken all the same.
        self.assertEqual(sessions.Output.note, note)
        # From the command line the failure is one line, with the status of a file that cannot be written.
        self.session(steps, arguments=arguments, name="full")
        out, err = io.StringIO(), io.StringIO()
        with unittest.mock.patch.object(sessions, "open", refusing(sessions.OUTPUT), create=True), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = sessions.main(["record", "--session", str(self.directory / "full.yaml"), "--cli", str(self.application("hang")),
                                    "--state", str(self.state), "--chapters", *map(str, self.chapters), "--work", str(self.work),
                                    "--out", str(self.directory / "out"), "--grace-seconds", "1"])
        self.assertEqual((status, out.getvalue()), (2, ""))
        self.assertEqual(err.getvalue().count("\n"), 1 + err.getvalue().count("holds the claim of an earlier run"), err.getvalue())
        self.assertIn("session_comparison: [Errno 28] No space left on device", err.getvalue())
        self.assertEqual(of_the_case(self.directory.resolve(), self.since), set())

    def test_what_the_recorder_could_not_end_itself_is_left_to_its_guard(self):
        # The recorder's own ending of the application's group, or of what the application left, can fail: the
        # one function for signals refuses what it is asked, as it would in a tool that a change has broken. The
        # guard is then not told that the recording is over. Its pipe closes without the word, as a dead
        # recorder's does, and it ends what is left before the recorder says what failed.
        steps = self.PLAY + [{"wait": "^HSTREAM_NEVER", "within": 0.5}, {"exit": 20}]
        arguments = ("--enable-sinks=FAKE", "--stand-in=hang", "--stand-in=leave-session-child")
        waited, finish = [], sessions.Output.finish

        def finished(output, seconds):
            waited.append(seconds)
            return finish(output, seconds)

        for failing in ("end_group", "end_orphans"):
            with self.subTest(failing=failing):
                began = time.monotonic()
                del waited[:]
                with warnings.catch_warnings(record=True) as warned:
                    warnings.simplefilter("always")
                    with unittest.mock.patch.object(sessions, failing, side_effect=ValueError(f"no signal is sent: {failing} failed")), \
                            unittest.mock.patch.object(sessions.Guard, "done", side_effect=AssertionError("the guard was told done")), \
                            unittest.mock.patch.object(sessions.Output, "finish", finished), \
                            self.assertRaisesRegex(ValueError, f"no signal is sent: {failing} failed"):
                        self.record(self.session(steps, arguments=arguments), grace=1.0)
                # What was not ended may hold the output open, and may run on: neither the output's end nor the
                # application's status is waited for.
                self.assertEqual(waited, [0.0])
                # What the guard ended in the recorder's stead was the recorder's child still, and the recorder
                # took its status: no process is let go of that was not waited for.
                self.assertEqual([str(warning.message) for warning in warned if "is still running" in str(warning.message)], [])
                self.assertEqual(of_the_case(self.directory.resolve(), self.since), set())
                self.assertEqual((guards(os.getpid()), sessions.MADE), ([], set()))
                self.assertLess(time.monotonic() - began, 10)
        # Where both came to their end the guard is told, and sweeps nothing; and the output is waited for.
        del waited[:]
        with unittest.mock.patch.object(sessions.Guard, "leave", side_effect=AssertionError("the guard was left to sweep")), \
                unittest.mock.patch.object(sessions.Output, "finish", finished):
            value, _ = self.record(self.session(steps, arguments=arguments), grace=1.0)
        self.assertEqual((value["end"], value["left"]["processes"]), ("stopped by the recorder", 1))
        self.assertEqual(waited, [10.0])

    def test_a_recorder_that_is_not_handed_orphans_says_so(self):
        # The recorder asks the kernel for the orphans of what it starts. Where the kernel does not agree, what
        # the application left in a session of its own goes elsewhere and the recorder ends none of it: the
        # recording says so, in its timeline and in what is compared of it.
        steps = self.PLAY + [{"send": "q"}, {"exit": 20}]
        with unittest.mock.patch.object(sessions, "adopt_orphans", return_value=False) as asked:
            value, target = self.record(self.session(steps))
        self.assertEqual(asked.call_count, 1)
        self.assertIs(value["orphans_adopted"], False)
        self.assertIn(" >> the kernel does not hand this recorder the orphans of what it starts: it ends none\n",
                      (target / sessions.TIMELINE).read_text())
        self.assertEqual(self.form((value, target)).sections["end"],
                         ["status 0", "the recorder was not handed the orphans of what it started, and ended none"])
        read, _ = sessions.read_recording(target)
        self.assertIs(read["orphans_adopted"], False)
        # One that is handed them says that too, and nothing more is compared of it.
        handed, where = self.record(self.session(steps))
        self.assertIs(handed["orphans_adopted"], True)
        self.assertNotIn("orphans", (where / sessions.TIMELINE).read_text().replace("orphans-ended=", ""))
        self.assertEqual(self.form((handed, where)).sections["end"], ["status 0"])
        self.assertNotEqual(self.form((value, target)).identity(), self.form((handed, where)).identity())
        # The kernel's word is asked for in earnest, and given.
        self.assertIs(sessions.adopt_orphans(), True)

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
        # Its status came a moment after its output closed, and the recorder waited for it: it did not stop an
        # application that was ending by itself.
        timeline = (target / sessions.TIMELINE).read_text()
        self.assertIn("ended status=-11 stopped=0 ", timeline)
        self.assertNotIn("the session did not end the application", timeline)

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

    def test_a_sessions_first_wait_looks_from_the_applications_first_line(self):
        # A wait looks from the line after the one the wait before it found, and the first wait from the first
        # line the application prints: here a wait that any line answers.
        steps = [{"wait": "^.", "within": 20}] + self.PLAY + [{"send": "q"}, {"exit": 20}]
        value, target = self.record(self.session(steps))
        self.assertTrue(sessions.complete(value), self.outcomes(value))
        self.assertEqual(value["steps"][0]["line"], 1)
        self.assertGreater(value["steps"][1]["line"], 1)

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
        # A group is signalled only when a recording made it: the recorder notes the application's when it starts it.
        self.addCleanup(sessions.MADE.clear)
        with self.assertRaisesRegex(ValueError, f"no signal is sent to the process group {helper.pid}: no recording"):
            sessions.end_group(helper.pid, 0.4, self.since)
        self.assertIsNone(helper.poll())
        sessions.MADE.add(helper.pid)
        began = time.monotonic()
        sessions.end_group(helper.pid, 0.4, self.since)
        self.assertEqual(helper.wait(5), -signal.SIGKILL)
        self.assertGreaterEqual(time.monotonic() - began, 0.4)
        self.assertEqual(sessions.group_processes(helper.pid), [])
        # One that takes the interrupt is not waited for longer than it takes to end.
        helper = subprocess.Popen(["sleep", "600"], start_new_session=True,
                                  preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
        sessions.MADE.add(helper.pid)
        began = time.monotonic()
        sessions.end_group(helper.pid, 30.0, self.since)
        self.assertEqual(helper.wait(5), -signal.SIGINT)
        self.assertLess(time.monotonic() - began, 10)
        # A group that is gone is signalled all the same, and says so itself: no list is asked first.
        with unittest.mock.patch.object(sessions, "group_processes", side_effect=AssertionError("a list was asked")):
            sessions.end_group(helper.pid, 30.0, self.since)
            # One that is gone at the first of its two signals is sent no second, and one that goes between
            # the two is not waited for.
            for answers in ([False], [True, False]):
                with unittest.mock.patch.object(sessions, "send", side_effect=answers) as sent:
                    sessions.end_group(helper.pid, 30.0, self.since)
                self.assertEqual(sent.call_count, len(answers))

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
        with unittest.mock.patch.object(sessions, "send", wraps=sessions.send) as sent:
            value, target = self.record(self.session(steps))
        self.assertTrue(sessions.complete(value), self.outcomes(value))
        # The session's two signals went through the one function for signals, to the application's group, and
        # so did the recorder's own when the session was over. Each was handed one moment, the recording's
        # guard's, which is no earlier than this case's own beginning.
        to_the_group = {"group": value["process"]}
        self.assertEqual([(call.args[0], call.kwargs) for call in sent.call_args_list][:2],
                         [(signal.SIGSTOP, to_the_group), (signal.SIGCONT, to_the_group)])
        self.assertEqual([call.kwargs for call in sent.call_args_list], [to_the_group] * sent.call_count)
        moments = {call.args[1] for call in sent.call_args_list}
        self.assertEqual((len(moments), {type(moment) for moment in moments}), (1, {int}))
        self.assertGreaterEqual(min(moments), self.since)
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

    def test_a_session_with_windows_gets_the_callers_display_and_a_copy_of_what_lets_it_on(self):
        # The two things of the caller's session a recording with windows is given: the display's name, and the
        # file that lets a program onto it, as a copy in the application's own home. No other session gets either.
        class Made:
            def __init__(self, names):
                self.ids = {name: 71303169 + index for index, name in enumerate(names)}

            def argument(self):
                return ",".join(f"{name}:{number}" for name, number in self.ids.items())

            def close(self):
                pass

        authority = self.directory / "the-callers-authority"
        authority.write_bytes(b"\x01\x00\x00\x04host a cookie\n")
        authority.chmod(0o644)
        windows = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], windows=["program", "stitched"], name="windows",
                               arguments=("--enable-sinks=FAKE", "--ui-preview-windows={windows}"))
        plain = self.session(self.PLAY + [{"send": "q"}, {"exit": 20}])
        home = self.work.resolve() / "run/home"
        with unittest.mock.patch.dict(os.environ, {"DISPLAY": ":77", "XAUTHORITY": str(authority)}), \
                unittest.mock.patch.object(sessions, "Windows", Made):
            value, _ = self.record(windows)
            seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
            self.assertEqual((seen["DISPLAY"], seen["XAUTHORITY"]), (":77", str(home / ".Xauthority")))
            copy = home / ".Xauthority"
            self.assertEqual((copy.read_bytes(), copy.is_symlink(), stat.S_IMODE(copy.stat().st_mode)), (authority.read_bytes(), False, 0o600))
            self.assertEqual(value["environment"]["XAUTHORITY"], str(copy))
            self.assertEqual(value["window_ids"], {"program": "71303169", "stitched": "71303170"})
            # The copy is the recorder's, and is not listed as something the run left in its home.
            self.assertEqual(value["left"]["home"], [])
            # Nothing the application is given names where the caller's file lies.
            self.assertNotIn(str(authority), json.dumps(value["environment"]) + json.dumps(value["arguments"]))
            other, _ = self.record(plain)
            seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
            self.assertFalse({"DISPLAY", "XAUTHORITY"} & set(seen))
            self.assertFalse((home / ".Xauthority").exists())
            self.assertFalse({"DISPLAY", "XAUTHORITY"} & set(other["environment"]))
        # A caller that names no such file has the one in its home, and one without either gives none.
        callers = self.directory / "callers-home"
        callers.mkdir()
        without = {name: given for name, given in os.environ.items() if name != "XAUTHORITY"} | {"DISPLAY": ":77"}
        with unittest.mock.patch.dict(os.environ, without, clear=True), unittest.mock.patch.object(sessions, "Windows", Made), \
                unittest.mock.patch.object(pathlib.Path, "home", return_value=callers):
            self.record(windows)
            seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
            self.assertEqual(seen["DISPLAY"], ":77")
            self.assertNotIn("XAUTHORITY", seen)
            (callers / ".Xauthority").write_bytes(b"the home's own\n")
            self.record(windows)
            seen = json.loads((self.work / "run/state/stand-in-environment.json").read_text())["environment"]
            self.assertEqual((seen["XAUTHORITY"], (home / ".Xauthority").read_bytes()), (str(home / ".Xauthority"), b"the home's own\n"))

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
                self.assertRegex(str(refusal.exception),
                                 rf"the command line names the game \[.*\], and the recorder's is {re.escape(sessions.GAME)}\Z")
                self.assertFalse((self.work / "run/state/stand-in-environment.json").exists(), "an application was started")
        without = self.session([{"exit": 20}], desktop=False, name="clean")
        without.update(game=False, arguments=["--clean", "-g", sessions.GAME])
        with self.assertRaisesRegex(sessions.Refused, rf"the command line names the game \['{re.escape(sessions.GAME)}'\], and the "
                                                      r"recorder's is none\Z"):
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
            # The recorder writes to its guard too: the key is the write that tells it here.
            if data == b"p":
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
        # Nothing was started, so nothing was left for the recorder to end.
        self.assertEqual((value["process"], value["left"]["processes"]), (None, 0))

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
        self.assertEqual((usual["beside"], usual["left"]), ([], {"home": [], "settings": [], "cache": [], "runtime": [], "processes": 0}))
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
        self.assertEqual(wrote["left"], {"home": [], "settings": ["hstream-ui", "hstream-ui/defaults.yaml"], "cache": [], "runtime": [],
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

    def recorder(self, steps, *behaviours, grace="5", ignoring=(), runs="1", desktop=True, new=False, core=None):
        session = self.session(steps, arguments=("--enable-sinks=FAKE", *(f"--stand-in={behaviour}" for behaviour in behaviours)),
                               name="told", desktop=desktop)
        self.prepare(new)

        def as_a_shell_starts_it():
            # None of them is ignored, whatever started this test, but what the case says its caller ignores.
            for number in sessions.TOLD_BY:
                signal.signal(number, signal.SIG_IGN if number in ignoring else signal.SIG_DFL)
            if core is not None:
                # As a shell whose `ulimit -c` was given this number starts it: the limit, and the most it may be raised to.
                resource.setrlimit(resource.RLIMIT_CORE, (core, core))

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
        """The processes of the session that are still there: whatever runs in the recorder's work directory or on
        one of its games."""
        return sorted(set(left_of(self.directory)) | set(of_the_games_under(self.directory)))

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

    def killed(self, steps, *behaviours, desktop=True, said="step 2 ", settle=8.0, grace="1", with_its_guard=False):
        """A recorder that is killed outright once its timeline says `said`. Returns what is left running after `settle` seconds.

        `with_its_guard` kills the recording's guard first, as a kill of everything the caller started would.
        """
        recorder = self.recorder(steps, *behaviours, desktop=desktop, grace=grace)
        self.until(said)
        guard = guards(recorder.pid)
        self.assertEqual(len(guard), 1, "a recording has one guard")
        if with_its_guard:
            self.assertTrue(sessions.send(signal.SIGKILL, self.since, process=guard[0]))
        began = time.monotonic()
        recorder.send_signal(signal.SIGKILL)
        self.assertEqual(recorder.wait(30), -int(signal.SIGKILL))
        left = self.gone(settle)
        self.took = time.monotonic() - began
        # The guard is gone too: it ends what the recording started and ends.
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and guards(recorder.pid):
            time.sleep(0.02)
        self.assertEqual(guards(recorder.pid), [])
        return left

    def next_recording(self):
        told = io.StringIO()
        with contextlib.redirect_stderr(told):
            value, target = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        return value, target, told.getvalue()

    def test_a_recorder_that_is_killed_takes_its_application_with_it(self):
        # Nothing of the recorder runs after SIGKILL: the kernel ends the application, which the recorder asked
        # it to do when it started it. The application here hangs, and the recording's guard is killed first,
        # as by a kill of everything a caller started, so nothing else would end it: it writes nothing into the
        # pipe the recorder no longer reads, and refuses every signal it can. The recording has no
        # recording.json, and is read as one that did not finish. The application could not give up its claim:
        # the next recording says that it found one, and starts from the fixture.
        # A launch from a command line: the application asks the kernel for nothing of its own.
        steps = [{"wait": "Pipeline running$", "within": 20}, {"idle": 0.3}] + self.NEVER
        self.assertEqual(self.killed(steps, "hang", desktop=False, said="step 2 ", with_its_guard=True), [],
                         "the application outlived the recorder")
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

    def test_whatever_its_application_is_doing_a_killed_recorder_leaves_no_program_behind(self):
        # The kernel's signal at the recorder's death is not enough for these: an application of a desktop launch
        # that refuses the SIGTERM it asked for, one that the session had stopped and that takes no signal until
        # it runs, a helper in the application's own process group or in a session of its own, which no signal
        # reaches, and such a helper that is stopped. The recording's guard ends each: within the second it is
        # given, and a few more, no program the recorder started is left, and the next recording is made. A
        # helper in the application's group that has none of its environment holds no mark: the guard ends it
        # by the group the recorder told it.
        stopped = self.PLAY + [{"signal": "STOP"}] + self.NEVER
        for name, steps, behaviours, said in (("hung", self.PLAY + self.NEVER, ("hang",), "step 2 "),
                                              ("stopped", stopped, (), "step 3 "),
                                              ("stopped and hung", stopped, ("hang",), "step 3 "),
                                              ("a helper in its group", self.PLAY + self.NEVER, ("leave-child",), "step 2 "),
                                              ("a helper in its group with none of its environment", self.PLAY + self.NEVER,
                                               ("leave-bare-child",), "step 2 "),
                                              ("a helper in a session of its own", self.PLAY + self.NEVER, ("leave-session-child",), "step 2 "),
                                              ("a stopped helper", self.PLAY + self.NEVER, ("leave-stopped-child",), "step 2 "),
                                              ("a helper in its group whose first thread has ended", self.PLAY + self.NEVER,
                                               ("hang", "leave-threaded-child"), "step 2 "),
                                              ("hung, with a helper", self.PLAY + self.NEVER, ("hang", "leave-session-child"), "step 2 ")):
            with self.subTest(left=name):
                for path in (self.directory / "out", self.directory / "told.yaml"):
                    if path.exists():
                        sessions.remove(path)
                self.assertEqual(self.killed(steps, *behaviours, said=said), [], "something outlived the recorder")
                self.assertLess(self.took, 8.0)
                self.assertEqual(sessions.left_running(self.work.resolve()), {})
                self.assertEqual(of_the_games_under(self.directory), [])
                value, _, _ = self.next_recording()
                self.assertEqual(value["end"], "status 0")

    def test_an_application_that_crashes_is_recorded_so_under_a_core_limit_of_nothing(self):
        # A shell's `ulimit -c 0` leaves a recorder and its application a limit of nothing that cannot be raised.
        # The stand-in that crashes asks for no more than its limit allows, and dies of its signal all the same.
        steps = [{"wait": "Pipeline running$", "within": 20}, {"wait": "^HSTREAM_NEVER", "within": 20}, {"exit": 20}]
        for behaviour in ("crash", "crash-slowly"):
            with self.subTest(behaviour=behaviour):
                for path in (self.directory / "out", self.directory / "told.yaml"):
                    if path.exists():
                        sessions.remove(path)
                recorder = self.recorder(steps, behaviour, core=0)
                self.assertEqual(recorder.wait(60), 3, (self.directory / "recorder.log").read_text())
                written = self.written()
                self.assertEqual((written["end"], [step["outcome"] for step in written["steps"]]),
                                 ("signal SIGSEGV", ["matched", "the application ended first", "not reached"]))
                self.assertEqual(self.left(), [])

    def test_an_application_that_is_interrupted_as_it_claims_the_game_gives_the_claim_up(self):
        # The stand-in settles what an interrupt does before it claims the game, as the application does. An
        # interrupt that arrives with the claim is taken as a later one is: the run ends, and its claim with it.
        claim = self.work / "games/session/_hockeymon/game-operation.yaml"
        for _ in range(5):
            for path in (self.directory / "out", self.directory / "told.yaml"):
                if path.exists():
                    sessions.remove(path)
            recorder = self.recorder(self.PLAY + self.NEVER)
            deadline = time.monotonic() + 30
            application = []
            while time.monotonic() < deadline and not (application and claim.exists()):
                application = application or of_the_games_under(self.directory)
                time.sleep(0.0005)
            self.assertTrue(application and claim.exists(), "the application did not come to its claim")
            self.assertTrue(sessions.send(signal.SIGINT, self.since, process=application[0]))
            self.assertEqual(recorder.wait(30), 3, (self.directory / "recorder.log").read_text())
            output = (self.directory / "out/told/1" / sessions.OUTPUT).read_text()
            self.assertNotIn("KeyboardInterrupt", output)
            self.assertNotIn("Traceback", output)
            self.assertFalse(claim.exists(), "the claim was left")
            self.assertRegex(self.written()["end"], r"^status \d+$")

    def test_a_process_that_was_left_on_the_game_all_the_same_stops_the_next_recording(self):
        # A recorder that is killed together with its guard, as by a kill of everything a caller started, can
        # leave what the kernel's signal does not end: an application of a desktop launch that refuses SIGTERM,
        # one that was stopped, a helper in the application's group. Each still runs on the private game. The
        # next recording restores the game's state under them: it is refused, and names them.
        stopped = self.PLAY + [{"signal": "STOP"}] + self.NEVER
        for name, steps, behaviours, said, what in (("hung", self.PLAY + self.NEVER, ("hang",), "step 2 ", r"\d+ \([^)]*\)"),
                                                    ("stopped", stopped, (), "step 3 ", r"\d+ \([^)]*, stopped\)"),
                                                    ("helper", self.PLAY + self.NEVER, ("leave-child",), "step 2 ", r"\d+ \(sleep\)")):
            with self.subTest(left=name):
                for path in (self.directory / "out", self.directory / "told.yaml"):
                    if path.exists():
                        sessions.remove(path)
                left = self.killed(steps, *behaviours, said=said, settle=1.0, with_its_guard=True)
                self.assertEqual(len(left), 1, "what was to outlive the recorder and its guard did not")
                self.assertEqual(sorted(sessions.left_running(self.work.resolve())), left)
                made = sorted((self.directory / "recordings").rglob("*")) if (self.directory / "recordings").exists() else []
                with self.assertRaises(sessions.Refused) as refusal:
                    self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
                self.assertRegex(str(refusal.exception), r"an earlier recording left 1 of its processes running on this directory's "
                                 r"game, as a recorder that was killed with its guard can: " + what + r"\. End them by their numbers")
                self.assertIn(str(left[0]), str(refusal.exception))
                self.assertEqual(sorted((self.directory / "recordings").rglob("*")) if (self.directory / "recordings").exists() else [],
                                 made, "a recording was begun beside what was left")
                # Ended by its number, it is in the way no more. A stopped one takes its signal once it runs.
                self.assertTrue(sessions.send(signal.SIGCONT if name == "stopped" else signal.SIGKILL, self.since, process=left[0],
                                              mark=mark_of(left[0])))
                self.assertEqual(self.gone(), [])
                value, _, told = self.next_recording()
                self.assertEqual(value["end"], "status 0")
                # The application died of a signal each time, and its claim is still in the private game.
                self.assertIn("holds the claim of an earlier run", told)
        # A process of another work directory, and the recorder itself, are none of this one's.
        self.assertEqual(sessions.left_running(self.directory / "another-work"), {})

    def test_the_recorder_and_what_started_it_are_nothing_an_earlier_recording_left(self):
        # What an earlier recording left is told by the game's root in a process's environment. A recorder that
        # was itself started with that root in its environment, and what started it, are not that: a process
        # beside them that names the root is.
        self.prepare()
        environment = os.environ | {"HM_GAME_DIR": str(self.work.resolve() / "games")}
        beside = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], env=environment)
        self.addCleanup(lambda: (beside.kill(), beside.wait()))
        look = ("import sys; sys.path.insert(0, sys.argv[1]); import session_comparison as tool; "
                "print(sorted(tool.left_running(sys.argv[2])))")
        # One process that holds the root starts another that holds it, and that one looks.
        start = "import subprocess, sys; sys.exit(subprocess.run([sys.executable, '-B', '-c', *sys.argv[1:]]).returncode)"
        looked = subprocess.run([sys.executable, "-B", "-c", start, look, str(HERE), str(self.work.resolve())], env=environment,
                                capture_output=True, text=True, timeout=60)
        self.assertEqual((looked.returncode, looked.stdout.strip(), looked.stderr), (0, str([beside.pid]), ""))

    def test_a_recording_whose_guard_is_gone_goes_on_and_is_written(self):
        # The guard is for a recorder that dies. A guard that dies first, killed by whatever kills processes, takes
        # nothing with it: the recorder goes on, ends its application itself and writes the recording.
        steps = self.PLAY + [{"idle": 1.5}, {"send": "q"}, {"exit": 20}]
        recorder = self.recorder(steps, "leave-session-child")
        self.until("step 2 ")
        guard = guards(recorder.pid)
        self.assertEqual(len(guard), 1)
        self.assertTrue(sessions.send(signal.SIGKILL, self.since, process=guard[0]))
        self.assertEqual(recorder.wait(60), 0)
        recording, _ = sessions.read_recording(self.directory / "out/told/1")
        self.assertEqual((recording["end"], [step["outcome"] for step in recording["steps"]]),
                         ("status 0", ["matched", "matched", "done", "sent", "ended"]))
        self.assertTrue(sessions.complete(recording))
        self.assertEqual((self.gone(), guards(recorder.pid)), ([], []))
        self.assertNotIn("Traceback", (self.directory / "recorder.log").read_text())
        # A guard that was gone before the application was started is told nothing either.
        gone = sessions.Guard(f"{sessions.MARK}={os.getpid()}.{time.time_ns()}", 0.5)
        os.kill(gone.process, signal.SIGKILL)
        os.waitpid(gone.process, 0)
        gone.application(os.getpid())
        gone.done()

    def test_a_recording_that_ends_leaves_no_guard(self):
        value, _ = self.record(self.session(self.PLAY + [{"send": "q"}, {"exit": 20}]))
        self.assertEqual((value["end"], guards(os.getpid())), ("status 0", []))
        # Told to end, the recorder ends what it started itself and tells its guard so: the guard sweeps nothing.
        recorder = self.recorder(self.PLAY + self.NEVER, "leave-session-child")
        self.until("step 2 ")
        guard = guards(recorder.pid)
        self.assertEqual(len(guard), 1)
        self.assertNotIn(sessions.MARK.encode(), pathlib.Path(f"/proc/{guard[0]}/environ").read_bytes())
        self.assertNotEqual(os.getsid(guard[0]), os.getsid(recorder.pid))
        recorder.send_signal(signal.SIGTERM)
        self.assertEqual(recorder.wait(30), 128 + int(signal.SIGTERM))
        self.assertEqual(guards(recorder.pid), [])
        self.assertIn(" orphans-ended=1 ", self.timeline())


def naming(directory):
    """The processes whose command line or environment names a directory, by their numbers, but for this one."""
    wanted = os.fsencode(str(directory))
    found = []
    for entry in os.listdir("/proc"):
        try:
            if entry.isdigit() and int(entry) != os.getpid() and (
                    wanted in pathlib.Path("/proc", entry, "cmdline").read_bytes()
                    or any(wanted in one for one in sessions.environment_of(entry))):
                if sessions.there(entry) is not None:
                    found.append(int(entry))
        except OSError:
            continue
    return found


@contained
class Killed(unittest.TestCase):
    """What this test leaves when it is itself killed in the middle of a case, which runs no cleanup: nothing."""

    def killed_at(self, case, moment):
        """Runs one case of this file in a process of its own and kills it outright once `moment` holds of the
        case's directory. Returns the seconds until nothing of the case was left."""
        with tempfile.TemporaryDirectory() as directory:
            directory = pathlib.Path(directory).resolve()
            test = subprocess.Popen([sys.executable, "-B", __file__, case], env=os.environ | {"TMPDIR": str(directory)},
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
            self.addCleanup(lambda: test.poll() is None and test.kill())
            # What the case starts is no older than the test that runs it, and comes to this process when that
            # test is gone.
            sessions.adopt_orphans()
            since = sessions.started(test.pid)
            deadline = time.monotonic() + 60
            came = False
            while time.monotonic() < deadline and test.poll() is None and not came:
                # The look that finds the moment is the moment: a second look can find nothing, because the
                # application's shell has no environment while it becomes the application.
                came = moment(directory)
                if not came:
                    time.sleep(0.005)
            self.assertTrue(came, "the case ended before its moment came" if test.poll() is not None else "the moment did not come")
            began = time.monotonic()
            test.send_signal(signal.SIGKILL)
            test.wait(10)
            deadline = began + 30
            while time.monotonic() < deadline and naming(directory):
                time.sleep(0.05)
            time.sleep(sessions.LOOK_AGAIN)
            left = naming(directory)
            for process in sessions.not_older(left, since):
                with contextlib.suppress(OSError):
                    sessions.send(signal.SIGKILL, since, process=process, mark=mark_of(process))
            self.assertEqual(left, [], "something of the case outlived the test")
            return time.monotonic() - began

    def running(self, directory):
        """Something runs on the case's game."""
        return bool(of_the_games_under(directory))

    def without_its_recorder(self, directory):
        """Something runs on the case's game, and no recorder of the case's does: the recorder was killed."""
        if not of_the_games_under(directory):
            return False
        for process in naming(directory):
            with contextlib.suppress(OSError):
                if b"\0record\0" in pathlib.Path(f"/proc/{process}/cmdline").read_bytes():
                    return False
        return True

    def test_a_test_that_is_killed_while_a_recording_runs_in_it_leaves_no_program(self):
        # The recording runs in the test's own process, against an application that refuses the interrupt: the
        # recording's guard and the case's own end it.
        took = self.killed_at("Recorder.test_an_application_that_ignores_the_interrupt_is_killed", self.running)
        self.assertLess(took, 20)

    def test_a_test_that_is_killed_beside_a_recorder_of_its_own_leaves_no_program(self):
        # The recorder is a process the case started. It ends when its application is gone, which the case's
        # guard sees to.
        took = self.killed_at("ToldToEnd.test_a_helper_in_a_session_of_its_own_goes_with_a_recorder_that_is_told_to_end", self.running)
        self.assertLess(took, 25)

    def test_a_test_that_is_killed_after_it_killed_a_recorder_with_its_guard_leaves_no_program(self):
        # The one moment at which a hung application has neither its recorder nor its recording's guard: the
        # case killed both to see the next recording refused. A test that died there left that application
        # running for hours. The case's own guard ends it.
        took = self.killed_at("ToldToEnd.test_a_process_that_was_left_on_the_game_all_the_same_stops_the_next_recording",
                              self.without_its_recorder)
        self.assertLess(took, 20)


@contained
class Guarding(unittest.TestCase):
    """What a recording's guard does, on processes of this case's own: `marked`, `sweep` and `watch`.

    A sweep signals a process only if it started no earlier than `since`. Every case here takes that moment
    from a stand-in it starts first, so a sweep of a case reaches what the case started after it and nothing
    that was there before.
    """

    def setUp(self):
        self.mark = f"{sessions.MARK}={os.getpid()}.{time.time_ns()}"
        self.started = []
        self.addCleanup(lambda: [(process.poll() is None and process.kill(), process.wait()) for process in self.started])
        self.since = sessions.started(self.start(mark=False).pid)
        self.assertIsInstance(self.since, int)
        # A case that does not end is a failure, as in the cases that record: a sweep that goes on without end is
        # stopped where it is, and what the case started is ended by its cleanup.

        def hung(_number, _frame):
            raise AssertionError("the case did not end in time")
        self.addCleanup(signal.signal, signal.SIGVTALRM, signal.signal(signal.SIGVTALRM, hung))
        self.addCleanup(Alarm(120).cancel)

    def older(self, mark=True):
        """A stand-in that started before `since` and is stopped: a signal that lets it run shows in its state,
        one that would end it waits on it, and a kill ends it. Returns it once a later moment has begun."""
        process = self.start(mark=mark)
        os.kill(process.pid, signal.SIGSTOP)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and self.state(process) != "T":
            time.sleep(0.01)
        began = sessions.started(process.pid)
        while True:
            # The kernel counts in hundredths of a second: a later moment is one of its ticks further on.
            time.sleep(0.02)
            later = sessions.started(self.start(mark=False).pid)
            if later > began:
                return process, later

    def listed(self, *processes):
        """A stand-in for a list of a recording's processes: these, each for as long as it is there."""
        return lambda *_: {process.pid for process in processes if process.poll() is None}

    def untouched(self, process):
        """Whether a stopped stand-in is as it was left: there, stopped, and with no signal waiting on it."""
        status = dict(line.split(":", 1) for line in pathlib.Path(f"/proc/{process.pid}/status").read_text().splitlines() if ":" in line)
        return (process.poll(), self.state(process), int(status["SigPnd"], 16), int(status["ShdPnd"], 16)) == (None, "T", 0, 0)

    def start(self, script="exec sleep 60", mark=True, **more):
        name, _, value = self.mark.partition("=")
        process = subprocess.Popen(["/bin/sh", "-c", script], env={"PATH": "/usr/bin:/bin"} | ({name: value} if mark else {}),
                                   start_new_session=True, **more)
        self.started.append(process)
        return process

    def state(self, process):
        return sessions.stat_of(pathlib.Path(f"/proc/{process.pid}/stat").read_text())[1][0]

    def settle(self):
        time.sleep(0.2)

    def test_a_recordings_processes_are_those_that_hold_its_mark_whole(self):
        ours, other = self.start(), self.start(mark=False)
        name, _, value = self.mark.partition("=")
        longer = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], env={"PATH": "/usr/bin:/bin", name: value + "0"})
        prefixed = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], env={"PATH": "/usr/bin:/bin", "X" + name: value})
        self.started += [longer, prefixed]
        self.settle()
        self.assertEqual(sessions.marked(self.mark), {ours.pid})
        self.assertNotIn(other.pid, sessions.marked(self.mark))
        # One that has ended and is not yet reaped is no process to end.
        ours.kill()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and self.state(ours) != "Z":
            time.sleep(0.01)
        self.assertEqual((self.state(ours), sessions.marked(self.mark)), ("Z", set()))

    def test_a_process_that_is_gone_when_its_line_is_read_is_on_no_list(self):
        # /proc names a process that ends before its files are read: every list here is made from two reads. Such
        # a process is skipped, and is not taken for the one that was read before it. The listing here names one
        # that is there, and after it a number that no process has.
        gone = 4194303
        self.assertIsNone(sessions.started(gone))
        name, _, value = self.mark.partition("=")
        work = pathlib.Path("/a/work/directory")
        ours = subprocess.Popen(["/bin/sh", "-c", "exec sleep 60"], start_new_session=True,
                                env={"PATH": "/usr/bin:/bin", name: value, "HM_GAME_DIR": str(work / "games")})
        self.started.append(ours)
        self.settle()
        with unittest.mock.patch.object(sessions.os, "listdir", return_value=[str(ours.pid), str(gone)]):
            self.assertEqual(sessions.group_processes(ours.pid), [ours.pid])
            self.assertEqual(sessions.children(), {ours.pid: "S"})
            self.assertEqual(sessions.marked(self.mark), {ours.pid})
            self.assertEqual(sessions.on_the_game(work), {ours.pid: "sleep"})

    def test_a_process_whose_first_thread_has_ended_is_there_and_one_that_has_ended_is_not(self):
        # Under its own number `/proc` says the same of both: the state `Z`, and no environment. A process whose
        # first thread has ended while another runs takes signals and holds a GPU as before. Its tasks tell the
        # two apart, and every list of the tool's reads them: the mark, the group, the recorder's children, the
        # look before a recording.
        name, _, value = self.mark.partition("=")
        work = pathlib.Path("/a/work/directory")
        threaded = subprocess.Popen(
            [sys.executable, "-c", "import ctypes, threading, time\n"
                                   "threading.Thread(target=time.sleep, args=(60,)).start()\n"
                                   "ctypes.CDLL(None).pthread_exit(0)\n"],
            env={"PATH": "/usr/bin:/bin", name: value, "HM_GAME_DIR": str(work / "games")}, start_new_session=True)
        ended = subprocess.Popen(["/bin/sh", "-c", "exit 0"], env={"PATH": "/usr/bin:/bin", name: value, "HM_GAME_DIR": str(work / "games")},
                                 start_new_session=True)
        self.started += [threaded, ended]
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and not (self.state(threaded) == self.state(ended) == "Z"):
            time.sleep(0.01)
        self.assertEqual((self.state(threaded), self.state(ended)), ("Z", "Z"))
        tasks = {process.pid: sorted(os.listdir(f"/proc/{process.pid}/task")) for process in (threaded, ended)}
        self.assertEqual((len(tasks[threaded.pid]), tasks[ended.pid]), (2, [str(ended.pid)]))
        # What the tool says of each.
        self.assertEqual(sessions.there(threaded.pid)[1][0], "S")
        self.assertIsNone(sessions.there(ended.pid))
        self.assertIsNone(sessions.there(4194303))
        self.assertIn(self.mark.encode(), sessions.environment_of(threaded.pid))
        self.assertNotIn(self.mark.encode(), sessions.environment_of(ended.pid))
        self.assertEqual(sessions.environment_of(4194303), [])
        self.assertEqual(sessions.marked(self.mark), {threaded.pid})
        self.assertEqual((sessions.group_processes(threaded.pid), sessions.group_processes(ended.pid)), ([threaded.pid], []))
        self.assertEqual(sessions.on_the_game(work), {threaded.pid: pathlib.Path(sys.executable).name[:15]})
        mine = sessions.children()
        self.assertEqual((mine[threaded.pid], mine[ended.pid]), ("S", "Z"))
        self.assertEqual(of_the_games_under(work), [threaded.pid])
        # A task that ends between the listing and the read is passed over, and the next one is read.
        tasks = os.listdir(f"/proc/{threaded.pid}/task")
        with unittest.mock.patch.object(sessions.os, "listdir", return_value=["4194303", *tasks]):
            self.assertEqual(sessions.there(threaded.pid)[1][0], "S")
            self.assertIn(self.mark.encode(), sessions.environment_of(threaded.pid))
        # A sweep ends it: told to end, it ends, and the one that had ended is no process to count.
        self.assertEqual(sessions.sweep(self.mark, None, 1.0, self.since), 1)
        self.assertEqual(threaded.wait(5), -signal.SIGTERM)
        self.assertIsNone(sessions.there(threaded.pid))

    def test_a_process_group_is_not_its_session(self):
        # The application's group is its process group. A process of its session that has a group of its own is
        # not of it: it is told by the mark, or comes to the recorder as an orphan.
        leader = subprocess.Popen(
            [sys.executable, "-c", "import os, sys, time\n"
                                   "child = os.fork()\n"
                                   "if child == 0:\n"
                                   "    os.setpgid(0, 0)\n"
                                   "    time.sleep(60)\n"
                                   "    os._exit(0)\n"
                                   "print(child, flush=True)\n"
                                   "time.sleep(60)\n"],
            env={"PATH": "/usr/bin:/bin"}, stdout=subprocess.PIPE, text=True, start_new_session=True)
        self.started.append(leader)
        child = int(leader.stdout.readline())

        def end():
            with contextlib.suppress(OSError):
                sessions.send(signal.SIGKILL, self.since, process=child)
            leader.stdout.close()
        self.addCleanup(end)
        fields = []
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and fields[2:4] != [str(child), str(leader.pid)]:
            fields = sessions.stat_of(pathlib.Path(f"/proc/{child}/stat").read_text())[1]
            time.sleep(0.01)
        # Its group is its own, and its session is the leader's.
        self.assertEqual(fields[2:4], [str(child), str(leader.pid)])
        self.assertEqual((sessions.group_processes(leader.pid), sessions.group_processes(child)), ([leader.pid], [child]))

    def test_a_sweep_lets_run_tells_to_end_and_then_kills(self):
        taking = self.start()
        # What a shell ignores stays ignored in the program it becomes.
        refusing = self.start("trap '' TERM INT HUP; exec sleep 60")
        stopped = self.start()
        unmarked = self.start(mark=False)
        self.settle()
        os.kill(stopped.pid, signal.SIGSTOP)
        began = time.monotonic()
        self.assertEqual(sessions.sweep(self.mark, None, 1.0, self.since), 3)
        took = time.monotonic() - began
        # One that takes the signal ends by it, at once, and a stopped one is let run to take it. One that refuses
        # is killed when the grace is over, and not before.
        self.assertEqual((taking.wait(5), stopped.wait(5), refusing.wait(5)), (-signal.SIGTERM, -signal.SIGTERM, -signal.SIGKILL))
        self.assertGreaterEqual(took, 1.0)
        self.assertLess(took, 4.0)
        self.assertIsNone(unmarked.poll())
        self.assertEqual(sessions.sweep(self.mark, None, 1.0, self.since), 0)

    def test_a_sweep_leaves_the_process_that_sweeps(self):
        # A process that carries the mark itself and sweeps does not end itself: it ends the others and says how many.
        name, _, value = self.mark.partition("=")
        other = self.start()
        self.settle()
        sweeper = subprocess.run(
            [sys.executable, "-B", "-c", "import sys; sys.path.insert(0, sys.argv[1]); import session_comparison as tool; "
                                          "print(tool.sweep(sys.argv[2], None, 0.5, int(sys.argv[3])))", str(HERE), self.mark, str(self.since)],
            env={"PATH": "/usr/bin:/bin", name: value}, capture_output=True, text=True, timeout=60)
        self.assertEqual((sweeper.returncode, sweeper.stdout, sweeper.stderr), (0, "1\n", ""))
        self.assertEqual(other.wait(5), -signal.SIGTERM)

    def test_a_sweep_signals_nothing_that_started_before_its_guard(self):
        # The second bound, which rests on nothing the mark rests on. Whatever the list of a recording's processes
        # says, a process that started before `since` gets no signal: not the one that lets it run, not the one
        # that tells it to end, not the kill after the grace. The list here is a stand-in that names such a
        # process, which no real list of a recording's can.
        decoy, since = self.older(mark=False)
        newer = self.start()
        self.settle()
        self.assertLess(sessions.started(decoy.pid), since)
        self.assertGreaterEqual(sessions.started(newer.pid), since)
        with unittest.mock.patch.object(sessions, "marked", side_effect=self.listed(decoy, newer)):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, since), 1)
        self.assertEqual(newer.wait(5), -signal.SIGTERM)
        self.assertTrue(self.untouched(decoy))
        # A list of the application's group that names it: the same.
        with unittest.mock.patch.object(sessions, "group_processes", return_value=[decoy.pid]):
            self.assertEqual(sessions.sweep(self.mark, 4194303, 0.3, since), 0)
        self.assertTrue(self.untouched(decoy))
        # And one that holds the recording's mark in earnest and is older than the guard, which no recording's
        # process is: the mark alone does not make it the sweep's.
        holder, later = self.older(mark=True)
        self.assertIn(holder.pid, sessions.marked(self.mark))
        self.assertEqual(sessions.sweep(self.mark, None, 0.3, later), 0)
        self.assertTrue(self.untouched(holder))
        # The recorder's own ending of what the application left is held to it too: a process that is said to
        # be the recorder's child, and was there before the recording, is left alone.
        with unittest.mock.patch.object(sessions, "children", return_value={decoy.pid: "T", holder.pid: "T"}):
            self.assertEqual(sessions.end_orphans(set(), 0.3, later), 0)
        self.assertTrue(self.untouched(decoy))
        self.assertTrue(self.untouched(holder))
        # Without a moment to go by, nothing is of the recording.
        with unittest.mock.patch.object(sessions, "children", return_value={decoy.pid: "T"}), \
                unittest.mock.patch.object(sessions, "marked", return_value={decoy.pid}):
            self.assertEqual((sessions.end_orphans(set(), 0.2, None), sessions.sweep(self.mark, None, 0.2, None)), (0, 0))
        self.assertTrue(self.untouched(decoy))
        # The decoy takes a signal when it is sent one: the cases above saw it get none.
        os.kill(decoy.pid, signal.SIGTERM)
        self.assertFalse(self.untouched(decoy))

    def test_the_bound_of_age_holds_again_where_a_signal_leaves(self):
        # A list is held to the moment the guard started when it is made. The one function for signals holds
        # what it is handed to the same moment again: with the lists' bound taken away, by a stand-in that lets
        # everything through, a process that holds the recording's mark in earnest and is older than the guard
        # is an error of the tool's own, raised before the process gets any signal.
        holder, later = self.older(mark=True)
        self.assertLess(sessions.started(holder.pid), later)
        with unittest.mock.patch.object(sessions, "not_older", side_effect=lambda processes, since: set(processes)):
            with self.assertRaisesRegex(ValueError, f"no signal is sent to the process {holder.pid}: it started before"):
                sessions.sweep(self.mark, None, 0.3, later)
            self.assertTrue(self.untouched(holder))
            with unittest.mock.patch.object(sessions, "children", return_value={holder.pid: "T"}), \
                    self.assertRaisesRegex(ValueError, f"no signal is sent to the process {holder.pid}: it started before"):
                sessions.end_orphans(set(), 0.3, later)
            self.assertTrue(self.untouched(holder))
        # A group that holds such a process is no group to signal, though a recording made it.
        self.addCleanup(sessions.MADE.clear)
        sessions.MADE.add(holder.pid)
        with self.assertRaisesRegex(ValueError, f"no signal is sent to the process group {holder.pid}: the process {holder.pid} of it"):
            sessions.end_group(holder.pid, 0.3, later)
        self.assertTrue(self.untouched(holder))
        sessions.MADE.clear()
        # With the moment as it is, each of the three ends it: here the sweep.
        self.assertEqual(sessions.sweep(self.mark, None, 0.3, sessions.started(holder.pid)), 1)
        self.assertEqual(holder.wait(5), -signal.SIGTERM)

    def test_each_signal_is_handed_the_moment_the_guard_started(self):
        # The bound of age holds where a signal leaves only if each call hands the guard's moment on, and the
        # mark where a list went by one. The one function for signals is watched here through a sweep, the
        # ending of orphans and the ending of a group, each on a stand-in that takes no request to end, so
        # that every signal of each is sent.
        def deaf(number):
            return self.start(preexec_fn=lambda: signal.signal(number, signal.SIG_IGN))

        def handed(sent):
            return {(call.args[0], call.args[1], tuple(sorted(call.kwargs.items()))) for call in sent.call_args_list}

        ours = deaf(signal.SIGTERM)
        self.settle()
        with unittest.mock.patch.object(sessions, "send", wraps=sessions.send) as sent:
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
        self.assertEqual(ours.wait(5), -signal.SIGKILL)
        self.assertEqual(handed(sent), {(number, self.since, (("mark", self.mark), ("process", ours.pid)))
                                        for number in (signal.SIGCONT, signal.SIGTERM, signal.SIGKILL)})
        # What the kernel handed over as an orphan: here a child of the test that is not among the known.
        orphan = deaf(signal.SIGINT)
        self.settle()
        known = set(sessions.children()) - {orphan.pid}
        with unittest.mock.patch.object(sessions, "send", wraps=sessions.send) as sent:
            self.assertEqual(sessions.end_orphans(known, 0.3, self.since), 1)
        self.assertIsNone(sessions.there(orphan.pid))
        self.assertEqual(handed(sent), {(number, self.since, (("process", orphan.pid),))
                                        for number in (signal.SIGCONT, signal.SIGINT, signal.SIGKILL)})
        # A group that a recording made.
        leader = deaf(signal.SIGINT)
        self.settle()
        self.addCleanup(sessions.MADE.clear)
        sessions.MADE.add(leader.pid)
        with unittest.mock.patch.object(sessions, "send", wraps=sessions.send) as sent:
            sessions.end_group(leader.pid, 0.3, self.since)
        self.assertEqual(leader.wait(5), -signal.SIGKILL)
        self.assertEqual([(call.args, call.kwargs) for call in sent.call_args_list],
                         [((number, self.since), {"group": leader.pid})
                          for number in (signal.SIGCONT, signal.SIGINT, signal.SIGCONT, signal.SIGKILL)])

    def test_a_list_that_names_what_is_none_of_the_recordings_gets_it_no_signal(self):
        # A list says where to look. The one function for signals reads of each process itself whether it is the
        # recording's: by the mark in its environment, by the application's group, or because it descends from
        # the process that signals. A list that names anything else, as one in a tool that a change has broken
        # can, gets it no signal. Everything a test starts descends from the test, so here that reading is a
        # stand-in's: nothing descends.
        ours, stopped, running = self.start(), self.start(mark=False), self.start(mark=False)
        os.kill(stopped.pid, signal.SIGSTOP)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and self.state(stopped) != "T":
            time.sleep(0.01)
        self.settle()

        def at_first(*processes):
            """A stand-in list that names these at its first three looks, each for as long as it is there."""
            looks = []

            def look(*_):
                looks.append(1)
                return {process.pid for process in processes if process.poll() is None} if len(looks) <= 3 else set()
            return look

        with unittest.mock.patch.object(sessions, "descends", return_value=False):
            # A list by the mark that names two processes without it: the one that holds it is told to end.
            with unittest.mock.patch.object(sessions, "marked", side_effect=at_first(ours, stopped, running)):
                self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
            self.assertEqual(ours.wait(5), -signal.SIGTERM)
            self.assertTrue(self.untouched(stopped))
            self.assertIsNone(running.poll())
            # A list of the application's group that names them. Such a list could go on naming them for as
            # long as they are there: the sweep is over when nothing it told to end is left.
            began = time.monotonic()
            with unittest.mock.patch.object(sessions, "group_processes", return_value=[stopped.pid, running.pid]):
                self.assertEqual(sessions.sweep(self.mark, 4194303, 0.3, self.since), 0)
            self.assertLess(time.monotonic() - began, 5)
            self.assertTrue(self.untouched(stopped))
            self.assertIsNone(running.poll())
            # A list of the recorder's children that names them: none is counted as one it had to end.
            orphans = at_first(stopped, running)
            with unittest.mock.patch.object(sessions, "children", side_effect=lambda: {process: "S" for process in orphans()}):
                self.assertEqual(sessions.end_orphans(set(), 0.2, self.since), 0)
            self.assertTrue(self.untouched(stopped))
            self.assertIsNone(running.poll())
            self.assertEqual(sessions.MADE, set())
        # They take a signal when one is sent them: what descends from the process that signals is its own.
        with unittest.mock.patch.object(sessions, "marked", side_effect=at_first(stopped, running)):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 2)
        self.assertEqual((stopped.wait(5), running.wait(5)), (-signal.SIGTERM, -signal.SIGTERM))

    def test_nothing_is_left_when_three_looks_in_a_row_find_nothing(self):
        # A process that is replacing its program has no environment for a moment, so a list made from
        # environments can miss it once. A sweep whose look finds nothing looks again, and ends what that finds.
        def missing_at(process, *misses):
            """A stand-in list that does not name the process at these looks, the first being 1."""
            looks = []

            def look(*_):
                looks.append(len(looks) + 1)
                return set() if looks[-1] in misses or process.poll() is not None else {process.pid}
            return looks, look

        late = self.start()
        self.settle()
        looks, look = missing_at(late, 1)
        with unittest.mock.patch.object(sessions, "marked", side_effect=look):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
        self.assertEqual(late.wait(5), -signal.SIGTERM)
        # One that the first two looks miss: the third finds it.
        later = self.start()
        self.settle()
        looks, look = missing_at(later, 1, 2)
        with unittest.mock.patch.object(sessions, "marked", side_effect=look):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
        self.assertEqual(later.wait(5), -signal.SIGTERM)
        # One that was found once is the recording's for as long as it is there, whatever a later look at its
        # environment finds: here one that refuses to end and that no later list names, as a process that
        # replaces its program again and again. The kill after the grace ends it.
        refusing = self.start("trap '' TERM INT HUP; exec sleep 60")
        self.settle()
        looks, look = missing_at(refusing, *range(2, 400))
        with unittest.mock.patch.object(sessions, "marked", side_effect=look):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
        self.assertEqual(refusing.wait(5), -signal.SIGKILL)
        self.assertGreater(len(looks), 3)
        # It is known by its number and by when it started. A process that has the number later and started at
        # another moment is another process: it is not signalled for the number, and the sweep is over.
        other = self.start("trap '' TERM INT HUP; exec sleep 60")
        self.settle()
        looks, look = missing_at(other, *range(2, 400))
        really = sessions.started

        def another(process):
            return really(process) + (1 if looks[-1:] > [1] and process == other.pid else 0)
        with unittest.mock.patch.object(sessions, "marked", side_effect=look), \
                unittest.mock.patch.object(sessions, "started", side_effect=another):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 1)
        self.assertEqual(looks, [1, 2, 3, 4])
        self.assertIsNone(other.poll())
        # With nothing there, it says so after three looks, each a moment after the one before.
        self.assertEqual(sessions.LOOKS, 3)
        looks, look = missing_at(late)
        began = time.monotonic()
        with unittest.mock.patch.object(sessions, "marked", side_effect=look):
            self.assertEqual(sessions.sweep(self.mark, None, 0.3, self.since), 0)
        self.assertEqual(looks, [1, 2, 3])
        self.assertGreaterEqual(time.monotonic() - began, 2 * sessions.LOOK_AGAIN)
        # The look before a recording, for what an earlier one left: the same.
        for found, wanted, looked in (([{}, {7: "program"}], {7: "program"}, 2), ([{}, {}], {}, 2), ([{7: "program"}], {7: "program"}, 1)):
            with self.subTest(found=found), unittest.mock.patch.object(sessions, "on_the_game", side_effect=found) as look:
                began = time.monotonic()
                self.assertEqual(sessions.left_running(pathlib.Path("/nowhere")), wanted)
                self.assertEqual(look.call_count, looked)
                if looked == 2:
                    self.assertGreaterEqual(time.monotonic() - began, sessions.LOOK_AGAIN)
        # And the guard's own program has the pause the tool has. (Its command line is there once it has
        # become that program.)
        guard = sessions.Guard(self.mark, 0.3)
        self.addCleanup(guard.done)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and b"watch(" not in (program := pathlib.Path(f"/proc/{guard.process}/cmdline").read_bytes()):
            time.sleep(0.01)
        self.assertIn(f"LOOK_AGAIN = {sessions.LOOK_AGAIN!r}\nLOOKS = {sessions.LOOKS!r}\n".encode(), program)

    def test_a_real_guard_leaves_what_is_older_than_itself_though_it_holds_the_mark(self):
        # The guard as a process, with its own word for when it started. A stand-in that holds the mark and was
        # there before the guard is left as it was, and one that came after is ended.
        decoy, _ = self.older(mark=True)
        guard = sessions.Guard(self.mark, 0.3)
        self.assertEqual(guard.since, sessions.started(guard.process))
        self.assertGreater(guard.since, sessions.started(decoy.pid))
        newer = self.start()
        self.settle()
        os.close(guard._write)  # pylint: disable=protected-access
        self.assertEqual(newer.wait(10), -signal.SIGTERM)
        guard._process.wait(15)  # pylint: disable=protected-access
        self.assertTrue(self.untouched(decoy))

    def test_when_a_process_started_is_the_kernels_word_and_the_same_moment_is_not_older(self):
        mine = sessions.started(os.getpid())
        self.assertEqual(mine, int(pathlib.Path("/proc/self/stat").read_text().rsplit(")", 1)[1].split()[19]))
        self.assertGreater(mine, 0)
        ended = self.start("exit 0")
        ended.wait(5)
        self.assertIsNone(sessions.started(ended.pid))
        self.assertIsNone(sessions.started(4194303))
        one, other = self.start(), self.start()
        began = sessions.started(one.pid)
        # What started at the moment itself is not older: an application can start in its guard's own tick.
        self.assertEqual(sessions.not_older({one.pid}, began), {one.pid})
        self.assertEqual(sessions.not_older({one.pid}, began + 1), set())
        self.assertEqual(sessions.not_older({one.pid, other.pid, ended.pid, 4194303}, self.since), {one.pid, other.pid})
        self.assertEqual(sessions.not_older({one.pid}, None), set())
        self.assertEqual(sessions.not_older(set(), self.since), set())

    def test_a_sweep_ends_the_applications_process_group_whatever_its_environment(self):
        leader = self.start("sleep 60 & sleep 60 & wait", mark=False)
        self.settle()
        self.assertEqual(len(sessions.group_processes(leader.pid)), 3)
        self.assertEqual(sessions.sweep(self.mark, leader.pid, 1.0, self.since), 3)
        self.assertEqual(leader.wait(5), -signal.SIGTERM)
        self.assertEqual(sessions.group_processes(leader.pid), [])
        # No group is given before the application is started: then the mark alone says what there is to end.
        self.assertEqual(sessions.sweep(self.mark, None, 0.1, self.since), 0)

    def test_a_guard_that_is_told_done_sweeps_nothing_and_one_whose_pipe_closes_sweeps(self):
        kept = self.start()
        self.settle()
        for said, swept in ((b"done\n", 0), (f"{kept.pid}\ndone\n".encode(), 0), (b"", 1)):
            with self.subTest(said=said):
                read, write = os.pipe()
                os.write(write, said)
                os.close(write)
                self.assertEqual(sessions.watch(read, self.mark, 0.5), swept)
                os.close(read)
                if swept:
                    # A sweep is over when it finds nothing to end; the kernel may not have made the process a
                    # zombie yet at that moment, so its end is waited for.
                    self.assertEqual(kept.wait(5), -signal.SIGTERM)
                else:
                    self.assertIsNone(kept.poll())
        # A pipe that closes after the application's group was told: the group is swept, mark or none.
        leader = self.start(mark=False)
        self.settle()
        read, write = os.pipe()
        os.write(write, f"{leader.pid}\n".encode())
        os.close(write)
        self.assertEqual(sessions.watch(read, self.mark, 0.5), 1)
        os.close(read)
        self.assertEqual(leader.wait(5), -signal.SIGTERM)
        # A word that only begins like `done` is not that word.
        ours = self.start()
        self.settle()
        read, write = os.pipe()
        os.write(write, b"done and more\n")
        os.close(write)
        self.assertEqual(sessions.watch(read, self.mark, 0.5), 1)
        os.close(read)

    def test_the_guard_is_a_process_of_its_own_that_goes_when_it_is_told_or_its_recorder_does(self):
        self.assertEqual(guards(os.getpid()), [])
        open_before = len(os.listdir("/proc/self/fd"))
        guard = sessions.Guard(self.mark, 0.5)
        # Of the pipe the recorder keeps the end it writes to, and nothing else.
        self.assertEqual(len(os.listdir("/proc/self/fd")), open_before + 1)
        self.settle()
        process = guard.process
        self.assertEqual(guards(os.getpid()), [process])
        self.assertNotEqual(os.getsid(process), os.getsid(0))
        # It holds nothing of the recorder's but the pipe: no descriptor above the three, and an environment of nothing.
        self.assertEqual(pathlib.Path(f"/proc/{process}/environ").read_bytes(), b"")
        self.assertEqual(len(os.listdir(f"/proc/{process}/fd")), 4)
        ours = self.start()
        self.settle()
        guard.application(ours.pid)
        guard.done()
        self.assertEqual(guards(os.getpid()), [])
        self.assertIsNone(ours.poll())
        # A guard that is done leaves no descriptor open in its recorder.
        self.assertEqual(len(os.listdir("/proc/self/fd")), open_before)
        # One whose recorder is gone, with the pipe: here the pipe is closed, as the kernel closes a dead recorder's.
        # It ends what holds the mark and started after it. What holds the mark and was there before it, as the
        # stand-in of the guard before is, is none of its recording's.
        time.sleep(0.02)
        guard = sessions.Guard(self.mark, 0.5)
        self.assertEqual(guard.since, sessions.started(guard.process))
        self.assertGreater(guard.since, sessions.started(ours.pid))
        later = self.start()
        self.settle()
        process = guard.process
        os.close(guard._write)  # pylint: disable=protected-access
        self.assertEqual(later.wait(10), -signal.SIGTERM)
        guard._process.wait(10)  # pylint: disable=protected-access
        self.assertEqual(guards(os.getpid()), [])
        self.assertIsNone(ours.poll())
        # What the recorder tells its guard reaches it: the application's process group, which is ended when the
        # recorder is gone whether or not its processes still hold the mark.
        guard = sessions.Guard(self.mark, 0.5)
        leader = self.start(mark=False)
        self.settle()
        guard.application(leader.pid)
        os.close(guard._write)  # pylint: disable=protected-access
        self.assertEqual(leader.wait(10), -signal.SIGTERM)
        guard._process.wait(10)  # pylint: disable=protected-access
        self.assertEqual(guards(os.getpid()), [])
        # A guard that has not gone ten seconds after it was told that the recording is over is killed. The one
        # here is stopped and takes no word; the ten seconds are a stand-in's.
        guard = sessions.Guard(self.mark, 0.5)
        self.settle()
        os.kill(guard.process, signal.SIGSTOP)
        waited, really = [], guard._process.wait  # pylint: disable=protected-access

        def wait(timeout=None):
            waited.append(timeout)
            if timeout is not None:
                raise subprocess.TimeoutExpired("the guard", timeout)
            return really(5)
        with unittest.mock.patch.object(guard._process, "wait", side_effect=wait), \
                unittest.mock.patch.object(sessions, "send", wraps=sessions.send) as sent:  # pylint: disable=protected-access
            guard.done()
        self.assertEqual((waited, guard._process.returncode), ([10.0, None], -signal.SIGKILL))  # pylint: disable=protected-access
        # The kill is the one function's, of the guard's own number and with the guard's own moment.
        self.assertEqual(sent.call_args_list, [unittest.mock.call(signal.SIGKILL, guard.since, process=guard.process)])
        self.assertEqual(guards(os.getpid()), [])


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

    def test_a_complaint_of_a_helper_of_the_applications_is_a_difference(self):
        # A complaint is kept by what it is, whatever its process is called.
        status, said = self.versus("helper-complains")
        self.assertEqual(status, 1)
        self.assertIn("only head: (stand-in-helper:*): GLib-CRITICAL **: *: g_strdup: assertion 'str != NULL' failed", said)
        self.assertEqual(said.splitlines()[-1], summary(2, 1, differ=1))

    def test_a_complaint_before_the_program_has_its_name_is_a_difference(self):
        status, said = self.versus("early-critical")
        self.assertEqual(status, 1)
        self.assertIn("only head: (process:*): GLib-GObject-CRITICAL **: *: g_object_unref: assertion 'G_IS_OBJECT (object)' failed", said)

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

    def test_what_a_recording_is_given_has_to_be_there_and_what_is_not_is_said_in_one_line(self):
        self.session(self.PLAY + [{"send": "q"}, {"exit": 20}], name="given")
        common = self.common("given")

        def with_(option, value):
            changed = list(common)
            index = changed.index(option)
            changed[index + 1:index + 2] = [value]
            return changed

        missing = self.directory / "not-there"
        a_file = self.directory / "a-file"
        a_file.write_text("a file\n")
        for name, arguments, said in (
                ("cli", with_("--cli", missing), "what a recording is given is not there: "),
                ("state", with_("--state", missing), "what a recording is given is not there: "),
                ("models", common + ["--models", missing], "what a recording is given is not there: "),
                ("engines", common + ["--tensorrt-cache", missing], "what a recording is given is not there: "),
                ("a link in a ring", with_("--state", self.ring()), "what a recording is given is not there: "),
                ("work under a file", with_("--work", a_file / "work"), "the work directory cannot be made: "),
                ("models that are a file", common + ["--models", a_file], "the models given, "),
                ("engines that are a file", common + ["--tensorrt-cache", a_file], "the engine cache given, "),
                ("runs", common + ["--runs", "0"], "--runs is at least 1")):
            with self.subTest(given=name):
                status, out, err = self.run_tool(*arguments)
                self.assertEqual((status, out), (2, ""))
                self.assertEqual(len(err.splitlines()), 1)
                self.assertTrue(err.startswith("session_comparison: "))
                self.assertIn(said, err)
                self.assertFalse((self.directory / "out").exists() and any((self.directory / "out").rglob("*.log")))
        # A chapter that is not there.
        changed = list(common)
        changed[changed.index("--chapters") + 1] = missing
        status, _, err = self.run_tool(*changed)
        self.assertEqual(status, 2)
        self.assertIn("what a recording is given is not there: ", err)
        # A link in the work directory that leads to itself, where the private game is to be.
        sessions.prepare_work(self.work)
        (self.work / "games").symlink_to(self.work / "games")
        status, _, err = self.run_tool(*common)
        self.assertEqual((status, len(err.splitlines())), (2, 1))
        self.assertRegex(err, r"holds a link that leads to itself|Too many levels of symbolic links")
        (self.work / "games").unlink()
        # A refusal of any length, and of more lines than one, is said in one line of a thousand characters.
        with unittest.mock.patch.object(sessions, "load_session", side_effect=sessions.Refused("a long\n  refusal " + "x" * 5000)):
            status, _, err = self.run_tool(*common)
        self.assertEqual((status, err), (2, "session_comparison: " + ("a long refusal " + "x" * 5000)[:1000] + "...\n"))

    def ring(self):
        ring = self.directory / "ring"
        ring.symlink_to(ring)
        return ring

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
                (self.directory / f"astray-{name}.yaml").write_text(written({"launch": launch, "steps": steps}) + "\n")
                status, told, err = self.run_tool(*self.common(f"astray-{name}"))
                self.assertEqual((status, told), (2, ""))
                self.assertIn(said, err)
                self.assertFalse(self.work.exists())
                self.assertFalse((self.directory / "out").exists())
        self.assertEqual({path.name: path.read_text() for path in (outside / "session/_hockeymon").iterdir()},
                         {"hm_project.pto": "theirs\n"})

    def test_a_session_that_sends_a_path_or_drops_a_line_is_refused_before_anything_starts(self):
        # Two that were tried: commands that name files of a game outside the recorder's directories, which
        # the application read and would have written, and a rule of the session's own that drops the errors.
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
                 "a string in double quotes with an escape other than"),
                ("own-rule", {"lines": [{"match": r"^\*\* ERROR: ", "keep": False, "why": "this session does not want them"}],
                              "steps": play + [{"send": "q"}, {"exit": 20}]},
                 "a session's line rule is a pattern, `match`, and why the line is kept")):
            with self.subTest(session=name):
                (self.directory / f"astray-{name}.yaml").write_text(written({"launch": launch} | document) + "\n")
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

    def test_a_recorder_that_fails_in_a_way_it_did_not_foresee_says_so_in_one_line(self):
        # Whatever a recording raises that is no refusal and no file's error comes to the entry point: a thread
        # that cannot be started, for one. The recording here is a stand-in that raises, and starts nothing.
        session = self.directory / "plain.yaml"
        session.write_text(LAUNCH + "steps:\n  - exit: 1\n")
        command = ("record", "--session", session, "--cli", "/bin/true", "--state", self.state, "--chapters", *self.chapters,
                   "--work", self.directory / "another-work", "--out", self.directory / "out")
        for error, status, said in ((RuntimeError("can't start new thread"), 70,
                                     "session_comparison: an error this tool did not foresee: RuntimeError: can't start new thread. "
                                     "Run it with --traceback before the command to see where\n"),
                                    (RuntimeError("Symlink loop from '/a/work/games'"), 2, "holds a link that leads to itself: Symlink loop from"),
                                    (ValueError("no signal is sent to 0"), 70, "an error this tool did not foresee: ValueError: no signal is sent to 0")):
            with self.subTest(error=error), unittest.mock.patch.object(sessions, "record_once", side_effect=error):
                code, out, err = self.run_tool(*command)
                self.assertEqual((code, out, err.count("\n")), (status, "", 1), err)
                self.assertIn(said, err)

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
        self.assertIn("the run changed what it was given and only reads: changed state/config.yaml. No further recording is made", err)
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
