#!/usr/bin/env python3
"""Record a scripted session of hstream-cli, and compare two sessions in a normal form.

docs/session-comparison.md says what a session is, what the normal form keeps and what it cannot see.

    scripts/session_comparison.py schema
    scripts/session_comparison.py record --session scripts/sessions/keys.yaml --cli CLI \\
        --state GAME/_hockeymon --chapters GAME/GX*.MP4 --work SCRATCH --out RECORDINGS --runs 10
    scripts/session_comparison.py compare RECORDINGS
    scripts/session_comparison.py compare BASE-RECORDINGS HEAD-RECORDINGS
    scripts/session_comparison.py normal RECORDINGS/keys/1
    scripts/session_comparison.py keep RECORDINGS/keys/1 scripts/session_comparison_testdata/recordings/NAME/keys/1

`schema` prints what a session file may hold: the part of YAML it is written in, every key and every value
a key takes. A file that holds anything else is refused when it is read, in one line that names the line and
the column, before anything is started and before anything of the file is built. What a session sends is one
key or one command of a list, with arguments of kinds none of which is a path, and the recorder writes it in
one spelling.

`record` starts CLI on a private copy of a saved game, feeds it the session's steps and keeps everything it
printed. The copy is SCRATCH/games/session: links to the chapters and the state directory restored from
--state before every run, so each run opens the same game. The application gets a home of its own under
SCRATCH, new for every recording, private settings, state, cache, runtime and temporary directories, a cache
of CUDA's compiled kernels there, the repository's empty user configuration and a sound device that plays
nothing. Its environment is built from nothing: `USER`, `LOGNAME`, `LANG` and `LC_ALL` of the caller's, what
the recorder sets, `HOME` and `PATH` among it, and the three launch preferences a session may set. Nothing
of the caller's home is named to it. What it needs from outside SCRATCH comes as seeds, each given by its
path, listed before and after the run and only read: the state, the chapters, the models (--models, which
the application finds as `~/.hstream/models`) and an engine cache (--tensorrt-cache, of which SCRATCH gets a
copy). A session that asks for the desktop's protocol is given the recorder's process number as
`HSTREAM_UI_PARENT_PID`, and one that asks for preview windows gets X11 windows the recorder makes on the
caller's display and never maps, with `DISPLAY` and, as `XAUTHORITY`, a copy in its home of the file that
lets a program onto that display. When a session ends, the recorder ends the application's process group and
what the application left in a session of its own. A recorder that is killed outright leaves a guard, a
process of its own that outlives it for a moment and ends everything the recording started. The guard, and
the recorder where it ends what the application left, signal no process that started before the guard did.
Every signal the tool sends leaves it through one function, `send`, which refuses what can be no recording's.

`compare` reads recordings, one directory or two, and compares every recording of a session with that
session's first, in the normal form: the session as it was launched; what each step came to; how the
application ended; the records and lines the table keeps, in their order, with the values the table takes
out replaced by `*`; what the run did to the game, what it wrote and what it left. A recording that did not
run to its session's end is named and set aside, and is never equal to anything. It exits 0 when every
recording ran to its end and all of a session's are equal; 3 when that holds but for recordings set aside;
1 when two differ, a head failed in a way of its own or a side has nothing that ran to its end, and says
where; 2 when a recording cannot be read, holds what the table does not classify, names no session file, or
a session's recordings were made under more than one session file or by recorders of two formats. With two
directories it also lists, without a change of status, the lines that are not compared and that only one
side prints: those no rule matches and those a rule drops.

`keep` copies a recording for the repository, which is public, with what names its machine and its person
replaced: the account, the host, the directories of the run, the seeds' and the application's home, and the
GPU's identifier. It refuses a recording in which something of its list is left, and one of this recorder
that names a home other than the application's own.

Whatever it was asked for, the tool says what it refuses in one line. An error of its own that it did not
foresee is one line too, with exit status 70; `--traceback` before the command prints where it was met.

Offline tooling. Nothing here enters playback or calibration.
"""

import argparse
import contextlib
import ctypes
import ctypes.util
import datetime
import difflib
import hashlib
import inspect
import json
import os
import pwd
from pathlib import Path
import re
import shutil
import signal
import socket
import stat
import subprocess
import sys
import threading
import time
import traceback
import warnings

import yaml

HERE = Path(__file__).absolute().parent
TABLE = HERE / "session_normal_form.yaml"
USER_CONFIGURATION = HERE / "reference_run_user_config.yaml"
SILENT_SOUND = HERE / "sessions" / "silent-sound.conf"
RECORDING = "recording.json"
OUTPUT = "output.log"
TIMELINE = "timeline.log"
MARKER = ".session-comparison-work"
GAME = "session"
# The file in a game's state that says a run owns the game.
CLAIM = "game-operation.yaml"
# What the application's environment takes from the caller's: who runs it and in which language. Everything
# else is the recorder's or the session's: the home, the search path and every directory among them.
INHERITED = ("USER", "LOGNAME", "LANG", "LC_ALL")
# Where the application looks for the programs it starts: the system's directories, and none of the caller's.
SEARCH_PATH = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
# A session with preview windows also needs the caller's display, and the display's authority file, which the
# recorder copies into the application's home.
DISPLAY = "DISPLAY"
AUTHORITY = "XAUTHORITY"
# The variable by which a recording's own processes are told: the application gets it, with a value of this
# recording alone, and everything the application starts inherits it.
MARK = "SESSION_COMPARISON_RECORDING"
# A recording's mark, whole: the variable, and a value of the recorder's making. The value is the recorder's
# process number, one to seven digits, a point, and the time in nanoseconds, nineteen digits. Nothing else is a
# mark: what lists a recording's processes by their environment, and the guard, refuse any other text.
MARK_FORM = MARK + r"=[1-9][0-9]{0,6}\.[1-9][0-9]{18}"
# The seconds after which a look that found no process of a recording is made again, and how many looks in a
# row have to find nothing before nothing is there. A process that is replacing its program has neither an
# environment nor a command line for a moment, some tens of microseconds, so one look that finds nothing does
# not say that nothing is there.
LOOK_AGAIN = 0.05
LOOKS = 3
# The status with which the tool ends when it met an error it did not foresee: it says so in one line.
UNFORESEEN = 70
# What a session may set in the application's environment: the launch preferences the desktop exports to its
# runner, each a flag or a list of layer names. Where the game, the output, the settings, the caches and the
# home are is the recorder's to say, so a session that names anything else is refused before anything starts.
SESSION_ENVIRONMENT = {
    "HSTREAM_RENDER_AUDIO_MUTED": ("0 or 1", r"[01]"),
    "HSTREAM_UI_PREVIEW_OVERLAYS": ("up to eight layer names, or nothing", r"(?:[a-z]{1,16}(?:,[a-z]{1,16}){0,7})?"),
    "HSTREAM_UI_PREVIEW_RINK_MAP": ("0 or 1", r"[01]"),
}
# What a session may put on the application's command line: these options, each with a value of the kind it
# names, and none of them a path or a URI. The game is not among them: the recorder names it, for a session
# that says `game: true`, and a session that spells the game's option in any way is refused. So is every option
# that is not here, before anything is started.
#
# A kind is as narrow as what the application takes for it, and every value has a longest length: a number has
# no leading zero and no sign it does not need, a run's identifier is in small letters, a channel is one of the
# application's own.
UUID = r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"
# A run's identifier as the application takes one (`ValidWebPreviewRun`): small letters only.
RUN = r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}"
# A whole number above nothing, of eighteen digits at most: it fits the application's signed 64 bits.
POSITIVE = r"[1-9][0-9]{0,17}"
# A window's channel and a channel (`Channel` in WebPreviewOptions.cpp): a camera's has a number below 128.
SOURCE_CHANNEL = r"source(?:[0-9]|[1-9][0-9]|1[01][0-9]|12[0-7])"
WINDOW = rf"program|stitched|{SOURCE_CHANNEL}"
CHANNEL = rf"program|stitched|none|{SOURCE_CHANNEL}"
SINKS = ("FAKE", "RENDER", "WEBRTC", "ENCODE_PROGRAM_4K_FILE")
FLAGS = ("--version-all", "--tensorrt-runtime-info", "--benchmark-backend", "--clean", "--show", "--headless-render-video")
SECONDS_OF_DAY = r"(?:0|[1-9][0-9]{0,6})(?:\.[0-9]{1,3})?|(?:0|[1-9][0-9]{0,3}):[0-5][0-9](?::[0-5][0-9])?(?:\.[0-9]{1,3})?"
VALUED = {
    "--enable-sources": ("the kind of source the sessions play, URI-MULTIPLE", r"URI-MULTIPLE"),
    "--enable-sinks": ("one to four sinks of " + ", ".join(SINKS), rf"(?:{'|'.join(SINKS)})(?:,(?:{'|'.join(SINKS)})){{0,3}}"),
    "--start-time": ("a time in seconds or as H:MM:SS, to the millisecond", SECONDS_OF_DAY),
    "--ui-preview-windows": ("the recorder's windows, {windows}", r"\{windows\}"),
    "--ui-preview-active": ("a channel: program, stitched, none, or source and a number below 128", CHANNEL),
    "--web-preview-run-id": ("a run's identifier, in small letters", RUN),
}
# An option whose value is the next argument.
SEPARATE = {"-t": ("whole seconds above 0", r"[1-9][0-9]{0,5}")}
# `--options=KEY=VALUE`: the settings a session may give.
SETTINGS = {
    "telemetry.enabled": ("0 or 1", r"[01]"),
    "pipeline.hmaudio.enable": ("0 or 1", r"[01]"),
    "runtime.gpu_memory_profile": ("a memory profile", r"auto|low|standard"),
    "pipeline.sink4.webrtc-port": ("the recorder's port, {port}", r"\{port\}"),
}
SIGNALS = {"INT": signal.SIGINT, "TERM": signal.SIGTERM, "STOP": signal.SIGSTOP, "CONT": signal.SIGCONT}
RECORD = re.compile(r"^(HSTREAM_[A-Z0-9_]+)(?:[ \t](.*))?$")


class Refused(Exception):
    """The tool was asked for something it does not do; the message says what."""


def digest(path):
    value = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def only(mapping, allowed, where):
    unknown = sorted(str(key) for key in mapping if key not in allowed)
    if unknown:
        raise Refused(f"{where}: unknown key {', '.join(unknown)}")


# --- A session ------------------------------------------------------------------------------------------------------

STEP_KINDS = ("wait", "send", "signal", "idle", "remove", "close", "exit")
# The longest a wait or the exit may be given, and the longest idle, in seconds.
LONGEST_WAIT = 3600
LONGEST_IDLE = 60
# The wait for the next progress record with time played, in its one spelling.
PROGRESS_WAIT = "^HSTREAM_PROGRESS processed_ns=[1-9]"

# What a session may send. A `send` is one key or one command, and nothing else: the application reads a key
# at its byte and a command at its line end, so the recorder writes a key as its byte and a command as its one
# spelling followed by a line end. No blank, tab or line end of a session file's reaches the application.
#
# The keys, of the application's own: `c`, `z` and the digits choose a tile of a tiled display, which the
# game's graph has none of, and are not here.
KEYS = {
    "p": "pauses the pipeline",
    "r": "resumes it",
    "q": "ends the run",
    "h": "prints the keys",
}
# The kinds of value a command's argument may be, each as narrow as the application's own reading of it
# (`handle_runtime_command_line` and the parsers it calls). None is a path, and none is free text.
ARGUMENT_KINDS = {
    "position": ("a whole number, 0 or above", rf"0|{POSITIVE}"),
    "delta": ("a whole number that is not 0, with a minus sign or without", rf"-?{POSITIVE}"),
    "generation": ("a whole number above 0", POSITIVE),
    "flag": ("0 or 1", r"[01]"),
    "layers": ("a number from 0 to 31", r"[0-9]|[12][0-9]|3[01]"),
    "stage": ("a whole number, with a minus sign or without", r"0|-?[1-9][0-9]{0,8}"),
    "channel": ("a channel: program, stitched, none, or source and a number below 128", CHANNEL),
    "element": ("an element's name", r"[a-z][a-z0-9_]{0,63}"),
    "assignment": ("PROPERTY=VALUE, a property of the list with a value of its kind", None),
}
# The properties `@set-property` may set, of the application's allowlist (RuntimePropertyAllowlist.h), each with
# its kind of value. Not here: `runtime-tuning-config-file`, whose value is a path; `stitched-output-epoch`, an
# authorization's text; `scoreboard-perspective-polygon`, a list of corners; `scoreboard-reselect`, which
# starts the scoreboard's selector, a server and a browser.
NUMBER = ("a decimal number", r"-?(?:0|[1-9][0-9]{0,8})(?:\.[0-9]{1,9})?")
PROPERTIES = {
    "exposure": NUMBER,
    "shadow-lift": NUMBER,
    "shadow-lift-black-point": NUMBER,
    "fixed-edge-rotation-angle": NUMBER,
    "fixed-edge-rotation-angle-left": NUMBER,
    "fixed-edge-rotation-angle-right": NUMBER,
    "dynamic-acceleration-scaling": NUMBER,
    "draw": NUMBER,
    "player-drawing-layers": NUMBER,
    "show-player-tracking": NUMBER,
    "show-play-tracking": NUMBER,
    "show-rink-mask": NUMBER,
    "scoreboard-position": ("upper-left, upper-center or upper-right", r"upper-(?:left|center|right)"),
}
# The kinds of value a field of a browser's request may be: (what it is, the JSON type, the pattern of a string).
# Each is as the application reads it (WebPreviewOptions.cpp): a number as a string has no leading zero, a
# seek's request is such a number and the other requests' a name, and a run's identifier is in small letters.
FIELD_KINDS = {
    "version": ("the number 1", int, r"1"),
    "stage": ("a whole number", int, r"0|-?[1-9][0-9]{0,8}"),
    "run": ("a run's identifier, in small letters", str, RUN),
    "digits": ("a whole number above 0 as a string", str, POSITIVE),
    "position": ("a whole number, 0 or above, as a string", str, rf"0|{POSITIVE}"),
    "request": ("a request's name", str, r"[A-Za-z0-9-]{1,32}"),
    "channel": ("a channel", str, CHANNEL),
    "boolean": ("true or false", bool, None),
}
IDENTITY = (("version", "version"), ("run", "run"), ("stage", "stage"), ("topology", "digits"))
REQUEST = IDENTITY + (("requestId", "request"),)
# The commands, of the application's own (PipelineApp.cpp, `handle_runtime_command_line`), each with its
# arguments in their order: (name, kind). A command with `fields` takes one JSON object of exactly those fields,
# in that order. A command with `answer` changes where the run is: `answer` is the wait for its answer, in the
# one spelling a session gives it, with the command's own argument of that name in it.
#
# Not here, because it takes a path or names something outside the recorder's directories:
# `capture-preview-frame CHANNEL PATH`, `set-render-window WINDOW`, `inspect-set-property` and
# `inspect-properties`, whose element, property and value are free text. Not here because no session sends
# them yet: `set-properties`, `set-tone-controls`, `query-tone-controls`, `scoreboard-presented` and the
# browser's `web-rotation-controls`, `web-camera-controls`, `web-scoreboard` and `web-player-drawing`, each
# with its query. A command is added here with the kinds of its arguments, and to the schema's kept text.
#
# A command with `refused` may be sent with a value the application refuses, on purpose: {argument: (the value,
# the wait for the refusal)}. The step after such a send is that wait, in that spelling, so that the session
# itself says that the value is one the application turns down.
COMMANDS = {
    "seek": {"arguments": (("position-ns", "position"), ("generation", "generation")),
             "answer": r"^HSTREAM_SEEK status=\w+ generation={generation} "},
    "seek-relative": {"arguments": (("delta-ns", "delta"), ("generation", "generation")),
                      "answer": r"^HSTREAM_SEEK status=\w+ generation={generation} "},
    "process-pause": {"arguments": (("generation", "generation"),)},
    "process-resume": {"arguments": (("generation", "generation"),)},
    "reset-progress-rate": {"arguments": (("generation", "generation"),)},
    "set-render-audio-muted": {"arguments": (("muted", "flag"),),
                               "refused": {"muted": ("2", r"^runtime command failed: set-render-audio-muted")}},
    "set-preview-active": {"arguments": (("channel", "channel"), ("generation", "generation"))},
    "set-preview-overlays": {"arguments": (("generation", "generation"), ("players", "flag"), ("play", "flag"), ("rink", "flag"))},
    "set-player-drawing": {"arguments": (("generation", "generation"), ("layers", "layers"))},
    "inspect-pipeline": {"arguments": (("request", "generation"), ("stage", "stage"), ("generation", "generation"))},
    "set-property": {"arguments": (("element", "element"), ("assignment", "assignment"))},
    "preview-seek": {"fields": IDENTITY + (("requestId", "digits"), ("positionNs", "position")),
                     "answer": r'^HSTREAM_PREVIEW_SEEK (?=.*"requestId":"{requestId}")(?=.*"status":"(completed|failed)")'},
    "preview-route": {"fields": REQUEST + (("operation", "digits"), ("channel", "channel"))},
    "preview-overlays": {"fields": REQUEST + (("generation", "digits"), ("players", "boolean"), ("play", "boolean"),
                                              ("rink", "boolean"))},
    "preview-overlays-query": {"fields": REQUEST},
}
# What ends the run when a session sends it: the key, and the two signals.
ENDS_THE_RUN = ('send "q"', "signal INT", "signal TERM")


def clipped(value, most=60):
    """A value as a refusal shows it: whole when it is short, and its beginning when it is not."""
    shown = repr(value)
    return shown if len(shown) <= most else shown[:most] + "..."


# What a pattern may not hold: an escape that names a character by a number above 255 or by its name. The
# lines a pattern is for are the application's records, which are ASCII, and a class of characters as wide as
# Unicode is what makes a short pattern take long to compile.
WIDE_ESCAPE = re.compile(r"(?<!\\)(?:\\\\)*\\[uUN]")


def compiled(pattern, where, written=None):
    """A pattern this tool was given, compiled; one it does not take is refused in one line.

    Every pattern of a session file, of a recording and of the table is compiled here and nowhere else.
    `written` is the text as its file has it, where `pattern` is that text with a rule's `{kind}` filled in. A
    pattern is printable ASCII of at most `LONGEST["pattern"]` characters, and names no character by a number
    above 255 or by its name. Whatever the compiler raises of it is a refusal, by the error's name: a text
    that is no expression, a repetition too large for the compiler, groups nested too deep. What the compiler
    only warns of is refused as well.
    """
    written = pattern if written is None else written
    if not isinstance(written, str) or not isinstance(pattern, str):
        raise Refused(f"{where}: a pattern is a text")
    if len(written) > LONGEST["pattern"]:
        raise Refused(f"{where}: a pattern has at most {LONGEST['pattern']} characters, and this one has {len(written)}")
    if not all(" " <= character <= "~" for character in written):
        raise Refused(f"{where}: a pattern is printable ASCII, and {clipped(written)} is not")
    if WIDE_ESCAPE.search(written):
        raise Refused(f"{where}: the pattern {clipped(written)} names a character by `\\u`, `\\U` or `\\N`. A pattern "
                      "names a character by itself, or by a number of at most 255 as `\\xHH`")
    try:
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            return re.compile(pattern)
    except Exception as error:  # pylint: disable=broad-except
        # The compiler's own error for a text that is no expression is told by what it says; any other by its name too.
        said = " ".join(str(error).split())
        named = "" if isinstance(error, re.error) else type(error).__name__ + (": " if said else "")
        raise Refused(f"{where}: the pattern {clipped(written)} does not compile: {named}{said}") from None


def of_kind(pattern, value):
    """Whether a value is of a kind, whole and in ASCII: a digit is one of the ten, a letter one of the fifty-two."""
    return isinstance(value, str) and re.fullmatch(pattern, value, re.ASCII) is not None


def read_send(text, where):
    """A session's `send`, read: what it is, and the text the recorder writes for it.

    Returns {"key": K, "text": K} or {"command": NAME, "values": {argument: value}, "text": SPELLING + line end},
    the latter with `refusal`, the wait that has to follow, when an argument is the value its command lists as
    one the application refuses. A send is refused unless it is one key of `KEYS`, or one command of `COMMANDS`
    with each argument of its kind, written exactly as the recorder spells it: the name, then the arguments
    with one blank between them, or one JSON object without blanks and with its fields in their order.
    """
    listed = ", ".join(f"`{key}`" for key in KEYS)
    if not isinstance(text, str) or not text:
        raise Refused(f"{where}: send takes one key of {listed}, or one command, `@NAME ARGUMENT...`")
    if text in KEYS:
        return {"key": text, "text": text}
    if not text.startswith("@"):
        raise Refused(f"{where}: send takes one key of {listed}, or one command, `@NAME ARGUMENT...`, and "
                      f"{clipped(text)} is neither")
    name, _, rest = text[1:].partition(" ")
    if name not in COMMANDS:
        raise Refused(f"{where}: {clipped('@' + name)} is not a command a session may send. It may send "
                      f"{', '.join('@' + known for known in COMMANDS)}")
    command = COMMANDS[name]
    values = {}
    refusal = None
    if "fields" in command:
        def object_of(pairs):
            if len({key for key, _ in pairs}) != len(pairs):
                raise ValueError("a field twice")
            return dict(pairs)

        try:
            value = json.loads(rest, object_pairs_hook=object_of)
        except ValueError as error:
            raise Refused(f"{where}: @{name} takes one JSON object: {error}") from None
        fields = dict(command["fields"])
        if not isinstance(value, dict) or set(value) != set(fields):
            raise Refused(f"{where}: @{name} takes one JSON object with the fields {', '.join(fields)}, and no other")
        for field, kind in command["fields"]:
            what, expected, pattern = FIELD_KINDS[kind]
            given = value[field]
            # `True` is an integer to Python, and is no number here.
            if type(given) is not expected or (pattern is not None and not of_kind(pattern, str(given))):
                raise Refused(f"{where}: @{name}: {field} is {what}, and {clipped(json.dumps(given))[1:-1]} is not that")
            values[field] = given
        spelled = f"@{name} " + json.dumps({field: value[field] for field, _ in command["fields"]}, separators=(",", ":"))
    else:
        arguments = rest.split(" ") if rest else []
        expected = command["arguments"]
        if len(arguments) != len(expected):
            raise Refused(f"{where}: @{name} is written `@{name} {' '.join(argument.upper() for argument, _ in expected)}`, "
                          "with one blank before each argument and nothing after the last")
        for (argument, kind), given in zip(expected, arguments):
            if kind == "assignment":
                assigned, equals, to = given.partition("=")
                if not equals or assigned not in PROPERTIES:
                    raise Refused(f"{where}: @{name}: {clipped(given)} is not PROPERTY=VALUE with a property a session may "
                                  f"set. It may set {', '.join(PROPERTIES)}")
                if not of_kind(PROPERTIES[assigned][1], to):
                    raise Refused(f"{where}: @{name}: {assigned} takes {PROPERTIES[assigned][0]}, and {clipped(to)} is not that")
            elif given == command.get("refused", {}).get(argument, (None, None))[0]:
                # A value the application refuses, sent on purpose: the step after it is the wait for the refusal.
                refusal = command["refused"][argument][1]
            elif not of_kind(ARGUMENT_KINDS[kind][1], given):
                raise Refused(f"{where}: @{name}: {argument} is {ARGUMENT_KINDS[kind][0]}, and {clipped(given)} is not that")
            values[argument] = given
        spelled = " ".join(["@" + name] + arguments)
    if spelled != text:
        raise Refused(f"{where}: a command is written in one spelling, and the recorder adds the line end: {clipped(spelled, 400)}")
    return {"command": name, "values": values, "text": spelled + "\n"} | ({"refusal": refusal} if refusal else {})


def answer_of(step):
    """The wait for the answer of a command that changes where the run is, or None for any other step."""
    if step["kind"] != "send" or "command" not in step:
        return None
    answer = COMMANDS[step["command"]].get("answer")
    if answer is None:
        return None
    return re.sub(r"\{(\w+)\}", lambda found: str(step["values"][found.group(1)]), answer)


def allowed_arguments(arguments, where):
    """Refuses a command line that holds anything but the options a session may give, each once and with its kind of value."""
    def takes(option, value, kind, pattern):
        if not of_kind(pattern, value):
            raise Refused(f"{where}: {option} takes {kind}, and {clipped(value)} is not that")

    given = set()

    def once(option):
        if option in given:
            raise Refused(f"{where}: {option} is given twice")
        given.add(option)

    index = 0
    while index < len(arguments):
        argument = arguments[index]
        name, separator, value = argument.partition("=")
        index += 1
        # Every spelling the applications' option tables have for the game: `-g` and `--game-id`, with the
        # value in the next argument or behind `=`, and a short option followed by its value.
        if name in ("--game-id", "--game") or (argument.startswith("-g") and not argument.startswith("--")):
            raise Refused(f"{where}: {clipped(argument)[1:-1]} names the game. The recorder names it, and it alone: a session that "
                          "plays a game says `game: true`")
        if "{game}" in argument:
            raise Refused(f"{where}: {clipped(argument)[1:-1]} holds {{game}}. The recorder names the game: say `game: true`")
        if argument in FLAGS:
            once(argument)
            continue
        if argument in SEPARATE:
            once(argument)
            if index >= len(arguments):
                raise Refused(f"{where}: {argument} takes {SEPARATE[argument][0]}, and nothing follows it")
            takes(argument, arguments[index], *SEPARATE[argument])
            index += 1
        elif separator and name == "--options":
            key, equals, setting = value.partition("=")
            if not equals or key not in SETTINGS:
                raise Refused(f"{where}: {clipped(argument)[1:-1]} is not a setting a session may give. It may give "
                              f"{', '.join(SETTINGS)}, one in each --options")
            once(f"--options={key}")
            takes(f"--options={key}", setting, *SETTINGS[key])
        elif separator and name in VALUED:
            once(name)
            takes(name, value, *VALUED[name])
        else:
            raise Refused(f"{where}: {clipped(argument)[1:-1]} is not an option a session may give. It may give "
                          f"{', '.join(FLAGS + tuple(SEPARATE) + tuple(name + '=' for name in VALUED))} and --options=")


# --- A session file's text --------------------------------------------------------------------------------------------
#
# A session file is text in a small language. The language is a part of YAML, so a reader of YAML reads from a
# session file what this tool reads; but the tool reads it from the parser's events, one by one, and never has a
# loader build the document: what YAML can spell beyond the forms below is refused where it stands, with its
# line and column, before any value is made of it. An alias cannot be followed, so nothing multiplies; a tag
# and a merge key are never obeyed; and reading stops at the first thing that is not of the language, so no
# file takes longer to refuse than its 64 KiB take to scan.

# The longest a session file may be, in bytes: twenty times the longest of the sessions kept here.
FILE_BYTES = 64 * 1024
# How deep a file nests: the session's mapping, the launch or a list in it, a step's or a rule's mapping.
DEPTH = 3
# The most there may be of each list, and the longest each free text may be, in characters.
MOST = {"steps": 200, "lines": 32, "arguments": 32, "windows": 8}
LONGEST = {"description": 2000, "pattern": 500, "why": 1000}
# A chapter's file name: letters, digits, dot, dash and underscore, and no dot first.
CHAPTER = r"[A-Za-z0-9_][A-Za-z0-9._-]{0,127}"
# A number of seconds as a session file writes it: decimal digits, and a point with up to three more.
SECONDS = r"(?:0|[1-9][0-9]{0,3})(?:\.[0-9]{1,3})?"
STRING_TAG = "tag:yaml.org,2002:str"
RESOLVER = yaml.resolver.Resolver()
# What a reader of YAML 1.2 takes for a number, some of which the loader this tool is built on, a reader of
# YAML 1.1, takes for a string: `1e3`, `1.5e3`, `0o17`.
NUMBER_1_2 = re.compile(r"[-+]?(?:\.[0-9]+|[0-9]+(?:\.[0-9]*)?)(?:[eE][-+]?[0-9]+)?|0o[0-7]+|0x[0-9a-fA-F]+")


def plain_string(value):
    """Whether a plain scalar is a string to a reader of YAML, of version 1.1 and of version 1.2 alike.

    To the first by the resolver of the loader this tool is built on, and to the second by the numbers of its
    core schema; what the second takes for a flag or for nothing, the first does too.
    """
    return RESOLVER.resolve(yaml.ScalarNode, value, (True, False)) == STRING_TAG and NUMBER_1_2.fullmatch(value) is None


class Node:
    """A value as a session file writes it: a mapping, a list or a scalar, and where in the file it begins.

    A mapping's value is a list of (key, value) pairs of nodes, a list's a list of nodes, a scalar's its text.
    `style` says how it is written: `block` or `flow` for the first two; `plain`, `single`, `double` or
    `folded` for a scalar.
    """

    __slots__ = ("kind", "value", "style", "line", "column")

    def __init__(self, kind, value, style, mark):
        self.kind, self.value, self.style = kind, value, style
        self.line, self.column = mark.line + 1, mark.column + 1

    def at(self):
        return f"line {self.line}, column {self.column}"


def read_text(content, where):
    """The bytes of a session file as a tree of nodes, or a refusal that names the line and the column.

    Read here is the form alone: which characters, which of YAML's styles, how deep, each key once. What a
    key may be and what its value is, `load_session` says.
    """
    if len(content) > FILE_BYTES:
        raise Refused(f"{where}: a session file is at most {FILE_BYTES} bytes, and this one has {len(content)}")
    line, column = 1, 1
    for byte in content:
        if byte == 10:
            line, column = line + 1, 1
            continue
        if not 32 <= byte <= 126:
            what = {9: "a tab", 13: "a carriage return", 0: "a NUL"}.get(
                byte, "a control character" if byte < 32 or byte == 127 else "a byte that is not ASCII")
            raise Refused(f"{where}: line {line}, column {column}: {what}. A session file is ASCII text: the "
                          "characters from the blank to the tilde, and line ends")
        column += 1
    text = content.decode("ascii")

    def no(mark, what):
        return Refused(f"{where}: line {mark.line + 1}, column {mark.column + 1}: {what}")

    def before(index):
        """The character before a place in the file that is no blank; nothing at the file's beginning."""
        while index > 0 and text[index - 1] == " ":
            index -= 1
        return text[index - 1:index]

    root = None
    # The collections that are open: [node, the key that waits for its value or None, the keys seen].
    open_ = []
    documents = 0
    try:
        for event in yaml.parse(text, Loader=yaml.SafeLoader):
            mark = event.start_mark
            if isinstance(event, (yaml.StreamStartEvent, yaml.StreamEndEvent)):
                continue
            if isinstance(event, yaml.DocumentStartEvent):
                documents += 1
                if documents > 1:
                    raise no(mark, "a second document. A session file is one document")
                if event.explicit or event.version or event.tags:
                    raise no(mark, "a directive or a `---`. A session file is one document without either")
                continue
            if isinstance(event, yaml.DocumentEndEvent):
                if event.explicit:
                    raise no(mark, "a `...`. A session file is one document, which ends where the file does")
                continue
            if isinstance(event, (yaml.MappingEndEvent, yaml.SequenceEndEvent)):
                node, pending, _ = open_.pop()
                # The parser gives every key a value, an empty one where the file has none, before a mapping ends.
                assert pending is None, "a mapping ended at a key"
                if node.kind == "list" and node.style == "flow":
                    if mark.line + 1 != node.line:
                        raise no(mark, "a list in brackets over more than one line. Brackets hold words, on one line")
                    if before(mark.index) == ",":
                        raise no(mark, "a comma before the closing bracket. A comma stands between two words")
                continue
            if isinstance(event, yaml.AliasEvent):
                raise no(mark, f"an alias, `*{event.anchor}`. A session file writes every value where it is used")
            if event.anchor is not None:
                raise no(mark, f"an anchor, `&{event.anchor}`. A session file writes every value where it is used")
            if event.tag is not None:
                raise no(mark, f"a tag, `{event.tag}`. A value's kind is its key's, and a session file names none")
            if isinstance(event, yaml.ScalarEvent):
                style = {None: "plain", "'": "single", '"': "double", ">": "folded"}.get(event.style)
                if style is None:
                    raise no(mark, "a literal block, `|`. A string is plain or in quotes, on one line")
                raw = text[mark.index:event.end_mark.index]
                if style == "plain" and raw != event.value:
                    raise no(mark, "a value over more than one line. A string is plain or in quotes, on one line")
                if style == "single" and raw != "'" + event.value.replace("'", "''") + "'":
                    raise no(mark, "a string in single quotes over more than one line. It is written on one line, "
                                   "with a quote in it written twice")
                if style == "double" and raw != '"' + event.value.replace("\\", "\\\\").replace('"', '\\"') + '"':
                    raise no(mark, "a string in double quotes with an escape other than `\\\\` and `\\\"`, or over "
                                   "more than one line")
                if style == "folded" and not raw.startswith(">-\n"):
                    raise no(mark, "a folded block that is not written `>-`")
                node = Node("scalar", event.value, style, mark)
            else:
                mapping = isinstance(event, yaml.MappingStartEvent)
                if mapping and event.flow_style:
                    raise no(mark, "a mapping in braces. A mapping is written in block style, a key a line")
                if open_ and open_[-1][0].kind == "list":
                    if open_[-1][0].style == "flow":
                        raise no(mark, "a mapping or a list in brackets. Brackets hold words")
                    if not mapping:
                        raise no(mark, "a list in a list")
                if len(open_) >= DEPTH:
                    raise no(mark, "a mapping or a list inside a step's or a rule's. A session file does not nest "
                                   "deeper than that")
                node = Node("mapping" if mapping else "list", [], "flow" if event.flow_style else "block", mark)
            if not open_:
                if node.kind != "mapping":
                    raise no(mark, "a session is a mapping")
                root = node
            else:
                above = open_[-1]
                if above[0].kind == "list":
                    if above[0].style == "block" and before(mark.index) != "-":
                        raise no(mark, "an item on a line after its `-`. A list is written an item a line, `- item`")
                    above[0].value.append(node)
                elif above[1] is None:
                    # A key: a plain word, once in its mapping, with its colon at once behind it. The parser's
                    # events are the same for `key: value` and for `? key` with `: value` on the next line, so
                    # the file's own text says which was written.
                    if node.kind != "scalar" or node.style != "plain" or not plain_string(node.value):
                        raise no(mark, "a key that is not a plain word. A key is a word of the schema, written plain: "
                                       "no quotes, no `<<`, no `?`, and nothing YAML reads as a number or a flag")
                    if text[event.end_mark.index:event.end_mark.index + 1] != ":":
                        raise no(mark, f"the key {node.value[:60]} does not have its colon at once behind it. A mapping "
                                       "is written a key a line, `key: value`: no `? key` with its value on a line "
                                       "of its own, and no blank before the colon")
                    if node.value in above[2]:
                        raise no(mark, f"the key {node.value[:60]} is given twice")
                    above[2].add(node.value)
                    above[1] = node
                else:
                    if (node.kind == "scalar" or node.style == "flow") and node.line != above[1].line:
                        raise no(mark, "a value on a line after its key. A string, a flag, a number and a list in "
                                       "brackets begin on the line of their key")
                    above[0].value.append((above[1], node))
                    above[1] = None
            if node.kind != "scalar":
                open_.append([node, None, set()])
    except yaml.YAMLError as error:
        mark = getattr(error, "problem_mark", None) or getattr(error, "context_mark", None)
        said = " ".join(str(getattr(error, "problem", None) or error).split())
        raise (no(mark, said) if mark is not None else Refused(f"{where}: {said}")) from None
    if root is None:
        raise Refused(f"{where}: line 1, column 1: a session is a mapping, and the file holds none")
    return root


def line_pattern(match, where):
    """A line rule's pattern, compiled: (the expression, the names of the values it takes out).

    `{kind}` in a pattern is a value of that kind, which is taken out of the line. Nothing else is, and a name
    in braces that is no kind is refused: a rule that cannot be applied is not read.
    """
    taken = []

    def group(found):
        taken.append(f"taken{len(taken)}")
        return f"(?P<{taken[-1]}>{KINDS[found.group(1)]})"

    pattern = re.sub(r"\{(" + "|".join(KINDS) + r")\}", group, match)
    unknown = re.search(r"\{([a-z_]+)\}", pattern)
    if unknown:
        raise Refused(f"{where}: {{{unknown.group(1)}}} is not a kind of value a line rule may take out: "
                      f"{', '.join(KINDS)}")
    return compiled(pattern, where, match), taken


def session_line(entry, here):
    """One line rule of a session's own, held to what a session may say: a line that is kept whole, and why."""
    if not isinstance(entry, dict):
        raise Refused(f"{here}: a rule is a mapping")
    if set(entry) != {"match", "why"} or not isinstance(entry["match"], str) or not isinstance(entry["why"], str) \
            or not entry["match"] or not entry["why"]:
        raise Refused(f"{here}: a session's line rule is a pattern, `match`, and why the line is kept, `why`, and "
                      "nothing else: what is dropped, taken out of a line or let move is the table's to say")
    if len(entry["match"]) > LONGEST["pattern"] or len(entry["why"]) > LONGEST["why"]:
        raise Refused(f"{here}: a pattern has at most {LONGEST['pattern']} characters and a reason {LONGEST['why']}")
    _, taken = line_pattern(entry["match"], here)
    if taken:
        raise Refused(f"{here}: a value of a kind in braces is taken out of the line, which only the table's rules do")
    return entry


def session_lines(entries, where):
    """A session's own line rules, held to what a session may say: lines that are kept whole, and nothing else.

    A rule is a pattern and why. It keeps a line that no rule of the table matches, whole. Whatever drops a
    line, takes a value out of one or lets one move is the table's to say, where the test asks for its evidence.
    A pattern the comparison could not apply is refused here, where the session is read.
    """
    if not isinstance(entries, list) or len(entries) > MOST["lines"]:
        raise Refused(f"{where}: lines is a list of at most {MOST['lines']} line rules")
    return [session_line(entry, f"{where}: line rule {number}") for number, entry in enumerate(entries, 1)]


def load_session(path):
    """A session file as a dictionary: `name`, `sha256`, `description`, the launch's keys, `steps` and `lines`.

    The file is held to the schema that `schema()` prints: first its text, to the small language `read_text`
    reads, then key by key. A key, a form or a value the schema does not have is refused here, with the line
    and the column where it stands, before anything is started.
    """
    path = Path(path)
    try:
        content = path.read_bytes()
    except OSError as error:
        raise Refused(f"{path} is not a session file: {' '.join(str(error).split())}") from None
    document = read_text(content, str(path))

    def no(node, what):
        return Refused(f"{path}: {node.at()}: {what}")

    def keys_of(node, allowed, what):
        """A mapping's (key, value) pairs, each key one of `allowed`."""
        if node.kind != "mapping":
            raise no(node, f"{what} is a mapping")
        unknown = [key for key, _ in node.value if key.value not in allowed]
        if unknown:
            raise no(unknown[0], f"{what}: unknown key {', '.join(key.value[:40] for key in unknown[:4])}"
                                 + (f" and {len(unknown) - 4} more" if len(unknown) > 4 else ""))
        return node.value

    def string(node, what, folded=False):
        """The text of a scalar that stands for a string: plain, in quotes, or folded where that is allowed."""
        if node.kind != "scalar":
            raise no(node, f"{what} is a string")
        if node.style == "folded" and not folded:
            raise no(node, f"{what} is plain or in quotes, on one line: only the description may be a folded block")
        if node.style == "plain" and not plain_string(node.value):
            raise no(node, f"{what} is a string, and {clipped(node.value)} written plain is a number, a flag, a time or "
                           "nothing to YAML: write it in quotes")
        if "\n" in node.value:
            raise no(node, f"{what} is one paragraph, without an empty line in it")
        return node.value

    def word(node):
        """The text of a scalar that is a string, or None: for a value that is one word of a short list."""
        try:
            return string(node, "a word")
        except Refused:
            return None

    def flag(node, what):
        if node.kind != "scalar" or node.style != "plain" or node.value not in ("true", "false"):
            raise no(node, f"{what} is true or false, written plain and in small letters")
        return node.value == "true"

    def seconds(node, most):
        """A number of seconds above nothing and no more than `most`, or None for anything else."""
        if node is None or node.kind != "scalar" or node.style != "plain" or not of_kind(SECONDS, node.value):
            return None
        value = float(node.value)
        return value if 0 < value <= most else None

    def words(node, what, most):
        """A list of scalars, in block style or in brackets, of at most `most`."""
        if node.kind != "list":
            raise no(node, f"{what} is a list of strings")
        if len(node.value) > most:
            raise no(node.value[most], f"{what} has at most {most} entries")
        return node.value

    def block_list(node, what, most):
        if node.kind != "list" or node.style != "block":
            raise no(node, f"{what} is a list in block style, an entry a line")
        if len(node.value) > most:
            raise no(node.value[most], f"{what} has at most {most} entries")
        return node.value

    top = dict((key.value, value) for key, value in keys_of(document, ("description", "launch", "steps", "lines"), "a session"))
    description = ""
    if "description" in top:
        description = string(top["description"], "description", folded=True)
        if len(description) > LONGEST["description"]:
            raise no(top["description"], f"description has at most {LONGEST['description']} characters")
    if "launch" not in top:
        raise no(document, "a session has a launch")
    launch = dict((key.value, value) for key, value in keys_of(
        top["launch"], ("desktop", "game", "windows", "arguments", "environment", "port"), "launch"))
    flags = {name: flag(launch[name], f"launch.{name}") if name in launch else False for name in ("desktop", "game", "port")}
    if "arguments" not in launch:
        raise no(top["launch"], "launch.arguments is a list of strings")
    arguments = [string(node, "launch.arguments: an argument")
                 for node in words(launch["arguments"], "launch.arguments", MOST["arguments"])]
    allowed_arguments(arguments, f"{path}: {launch['arguments'].at()}: launch.arguments")
    environment = {}
    if "environment" in launch:
        if launch["environment"].kind != "mapping":
            raise no(launch["environment"], "launch.environment maps names to strings")
        for key, value in launch["environment"].value:
            if key.value not in SESSION_ENVIRONMENT:
                raise no(key, f"launch.environment sets {key.value[:60]}: a session may set only "
                              f"{', '.join(SESSION_ENVIRONMENT)}, and the rest of the environment is the recorder's")
            kind, pattern = SESSION_ENVIRONMENT[key.value]
            given = string(value, f"launch.environment: {key.value}")
            if not of_kind(pattern, given):
                raise no(value, f"launch.environment gives {key.value} the value {clipped(given)}: it takes {kind}")
            environment[key.value] = given
    windows = []
    if "windows" in launch:
        windows = [word(node) for node in words(launch["windows"], "launch.windows", MOST["windows"])]
        if not all(of_kind(WINDOW, name) for name in windows) or len(set(windows)) != len(windows):
            raise no(launch["windows"], "launch.windows is a list of channels that have a window, each once: program, "
                                        "stitched, or source and a number below 128")
    # What the recorder makes for a launch is asked for and used together: windows and the argument that takes
    # them, a port and the argument that takes it.
    for name, asked in (("windows", bool(windows)), ("port", flags["port"])):
        if asked != any("{" + name + "}" in argument for argument in arguments):
            raise no(top["launch"], f"launch.{name} and {{{name}}} in an argument go together: the recorder makes "
                                    f"{'windows' if name == 'windows' else 'a port'} for the argument that takes them")
    if "steps" not in top or top["steps"].kind != "list" or not top["steps"].value:
        raise no(top.get("steps", document), "a session has steps")
    read = []
    places = []
    for number, step in enumerate(block_list(top["steps"], "steps", MOST["steps"]), 1):
        where = f"step {number}"
        if step.kind != "mapping":
            raise no(step, f"{where}: a step is a mapping")
        given = dict((key.value, value) for key, value in step.value)
        kinds = [kind for kind in STEP_KINDS if kind in given]
        if len(kinds) != 1:
            raise no(step, f"{where}: a step is one of {', '.join(STEP_KINDS)}")
        kind = kinds[0]
        keys_of(step, (kind, "within") if kind == "wait" else (kind,), where)
        value = given[kind]
        places.append(step)
        if kind == "wait":
            within = seconds(given.get("within"), LONGEST_WAIT)
            pattern = word(value)
            if not pattern or within is None or len(pattern) > LONGEST["pattern"]:
                raise no(step, f"{where}: a wait is a pattern of at most {LONGEST['pattern']} characters and a deadline "
                               f"in seconds, `within`, of at most {LONGEST_WAIT}")
            compiled(pattern, f"{path}: {value.at()}: {where}")
            read.append({"kind": kind, "pattern": pattern, "within": within})
        elif kind == "send":
            read.append({"kind": kind} | read_send(word(value), f"{path}: {value.at()}: {where}"))
        elif kind == "signal":
            if word(value) not in SIGNALS:
                raise no(value, f"{where}: signal is one of {', '.join(SIGNALS)}")
            read.append({"kind": kind, "signal": value.value})
        elif kind == "idle":
            idle = seconds(value, LONGEST_IDLE)
            if idle is None:
                raise no(value, f"{where}: idle takes seconds, at most {LONGEST_IDLE}")
            read.append({"kind": kind, "seconds": idle})
        elif kind == "remove":
            if not of_kind(CHAPTER, word(value)):
                raise no(value, f"{where}: remove takes the name of a chapter in the game")
            read.append({"kind": kind, "name": value.value})
        elif kind == "close":
            if word(value) != "stdin":
                raise no(value, f"{where}: close takes stdin")
            read.append({"kind": kind})
        else:
            within = seconds(value, LONGEST_WAIT)
            if within is None:
                raise no(value, f"{where}: exit takes the seconds the application has to end in, at most {LONGEST_WAIT}")
            read.append({"kind": kind, "within": within})
    if read[-1]["kind"] != "exit" or any(step["kind"] == "exit" for step in read[:-1]):
        raise no(top["steps"], "a session ends with its one exit step")
    closed = None
    removed = {}
    # A step that changes where the run is, is followed at once by the wait for its answer, and then by a wait
    # for the next progress record, before the next such step and before the session's end: where the run says
    # it is after the step is then in every recording, and is compared. A value sent to be refused is followed
    # at once by the wait for the refusal.
    moved = None
    for number, (step, place) in enumerate(zip(read, places), 1):
        if step["kind"] == "close":
            if closed is not None:
                raise no(place, f"step {number} closes the application's input, which step {closed} has closed")
            closed = number
        elif step["kind"] == "send" and closed is not None:
            raise no(place, f"step {number} sends to the application's input, which step {closed} has closed")
        elif step["kind"] == "remove":
            if step["name"] in removed:
                raise no(place, f"step {number} removes {step['name']}, which step {removed[step['name']]} has removed")
            removed[step["name"]] = number
        answer = answer_of(step)
        if step["kind"] == "wait" and step["pattern"] == PROGRESS_WAIT:
            moved = None
        elif step["kind"] == "exit" or answer is not None:
            if moved is not None:
                raise no(places[moved - 1], f"step {moved} changes where the run is, and no wait for the next progress "
                                            f"record, {PROGRESS_WAIT}, follows it before step {number}: where the run "
                                            "says it is after the step would be in no recording")
            if answer is not None:
                after = read[number]
                if after["kind"] != "wait" or after["pattern"] != answer:
                    raise no(place, f"step {number} changes where the run is, and the step after it is not the "
                                    f"wait for its answer, {answer}")
                moved = number
        if step.get("refusal") is not None:
            after = read[number]
            if after["kind"] != "wait" or after["pattern"] != step["refusal"]:
                raise no(place, f"step {number} sends a value the application refuses, and the step after it is not "
                                f"the wait for the refusal, {step['refusal']}")
    lines = []
    if "lines" in top:
        for number, rule in enumerate(block_list(top["lines"], "lines", MOST["lines"]), 1):
            here = f"line rule {number}"
            if rule.kind != "mapping" or sorted(key.value for key, _ in rule.value) != ["match", "why"]:
                raise no(rule, f"{here}: a session's line rule is a pattern, `match`, and why the line is kept, `why`, and "
                               "nothing else: what is dropped, taken out of a line or let move is the table's to say")
            lines.append(session_line({key.value: string(value, f"{here}: {key.value}") for key, value in rule.value},
                                      f"{path}: {rule.at()}: {here}"))
    return {
        "name": path.stem,
        "sha256": hashlib.sha256(content).hexdigest(),
        "description": " ".join(description.split()),
        "desktop": flags["desktop"],
        "game": flags["game"],
        "windows": windows,
        "port": flags["port"],
        "arguments": arguments,
        "environment": environment,
        "steps": read,
        "lines": lines,
    }


def schema():
    """What a session file may hold, as text: how it is written, every key, and every value a key takes.

    This is made from the lists `load_session` reads a file by, so it says what the tool does. The test keeps a
    copy, `session_comparison_testdata/schema.txt`, and fails when the two differ: a change of what a session
    may say is a change of that file.
    """
    def table(rows, indent):
        """Rows of (the form, what it is, the pattern a value is held to, or None), in columns."""
        widths = [max(len(row[column]) for row in rows) for column in (0, 1)]
        return [" " * indent + (row[0].ljust(widths[0]) + "  " + row[1].ljust(widths[1])
                                + ("  " + row[2] if row[2] else "")).rstrip() for row in rows]

    def spelled(name, command):
        if "fields" in command:
            return f"@{name} " + "{" + ",".join(f'"{field}":{kind.upper()}' for field, kind in command["fields"]) + "}"
        return " ".join(["@" + name] + [(argument if kind != "assignment" else "PROPERTY=VALUE").upper()
                                        for argument, kind in command["arguments"]])

    def used_as(kind):
        return ", ".join(sorted({argument.upper() for command in COMMANDS.values()
                                 for argument, of in command.get("arguments", ()) if of == kind}))

    lines = [
        "A session file is text in a small language. The language is a part of YAML: the YAML loader this tool is",
        "built on reads from a session file what this tool reads. What YAML can write beyond it is refused, with",
        "its line and column.",
        "",
        f"  The file    at most {FILE_BYTES} bytes of ASCII: the characters from the blank to the tilde, and line ends.",
        "              No tab, no carriage return, no byte order mark. One document, with no `---`, no `...` and",
        "              no directive. A `#` begins a comment where YAML has one.",
        "  A mapping   in block style, a key a line: `key: value`, the colon at once behind the key. A key is a",
        "              plain word of this schema, once in its mapping. No mapping in braces, no `<<`, no `? key`.",
        "  A list      in block style, an item a line: `- item`, the item on the line of its `-`. The two lists",
        "              of words, `windows` and `arguments`, may also stand in brackets on one line, `[a, b]`,",
        "              with no comma behind the last word.",
        "  A value     that is a string, a flag, seconds or a list in brackets begins on the line of its key.",
        "  A string    plain, in single quotes or in double quotes, on one line. In single quotes a quote is",
        "              written twice. In double quotes `\\\\` and `\\\"` are the only escapes. Plain, it is one that",
        "              YAML reads as a string, in its version 1.1 and in its version 1.2: what either would read",
        "              as a number, a flag, a time or nothing is written in quotes. The description may also be",
        "              one folded paragraph, `>-`.",
        "  A pattern   a regular expression of Python's, in printable ASCII, that names no character by `\\u`,",
        "              `\\U` or `\\N`. One that Python's compiler refuses, or warns of, is refused.",
        "  A flag      `true` or `false`, plain.",
        "  Seconds     plain decimal digits, and a point with one to three digits more for a fraction: no sign,",
        "              no exponent, no underscore, no other base, and no leading zero but a single `0`.",
        "  Nowhere     an anchor, an alias, a tag, a literal block, a value over more than one line, or a",
        "              mapping or a list inside a step's or a rule's.",
        f"  At most     {MOST['steps']} steps, {MOST['lines']} line rules, {MOST['arguments']} arguments and {MOST['windows']} windows; "
        f"a description of {LONGEST['description']} characters, a",
        f"              pattern of {LONGEST['pattern']} and a reason of {LONGEST['why']}.",
        "",
        "It is one mapping of the keys below. A key that is not below is refused, and so is a value of another",
        "form and a value that its pattern does not match whole.",
        "",
        "description  text. It changes nothing.",
        "launch       a mapping:",
        "  desktop      a flag. True: launched as the desktop launches, with the recorder as the parent the",
        "               desktop's protocol names.",
        "  game         a flag. True: the recorder puts its private game, `-g " + GAME + "`, first on the command line.",
        "               No argument names a game.",
        "  port         a flag. True: the recorder chooses a free port for the `{port}` of an argument.",
        "  windows      a list of the channels that have a window (" + WINDOW + "),",
        "               each once: the recorder makes a window for each, for the `{windows}` of an argument.",
        "  arguments    a list of these options, each at most once:",
    ]
    lines += table([(flag, "", None) for flag in FLAGS]
                   + [(f"{name}=VALUE", kind, pattern) for name, (kind, pattern) in VALUED.items()]
                   + [(f"{name} VALUE", kind + ", as the next argument", pattern) for name, (kind, pattern) in SEPARATE.items()]
                   + [(f"--options={key}=VALUE", kind, pattern) for key, (kind, pattern) in SETTINGS.items()], 17)
    lines += ["  environment  a mapping of these names to strings:"]
    lines += table([(name, kind, pattern or "nothing") for name, (kind, pattern) in SESSION_ENVIRONMENT.items()], 17)
    lines += [
        "lines        a list of rules, each `match: PATTERN` and `why: TEXT` and no other key. A line of the",
        "             output that no rule of the table matches and PATTERN is found in is kept, whole, where",
        "             it came. PATTERN names no `{kind}`: nothing is taken out, nothing is dropped, nothing",
        "             moves, and such a line is no bound of a lane.",
        "steps        a list of steps. Each is a mapping of one of these keys:",
        f"  wait: PATTERN   with `within: SECONDS`, above 0 and at most {LONGEST_WAIT}. Waits for the next line of the",
        "                  output that PATTERN, a regular expression of Python's, is found in. A pattern reads",
        "                  the output and does nothing else. One that backtracks without end on a line holds",
        "                  the recorder for as long: its deadline and a signal to the recorder wait with it.",
        "  send: KEY       one key, written to the application as its byte:",
    ]
    lines += table([(key, what, None) for key, what in KEYS.items()], 20)
    lines += ["  send: COMMAND   one command, in this one spelling, written to the application with a line end after it.",
              "                  `moves` marks a command that changes where the run is:"]
    lines += [" " * 20 + spelled(name, command) + ("    moves" if "answer" in command else "") for name, command in COMMANDS.items()]
    lines += ["                  The kinds of an argument:"]
    lines += table([(used_as(kind), what, pattern) for kind, (what, pattern) in ARGUMENT_KINDS.items() if pattern is not None], 20)
    lines += ["                  PROPERTY=VALUE is one of:"]
    lines += table([(name + "=VALUE", kind, pattern) for name, (kind, pattern) in PROPERTIES.items()], 20)
    lines += ["                  A JSON object has exactly its fields, in their order, and no blank. The kinds of a field:"]
    lines += table([(kind.upper(), what + (", in quotes" if expected is str else ""), pattern)
                    for kind, (what, expected, pattern) in FIELD_KINDS.items()], 20)
    lines += [
        f"  signal: NAME    one of {', '.join(SIGNALS)}, to the application's process group.",
        f"  idle: SECONDS   above 0 and at most {LONGEST_IDLE}.",
        "  remove: NAME    the name of one of the game's chapters (" + CHAPTER + "), which is then",
        "                  taken out of the private game. A chapter is removed once.",
        "  close: stdin    closes the application's input. Once, and no send follows it.",
        f"  exit: SECONDS   above 0 and at most {LONGEST_WAIT}: the application has that long to end. The last step,",
        "                  and the only exit.",
        "The step after a command that moves is the wait for its answer, in this spelling, with the command's own",
        "argument or field of that name where the braces are:",
    ]
    lines += table([("@" + name, "wait: " + repr(command["answer"])[1:-1].join("''").replace("\\\\", "\\"), None)
                    for name, command in COMMANDS.items() if "answer" in command], 2)
    lines += [f"and `wait: '{PROGRESS_WAIT}'` follows before the next command that moves and before the exit.",
              "A command may be sent with one value its kind does not have, which the application refuses. The step",
              "after it is then the wait for the refusal, in this spelling:"]
    lines += table([(f"@{name} with {argument.upper()} {value}", "wait: " + repr(refusal)[1:-1].join("''").replace("\\\\", "\\"), None)
                    for name, command in COMMANDS.items()
                    for argument, (value, refusal) in command.get("refused", {}).items()], 2)
    return "\n".join(lines) + "\n"


def shown(step):
    """A step as the normal form and the reports name it: the session's own text, the same in every run."""
    kind = step["kind"]
    if kind == "wait":
        return f"wait /{step['pattern']}/ within {step['within']:g} s"
    if kind == "send":
        return "send " + json.dumps(step["text"])
    if kind == "signal":
        return "signal " + step["signal"]
    if kind == "idle":
        return f"idle {step['seconds']:g} s"
    if kind == "remove":
        return "remove " + step["name"]
    if kind == "close":
        return "close stdin"
    return f"exit within {step['within']:g} s"


# --- The recorder ---------------------------------------------------------------------------------------------------


def restore(source, destination):
    """Makes `destination` hold what `source` holds, leaving in place every file that was not changed.

    A file is unchanged when its size and its modification time are the source's: a copy keeps both, and
    whatever writes a file again changes the time. Files stay where they are so that a run does not pay for
    a gigabyte of copying; the state a run finds is the same either way.
    """
    source, destination = Path(source), Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    wanted = set()
    for directory, names, files in os.walk(source):
        relative = Path(directory).relative_to(source)
        (destination / relative).mkdir(exist_ok=True)
        wanted.add(relative)
        for name in files:
            origin = Path(directory) / name
            if origin.is_symlink() or not origin.is_file():
                raise Refused(f"the state holds something that is not an ordinary file: {origin}")
            wanted.add(relative / name)
            copy = destination / relative / name
            before = origin.stat()
            if copy.is_symlink() or copy.is_dir():
                remove(copy)
            if copy.exists():
                now = copy.stat()
                if now.st_size == before.st_size and now.st_mtime_ns == before.st_mtime_ns:
                    continue
                copy.unlink()
            shutil.copy2(origin, copy)
        for name in names:
            if (Path(directory) / name).is_symlink():
                raise Refused(f"the state holds a link: {Path(directory) / name}")
    for directory, names, files in os.walk(destination, topdown=False):
        relative = Path(directory).relative_to(destination)
        for name in files + names:
            if relative / name not in wanted:
                remove(Path(directory) / name)


def remove(path):
    if path.is_symlink() or not path.is_dir():
        path.unlink()
    else:
        shutil.rmtree(path)


def tree(root):
    """Every entry under `root` with what tells one version of it from another.

    A file is [kind, size, time]. A directory is its kind alone: its time moves with every file a run puts in it
    and takes out again, which is no change of the game.
    """
    found = {}
    root = Path(root)
    if not root.is_dir():
        return found
    for directory, names, files in os.walk(root):
        relative = Path(directory).relative_to(root)
        for name in names:
            path = Path(directory) / name
            found[(relative / name).as_posix()] = ["link"] if path.is_symlink() else ["directory"]
        for name in files:
            path = Path(directory) / name
            if path.is_symlink():
                found[(relative / name).as_posix()] = ["link"]
                continue
            status = path.lstat()
            kind = "file" if stat.S_ISREG(status.st_mode) else "other"
            found[(relative / name).as_posix()] = [kind, status.st_size, status.st_mtime_ns]
    return found


def changes(before, after):
    """What a run did to a tree: sorted `removed NAME`, `added NAME` and `changed NAME` lines."""
    lines = []
    for name in sorted(before.keys() | after.keys()):
        if name not in after:
            lines.append("removed " + name)
        elif name not in before:
            lines.append("added " + name)
        elif before[name] != after[name]:
            lines.append("changed " + name)
    return lines


class Windows:
    """X11 windows for the desktop's preview channels: made on the caller's display and never mapped."""

    def __init__(self, names):
        self.ids = {}
        self._display = None
        if not names:
            return
        library = ctypes.util.find_library("X11")
        if not library:
            raise Refused("a session with preview windows needs libX11")
        x11 = ctypes.CDLL(library)
        x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x11.XOpenDisplay.restype = ctypes.c_void_p
        x11.XDefaultScreen.argtypes = [ctypes.c_void_p]
        x11.XRootWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x11.XRootWindow.restype = ctypes.c_ulong
        x11.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                            ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong,
                                            ctypes.c_ulong]
        x11.XCreateSimpleWindow.restype = ctypes.c_ulong
        x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x11.XDestroyWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        display = x11.XOpenDisplay(None)
        if not display:
            raise Refused("a session with preview windows needs an X11 display: set DISPLAY, and XAUTHORITY "
                          "where the display asks for it")
        self._x11, self._display = x11, display
        root = x11.XRootWindow(display, x11.XDefaultScreen(display))
        for name in names:
            self.ids[name] = x11.XCreateSimpleWindow(display, root, 0, 0, 1280, 720, 0, 0, 0)
        x11.XSync(display, 0)

    def argument(self):
        return ",".join(f"{name}:{number}" for name, number in self.ids.items())

    def close(self):
        if self._display:
            for number in self.ids.values():
                self._x11.XDestroyWindow(self._display, number)
            self._x11.XCloseDisplay(self._display)
            self._display = None


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class Output:
    """The application's output as it arrives: every byte to a file, every line to whoever waits for one."""

    def __init__(self, descriptor, directory):
        self._descriptor = descriptor
        self._raw = open(directory / OUTPUT, "wb")
        try:
            self._timeline = open(directory / TIMELINE, "w", encoding="utf-8", errors="replace")
        except OSError:
            self._raw.close()
            raise
        self._lines = []
        self._changed = threading.Condition()
        self._ended = False
        # What stopped the reading of the output, where something did: a file of the recording that could not be
        # written. The recorder tells it when it has ended the application.
        self.failed = None
        self._thread = threading.Thread(target=self._read, daemon=True)
        self._thread.start()

    def _keep(self, line):
        text = line.decode("utf-8", "replace")
        with self._changed:
            self._lines.append(text)
            self._timeline.write(f"{time.time():.6f} << {text}\n")
            self._changed.notify_all()

    def _read(self):
        pending = b""
        try:
            while True:
                try:
                    block = os.read(self._descriptor, 65536)
                except OSError:
                    block = b""
                if not block:
                    break
                self._raw.write(block)
                self._raw.flush()
                pending += block
                *whole, pending = pending.split(b"\n")
                for line in whole:
                    self._keep(line)
            if pending:
                self._keep(pending)
        except Exception as error:  # pylint: disable=broad-except
            # A file of the recording that cannot be written, as on a full disk. Whoever waits for a line is
            # told that the output has ended, and the recorder says why.
            self.failed = error
        finally:
            with self._changed:
                self._ended = True
                self._changed.notify_all()

    def note(self, text):
        """A line of the recorder's own in the timeline: what it did and when."""
        with self._changed:
            self._timeline.write(f"{time.time():.6f} >> {text}\n")
            self._timeline.flush()

    def find(self, pattern, start, deadline, alive, told=lambda: None):
        """The index of the first line at or after `start` that `pattern` is found in.

        Returns (index, None), or (None, "timed out") at the deadline, or (None, "ended") once the application
        has ended and what it wrote has been read, or (None, "told") once the recorder has been told to end.
        """
        expression = compiled(pattern, "a wait")
        at = start
        gone = None
        with self._changed:
            while True:
                while at < len(self._lines):
                    if expression.search(self._lines[at]):
                        return at, None
                    at += 1
                if self._ended:
                    return None, "ended"
                if told():
                    return None, "told"
                now = time.monotonic()
                if now >= deadline:
                    return None, "timed out"
                # The pipe stays open while anything the application started holds it. An application that has
                # ended has written its last line: a second is enough to read what the pipe still held.
                if not alive():
                    gone = gone or now
                    if now - gone >= 1.0:
                        return None, "ended"
                self._changed.wait(min(deadline - now, 0.05))

    def finish(self, seconds):
        self._thread.join(seconds)
        with self._changed:
            self._timeline.flush()
        return not self._thread.is_alive()

    def close(self):
        try:
            self._raw.close()
        finally:
            self._timeline.close()


def stat_of(text):
    """What a process's `/proc/N/stat` says: (its program's name, the fields after it: state, parent, group, ...).

    The name stands in parentheses and may hold any sign, a parenthesis or a blank among them: it begins after
    the first opening one and ends at the last closing one.
    """
    name, closed, fields = text.partition("(")[2].rpartition(")")
    if not closed:
        raise ValueError("not a process's stat line")
    return name, fields.split()


def there(process):
    """What `/proc` says of a process that is still there: (its program's name, the fields of its stat line, the
    state first). None for a process that is gone.

    Gone is a process that is not listed, and one that has ended and waits for its parent to ask: it reads `Z`
    and takes no signal. A process whose first thread has ended while others run reads `Z` under its own number
    too, and is there. Its tasks tell the two apart: the state given for such a process is that of a task of it
    that still runs.
    """
    base = Path("/proc", str(process))
    try:
        name, fields = stat_of((base / "stat").read_text())
        if fields[0] not in ("Z", "X"):
            return name, fields
        tasks = os.listdir(base / "task")
    except (OSError, ValueError):
        return None
    for task in tasks:
        try:
            _, other = stat_of((base / "task" / task / "stat").read_text())
        except (OSError, ValueError):
            continue
        if other[0] not in ("Z", "X"):
            return name, [other[0]] + fields[1:]
    return None


def environment_of(process):
    """The environment a process was started with, as `/proc` has it: its `NAME=value` entries, each as bytes.

    Empty for a process that has none to read: one that is gone, one of the kernel's own, one of another
    account's, and one that is replacing its program at this moment (`LOOK_AGAIN`). A process whose first
    thread has ended has none under its own number, and has it under its other tasks.
    """
    base = Path("/proc", str(process))
    entries = b""
    try:
        entries = (base / "environ").read_bytes()
    except OSError:
        pass
    if not entries:
        try:
            tasks = [task for task in os.listdir(base / "task") if task != str(process)]
        except OSError:
            return []
        for task in tasks:
            try:
                entries = (base / "task" / task / "environ").read_bytes()
            except OSError:
                continue
            if entries:
                break
    return entries.split(b"\0")


def group_processes(group):
    """The processes of a process group that are still there."""
    found = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        process = there(entry)
        if process is not None and int(process[1][2]) == group:
            found.append(int(entry))
    return found


LIBC = ctypes.CDLL(None, use_errno=True)
PR_SET_PDEATHSIG = 1
PR_SET_CHILD_SUBREAPER = 36


def adopt_orphans():
    """Makes this process the one the kernel hands orphans to.

    A helper the application starts in a session or a group of its own is not in the application's process
    group. When its parent ends, such a process goes to the nearest ancestor that asked for orphans, as
    `common/ProcessGuard` does for the desktop's runner: here, the recorder. Returns whether the kernel agreed.
    """
    return LIBC.prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0


def children():
    """The processes whose parent is this one: {process: state}, with `Z` for one that has ended and waits to be
    asked for, and for no other."""
    found = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            _, fields = stat_of(Path("/proc", entry, "stat").read_text())
        except (OSError, ValueError):
            continue
        if int(fields[1]) == os.getpid():
            process = there(entry)
            found[int(entry)] = process[1][0] if process is not None else "Z"
    return found


def started(process):
    """When a process started, as the kernel counts it: in clock ticks since the machine started, the 22nd field
    of its `/proc/N/stat`. None for a process that is not there."""
    try:
        return int(stat_of(Path("/proc", str(process), "stat").read_text())[1][19])
    except (OSError, ValueError, IndexError):
        return None


def not_older(processes, since):
    """Those of `processes` that started at `since` or later, by the kernel's word for each.

    This is the second of the two bounds on what this tool signals, and it rests on nothing the first rests
    on. The first is a list: the processes that hold a recording's mark, those of the application's group,
    the recorder's children. The second is when a process started. What a recording starts, starts after the
    recording's guard did, so a process that was there before the guard is signalled by nothing here, whatever
    a list says of it. Without a `since` nothing is of the recording.
    """
    if since is None:
        return set()
    return {process for process in processes if (began := started(process)) is not None and began >= since}


def a_mark(text):
    """`text`, when it is a recording's mark as this tool makes one. Anything else is an error of this tool's.

    A mark is `MARK_FORM`, whole: the variable's name, `=`, the recorder's process number, a point and the time
    in nanoseconds. The empty text is in every environment, and a name alone or a value of another form may be
    in those of processes no recording started: no list is made by one, and no guard is started with one.
    """
    if not isinstance(text, str) or re.fullmatch(MARK_FORM, text) is None:
        raise ValueError(f"not a recording's mark: {str(text)[:80]!r}")
    return text


def descends(process):
    """Whether a process descends from this one: its parent is this process, or its parent's parent, and so on.

    What a recorder starts descends from it, and so does what the kernel hands it as an orphan.
    """
    seen = set()
    while process not in seen:
        seen.add(process)
        try:
            process = int(stat_of(Path("/proc", str(process), "stat").read_text())[1][1])
        except (OSError, ValueError, IndexError):
            return False
        if process == os.getpid():
            return True
    return False


# The process groups of a running recording that this process may signal: an application's, which its recorder
# starts in a session and a group of its own and tells its guard. A signal goes to no other group.
MADE = set()


def send(number, since, process=None, group=None, mark=None):
    """The one place where this tool sends a signal: `number` to one process, or to one process group.

    Nothing else in this file calls `os.kill` or `os.killpg`, and nothing calls another function that sends a
    signal: the test reads the file for that. A list of a recording's processes says where to look, and no
    more: whether a target may be signalled, this function reads of the target itself.

    These are errors of this tool's own, raised before anything is sent:

      - a target that is not one whole number of 2 or more. As a group 0 is the caller's own, 1 is the first
        process, -1 is every process the account may signal, and another negative number is a group;
      - this process, its group, its session, its parent or its parent's group;
      - no `since`, which is the moment the recording's guard started as `started` counts it; a process of the
        recording that started before it; a group that holds a process that did;
      - a group that is none of a running recording's that this process made or was told of (`MADE`).

    And a process is sent nothing, which is no error, when it is none of the recording's by what can be read of
    it at this moment: it does not descend from this process, its process group is none of `MADE`, and its
    environment does not hold `mark`, the recording's mark. A process that is replacing its program has no
    environment for a moment, and a list can name a process that has ended since.

    Returns whether the signal was sent: a process or a group that is gone takes none.
    """
    target = process if group is None else group
    if (process is None) == (group is None) or type(target) is not int or target < 2:
        raise ValueError(f"no signal is sent to {target!r}: a signal goes to one process or to one group, by a "
                         "whole number of 2 or more")
    own = {os.getpid(), os.getpgrp(), os.getsid(0), os.getppid()}
    try:
        own.add(os.getpgid(os.getppid()))
    except OSError:
        pass
    if target in own:
        raise ValueError(f"no signal is sent to {target}: it is this process, its group, its session, its parent or "
                         "its parent's group")
    if type(since) is not int:
        raise ValueError("no signal is sent without the moment the recording's guard started")
    try:
        if group is None:
            found = there(process)
            if found is None:
                return False
            fields = found[1]
            if not (descends(process) or int(fields[2]) in MADE
                    or (mark is not None and a_mark(mark).encode() in environment_of(process))):
                return False
            if int(fields[19]) < since:
                raise ValueError(f"no signal is sent to the process {process}: it started before the recording's guard")
            os.kill(process, number)
        else:
            if group not in MADE:
                raise ValueError(f"no signal is sent to the process group {group}: no recording of this process made it")
            for entry in os.listdir("/proc"):
                if not entry.isdigit():
                    continue
                try:
                    _, fields = stat_of(Path("/proc", entry, "stat").read_text())
                except (OSError, ValueError):
                    continue
                if int(fields[2]) == group and int(fields[19]) < since:
                    raise ValueError(f"no signal is sent to the process group {group}: the process {entry} of it "
                                     "started before the recording's guard")
            os.killpg(group, number)
    except ProcessLookupError:
        return False
    return True


def end_orphans(known, grace, since):
    """Ends and reaps every process the kernel handed to this one since `known` was taken.

    Each is interrupted, and killed after `grace` seconds. What an orphan leaves behind when it ends comes here
    in turn, so this goes on until nothing is left, and for ten seconds past the grace at most. Returns how many
    processes it had to end. An orphan of this recording started after the recording's guard did, at `since`:
    a process that is older is left alone, whatever its parent is said to be.
    """
    asked = set()
    began = time.monotonic()
    while True:
        left = {process: state for process, state in children().items() if process not in known}
        young = not_older(left, since)
        left = {process: state for process, state in left.items() if process in young}
        waited = time.monotonic() - began
        if not left or waited > grace + 10.0:
            return len(asked)
        for process, state in left.items():
            try:
                if state == "Z":
                    os.waitpid(process, os.WNOHANG)
                elif process not in asked:
                    # One that was left stopped has to run to take the interrupt. What the one function for
                    # signals does not take for the recording's is not counted, whatever named it here.
                    if send(signal.SIGCONT, since, process=process):
                        asked.add(process)
                        send(signal.SIGINT, since, process=process)
                elif waited >= grace:
                    send(signal.SIGKILL, since, process=process)
            except ChildProcessError:
                pass
        time.sleep(0.05)


def end_group(group, grace, since):
    """Asks a process group to end, and kills what is left of it after `grace` seconds.

    The group is signalled whatever a list says of it. A list is what `/proc` shows of each process at one
    moment, and a group that is gone says so itself, to the signal.
    """
    for number, wait in ((signal.SIGINT, grace), (signal.SIGKILL, 5.0)):
        # A group the session left stopped has to run to take the interrupt.
        if not send(signal.SIGCONT, since, group=group) or not send(number, since, group=group):
            return
        deadline = time.monotonic() + wait
        while time.monotonic() < deadline and group_processes(group):
            time.sleep(0.05)


class Told:
    """Whether a signal has told the recorder to end, and which.

    A signal's handler only notes it here. Nothing is raised where the signal arrives, so the code that stops
    the application and writes the recording runs to its end whenever a signal comes, and a second signal
    changes nothing. The recorder looks here between a session's steps and in every wait, and acts on what it
    was told when the recording has been written.
    """

    signal = None

    @classmethod
    def note(cls, number, _frame):
        cls.signal = cls.signal or signal.Signals(number).name


# The signals a person, a shell, a terminal, a scheduler or a timer sends a process to end it. Any other signal
# that ends a process ends the recorder as KILL does: the kernel's own for an error, the profiling and
# resource-limit timers and the real-time signals.
TOLD_BY = (signal.SIGTERM, signal.SIGHUP, signal.SIGINT, signal.SIGQUIT, signal.SIGUSR1, signal.SIGUSR2, signal.SIGALRM)


@contextlib.contextmanager
def listening():
    """Notes TERM, HUP, INT, QUIT, USR1, USR2 and ALRM instead of ending at them, for as long as a recording may
    be running.

    A signal the caller already ignores stays ignored: under `nohup` that is HUP, and in the background of a
    shell without job control INT and QUIT.
    """
    previous = {}
    if threading.current_thread() is threading.main_thread():
        for number in TOLD_BY:
            if signal.getsignal(number) is not signal.SIG_IGN:
                previous[number] = signal.signal(number, Told.note)
    try:
        yield
    finally:
        for number, handler in previous.items():
            signal.signal(number, handler)


def before_the_application(recorder):
    """What runs in the application's process before the application.

    An interrupt and a quit are not ignored there: a shell without job control starts a background command
    with both ignored, what is ignored stays ignored across an exec, and the desktop starts its runner with
    neither. And the kernel is asked to kill the process when the recorder dies, however it dies, so that a
    recorder that is killed outright does not leave its application. An application that asks the kernel for
    another signal at its parent's death, as the NVIDIA application does in a desktop launch, gets that one,
    and may ignore it or be stopped when it comes: what is left then is the guard's to end (`Guard`).
    """
    def run():
        signal.signal(signal.SIGINT, signal.SIG_DFL)
        signal.signal(signal.SIGQUIT, signal.SIG_DFL)
        LIBC.prctl(PR_SET_PDEATHSIG, int(signal.SIGKILL), 0, 0, 0)
        if os.getppid() != recorder:
            # The recorder died before the kernel was asked.
            os._exit(127)
    return run


def marked(mark):
    """The processes whose environment holds `mark`, a recording's mark, whole: what one recording started."""
    wanted = a_mark(mark).encode()
    found = set()
    for entry in os.listdir("/proc"):
        if entry.isdigit() and wanted in environment_of(entry) and there(entry) is not None:
            found.add(int(entry))
    return found


def sweep(mark, group, grace, since):
    """Ends what a recording started: every process that holds its mark, and the application's process group.

    Two things hold of a process that is signalled here, and neither rests on the other: it holds the mark or
    is of the application's group, and it started at `since` or later, which is when the recording's guard
    started. Each such process is let run, in case it was stopped, and told to end; what is still there after
    `grace` seconds is killed. This goes on until nothing is left, for ten seconds past the grace at most.

    Nothing is left when `LOOKS` looks in a row find nothing: a process that is replacing its program has no
    environment for a moment, and so no mark (`LOOK_AGAIN`). A process that was told to end is the recording's
    for as long as it is there, whatever a later look at its environment finds: it is known by its number and
    by when it started, which no other process shares. Returns how many processes it told to end.
    """
    a_mark(mark)
    found = {}
    began = time.monotonic()
    nothing = 0
    # The group this sweep was told of is one a signal may go to a process of, for as long as the sweep lasts.
    told = {group} - MADE if group else set()
    MADE.update(told)

    def there_still():
        return {process for process, at in found.items() if started(process) == at and there(process) is not None}

    try:
        while True:
            named = not_older(marked(mark) | (set(group_processes(group)) if group else set()), since)
            named.discard(os.getpid())
            waited = time.monotonic() - began
            for process in named | there_still():
                try:
                    if process not in found:
                        # Let run, in case it was stopped, and told to end. What the one function for signals
                        # does not take for the recording's is not, whatever named it here.
                        if send(signal.SIGCONT, since, process=process, mark=mark):
                            found[process] = started(process)
                            send(signal.SIGTERM, since, process=process, mark=mark)
                    elif waited >= grace:
                        send(signal.SIGKILL, since, process=process, mark=mark)
                except OSError:
                    pass
            nothing = 0 if there_still() else nothing + 1
            if nothing == LOOKS or waited > grace + 10.0:
                return len(found)
            time.sleep(LOOK_AGAIN)
    finally:
        MADE.difference_update(told)


def watch(descriptor, mark, grace):
    """What a recording's guard does: it reads what the recorder writes until the recorder is done or gone.

    The recorder writes its application's process group, a line, once it has started it, and `done`, a line,
    when the recording is over and it has ended everything itself. Then the pipe closes. A pipe that closes
    without `done` is a recorder that is gone, however it went: what its recording started is swept. Returns
    how many processes the sweep found. What the recording started is no older than this guard, so the sweep
    is given the moment this process started and signals nothing from before it.
    """
    a_mark(mark)
    since = started(os.getpid())
    said = b""
    while True:
        block = os.read(descriptor, 256)
        if not block:
            break
        said += block
    lines = said.decode("ascii", "replace").split("\n")
    if "done" in lines:
        return 0
    group = next((int(line) for line in lines if line.isdigit()), None)
    return sweep(mark, group, grace, since)


# What a guard's own program is made of: these functions' text, in an interpreter of its own.
GUARD_RUNS = (stat_of, there, environment_of, group_processes, started, not_older, a_mark, marked, descends, send, sweep, watch)


class Guard:
    """A process beside the recorder that outlives it for a moment, so that nothing a recording started does.

    The kernel kills the application when its recorder dies, unless the application has asked for another
    signal, as the NVIDIA application does in a desktop launch: that one it may ignore, and a process that is
    stopped takes none. A helper in a session of its own gets no signal at all. So every recording has a guard:
    a process in a session of its own that holds the read end of a pipe from the recorder and runs `watch`.
    Whatever ends the recorder closes the pipe, and the guard then ends what the recording started and goes.
    It runs this file's own functions in an interpreter of its own, so that it shares nothing with a recorder
    that may be dying, and it is given none of the recording's environment.

    A guard signals a process only if the process holds the recording's mark or is of the application's
    process group, and started no earlier than the guard itself. `since` is that moment as the recorder reads
    it, for what the recorder ends itself. A guard is started with a recording's mark and with nothing else.
    """

    def __init__(self, mark, grace):
        a_mark(mark)
        source = ("import os, re, signal, sys, time\nfrom pathlib import Path\n\n"
                  f"MARK_FORM = {MARK_FORM!r}\nLOOK_AGAIN = {LOOK_AGAIN!r}\nLOOKS = {LOOKS!r}\nMADE = set()\n\n\n")
        source += "\n\n".join(inspect.getsource(function) for function in GUARD_RUNS)
        source += "\n\nsys.exit(0 if watch(int(sys.argv[1]), sys.argv[2], float(sys.argv[3])) >= 0 else 1)\n"
        read, self._write = os.pipe()
        try:
            self._process = subprocess.Popen(
                [sys.executable, "-S", "-E", "-c", source, str(read), mark, str(grace)], pass_fds=(read,), env={},
                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        finally:
            os.close(read)
        self._grace = grace
        self.since = started(self._process.pid)

    @property
    def process(self):
        """The guard's own process number: a child of the recorder's that is no orphan of the application's."""
        return self._process.pid

    def application(self, group):
        """Tells the guard the application's process group. A guard that is gone is told nothing: the recording
        goes on without it, and the recorder ends what it started itself."""
        with contextlib.suppress(OSError):
            os.write(self._write, f"{group}\n".encode())

    def done(self):
        """The recording is over and the recorder has ended what it started: the guard goes without a sweep."""
        try:
            with contextlib.suppress(OSError):
                os.write(self._write, b"done\n")
        finally:
            os.close(self._write)
        try:
            self._process.wait(10.0)
        except subprocess.TimeoutExpired:
            send(signal.SIGKILL, self.since, process=self._process.pid)
            self._process.wait()

    def leave(self):
        """The recorder could not end what it started itself: the guard is left to. Its pipe closes without the
        word, as a dead recorder's does, and the guard is waited for as long as a sweep may take."""
        os.close(self._write)
        with contextlib.suppress(subprocess.TimeoutExpired):
            self._process.wait(self._grace + 15.0)


def supply(seed, destination):
    """Makes `destination` hold what the seed `seed` holds, and leaves what else is there.

    A seed is what a recording is given from outside its work directory and only reads. An engine cache is
    one: the application adds launch files beside the engines, and builds an engine the cache has not. So the
    application is given a copy in the work directory, to which a file of the seed is copied when it is missing
    there or is another, by its size and its time, and what the application added stays for the next recording.
    """
    seed, destination = Path(seed), Path(destination)
    for directory, names, files in os.walk(seed):
        relative = Path(directory).relative_to(seed)
        (destination / relative).mkdir(parents=True, exist_ok=True)
        for name in names:
            if (Path(directory) / name).is_symlink():
                raise Refused(f"the seed holds a link: {Path(directory) / name}")
        for name in files:
            origin = Path(directory) / name
            if origin.is_symlink() or not origin.is_file():
                raise Refused(f"the seed holds something that is not an ordinary file: {origin}")
            copy = destination / relative / name
            before = origin.stat()
            if copy.is_symlink() or copy.is_dir():
                remove(copy)
            if copy.exists():
                now = copy.stat()
                if now.st_size == before.st_size and now.st_mtime_ns == before.st_mtime_ns:
                    continue
                copy.unlink()
            shutil.copy2(origin, copy)


def games_named(arguments):
    """The values a command line gives the game's option, in every spelling the applications take."""
    values = []
    rest = list(arguments[1:])
    for index, argument in enumerate(rest):
        if argument in ("-g", "--game-id"):
            values.append(rest[index + 1] if index + 1 < len(rest) else "")
        elif argument.startswith("--game-id="):
            values.append(argument.split("=", 1)[1])
        elif argument.startswith("-g") and not argument.startswith("--"):
            values.append(argument[2:].lstrip("="))
    return values


def fixture_listing(state, chapters, models=None, engines=None):
    """What a recording is given and only reads, as the recorder lists it before and after: names, sizes, times.

    Every entry of the state directory, each chapter's file, and every entry of the two seeds the application
    is given from outside the work directory: the models and the engine cache.
    """
    listing = {"state/" + name: value for name, value in tree(state).items()}
    for chapter in chapters:
        status = Path(chapter).stat()
        listing["chapter/" + Path(chapter).name] = ["file", status.st_size, status.st_mtime_ns]
    for name, seed in (("models", models), ("engines", engines)):
        if seed is not None:
            listing.update({f"{name}/{entry}": value for entry, value in tree(seed).items()})
    return listing


def left_running(work):
    """The processes an earlier recording left running on a work directory's game: {process: what it is}.

    A process is this work directory's when its environment names the directory's private game root, as the
    application's does and that of everything the application starts. A recorder that ends, however it is told
    to, leaves none. One that is killed outright can: a helper in the application's own process group, which
    the kernel's signal at the recorder's death does not reach, and an application that was stopped when its
    recorder died and has the signal still to take. A look that finds nothing is made once more a moment
    later: a process that is replacing its program has no environment for a moment (`LOOK_AGAIN`).
    """
    found = on_the_game(work)
    if not found:
        time.sleep(LOOK_AGAIN)
        found = on_the_game(work)
    return found


def on_the_game(work):
    """One look at the processes whose environment names a work directory's game root: {process: what it is}."""
    wanted = b"HM_GAME_DIR=" + os.fsencode(str(Path(work) / "games"))
    # This recorder and what started it are no earlier recording's, whatever their environment names.
    ours, process = set(), os.getpid()
    while process:
        if process in ours:
            break
        ours.add(process)
        try:
            process = int(stat_of(Path("/proc", str(process), "stat").read_text())[1][1])
        except (OSError, IndexError, ValueError):
            break
    found = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit() or int(entry) in ours or wanted not in environment_of(entry):
            continue
        process = there(entry)
        if process is not None:
            found[int(entry)] = process[0] + (", stopped" if process[1][0] in "Tt" else "")
    return found


def two_levels(names):
    """Names of a listing cut to two levels: what a directory holds further down is its owner's naming."""
    return sorted({"/".join(name.split("/")[:2]) for name in names})


def left_in(directory):
    """What a run left in one of its private directories, two levels deep."""
    return two_levels(tree(directory))


def record_once(session, cli, work, directory, state, chapters, tensorrt_cache=None, grace=20.0, models=None):
    """One recording of `session` into `directory`. Returns its recording.json as a dictionary.

    The recorder names the game: its own private copy under `work`, and nothing else. It refuses to start an
    application whose command line names another, and it lists what the recording is given and only reads,
    the state, the chapters and the two seeds, before and after the run. The application gets a home of its
    own, new for every recording. A recorder that is told to end stops the application and writes the
    recording, with the steps it did not come to as not reached; one that is killed leaves its guard to end
    what it had started.
    """
    with listening():
        return _record_once(session, Path(cli), Path(work), Path(directory), Path(state), [Path(chapter) for chapter in chapters],
                            Path(tensorrt_cache) if tensorrt_cache else None, grace, Path(models) if models else None)


def _record_once(session, cli, work, directory, state, chapters, engines, grace, models):
    game = work / "games" / GAME
    run = work / "run"
    # The private game is inside the work directory, whatever a link there says.
    if work.resolve() not in game.resolve().parents:
        raise Refused(f"{game} is not inside {work}: it leads to {game.resolve()}")
    links = {chapter.name for chapter in chapters}
    for step in session["steps"]:
        if step["kind"] == "remove" and step["name"] not in links:
            raise Refused(f"remove names something that is not one of the game's chapters: {step['name']}")
    for name, seed in (("models", models), ("engine cache", engines)):
        if seed is not None and (not seed.is_dir() or work.resolve() in (seed.resolve(), *seed.resolve().parents)):
            raise Refused(f"the {name} given, {seed}, is a directory outside the work directory")
    # Nothing of an earlier recording runs on this game: the state is about to be restored under it.
    running = left_running(work)
    if running:
        raise Refused(f"{work}: an earlier recording left {len(running)} of its processes running on this directory's "
                      f"game, as a recorder that was killed with its guard can: "
                      f"{', '.join(f'{process} ({what})' for process, what in sorted(running.items()))}. "
                      "End them by their numbers before another recording is made")
    directory.mkdir(parents=True)
    if run.exists():
        shutil.rmtree(run)
    # What is new for every recording is under `run`; what a work directory keeps from one recording to the
    # next is beside it: the game, the launch's staged libraries and plugin registry, CUDA's cache of compiled
    # kernels and the engine cache.
    roots = {
        "game": game,
        "home": run / "home",
        "output": run / "output",
        "config": run / "config",
        "cache": run / "cache",
        "state": run / "state",
        "runtime": run / "runtime",
        "tmp": run / "tmp",
        "given": run / "given",
        "runtime-cache": work / "runtime-cache",
        "cuda-cache": work / "cuda-cache",
        "tensorrt": work / "tensorrt",
    }
    for name, where in roots.items():
        if name != "game":
            where.mkdir(parents=True, exist_ok=True)
    roots["runtime"].chmod(0o700)
    fixture = fixture_listing(state, chapters, models, engines)
    # The game is made again for every run: its links, and its state as the fixture holds it. Whatever else a
    # run left there goes, a file as a link does.
    game.mkdir(parents=True, exist_ok=True)
    if (game / "_hockeymon" / CLAIM).exists():
        # A run that ends by itself gives its claim back. One that had to be killed leaves it.
        print(f"session_comparison: {game} holds the claim of an earlier run that did not end by itself; it goes as "
              "the state is restored", file=sys.stderr)
    for entry in game.iterdir():
        if entry.name != "_hockeymon":
            remove(entry)
    for chapter in chapters:
        (game / chapter.name).symlink_to(chapter.resolve(strict=True))
    restore(state, game / "_hockeymon")
    # The home is the application's own and new: where it looks for its models there is the seed, by the alias
    # the application takes for a private home, and nothing else of any home is there.
    (roots["home"] / ".hstream").mkdir()
    if models is not None:
        (roots["home"] / ".hstream" / "models").symlink_to(models.resolve(strict=True), target_is_directory=True)
    if engines is not None:
        supply(engines, roots["tensorrt"])
    # The two files of the tool's that the application reads are given as copies: where the tool lies is not named.
    for given in (USER_CONFIGURATION, SILENT_SOUND):
        shutil.copyfile(given, roots["given"] / given.name)
    before = tree(game)
    # Without the kernel's word the orphans of what the application starts go elsewhere, and the recorder
    # ends none of them: the recording says so.
    adopted = adopt_orphans()
    known = set(children())
    mark = f"{os.getpid()}.{time.time_ns()}"
    # What the recorder itself put into the home: the run did not leave that.
    given_home = None
    environment = {name: os.environ[name] for name in INHERITED if name in os.environ}
    environment.update({
        "HOME": str(roots["home"]),
        "PATH": SEARCH_PATH,
        "TMPDIR": str(roots["tmp"]),
        "XDG_CONFIG_HOME": str(roots["config"]),
        "XDG_CACHE_HOME": str(roots["cache"]),
        "XDG_STATE_HOME": str(roots["state"]),
        "XDG_RUNTIME_DIR": str(roots["runtime"]),
        "CUDA_CACHE_PATH": str(roots["cuda-cache"]),
        "HM_GAME_DIR": str(game.parent),
        "HM_OUTPUT_WORK_DIR": str(roots["output"]),
        "HSTREAM_USER_CONFIG_SNAPSHOT": str(roots["given"] / USER_CONFIGURATION.name),
        "HSTREAM_RUNTIME_CACHE_DIR": str(roots["runtime-cache"]),
        "HSTREAM_TENSORRT_CACHE_DIR": str(roots["tensorrt"]),
        # A selector that opens must not start a browser on the host.
        "HSTREAM_SCOREBOARD_BROWSER": "/bin/true",
        "ALSA_CONFIG_PATH": str(roots["given"] / SILENT_SOUND.name),
        MARK: mark,
    })
    windows = Windows(session["windows"])
    outcomes = []
    status = None
    killed = False
    left = 0
    orphans = 0
    process = None
    output = None
    guard = None
    started = datetime.datetime.now(datetime.timezone.utc)
    try:
        if session["windows"]:
            # The caller's display, and a copy of what lets a program onto it.
            if DISPLAY in os.environ:
                environment[DISPLAY] = os.environ[DISPLAY]
            authority = Path(os.environ.get(AUTHORITY) or Path.home() / ".Xauthority")
            if authority.is_file():
                shutil.copyfile(authority, roots["home"] / ".Xauthority")
                (roots["home"] / ".Xauthority").chmod(0o600)
                environment[AUTHORITY] = str(roots["home"] / ".Xauthority")
        if session["desktop"]:
            environment["HSTREAM_UI_PARENT_PID"] = str(os.getpid())
        values = {
            "windows": windows.argument(),
            "port": str(free_port()) if session["port"] else "",
        }

        def filled(text):
            return re.sub(r"\{(windows|port)\}", lambda match: values[match.group(1)], text)

        environment.update(session["environment"])
        given_home = set(tree(roots["home"]))
        # The game's option is the recorder's, and it comes first on the command line.
        arguments = [str(cli)] + (["-g", GAME] if session["game"] else []) + [filled(argument) for argument in session["arguments"]]
        named = games_named(arguments)
        if named != ([GAME] if session["game"] else []):
            raise Refused(f"the command line names the game {named}, and the recorder's is {GAME if session['game'] else 'none'}")
        if (Path(environment["HM_GAME_DIR"]) / GAME).resolve() != game.resolve():
            raise Refused(f"the application's game root does not lead to {game}")
        aborted = "the recorder was told to end" if Told.signal else None
        if not aborted:
            try:
                # The guard is there before the application is: no moment has an application without one.
                guard = Guard(f"{MARK}={mark}", min(grace, 5.0))
                process = subprocess.Popen(arguments, cwd=work, env=environment, stdin=subprocess.PIPE,
                                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True,
                                           preexec_fn=before_the_application(os.getpid()))
            except OSError as error:
                # Nothing was started, and nothing is recorded.
                with contextlib.suppress(OSError):
                    directory.rmdir()
                raise Refused(f"{cli} could not be started: {error}") from None
            # The application's group is one this recording made: a signal may go to it.
            MADE.add(process.pid)
            guard.application(process.pid)
            output = Output(process.stdout.fileno(), directory)
            output.note("start " + json.dumps(arguments))
            if not adopted:
                output.note("the kernel does not hand this recorder the orphans of what it starts: it ends none")
        cursor = 0
        begin = time.monotonic()

        def take(step, entry):
            """Does one step and says in `entry` what came of it. Returns why the session stops there, or None."""
            nonlocal cursor
            kind = step["kind"]
            if kind == "wait":
                index, failure = output.find(step["pattern"], cursor, time.monotonic() + step["within"],
                                             lambda: process.poll() is None, lambda: Told.signal)
                if failure:
                    entry["outcome"] = {"timed out": "timed out", "told": "the recorder was told to end"}.get(
                        failure, "the application ended first")
                    return entry["outcome"]
                entry["outcome"] = "matched"
                entry["line"] = index + 1
                cursor = index + 1
            elif kind == "send":
                try:
                    os.write(process.stdin.fileno(), step["text"].encode())
                except OSError:
                    entry["outcome"] = "the application had closed its input"
                    return entry["outcome"]
                except ValueError:
                    entry["outcome"] = "the session had closed the application's input"
                    return entry["outcome"]
                entry["outcome"] = "sent"
            elif kind == "signal":
                if not send(SIGNALS[step["signal"]], guard.since, group=process.pid):
                    entry["outcome"] = "the application had ended"
                    return entry["outcome"]
                entry["outcome"] = "sent"
            elif kind == "idle":
                until = time.monotonic() + step["seconds"]
                while time.monotonic() < until and not Told.signal:
                    time.sleep(min(0.05, max(0.0, until - time.monotonic())))
                if Told.signal:
                    entry["outcome"] = "the recorder was told to end"
                    return entry["outcome"]
                entry["outcome"] = "done"
            elif kind == "remove":
                try:
                    (game / step["name"]).unlink()
                except FileNotFoundError:
                    entry["outcome"] = "the chapter was not there"
                    return entry["outcome"]
                entry["outcome"] = "done"
            elif kind == "close":
                process.stdin.close()
                entry["outcome"] = "done"
            else:
                until = time.monotonic() + step["within"]
                while process.poll() is None and time.monotonic() < until and not Told.signal:
                    try:
                        process.wait(min(0.05, max(0.001, until - time.monotonic())))
                    except subprocess.TimeoutExpired:
                        pass
                if process.poll() is None:
                    entry["outcome"] = "the recorder was told to end" if Told.signal else "timed out"
                    return entry["outcome"]
                entry["outcome"] = "ended"
            return None

        for number, step in enumerate(session["steps"], 1):
            entry = {"step": shown(step)}
            outcomes.append(entry)
            if not aborted and Told.signal:
                aborted = "the recorder was told to end"
            if aborted:
                entry["outcome"] = "not reached"
                continue
            try:
                aborted = take(step, entry)
            except Exception as error:  # pylint: disable=broad-except
                # Whatever stopped a step, the recording says so by name and is written.
                entry["outcome"] = f"the recorder could not do this step: {error.__class__.__name__}: {error}"
                aborted = entry["outcome"]
            entry["seconds"] = round(time.monotonic() - begin, 3)
            output.note(f"step {number} {entry['step']}: {entry['outcome']}")
        if process is not None and aborted == "the application ended first":
            # Its output has closed, so it is ending, and its status follows at once. Asked for before it is
            # there, a crash would be recorded as an application the recorder stopped.
            try:
                process.wait(2.0)
            except subprocess.TimeoutExpired:
                pass
    finally:
        # Whatever happened, nothing the application started is left running, and the guard is told. A signal
        # that comes now is noted and changes nothing here: this runs to its end, and each of its waits has a
        # deadline. The steps are taken one by one, in this order, each whatever the one before it came to: an
        # output file that could not be opened or written does not keep the application from being ended, and
        # what failed is raised when all of them are done.
        ended = []

        def noted(text):
            """A line of the recorder's own in the timeline, where there is a timeline to write to."""
            if output is not None:
                output.note(text)

        def stop():
            nonlocal killed, left
            if process.poll() is None:
                # A session that did not run to its end leaves an application to stop.
                killed = True
            else:
                # What the application left in its own process group when it ended by itself.
                left = len([member for member in group_processes(process.pid) if member != process.pid])
            try:
                if killed:
                    noted("the session did not end the application: interrupt, then kill")
            finally:
                end_group(process.pid, grace, guard.since)
                ended.append("the application's group")

        def reap():
            # An application that nothing has told to end is not waited for.
            nonlocal status
            try:
                status = process.wait(10.0 if ended else 0.0)
            except subprocess.TimeoutExpired:
                status = None

        def orphaned():
            # What it started in a session or a group of its own is the recorder's child now.
            nonlocal orphans
            orphans = end_orphans(known | {process.pid, guard.process}, min(grace, 5.0), guard.since)
            ended.append("what it left")

        def written():
            try:
                # What was not ended may hold the output open: it is not waited for.
                finished = output.finish(10.0 if len(ended) == 2 else 0.0)
                output.note(f"ended status={status} stopped={int(killed)} orphans-ended={orphans} "
                            f"output-complete={int(finished)}")
            finally:
                output.close()

        def closed():
            try:
                if not process.stdin.closed:
                    process.stdin.close()
            finally:
                process.stdout.close()

        def told():
            # The guard is told that the recording is over when the recorder has ended what it started. Where a
            # step of that did not come to its end, the guard ends what is left, as after a recorder that died.
            if process is None or len(ended) == 2:
                guard.done()
            else:
                guard.leave()
                # What the guard ended is this recorder's child still: its status is taken.
                with contextlib.suppress(subprocess.TimeoutExpired):
                    process.wait(1.0)

        with contextlib.ExitStack() as last:
            # Pushed in the reverse of the order they run in.
            last.callback(windows.close)
            if guard is not None:
                last.callback(told)
            if process is not None:
                last.callback(closed)
                last.callback(MADE.discard, process.pid)
                if output is not None:
                    last.callback(written)
                last.callback(orphaned)
                last.callback(reap)
                last.callback(stop)
    if output is not None and output.failed is not None:
        raise Refused(f"{directory}: the application's output could not be written: "
                      f"{type(output.failed).__name__}: {output.failed}")
    # An application that dies of a signal the recorder does not send died by itself, whenever that was: one
    # that is writing its core when the recorder comes to stop it still ends by the signal that began it.
    if process is None:
        end = "the application was not started"
    elif status is None:
        end = "the application could not be ended"
    elif killed and not (status < 0 and -status not in (signal.SIGINT, signal.SIGKILL)):
        end = "stopped by the recorder"
    elif status < 0:
        end = "signal " + signal.Signals(-status).name
    else:
        end = f"status {status}"
    after = tree(game)
    removed_by_the_session = {step["name"] for step, entry in zip(session["steps"], outcomes)
                              if step["kind"] == "remove" and entry["outcome"] == "done"}

    def inside(listing, state_directory):
        """The part of a listing of the game that is the state directory's, by its names there, or the rest."""
        prefix = "_hockeymon/"
        if state_directory:
            return {name[len(prefix):]: value for name, value in listing.items() if name.startswith(prefix)}
        return {name: value for name, value in listing.items()
                if name != "_hockeymon" and not name.startswith(prefix) and name not in removed_by_the_session}

    recording = {
        "format": 3,
        "session": {key: session[key] for key in ("name", "sha256", "description")},
        "lines": session["lines"],
        "host": socket.gethostname().split(".")[0],
        "started": started.strftime("%Y-%m-%dT%H:%M:%SZ"),
        "cli": {"path": str(cli), "sha256": digest(cli)},
        "arguments": arguments if process is not None else [str(cli)],
        "environment": environment,
        "roots": {name: str(where) for name, where in roots.items()} | {"work": str(work)},
        # What the recording was given from outside the work directory, which it only reads.
        "seeds": {"state": str(state), "chapters": [str(chapter) for chapter in chapters],
                  "models": str(models) if models else None, "engines": str(engines) if engines else None},
        "per_run": {name: values[name] for name in ("windows", "port") if values[name]},
        "window_ids": {name: str(number) for name, number in windows.ids.items()},
        "process": process.pid if process is not None else None,
        "steps": outcomes,
        "end": end,
        "told": Told.signal,
        # Whether the kernel handed this recorder the orphans of what it started: without them it ends none.
        "orphans_adopted": adopted,
        # What the run did to the game's state, by the state directory's own names.
        "game": changes(inside(before, True), inside(after, True)),
        # What it did beside the state: to the chapters' links and to anything else in the game's directory,
        # but for the links the session itself removed.
        "beside": changes(inside(before, False), inside(after, False)),
        "output": sorted(tree(roots["output"])),
        # What it left where nothing is expected: in its home, its settings, cache and runtime directories, and
        # processes that the recorder had to end after an application that ended by itself.
        "left": {"home": two_levels(name for name in tree(roots["home"]) if given_home is None or name not in given_home),
                 "settings": left_in(roots["config"]), "cache": left_in(roots["cache"]),
                 "runtime": left_in(roots["runtime"]), "processes": left + orphans},
        # What changed in what the run was given, which a run only reads.
        "fixture": changes(fixture, fixture_listing(state, chapters, models, engines)),
    }
    (directory / RECORDING).write_text(json.dumps(recording, indent=2) + "\n")
    return recording


def prepare_work(work):
    """A work directory is one this tool made: it holds the games the recorder writes into."""
    work = Path(work)
    if work.exists():
        if not (work / MARKER).is_file() and any(work.iterdir()):
            raise Refused(f"{work} is not empty and was not made by this tool")
    work.mkdir(parents=True, exist_ok=True)
    (work / MARKER).write_text("scripts/session_comparison.py keeps its private game and directories here.\n")
    return work.resolve()


RAN = ("matched", "sent", "done", "ended")


def complete(recording):
    """Whether a recording's session ran to its end: every step done, and the application ended by itself.

    An application that a signal ended did not end by itself, unless the session sent that signal. A step
    with an outcome that is not one of the four a step that ran has did not run, whatever it says. A run that
    changed the fixture it was given is not one to compare.
    """
    end = recording["end"]
    sent = {"signal SIG" + step["step"].split()[1] for step in recording["steps"] if step["step"].startswith("signal ")}
    return ((end.startswith("status ") or end in sent) and all(step["outcome"] in RAN for step in recording["steps"])
            and not recording.get("fixture"))


# --- The normal form ------------------------------------------------------------------------------------------------

RULE_KEYS = ("when", "found_by_a_wait", "ended_by_the_session", "keep", "measured", "varies", "counted", "position",
             "within_ns", "derived", "lands", "json", "graph", "lane", "from", "until", "past", "adjacent_in_any_order", "why")
LINE_KEYS = ("match", "keep", "lane", "from", "until", "past", "adjacent_in_any_order", "why")
FAILURE_KEYS = ("name", "since", "end", "step", "outcome", "after", "never_after", "why")
RECORDS = "records"
# A line that begins as a record does and is not one: a name in another case, punctuation glued to it, or
# blanks, a carriage return or an escape sequence before it. Such a line is no record the table can name.
RECORD_LIKE = re.compile(r"^(?:\s|\x1b\[[0-9;?]*[ -/]*[@-~])*((?i:HSTREAM_)[A-Za-z0-9_]*)")
ESCAPES = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
# What may be taken out of a line or a record because of what it is: a value of one of these kinds cannot be
# the same in two runs, or is no behaviour of the application's. Each is told by its form, and a value that
# has not that form stays.
KINDS = {
    # How long something took, in milliseconds.
    "duration": r"\d+(?:\.\d+)?",
    # The time of day.
    "time": r"\d\d:\d\d:\d\d\.\d{3}",
    # A day and the time of day, to the second.
    "date": r"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d",
    # A process's number.
    "pid": r"\d+",
    # A place in the source: the function and the line that print. A cut moves them, and a comparison that
    # held them would fail every cut. What is printed there is compared. The function is what `__func__` gives:
    # a name, a destructor's, or an operator's, which is what a lambda's body is.
    "source": r"(?:~?\w+|operator(?: \w+|[^\w\s]{1,3})):\d+",
    # The directory the application makes for a run's diagnostics: the time, the program and a random word.
    "run": r"run-\d+-[a-z][a-z0-9-]*-[A-Za-z0-9]{6}",
}


def whole_line(pattern):
    """Whether a pattern is written for a whole line: it begins with `^` and ends with a `$` that is no escaped one."""
    return pattern.startswith("^") and re.search(r"(?<!\\)(?:\\\\)*\$$", pattern) is not None


def found_in(rule, expression, line):
    """What a rule's expression finds in a line: anywhere for a rule that keeps, the whole line for one that drops."""
    return expression.fullmatch(line) if rule.get("whole") else expression.search(line)


class Table:
    """The table: which records and plain lines are kept, what is taken out of each and why, and which lane it is in."""

    def __init__(self, document, where="the table"):
        if not isinstance(document, dict):
            raise Refused(f"{where}: a table is a mapping of records, lines and known failures")
        only(document, ("records", "lines", "known_failures"), where)
        self.records = {}
        for name, entry in (document.get("records") or {}).items():
            if not RECORD.fullmatch(name):
                raise Refused(f"{where}: {name} is not a record's name")
            rules = entry if isinstance(entry, list) else [entry]
            self.records[name] = [self._rule(rule, f"{where}: {name}", name) for rule in rules]
            if any(not rule["conditional"] for rule in self.records[name][:-1]):
                raise Refused(f"{where}: {name}: only the last rule may go without a condition")
        self.lines = []
        for number, entry in enumerate(document.get("lines") or [], 1):
            self.lines.append(self._line(entry, f"{where}: line rule {number}"))
        self.failures = [self._failure(entry, f"{where}: known failure {number}")
                         for number, entry in enumerate(document.get("known_failures") or [], 1)]

    @staticmethod
    def _bounds(rule, read, where):
        """A rule's lane, and the records of the others that a record of the lane stays between."""
        read["lane"] = rule.get("lane")
        read["adjacent"] = rule.get("adjacent_in_any_order", False)
        if not isinstance(read["adjacent"], bool):
            raise Refused(f"{where}: adjacent_in_any_order is true or false")
        bounds = [key for key in ("from", "until", "past") if key in rule]
        if read["lane"] is None:
            if bounds:
                raise Refused(f"{where}: `{bounds[0]}` is a lane's bound, and the rule names no lane")
            return
        if not isinstance(read["lane"], str) or not read["lane"]:
            raise Refused(f"{where}: a lane has a name")
        if ("until" in rule) == ("past" in rule):
            raise Refused(f"{where}: a lane says the record it comes before, `until`, or the one it may follow, `past`")
        if "from" not in rule:
            raise Refused(f"{where}: a lane says the record it comes after, `from`")
        if read["adjacent"]:
            raise Refused(f"{where}: a rule names a lane or says adjacent_in_any_order, not both")
        for key in ("from", "until", "past"):
            if key in rule and not isinstance(rule[key], str):
                raise Refused(f"{where}: `{key}` is a pattern")
            read[key] = compiled(rule[key], f"{where}: {key}") if key in rule else None

    def _rule(self, rule, where, name):
        if not isinstance(rule, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(rule, RULE_KEYS, where)
        if not isinstance(rule.get("keep"), bool):
            raise Refused(f"{where}: a rule says `keep: true` or `keep: false`")
        read = {"keep": rule["keep"], "name": name, "takes_out": []}
        if "when" in rule:
            read["when"] = compiled(rule["when"], f"{where}: when")
        for condition in ("found_by_a_wait", "ended_by_the_session"):
            if rule.get(condition, True) is not True:
                raise Refused(f"{where}: {condition} is true or absent")
            read[condition] = bool(rule.get(condition))
        read["conditional"] = "when" in rule or read["found_by_a_wait"] or read["ended_by_the_session"]
        measured = rule.get("measured", {})
        if not isinstance(measured, dict) or not all(kind in KINDS for kind in measured.values()):
            raise Refused(f"{where}: measured maps a field to its kind, one of {', '.join(KINDS)}")
        read["measured"] = {field: re.compile(KINDS[kind]) for field, kind in measured.items()}
        for kind in ("varies", "counted"):
            fields = rule.get(kind, [])
            if not isinstance(fields, list) or not all(isinstance(field, str) for field in fields):
                raise Refused(f"{where}: {kind} is a list of field names")
            read[kind] = fields
        read["position"] = rule.get("position")
        read["within_ns"] = rule.get("within_ns")
        read["derived"] = rule.get("derived", {})
        if (read["position"] is None) != (read["within_ns"] is None) or (read["derived"] and read["position"] is None):
            raise Refused(f"{where}: a position has `position`, the field, and `within_ns`, how far past where the run "
                          "last landed it may be; `derived` names fields that follow from it")
        if read["position"] is not None and (not isinstance(read["position"], str) or not isinstance(read["within_ns"], int)):
            raise Refused(f"{where}: position is a field's name and within_ns a number of nanoseconds")
        for field, how in (read["derived"].items() if isinstance(read["derived"], dict) else [(None, None)]):
            if not (isinstance(how, list) and len(how) == 3 and how[0] in ("difference", "ratio")):
                raise Refused(f"{where}: derived maps a field to [difference or ratio, a field, a field]")
        read["lands"] = rule.get("lands")
        if read["lands"] is not None and not isinstance(read["lands"], str):
            raise Refused(f"{where}: lands is a field's name")
        read["json"] = bool(rule.get("json"))
        read["graph"] = bool(rule.get("graph"))
        if read["graph"] and not read["json"]:
            raise Refused(f"{where}: a graph is a JSON record")
        taken = bool(read["measured"] or read["varies"] or read["counted"] or read["position"])
        if read["json"] and (taken or read["lands"]):
            raise Refused(f"{where}: a JSON record is compared by value, with nothing taken out")
        self._bounds(rule, read, where)
        needs_reason = (not rule["keep"] or taken or read["lane"] is not None or read["adjacent"] or read["graph"]
                        or read["found_by_a_wait"] or read["ended_by_the_session"] or read["lands"])
        if needs_reason and not rule.get("why"):
            raise Refused(f"{where}: a rule that drops, takes a field out, names a lane or holds for some "
                          "recordings only says why")
        if not rule["keep"]:
            if taken or read["json"] or read["lane"] is not None or read["adjacent"] or read["lands"]:
                raise Refused(f"{where}: a dropped record has nothing else to say")
            if "when" not in rule:
                # Another form of the record is not dropped with it: a form no rule is for is not classified.
                raise Refused(f"{where}: a rule that drops says in `when` which form of the record it drops")
            if not whole_line(rule["when"]):
                raise Refused(f"{where}: a rule that drops says the whole record it drops, from `^` to `$`")
        # A rule that drops is for the lines it was written for: it has to match a line from its first sign to
        # its last, and a line that only begins or ends like them is not dropped.
        read["whole"] = not rule["keep"]
        read["id"] = (name + (f" when {rule['when']}" if "when" in rule else "")
                      + (" found by a wait" if read["found_by_a_wait"] else "")
                      + (" ended by the session" if read["ended_by_the_session"] else ""))
        return read

    def _line(self, entry, where):
        if not isinstance(entry, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(entry, LINE_KEYS, where)
        if not isinstance(entry.get("match"), str) or not entry.get("why"):
            raise Refused(f"{where}: a line rule has a pattern, `match`, and says why the line is kept or dropped")
        if not isinstance(entry.get("keep", True), bool):
            raise Refused(f"{where}: keep is true or false")
        # `{kind}` in a pattern is a value of that kind, which is taken out of the line. Nothing else is.
        compiled, taken = line_pattern(entry["match"], where)
        read = {"match": compiled, "takes_out": taken, "measured": {}, "varies": [], "counted": [], "position": None,
                "derived": {}, "lands": None, "keep": entry.get("keep", True), "json": False, "graph": False,
                "found_by_a_wait": False, "ended_by_the_session": False, "id": "line " + entry["match"]}
        self._bounds(entry, read, where)
        if not read["keep"] and (read["lane"] is not None or read["adjacent"]):
            raise Refused(f"{where}: a dropped line has nothing else to say")
        if not read["keep"] and not whole_line(entry["match"]):
            raise Refused(f"{where}: a rule that drops says the whole line it drops, from `^` to `$`")
        read["whole"] = not read["keep"]
        return read

    def _failure(self, entry, where):
        if not isinstance(entry, dict):
            raise Refused(f"{where}: a known failure is a mapping")
        only(entry, FAILURE_KEYS, where)
        for key in ("name", "since", "end", "step", "outcome", "why"):
            if not isinstance(entry.get(key), str) or not entry[key]:
                raise Refused(f"{where}: a known failure says its {key}")
        after = entry.get("after", [])
        if not isinstance(after, list) or not all(isinstance(pattern, str) for pattern in after):
            raise Refused(f"{where}: after is a list of patterns")
        return {"name": entry["name"], "since": entry["since"], "end": entry["end"],
                "step": compiled(entry["step"], f"{where}: step"), "outcome": entry["outcome"],
                "after": [compiled(pattern, f"{where}: after") for pattern in after],
                "never_after": compiled(entry["never_after"], f"{where}: never_after") if entry.get("never_after") else None}

    def with_lines(self, entries, where):
        """This table with a session's own line rules behind its own.

        A session's rule keeps, whole, a line that no rule of the table matches, and does nothing else: a
        recording whose rules say more is refused, as the session file would be.
        """
        copy = Table.__new__(Table)
        copy.records = self.records
        copy.failures = self.failures
        own = [self._line(entry, where) for entry in session_lines(entries, where)]
        for rule in own:
            rule["session"] = True
        copy.lines = self.lines + own
        return copy

    def lanes(self):
        """The rules that name a lane, in the table's order."""
        rules = [rule for rules in self.records.values() for rule in rules] + self.lines
        return [rule for rule in rules if rule["lane"] is not None]

    def known_failure(self, recording, form):
        """The name of the known failure a recording that did not run to its end shows, or None.

        A known failure is told by how the recording ended, by the step it stopped at and what came of it,
        and by the records its output holds: each pattern of `after` in turn, each after the one before, and
        no record of `never_after` behind the first of them.
        """
        failed = next((step for step in recording["steps"] if step["outcome"] not in RAN), None)
        records = form.sections.get(RECORDS, [])
        for failure in self.failures:
            if recording["end"] != failure["end"] or failed is None:
                continue
            if not failure["step"].search(failed["step"]) or failed["outcome"] != failure["outcome"]:
                continue
            # The last place the first pattern matches: the failure belongs to the last such step of the run.
            first = max((index for index, record in enumerate(records) if failure["after"] and failure["after"][0].search(record)),
                        default=None)
            if failure["after"] and first is None:
                continue
            at = first if first is not None else -1
            for pattern in failure["after"][1:]:
                at = next((index for index in range(at + 1, len(records)) if pattern.search(records[index])), None)
                if at is None:
                    break
            if at is None:
                continue
            if failure["never_after"] and first is not None and any(failure["never_after"].search(record) for record in records[first:]):
                continue
            return f"{failure['name']} (since {failure['since']})"
        return None


# The longest table this tool reads, seven times the repository's, and how deep one nests at most, twice the
# repository's.
TABLE_BYTES = 1 << 18
TABLE_DEPTH = 12


def load_table(path=TABLE):
    """The table a file holds. A file that cannot be read, is not YAML or is not a table is refused in one line.

    The table is the repository's, and is read with YAML's safe loader. It uses no anchor and no alias, which
    is what lets a short file ask a loader for more memory than a machine has, and it has a longest length and
    a deepest nesting, which is what bounds the time a parser takes over it.
    """
    try:
        content = Path(path).read_bytes()
    except OSError as error:
        raise Refused(f"{path}: the table cannot be read: {error}") from None
    if len(content) > TABLE_BYTES:
        raise Refused(f"{path}: a table is at most {TABLE_BYTES} bytes, and this is {len(content)}")
    try:
        content = content.decode("utf-8")
        depth = 0
        for event in yaml.parse(content, Loader=yaml.SafeLoader):
            if isinstance(event, yaml.AliasEvent) or getattr(event, "anchor", None):
                raise Refused(f"{path}: line {event.start_mark.line + 1}: a table uses no anchor and no alias")
            if isinstance(event, (yaml.SequenceStartEvent, yaml.MappingStartEvent)):
                depth += 1
                if depth > TABLE_DEPTH:
                    raise Refused(f"{path}: line {event.start_mark.line + 1}: a table nests at most {TABLE_DEPTH} deep")
            elif isinstance(event, (yaml.SequenceEndEvent, yaml.MappingEndEvent)):
                depth -= 1
        document = yaml.safe_load(content)
    except (UnicodeDecodeError, yaml.YAMLError, RecursionError) as error:
        raise Refused(f"{path}: the table is not YAML: {clipped(' '.join(str(error).split()), 300)}") from None
    try:
        return Table(document, str(path))
    except (AttributeError, IndexError, KeyError, TypeError, ValueError, re.error) as error:
        # What `Table` checks it refuses in words. A file of another shape altogether fails where it is read.
        raise Refused(f"{path}: this is not a table: {type(error).__name__}: {clipped(' '.join(str(error).split()), 300)}") from None


def field_values(text):
    """The `name=value` fields of a record's text."""
    return dict(re.findall(r"(?<![^ \t])([A-Za-z_][\w-]*)=([^ \t]*)", text))


def with_field(text, field, value):
    """`text` with the value of one `field=value` replaced."""
    return re.sub(rf"((?<![^ \t]){re.escape(field)}=)[^ \t]*", lambda found: found.group(1) + value, text)


def graph_lines(head, value):
    """The pipeline inspector's graph as lines: the answer without its graph, each element, each link.

    Elements and links are in one order whatever order the answer listed them in. An element is named by its
    place in the pipeline. Inside a camera's `uridecodebin`, an element that GStreamer named for its factory and
    a counter reads `factory#`: GStreamer plugs those in on the cameras' threads, which share the counter.
    """
    nodes = {node.get("id"): node for node in value["nodes"] if isinstance(node, dict)}

    def name(node):
        text, factory = str(node.get("name", "")), str(node.get("factory", ""))
        above = nodes.get(node.get("parentId"))
        while above is not None:
            if above.get("factory") == "uridecodebin":
                return factory + "#" if factory and re.fullmatch(re.escape(factory) + r"\d+", text) else text
            above = nodes.get(above.get("parentId"))
        return text

    def place(identifier):
        node, names = nodes.get(identifier), []
        if node is None:
            return str(identifier)
        while node is not None and len(names) < 64:
            names.append(name(node))
            node = nodes.get(node.get("parentId"))
        return "/".join(reversed(names))

    def shown(member):
        return member if isinstance(member, str) else json.dumps(member)

    edges = [edge for edge in value.get("edges", []) if isinstance(edge, dict)]
    rest = {key: member for key, member in value.items() if key not in ("nodes", "edges")}
    rest.update(elements=len(nodes), links=len(edges))
    elements = sorted(
        "  element " + place(identifier) + "".join(
            f" {key}={shown(node[key])}" for key in sorted(node) if key not in ("id", "path", "parentId", "name"))
        for identifier, node in nodes.items())
    links = sorted(f"  link {place(edge.get('source'))}:{edge.get('sourcePad')} -> "
                   f"{place(edge.get('sink'))}:{edge.get('sinkPad')}" for edge in edges)
    return [head + " " + json.dumps(rest, sort_keys=True, separators=(",", ":"))] + elements + links


class NormalForm:
    """What is compared of one recording: sections of lines. `sources` has each line's place in the output.

    `dropped` is what is not compared: the lines of the output that no rule keeps, those a rule drops among
    them, each with its numbers and the run's own names taken out, so that two runs' lines can be told apart
    from two different lines.
    """

    def __init__(self):
        self.sections = {}
        self.sources = {}
        self.unclassified = []
        self.used = set()
        # How many lines each rule took, kept or dropped.
        self.times = {}
        self.dropped = set()

    def add(self, section, text, source=None):
        self.sections.setdefault(section, []).append(text)
        self.sources.setdefault(section, []).append(source)

    def text(self):
        lines = []
        for section, members in self.sections.items():
            lines.append(section)
            lines.extend("  " + member for member in members)
        return "\n".join(lines) + "\n"

    def identity(self):
        return hashlib.sha256(self.text().encode()).hexdigest()


def in_order(entries, lanes):
    """The kept entries in the order they are compared in.

    An entry is (rule, lane, texts, line). One without a lane stays where it came. One with a lane may come
    anywhere inside its bounds: after the last record that matches the rule's `from` and before the next one
    that matches its `until`, or before or right after the next one that matches its `past`. It is put at that
    end of its bounds, behind the other lanes' entries by the lane's name, and with its own lane's in the order
    they came. One that comes outside its bounds stays where it came, as does one whose bounds never end.
    Then entries of a rule that says `adjacent_in_any_order` and come one right after the other are put in the
    order of their texts.
    """
    placed = []
    windows = {rule["id"]: {"open": False, "held": []} for rule in lanes}
    arrived = 0
    for entry in entries:
        rule = entry[0]
        if rule is not None and rule["lane"] is not None:
            window = windows[rule["id"]]
            if window["open"]:
                arrived += 1
                window["held"].append((entry[1], arrived, len(placed), entry))
            else:
                placed.append(entry)
            continue
        text = entry[2][0]
        behind = []
        if rule is not None and rule.get("session"):
            # A line a session's own rule keeps is compared where it came, and is no bound of a lane.
            placed.append(entry)
            continue
        for lane in lanes:
            window = windows[lane["id"]]
            if (lane["until"] or lane["past"]).search(text):
                held = [item[3] for item in sorted(window["held"], key=lambda item: item[:2])]
                (placed if lane["until"] else behind).extend(held)
                window["held"] = []
                window["open"] = False
            if lane["from"].search(text):
                window["open"] = True
        placed.append(entry)
        placed.extend(behind)
    # What is still held has bounds that did not end: it goes back where it came.
    left = sorted((item for window in windows.values() for item in window["held"]), key=lambda item: (item[2], item[1]))
    for _, _, position, entry in reversed(left):
        placed.insert(position, entry)
    ordered = []
    index = 0
    while index < len(placed):
        rule = placed[index][0]
        stop = index + 1
        if rule is not None and rule["adjacent"]:
            while stop < len(placed) and placed[stop][0] is rule:
                stop += 1
        ordered.extend(sorted(placed[index:stop], key=lambda entry: entry[2]) if stop - index > 1 else placed[index:stop])
        index = stop
    return ordered


def ended_by_the_session(recording):
    """Whether the session ends the run: its last step before the exit is the key or a signal that ends one.

    Such a run ends when the host comes to that step, so how much work it did until then is the host's. A run
    whose session only waits for its end did the work its command line asks for, and so did one whose last
    step is a command that ends nothing.
    """
    steps = [step["step"] for step in recording["steps"]]
    return len(steps) > 1 and steps[-1].startswith("exit ") and steps[-2] in ENDS_THE_RUN


def normal_form(recording, output, table):
    """The normal form of a recording: its recording.json as a dictionary and its output as text."""
    session = recording["session"]["name"]
    table = table.with_lines(recording.get("lines") or [], f"session {session}")
    form = NormalForm()
    # The longest directory first, so that a directory inside another keeps its own name.
    roots = sorted(((path, name) for name, path in recording.get("roots", {}).items() if path),
                   key=lambda item: -len(item[0]))
    values = sorted(((value, name) for name, value in recording.get("per_run", {}).items() if value),
                    key=lambda item: -len(item[0]))
    values += sorted(((value, "window " + name) for name, value in recording.get("window_ids", {}).items()),
                     key=lambda item: -len(item[0]))

    def placed(text):
        for path, name in roots:
            text = text.replace(path, "{" + name + "}")
        return text

    def named(text):
        for value, name in values:
            text = re.sub(rf"(?<![0-9A-Za-z]){re.escape(value)}(?![0-9A-Za-z])", "{" + name + "}", text)
        return text

    # The session, by what it is: its name, the command line it launched and what it set, as they were recorded.
    # A session file that says the same in other words is the same session.
    environment = recording.get("environment", {})
    form.add("session", session)
    form.add("session", "launched as the desktop launches" if "HSTREAM_UI_PARENT_PID" in environment else "launched from a command line")
    for argument in recording.get("arguments", [])[1:]:
        form.add("session", "argument " + named(placed(argument)))
    if recording.get("window_ids"):
        # The channels the session asked windows for. The windows' numbers are the run's own.
        form.add("session", "windows " + " ".join(recording["window_ids"]))
    for name in SESSION_ENVIRONMENT:
        if name in environment:
            form.add("session", f"environment {name}={environment[name]}")
    for rule in recording.get("lines") or []:
        form.add("session", f"line {rule.get('match')}")
    lines = [(number, part) for number, line in enumerate(output.split("\n"), 1) for part in line.split("\r")]
    by_number = {}
    for number, part in lines:
        by_number.setdefault(number, []).append(part)
    waited = set()
    for number, step in enumerate(recording["steps"], 1):
        form.add("steps", f"{number} {step['step']}: {step['outcome']}", step.get("line"))
        if step.get("line"):
            # The line a wait found is in the output, and the wait's pattern is found in it: a recording whose
            # two files do not agree is not one.
            found = re.fullmatch(r"wait /(.*)/ within [0-9.e+]+ s", step["step"], re.S)
            parts = by_number.get(step["line"])
            # The pattern is the recording's word, and a recording is a file a hand can change: it is held to
            # what a session's pattern is held to, and one that does not compile makes the file no recording.
            waited_for = compiled(found.group(1), f"the recording of {session}: step {number}") if found else None
            if found is None or parts is None or not any(waited_for.search(part) for part in parts):
                raise Refused(f"the recording of {session} names line {step['line']} of its output for step {number}, "
                              f"{step['step']}, and the output has no such line there")
            waited.add(step["line"])
    form.add("end", recording["end"])
    if recording.get("orphans_adopted") is False:
        form.add("end", "the recorder was not handed the orphans of what it started, and ended none")
    left = recording.get("left", {})
    if left.get("processes"):
        form.add("end", f"left {left['processes']} processes for the recorder to end")
    by_the_session = ended_by_the_session(recording)
    entries = []
    landed = 0

    def took(rule):
        form.used.add(rule["id"])
        form.times[rule["id"]] = form.times.get(rule["id"], 0) + 1

    def keep(rule, text, number, fields):
        nonlocal landed
        took(rule)
        for kind in ("measured", "varies", "counted"):
            for field in rule[kind]:
                form.used.add(f"{rule['id']} {kind} {field}")
        if rule["json"]:
            head, _, body = text.partition(" ")
            try:
                value = json.loads(body)
            except ValueError:
                texts = [head + " (not JSON) " + body]
            else:
                if rule["graph"] and isinstance(value, dict) and isinstance(value.get("nodes"), list):
                    texts = graph_lines(head, value)
                else:
                    texts = [head + " " + json.dumps(value, sort_keys=True, separators=(",", ":"))]
        else:
            for field, kind in rule["measured"].items():
                if field in fields and kind.fullmatch(fields[field]):
                    text = with_field(text, field, "*")
            for field in rule["varies"]:
                if field in fields:
                    text = with_field(text, field, "*")
            for field in rule["counted"]:
                # A count of nothing stays: it says that nothing was done.
                if re.fullmatch(r"\d+(?:\.\d+)?", fields.get(field, "")) and float(fields[field]) > 0:
                    text = with_field(text, field, "*")
            if rule["position"] is not None:
                text = positioned(rule, text, fields)
            if rule["lands"] is not None and fields.get(rule["lands"], "").isdigit():
                landed = int(fields[rule["lands"]])
            texts = [text]
        lane = rule["lane"]
        if lane is not None:
            lane = re.sub(r"\{(\w[\w-]*)\}", lambda match: fields.get(match.group(1), "?"), lane)
        entries.append((rule, lane, [named(placed(text)) for text in texts], number))

    def positioned(rule, text, fields):
        """A record that says where the run is: `*` for a position no further past the last landing than the
        rule allows, and for what follows from that position by the rule's arithmetic. Anything else stays."""
        field = rule["position"]
        if not fields.get(field, "").isdigit() or not 0 <= int(fields[field]) - landed <= rule["within_ns"]:
            return text
        text = with_field(text, field, "*")
        for name, (how, first, second) in rule["derived"].items():
            try:
                a, b, said = int(fields[first]), int(fields[second]), float(fields[name])
            except (KeyError, ValueError):
                continue
            if (how == "difference" and said == a - b) or (how == "ratio" and b and abs(said - a / b) <= 1e-6):
                text = with_field(text, name, "*")
        return text

    def aside(line):
        """A line that is not compared, kept aside without its numbers and the run's own names."""
        plain = re.sub(r"0x[0-9a-fA-F]+|(?<![0-9A-Za-z])[0-9a-fA-F]{8,}(?![0-9A-Za-z])", "#", named(placed(ESCAPES.sub("", line))))
        # A number is `#`, and so is a bar drawn of one sign.
        plain = " ".join(re.sub(r"[=-]{3,}", "#", re.sub(r"\d+", "#", plain)).split())
        if plain:
            form.dropped.add(plain)

    def unclassified(name, line, number):
        if name not in form.unclassified:
            form.unclassified.append(name)
        entries.append((None, None, [named(placed(line))], number))

    def applies(rule, line, number):
        return (("when" not in rule or found_in(rule, rule["when"], line))
                and (not rule["found_by_a_wait"] or number in waited)
                and (not rule["ended_by_the_session"] or by_the_session))

    for number, line in lines:
        match = RECORD.match(line)
        if match:
            name = match.group(1)
            fields = field_values(match.group(2) or "")
            rule = next((rule for rule in table.records.get(name, []) if applies(rule, line, number)), None)
            if rule is None:
                unclassified(name, line, number)
            elif rule["keep"]:
                keep(rule, line, number, fields)
            else:
                took(rule)
                aside(line)
            continue
        like = RECORD_LIKE.match(line)
        if like:
            unclassified(like.group(1), line, number)
            continue
        for rule in table.lines:
            found = found_in(rule, rule["match"], line)
            if found:
                if rule["keep"]:
                    # Of a kept line only the values of the kinds its pattern names are taken out.
                    spans = sorted(found.span(group) for group in rule["takes_out"])
                    kept = line
                    for begin, end in reversed(spans):
                        kept = kept[:begin] + "*" + kept[end:]
                    keep(rule, kept.rstrip(), number, {})
                else:
                    took(rule)
                    aside(line)
                break
        else:
            # No rule keeps the line: it is not compared. What it says, without its numbers, is kept aside.
            aside(line)
    for _, _, texts, number in in_order(entries, table.lanes()):
        for text in texts:
            form.add(RECORDS, text, number)
    # What a run did to the game and what it wrote are names, as they are: a name made from a hash of what the
    # application resolved is a result of the run.
    for line in recording.get("game", []):
        form.add("game", line)
    for line in recording.get("beside", []):
        form.add("game", line + " beside the state")
    for name in recording.get("output", []):
        form.add("output", name)
    for where in ("home", "settings", "cache", "runtime"):
        for name in two_levels(left.get(where, [])):
            form.add("left", f"{where} {name}")
    for line in recording.get("fixture", []):
        form.add("fixture", line)
    return form


UNFINISHED = "the recorder did not finish this recording"
# The formats of a recording this tool reads. The third is the recorder's as it is: the application has a home
# of its own, and what it left there, the seeds it was given and what changed in them are recorded.
FORMATS = (1, 2, 3)


# What a recording.json holds, as far as this tool reads it: each key with the kind of its value. A key that is
# not here is not read; one that a recorder of an earlier format did not write may be missing.
SHAPE = {
    "session": dict, "lines": list, "steps": list, "end": str, "arguments": list, "environment": dict, "roots": dict,
    "cli": dict, "per_run": dict, "window_ids": dict, "left": dict, "game": list, "beside": list, "output": list,
    "fixture": list, "seeds": dict, "host": str, "started": str,
}


def misshapen(recording):
    """What is wrong with the shape of what a recording.json holds, in words; nothing when it has a recording's.

    A recording is the recorder's own file, and a hand can edit it. What is read of it is held to its kind
    here, so that a file of another shape is said to be no recording, and is not read half.
    """
    def texts(values):
        return all(isinstance(value, str) for value in values)

    if not isinstance(recording, dict):
        return "it holds no mapping"
    for key, kind in SHAPE.items():
        if key in recording and not isinstance(recording[key], kind):
            return f"its {key} is not a {'mapping' if kind is dict else 'list' if kind is list else 'text'}"
    for key in ("session", "steps", "end"):
        if key not in recording:
            return f"it has no {key}"
    if not isinstance(recording.get("orphans_adopted", True), bool):
        return "its orphans_adopted is not true or false"
    session = recording["session"]
    if not isinstance(session.get("name"), str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}", session["name"]):
        return "its session has no name of a session"
    if not isinstance(session.get("description", ""), str):
        return "its session's description is not a text"
    for step in recording["steps"]:
        if not isinstance(step, dict) or not isinstance(step.get("step"), str) or not isinstance(step.get("outcome"), str) \
                or not isinstance(step.get("line", 0), int) or isinstance(step.get("line", 0), bool):
            return "a step of it is not a step with its outcome"
    for line in recording.get("lines", []):
        if not isinstance(line, dict) or not isinstance(line.get("match"), str) or not isinstance(line.get("why"), str):
            return "a line rule of it is not a pattern with its reason"
    for key in ("arguments", "game", "beside", "output", "fixture"):
        if not texts(recording.get(key, [])):
            return f"its {key} holds something that is not a text"
    for key in ("environment", "roots", "per_run", "window_ids"):
        if not texts(recording.get(key, {})) or not texts(recording.get(key, {}).values()):
            return f"its {key} holds something that is not a text"
    cli = recording.get("cli", {})
    if not texts(cli.values()) or ("cli" in recording and not {"path", "sha256"} <= set(cli)):
        return "its cli is not a path and a hash"
    for where, left in recording.get("left", {}).items():
        if not (isinstance(left, int) and not isinstance(left, bool)) and not (isinstance(left, list) and texts(left)):
            return f"what it says the run left in {clipped(str(where))} is not a list of names or a count"
    seeds = recording.get("seeds", {})
    if not all(value is None or isinstance(value, str) for name, value in seeds.items() if name != "chapters") \
            or not isinstance(seeds.get("chapters", []), list) or not texts(seeds.get("chapters", [])):
        return "its seeds are not paths"
    return None


def read_recording(directory):
    """A recording's recording.json, as a dictionary, and its output, as text.

    A directory with an output and no recording.json is a recording that its recorder did not finish: the
    recorder was killed outright. It is read as a recording that did not run to its end, of the session its
    directory is named for.
    """
    directory = Path(directory)
    try:
        output = (directory / OUTPUT).read_bytes().decode("utf-8", "replace")
        if not (directory / RECORDING).exists():
            return {"format": FORMATS[-1], "session": {"name": directory.parent.name, "sha256": "", "description": ""},
                    "lines": [], "steps": [], "end": UNFINISHED, "arguments": [], "environment": {}}, output
        recording = json.loads((directory / RECORDING).read_text())
    except (OSError, ValueError, RecursionError) as error:
        raise Refused(f"{directory} is not a recording: {clipped(' '.join(str(error).split()), 300)}") from None
    wrong = misshapen(recording)
    if wrong:
        raise Refused(f"{directory} is not a recording: {wrong}")
    if recording.get("format") not in FORMATS:
        raise Refused(f"{directory} is a recording of another format")
    return recording, output


def recordings_under(directory):
    """The recordings a directory is or holds, in the order of their names."""
    directory = Path(directory)

    def order(path):
        return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", str(path))]

    # A recording is told by its output: one whose recorder was killed has no recording.json.
    return sorted({path.parent for name in (RECORDING, OUTPUT) for path in directory.rglob(name)}, key=order)


# --- The comparison -------------------------------------------------------------------------------------------------


def differences(first, second, names=("base", "head"), limit=6):
    """Where two normal forms differ, as lines for a reader; empty when they are equal.

    Of each section that differs: the line before a difference, then what only one side has. Two neighbours
    that changed places are told as that, which is one difference and not two. A section's list is cut after
    `limit` differences, and what one side alone has at one place after `limit` lines. Where one side's session
    was cut short, the steps say where, the records show their first difference, and the other sections,
    which differ from there on as they must, are only named.
    """
    blocks = []
    cut_short = False
    for section in list(first.sections) + [name for name in second.sections if name not in first.sections]:
        ours, theirs = first.sections.get(section, []), second.sections.get(section, [])
        if ours == theirs:
            continue
        ours_at, theirs_at = first.sources.get(section, []), second.sources.get(section, [])

        def place(sources, index):
            return f" ({OUTPUT} line {sources[index]})" if index < len(sources) and sources[index] else ""

        lines = []
        blocks.append((section, lines))
        steps = [(mine.rpartition(": "), yours.rpartition(": ")) for mine, yours in zip(ours, theirs)]
        if section == "steps" and len(ours) == len(theirs) and all(mine[0] == yours[0] for mine, yours in steps):
            # One session on both sides: a step is told once, with what it came to on each, and the steps that
            # were not reached after it are counted.
            lines.append("steps:")
            unreached = 0
            for mine, yours in steps:
                if mine[2] == yours[2]:
                    continue
                if "not reached" in (mine[2], yours[2]):
                    unreached += 1
                else:
                    lines.append(f"  {mine[0]}: {mine[2]} in {names[0]}, {yours[2]} in {names[1]}")
            if unreached:
                cut_short = True
                lines.append(f"  and {unreached} of the steps after it not reached on one side")
            continue
        if len(ours) == len(theirs) == 1:
            lines.append(f"{section}: {ours[0]} in {names[0]}, {theirs[0]} in {names[1]}")
            continue
        lines.append(f"{section}: {len(ours)} in {names[0]}, {len(theirs)} in {names[1]}")
        # (kind, where in ours, its end, where in theirs, its end), with a pair that changed places as one entry.
        found = []
        start = 0
        while True:
            at = next((index for index in range(start, min(len(ours), len(theirs))) if ours[index] != theirs[index]),
                      None)
            if at is None or len(ours[at:at + 2]) < 2 or ours[at:at + 2] != theirs[at:at + 2][::-1]:
                break
            found.append(("swapped", at, at + 2, at, at + 2))
            start = at + 2
        matcher = difflib.SequenceMatcher(None, ours[start:], theirs[start:], autojunk=False)
        found += [(kind, a + start, b + start, c + start, d + start)
                  for kind, a, b, c, d in matcher.get_opcodes() if kind != "equal"]
        for told, (kind, a, b, c, d) in enumerate(found):
            if told == (1 if cut_short else limit):
                lines.append("  and more")
                break
            lines.append(f"  after: {ours[a - 1]}" if a else "  at the start")
            if kind == "swapped":
                lines.append("    these two come in the other order:")
                lines.append(f"    {names[0]}: {ours[a]}{place(ours_at, a)}")
                lines.append(f"    {names[0]}: {ours[a + 1]}{place(ours_at, a + 1)}")
                continue
            for name, members, sources, begin, end in ((names[0], ours, ours_at, a, b), (names[1], theirs, theirs_at, c, d)):
                for index in range(begin, min(end, begin + limit)):
                    lines.append(f"    only {name}: {members[index]}{place(sources, index)}")
                if end - begin > limit:
                    lines.append(f"    and {end - begin - limit} more only {name}")
    if cut_short:
        told = [lines for section, lines in blocks if section in ("steps", "end", RECORDS)]
        others = [section for section, _ in blocks if section not in ("steps", "end", RECORDS)]
        if others:
            told.append([f"and from there on: {', '.join(others)}"])
        return [line for lines in told for line in lines]
    return [line for _, lines in blocks for line in lines]


def stopped_at(recording):
    """How a recording that did not run to its session's end ended, in a line: its end and the step it stopped at."""
    failed = next((f"step {number} {step['step']}: {step['outcome']}" for number, step in enumerate(recording["steps"], 1)
                   if step["outcome"] not in RAN), None)
    return recording["end"] + (f"; {failed}" if failed else "")


def worse(status, other):
    """The exit status that says more: unreadable or unclassified, then different, then set aside, then equal."""
    order = (0, 3, 1, 2)
    return max(status, other, key=order.index)


def only_one_side(members, labels, limit=12):
    """The lines no rule keeps that every recording of one side prints and no recording of the other, for a reader.

    Such a line is not compared: no rule matches it, or a rule drops it. It is shown so that a line of the
    application's that changed or went is seen. At most `limit` lines of a side are shown, and the rest counted.
    Numbers, long runs of hexadecimal digits and the run's own names are taken out of a line first, so that the
    same line of two runs is one line. A line that only some recordings of a side print is not listed: the
    SDK's lines with a random name in them are such, and so is a line that comes and goes.
    """
    sides = {label: [form.dropped for side, _, _, form in members if side == label] for label in labels}
    lines = []
    for label, other in (labels, labels[::-1]):
        if not sides[label] or not sides[other]:
            continue
        always = set.intersection(*sides[label]) - set().union(*sides[other])
        for line in sorted(always)[:limit]:
            lines.append(f"only {label}: {line}")
        if len(always) > limit:
            lines.append(f"and {len(always) - limit} more only {label}")
    return lines


def compare(directories, table, write=print):
    """Compares the recordings under the directories, session by session. Returns the exit status.

    A recording that did not run to its session's end is not a recording to compare: it is named, with how it
    ended and where it parted from one that ran to its end, and set aside. One that shows a failure the table
    knows says so. A head's that shows none, and ended as no base recording did, is the head's own failure,
    and a difference. The others are compared with their session's first.

    The status is 0 when every recording ran to its end and all of a session's are equal; 3 when that holds
    but for recordings set aside; 1 when two recordings differ, a head failed in a way of its own, or a side
    has nothing that ran to its end; 2 when a recording cannot be read, holds what the table does not classify,
    or a session's recordings were made under more than one session file.
    """
    labels = ["base", "head"] if len(directories) == 2 else ["first"]
    sessions = {}
    for label, directory in zip(labels, directories):
        found = recordings_under(directory)
        if not found:
            raise Refused(f"{directory} holds no recording")
        for path in found:
            recording, output = read_recording(path)
            form = normal_form(recording, output, table)
            sessions.setdefault(recording["session"]["name"], []).append((label, path, recording, form))
    status = 0
    total = {"recordings": 0, "equal": 0, "different": 0, "aside": 0, "known": 0, "refused": 0}
    for name, members in sessions.items():
        total["recordings"] += len(members)
        # One session file and one recorder made every recording that is compared: a file that says something
        # else is another session, whatever it is named, and a recorder of another format gave its application
        # another home. A recording says which file by the file's hash; one that names none cannot be told to
        # be of this session at all. Only a recording its recorder did not finish has no file to name, and
        # that one is set aside.
        files = {}
        for label, _, recording, _ in members:
            if recording["end"] != UNFINISHED:
                named = recording["session"].get("sha256")
                named = named if isinstance(named, str) and re.fullmatch(r"[0-9a-f]{64}", named) else ""
                files.setdefault((named, recording.get("format")), []).append(label)
        if len(files) > 1 or any(not named for named, _ in files):
            status = worse(status, 2)
            total["refused"] += len(members)
            made = "; ".join((named[:12] if named else "no session file named") + f", format {format_} made "
                             + ", ".join(f"{labels_.count(label)} {label}" for label in labels if label in labels_)
                             for (named, format_), labels_ in sorted(files.items(), key=str))
            if len(files) > 1:
                write(f"session {name}: not compared: its recordings were made under {len(files)} session files or formats "
                      f"of the recorder ({made}). Record every side under one session file, with one recorder")
            else:
                write(f"session {name}: not compared: its recordings name no session file ({made}). A recording names the "
                      "session file it was made under by the file's hash")
            continue
        unclassified = sorted({record for member in members for record in member[3].unclassified})
        if unclassified:
            status = worse(status, 2)
            write(f"session {name}: the table does not classify {', '.join(unclassified)}")
        whole = [member for member in members if complete(member[2])]
        aside = [member for member in members if not complete(member[2])]
        total["aside"] += len(aside)

        def counted(group):
            return ", ".join(f"{sum(1 for member in group if member[0] == label)} {label}"
                             for label in labels if any(member[0] == label for member in members))

        if aside:
            status = worse(status, 3)
            sides = ", ".join(f"{sum(1 for member in aside if member[0] == label)} of "
                              f"{sum(1 for member in members if member[0] == label)} {label}"
                              for label in labels if any(member[0] == label for member in members))
            write(f"session {name}: set aside, did not run to the session's end: {sides}")
            seen = set()
            base_ways = {stopped_at(member[2]) for member in aside if member[0] == "base"}
            for label, path, recording, form in aside:
                way = stopped_at(recording)
                known = table.known_failure(recording, form)
                if known:
                    total["known"] += 1
                    way += f"; known: {known}"
                elif label == "head" and way not in base_ways:
                    # A head that stops where neither its base nor a known failure does failed in a way of its own.
                    way += "; no known failure, and no base recording ended this way"
                    status = worse(status, 1)
                else:
                    way += "; no known failure"
                if form.identity() in seen:
                    write(f"  {path}: {way}; as the one before")
                    continue
                seen.add(form.identity())
                write(f"  {path}: {way}")
                if whole:
                    names = (whole[0][0], label if label != whole[0][0] else "other")
                    for line in differences(whole[0][3], form, names):
                        write("    " + line)
        missing = [label for label in labels if not any(member[0] == label for member in whole)]
        if missing:
            # Nothing of that side ran to the end, so nothing of the session is compared: it is not equal.
            status = worse(status, 1)
            total["different"] += len(whole)
            for label in missing:
                if any(member[0] == label for member in members):
                    write(f"session {name}: no {label} recording ran to the session's end")
                else:
                    write(f"session {name}: recorded on one side only ({counted(members)})")
            continue
        reference = whole[0]
        unequal = [member for member in whole[1:] if member[3].identity() != reference[3].identity()]
        total["different"] += len(unequal)
        total["equal"] += len(whole) - len(unequal)
        if not unequal:
            write(f"session {name}: {len(whole)} recordings equal ({counted(whole)})")
        else:
            status = worse(status, 1)
            write(f"session {name}: {len(unequal)} of {len(whole)} recordings differ from {reference[1]} ({counted(whole)})")
            seen = set()
            for label, path, _, form in unequal:
                if form.identity() in seen:
                    write(f"  {path}: as the one before")
                    continue
                seen.add(form.identity())
                write(f"  {path}:")
                for line in differences(reference[3], form, (reference[0], label if label != reference[0] else "other")):
                    write("    " + line)
        if len(labels) == 2:
            dropped = only_one_side(whole, labels)
            if dropped:
                write(f"session {name}: lines that no rule keeps and only one side prints, which are not compared")
                for line in dropped:
                    write("  " + line)
    write(f"{total['recordings']} recordings of {len(sessions)} sessions: {total['equal']} ran to their end and are equal, "
          f"{total['different']} differ, {total['aside']} set aside"
          + (f", {total['known']} of them a known failure" if total["aside"] else "")
          + (f", {total['refused']} not compared" if total["refused"] else ""))
    return status


# --- A recording for the repository ---------------------------------------------------------------------------------

# What stands in a kept recording for a value that names one machine.
NO_DEVICE = "0123456789abcdef0123456789abcdef"
NO_GPU = "GPU-01234567-89ab-cdef-0123-456789abcdef"
NO_HARDWARE_ADDRESS = "02:00:00:00:00:00"
NO_NETWORK_ADDRESS = "192.0.2.1"
NO_SESSION_DIRECTORY = "/run/user/0"
KEPT_FORM = "normal.txt"
# A hardware address, written with colons or with dashes, and what stands for it.
HARDWARE_ADDRESSES = {
    separator: (rf"(?<![0-9A-Fa-f{separator}])(?:[0-9A-Fa-f]{{2}}{separator}){{5}}[0-9A-Fa-f]{{2}}(?![0-9A-Fa-f{separator}])",
                NO_HARDWARE_ADDRESS.replace(":", separator))
    for separator in (":", "-")
}


# A home directory by its form.
HOMES = r"/(?:home|Users)/[A-Za-z0-9_.-]+|/root(?![A-Za-z0-9_.-])"


def identifying(text, names=(), given=()):
    """What in a text names a machine or a person, as lines for a reader; empty when nothing does.

    A recording that is kept in the repository is public. This is the list it is held to, and it is a list of
    forms, not of everything that can name a machine:
      - 32 hexadecimal digits, which is how a GPU, a machine and a disk are named;
      - an identifier in a UUID's dashed form, bare or as a GPU's or a MIG device's (`GPU-`, `MIG-`), unless it
        is one of `given`, which a session gives its application itself;
      - a hardware address, with colons or with dashes;
      - a network address: IPv4 that is not loopback, the unspecified one or the documentation's; IPv6 in its
        full form, or shortened with `::` and not loopback;
      - a PCI address with its domain, of four digits or of NVML's eight;
      - a home directory: `/home/NAME`, `/Users/NAME`, `/root`;
      - a path under `/var/tmp`, and a session's directory `/run/user/NUMBER`;
      - a mail address, and a password in a URL;
      - each of `names`, an account's or a host's, where it stands as a word.
    A serial number, a disk's WWN, a monitor's name, a kernel's or a driver's version string, a name written
    in another case and another machine's name have no form here, and pass. So does a PCI address without its
    domain (`01:00.0`), which has the form of a time, and one of `names` that is joined to another word by a
    dash or followed by a digit, as a host's name is in `rocky-2` and `rocky9`: the names are short words, and
    `rink-mini-map` holds one of them.
    """
    found = set()
    for value in re.findall(r"(?<![0-9a-fA-F])[0-9a-fA-F]{32}(?![0-9a-fA-F])", text):
        if value != NO_DEVICE:
            found.add(f"a device's identifier, {value}")
    for value in re.findall(rf"(?<![0-9A-Za-z-])(?:MIG-GPU-|GPU-|MIG-)?{UUID}(?![0-9A-Za-z-])", text):
        if value != NO_GPU and value not in given:
            found.add(f"{'a GPU' if value.startswith(('GPU-', 'MIG-')) else 'a machine'}'s identifier, {value}")
    for pattern, nobody in HARDWARE_ADDRESSES.values():
        for value in re.findall(pattern, text):
            if value != nobody:
                found.add(f"a hardware address, {value}")
    for value in re.findall(r"(?<![0-9.])(?:\d{1,3}\.){3}\d{1,3}(?![0-9.])", text):
        if value not in ("0.0.0.0", NO_NETWORK_ADDRESS) and not value.startswith("127."):
            found.add(f"a network address, {value}")
    group = r"[0-9A-Fa-f]{1,4}"
    for value in re.findall(rf"(?<![0-9A-Za-z:.])(?:(?:{group}:){{7}}{group}|(?:{group}(?::{group}){{0,5}})?::(?:{group}(?::{group}){{0,5}})?)"
                            r"(?![0-9A-Za-z:])", text):
        # A scope of C++ has letters only; the loopback and the unspecified address name no machine.
        if value not in ("::", "::1") and re.search(r"\d", value):
            found.add(f"a network address, {value}")
    for value in re.findall(r"(?<![0-9A-Fa-f:.])(?:[0-9A-Fa-f]{4}){1,2}:[0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}\.[0-7](?![0-9A-Fa-f])", text):
        found.add(f"a PCI address, {value}")
    for value in re.findall(HOMES, text):
        if value != "/home/user":
            found.add(f"a home directory, {value}")
    for value in re.findall(r"/var/tmp/[A-Za-z0-9_.-]+", text):
        found.add(f"a path under /var/tmp, {value}")
    for value in re.findall(r"/run/user/\d+", text):
        if value != NO_SESSION_DIRECTORY:
            found.add(f"a session's directory, {value}")
    for value in re.findall(r"(?<![A-Za-z0-9._%+-])[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+(?![A-Za-z0-9-])", text):
        found.add(f"a mail address, {value}")
    for value in re.findall(r"[A-Za-z][A-Za-z0-9+.-]*://[^/\s:@]*:[^/\s@]+@", text):
        found.add(f"a password in a URL, {value.split('://')[0]}://...")
    for name in names:
        if name and re.search(rf"(?<![A-Za-z0-9-]){re.escape(name)}(?![A-Za-z0-9-])", text):
            found.add(f"the name {name}")
    return sorted(found)


def neutralizer(recording, names=True):
    """What takes the names of a recording's machine and person out of a text: a function of the text.

    The directories the recorder made, the build's own and the seeds' are replaced by short names, the same
    wherever they stand, so that the directories a recording names are still the ones its output names. The
    application's home and, with `names`, the account's name, the host's name, the session's directory, the
    GPU's identifier and a hardware address are replaced by values that name nobody. What else `identifying`
    finds is not replaced: such a recording is refused, and whoever keeps it decides what the value is.
    """
    environment = recording.get("environment", {})
    roots = recording.get("roots", {})
    paths = {}
    built = re.match(r"(.*/[0-9a-f]{32})/(?:execroot|external)/", recording["cli"]["path"])
    paths[built.group(1) if built else str(Path(recording["cli"]["path"]).parent)] = "/build"
    if roots.get("work"):
        paths[roots["work"]] = "/work"
    for name, where in roots.items():
        if name not in ("work", "home") and where and not where.startswith(roots.get("work", "\0") + "/"):
            paths[where] = "/" + name
    if recording.get("format", 1) < 3:
        # The recorders before the third named the tool's own two files where they lay. The third gives the
        # application copies of them inside the work directory.
        for name in ("HSTREAM_USER_CONFIG_SNAPSHOT", "ALSA_CONFIG_PATH"):
            if environment.get(name):
                paths.setdefault(str(Path(environment[name]).parent), "/scripts" + ("/sessions" if name == "ALSA_CONFIG_PATH" else ""))
    # The application's home: the caller's with the recorders before the third, one of its own since. Either is
    # the home of nobody in a kept recording.
    home = environment.get("HOME") or roots.get("home")
    if home:
        paths[home] = "/home/user"
    seeds = recording.get("seeds") or {}
    for name in ("state", "models", "engines"):
        if seeds.get(name):
            paths.setdefault(seeds[name], "/given/" + name)
    for chapter in seeds.get("chapters") or []:
        paths.setdefault(str(Path(chapter).parent), "/given/chapters")
    words = {name: "user" for name in (environment.get("USER"), environment.get("LOGNAME")) if name and name != "user"}
    if recording.get("host") and recording["host"] != "host":
        words[recording["host"]] = "host"

    def neutral(text):
        # The longest directory first, so that a directory inside another is replaced whole.
        for where in sorted(paths, key=len, reverse=True):
            text = text.replace(where, paths[where])
        if not names:
            return text
        for name, instead in words.items():
            text = re.sub(rf"(?<![A-Za-z0-9-]){re.escape(name)}(?![A-Za-z0-9-])", instead, text)
        text = re.sub(r"\bgpu_uuid=[0-9a-fA-F]+", "gpu_uuid=" + NO_DEVICE, text)
        text = re.sub("GPU-" + UUID, NO_GPU, text)
        for pattern, nobody in HARDWARE_ADDRESSES.values():
            text = re.sub(pattern, nobody, text)
        text = re.sub(r"/run/user/\d+", NO_SESSION_DIRECTORY, text)
        return text

    return neutral


def for_the_repository(recording, output):
    """A recording with what names its machine and its person replaced: (recording, output as text)."""
    neutral = neutralizer(recording)
    kept = json.loads(neutral(json.dumps(recording)))
    if MARK in kept.get("environment", {}):
        # The recording's own mark is a process number and a time, and tells nothing of the application.
        kept["environment"][MARK] = "0.0"
    # What a run left is kept as it is compared, two levels deep: the names further down are their owner's.
    for where, names in kept.get("left", {}).items():
        if isinstance(names, list):
            kept["left"][where] = two_levels(names)
    return kept, neutral(output)


def named_here():
    """The account and the host this runs as and on, where they are names of their own and not a role's."""
    found = []
    try:
        found.append(pwd.getpwuid(os.getuid()).pw_name)
    except KeyError:
        pass
    found.append(socket.gethostname().split(".")[0])
    return [name for name in found if name and name not in ("user", "host", "localhost", "root", "nobody", "ubuntu", "build")]


def home_here():
    """The home directory of the account this runs as, where it is one of its own: a path with a name in it."""
    try:
        home = str(Path.home())
    except (KeyError, RuntimeError):
        return None
    return home if home.count("/") >= 2 and home != "/home/user" else None


def keep_recording(source, destination, table):
    """Keeps a recording for the repository: its two files rewritten, and its normal form beside them.

    A recording is kept only if nothing of `identifying` is left in it, and only if what is compared of it is
    what was compared of the original, with the same values replaced. A recording of this recorder that names
    a home other than the application's own is not kept at all: a home by its form, and the home of the account
    that keeps the recording by its path, wherever it lies.
    """
    source, destination = Path(source), Path(destination)
    if destination.exists():
        raise Refused(f"{destination} exists")
    recording, output = read_recording(source)
    if "cli" not in recording:
        raise Refused(f"{source} does not say which program it is a recording of, and is not kept")
    if recording.get("format", 1) >= 3:
        # The application had a home of its own, and what it was given of another is a seed, named by its path.
        # A home that is still named once the recording's own directories are, is one it was not given.
        placed = neutralizer(recording, names=False)(output + json.dumps(recording))
        homes = {value for value in re.findall(HOMES, placed) if value != "/home/user"}
        if home_here() and re.search(rf"{re.escape(home_here())}(?![A-Za-z0-9_.-])", placed):
            homes.add(home_here())
        if homes:
            raise Refused(f"{source} names a home that is not the application's own: {', '.join(sorted(homes))}. The recorder "
                          "gives the application a home in the work directory, and what the application reads of another "
                          "comes as a seed. A recording that names another home is not kept")
    kept, text = for_the_repository(recording, output)
    names = {name for name in (recording.get("host"), recording.get("environment", {}).get("USER"),
                               recording.get("environment", {}).get("LOGNAME")) if name not in (None, "user", "host")}
    names |= set(named_here())
    # An identifier the session itself gives its application, as the browser's run, names no machine.
    given = set(re.findall(UUID, " ".join(recording.get("arguments", []))))
    found = identifying(text, names, given) + identifying(json.dumps(kept), names, given)
    if found:
        raise Refused(f"{source} still names a machine or a person after the rewriting: {'; '.join(sorted(set(found)))}. "
                      "Add what it is to the tool's list before the recording is kept")
    form = normal_form(kept, text, table)
    if form.unclassified:
        raise Refused(f"{source}: the table does not classify {', '.join(form.unclassified)}")
    if form.text() != neutralizer(recording)(normal_form(recording, output, table).text()):
        raise Refused(f"{source}: the rewriting changes what is compared of the recording")
    destination.mkdir(parents=True)
    (destination / OUTPUT).write_text(text)
    (destination / RECORDING).write_text(json.dumps(kept, indent=2) + "\n")
    (destination / KEPT_FORM).write_text(form.text())
    return form


# --- The command line -----------------------------------------------------------------------------------------------


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--traceback", action="store_true",
                        help="print where the tool met an error it did not foresee, besides its one line")
    commands = parser.add_subparsers(dest="command", required=True)
    record = commands.add_parser("record", help="record a session")
    record.add_argument("--session", required=True, type=Path, action="append", help="a session file; may be repeated")
    record.add_argument("--cli", required=True, type=Path, help="the hstream-cli to record")
    record.add_argument("--state", required=True, type=Path, help="the saved game's _hockeymon directory")
    record.add_argument("--chapters", required=True, type=Path, nargs="+", help="the saved game's camera chapters")
    record.add_argument("--work", required=True, type=Path, help="a directory for the private game and directories")
    record.add_argument("--out", required=True, type=Path, help="where the recordings go: OUT/SESSION/N")
    record.add_argument("--runs", type=int, default=1, help="recordings of each session (default 1)")
    record.add_argument("--tensorrt-cache", type=Path,
                        help="a TensorRT engine cache to seed the work directory's own from; it is only read")
    record.add_argument("--models", type=Path,
                        help="the directory of models the application finds as ~/.hstream/models; it is only read")
    record.add_argument("--grace-seconds", type=float, default=20.0,
                        help="what an application that has to be stopped is given after its interrupt")
    for name in ("normal", "compare"):
        command = commands.add_parser(name, help="print a recording's normal form" if name == "normal"
                                      else "compare the recordings under one directory or two")
        command.add_argument("recordings", type=Path, nargs=1 if name == "normal" else "+")
        command.add_argument("--table", type=Path, default=TABLE)
    commands.add_parser("schema", help="print what a session file may hold")
    keep = commands.add_parser("keep", help="keep a recording for the repository, without what names the machine")
    keep.add_argument("recording", type=Path)
    keep.add_argument("destination", type=Path)
    keep.add_argument("--table", type=Path, default=TABLE)
    args = parser.parse_args(arguments)
    try:
        if args.command == "schema":
            sys.stdout.write(schema())
            return 0
        if args.command == "record":
            if args.runs < 1:
                raise Refused("--runs is at least 1")
            sessions = [load_session(path) for path in args.session]
            try:
                cli = args.cli.resolve(strict=True)
                state = args.state.resolve(strict=True)
                chapters = [Path(os.path.abspath(chapter)) for chapter in args.chapters if chapter.resolve(strict=True)]
                seeds = [seed.resolve(strict=True) if seed else None for seed in (args.tensorrt_cache, args.models)]
            except (OSError, RuntimeError) as error:
                # A link that leads to itself is a path that is not there; Python before 3.13 says so with an
                # error of another kind.
                raise Refused(f"what a recording is given is not there: {error}") from None
            if (state / CLAIM).exists():
                raise Refused(f"{state} is claimed by a run")
            try:
                work = prepare_work(args.work)
            except (OSError, RuntimeError) as error:
                raise Refused(f"the work directory cannot be made: {error}") from None
            status = 0
            # A signal that tells the recorder to end is noted from here on: the recording that is running is
            # stopped and written, no other is begun, and the exit status names the signal.
            with listening():
                for session in sessions:
                    for _ in range(args.runs):
                        if Told.signal:
                            break
                        taken = [int(path.name) for path in (args.out / session["name"]).glob("*") if path.name.isdigit()]
                        directory = args.out / session["name"] / str(max(taken, default=0) + 1)
                        try:
                            recording = record_once(session, cli, work, directory, state, chapters,
                                                    seeds[0], args.grace_seconds, seeds[1])
                        except RuntimeError as error:
                            if "Symlink loop" not in str(error):
                                raise
                            raise Refused(f"{work} holds a link that leads to itself: {error}") from None
                        ran = complete(recording)
                        status = status if ran else 3
                        print(f"{directory}: {recording['end']}" + ("" if ran else "; the session did not run to its end"),
                              flush=True)
                        if recording["fixture"]:
                            # What a recording is given is only read. A run that changed it wrote where no run may.
                            raise Refused(f"{directory}: the run changed what it was given and only reads: "
                                          f"{', '.join(recording['fixture'])}. No further recording is made")
            if Told.signal:
                print(f"session_comparison: told to end by {Told.signal}", file=sys.stderr)
                return 128 + int(signal.Signals[Told.signal])
            return status
        table = load_table(args.table)
        if args.command == "keep":
            form = keep_recording(args.recording, args.destination, table)
            print(f"{args.destination}: {len(form.sections.get(RECORDS, []))} records kept")
            return 0
        if args.command == "normal":
            recording, output = read_recording(args.recordings[0])
            form = normal_form(recording, output, table)
            sys.stdout.write(form.text())
            if form.unclassified:
                print("the table does not classify " + ", ".join(form.unclassified), file=sys.stderr)
                return 2
            return 0
        if len(args.recordings) > 2:
            raise Refused("compare takes one directory of recordings or two")
        return compare(args.recordings, table)
    except (Refused, OSError) as refusal:
        # A file or a directory that cannot be read, made or written is said as a refusal is, wherever it is
        # met: no path a command line can name ends this tool in a traceback.
        said = " ".join(str(refusal).split())
        print("session_comparison: " + (said if len(said) <= 1000 else said[:1000] + "..."), file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("session_comparison: interrupted", file=sys.stderr)
        return 128 + int(signal.SIGINT)
    except Exception as error:  # pylint: disable=broad-except
        # What this tool did not foresee is an error of its own. It is said in one line too, with a status that
        # is no other outcome's, and where it was met is printed for whoever asks.
        if args.traceback:
            traceback.print_exc()
        said = " ".join(f"{type(error).__name__}: {error}".split())
        print("session_comparison: an error this tool did not foresee: " + (said if len(said) <= 1000 else said[:1000] + "...")
              + ("" if args.traceback else ". Run it with --traceback before the command to see where"), file=sys.stderr)
        return UNFORESEEN


if __name__ == "__main__":
    sys.exit(main())
