#!/usr/bin/env python3
"""The pause, property, tone and progress cases of the AMD lifecycle list, for the AMD launcher and for the one
application.

    AmdPauseCommandCases.py CLI [--one] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it, or, with `--one`, the one application
(`hstream-cli-one`), which plays that graph and is asked nothing. The cases are the lifecycle harness's
(AmdProgramLifecycleTest.py: `paused_*`, `archive_controls`, `stitched_only`'s pause, `runtime_controls`,
`progress_screen`), as functions of a program and its role, and three more of the application's pause key:
`key_pause`, the key and then the key that resumes; `key_pause_quit`, a stop behind the key; and
`key_pause_at_end`, the key between the ends of two branches of a run's sinks, in a run that plays to the
recording's own end.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR, ffprobe and ffmpeg, and PyYAML. Every case plays a private copy of the game. The model cache
is HSTREAM_AMD_TEST_MODEL_CACHE where that is set, so that a second run compiles nothing. With
HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.

amd_pause_commands_case_test plays every case against a stand-in program (AmdPauseCommandsStandIn.py): no GPU.
"""

from collections import namedtuple
from decimal import Decimal
from fractions import Fraction
import base64
import fcntl
import importlib.util
import json
import math
import os
from pathlib import Path
import pty
import queue
import re
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time


def lifecycle():
    """The lifecycle harness, whose helpers the cases share (AmdProgramLifecycleTest.py, beside this file)."""
    if not hasattr(lifecycle, "module"):
        spec = importlib.util.spec_from_file_location(
            "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
        lifecycle.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(lifecycle.module)
    return lifecycle.module


CASES = ["pause_quit", "pause_desktop_quit", "pause_sigint", "pause_long", "pause_four", "pause_twice",
         "pause_before_first",
         "pause_at_end", "key_pause", "key_pause_quit", "key_pause_at_end", "controls", "tone_typed",
         "tone_command",
         "drawing_command", "progress_records", "progress_screen"]

# How long a case waits where it waits: `quiet` is how long a paused run is watched for a pair it must not
# report; `long_stop` how long the process stands still in `pause_long`, which is longer than the baseline's
# operation timeout of 30 s; `settle` how long a pipeline that a key pauses is given to stand, and `key_quiet`
# how long it is then watched; `acknowledge` how long a run may take to acknowledge a pause, which is how long
# a desktop waits for it; `patience` how long a launch may take before it is killed and its case fails;
# `tail` how long before the recording's end a run starts that is to play to that end; `end_wait` how long
# such a run may take to end by itself after its keys before it is told to end, which fails its case;
# `tries` how many launches a line of `key_pause_at_end` is given for its keys to fall between two ends: a
# key is taken up to 40 ms after it is sent, and two ends can lie closer than that.
Pace = namedtuple("Pace", "quiet long_stop settle key_quiet acknowledge patience tail end_wait tries",
                  defaults=(1.5, 20.0, 10))
PACE = Pace(quiet=1.0, long_stop=32.0, settle=3.0, key_quiet=2.0, acknowledge=5.0, patience=600)

# What each program says where the answer is the launcher's own.
#   precision     the run's precision record, which tells the desktop that the tone controls are the stitcher's
#   no_property   a batch that names a property the element does not have
#   out_of_range  a value outside the property's range
#   corners       the scoreboard's corners sent as a command: the launcher refuses them, the application takes them
#   cropper_tone  what the stitcher's exposure reads after 0.4 was addressed to the cropper under a ten-bit
#                 stitch: the launcher applies it to the stitcher, the application to the cropper
#   at_launch     whether a command that is in the input when the run is launched is taken before the first
#                 pair: the launcher serves its commands before it reads a pair; the application reads its
#                 input once its graph plays, by when pairs can have come
#   settles       whether a pause is acknowledged once every pair the cameras gave has come out, as the
#                 launcher's is, or at once, with the pairs under way left in the graph, as the
#                 application's: they wait behind a paused output, and where Program's picture has no output
#                 they come out after the acknowledgment, and then none
#   key           what the key `p` gets: the launcher has no keys but `q`
#   typed_tone    the typed tone transaction, which the launcher does not have
#   notice        what `--progress-ui` says where stderr is no terminal
#   screen        how long the run on a terminal is, in seconds of the recording: the launcher's screen is
#                 fed a pair at a time; the application's has its rows from its first playback interval on,
#                 five seconds into the run, so its run is longer than one at the pace cameras are read at
#   panel         names only the progress screen's graph panel draws: the launcher's live elements, the
#                 application's configured stages
#   records       a playback record a pair, with the launcher's fields; the application prints one an interval,
#                 as a desktop's child, with the topology's generation after them
# The application's precision record is the configurator's: it counts the recordings it read and names their
# least depth, neither of which is nought. The launcher's line has a nought for both, and does not match.
PRECISION = re.compile(
    r"^HSTREAM_HIGH_BIT_DEPTH mode=[^ ]+ enabled=1 sources=[1-9]\d* unknown=\d+ "
    r"minimum-source-bit-depth=[1-9]\d*$")
REFUSED_COMMAND = "runtime command failed: unsupported or malformed AMD Program command\n"
ANSWERS = {
    "launcher": dict(
        precision="HSTREAM_HIGH_BIT_DEPTH mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0\n",
        no_property="runtime command failed: hmstitcher0 nothing",
        out_of_range="runtime command failed: hmstitcher0 exposure",
        corners="runtime command failed: playcropper0 scoreboard-perspective-polygon",
        cropper_tone=0.4, at_launch=True, settles=True, key=REFUSED_COMMAND, typed_tone=False,
        notice="--progress-ui could not take the terminal", screen="0.5",
        panel=("hmstitcher0", "dsplaytracker0", "playcropper0"), records="pair"),
    "one": dict(
        precision=lambda line: PRECISION.match(line.rstrip("\n")),
        no_property="runtime command failed: property is not live-mutable here: hmstitcher0.nothing\n",
        out_of_range="runtime command failed: value out of range for hmstitcher0.exposure=9\n",
        corners="runtime property playcropper0 scoreboard-perspective-polygon=1,1,9,1,9,5,1,5\n",
        cropper_tone=0.2, at_launch=False, settles=False, key=None, typed_tone=True,
        notice="--progress-ui requested, but stderr is not an interactive terminal", screen="12",
        panel=("streammux", "sink0:FAKE"), records="interval"),
}


class After:
    """A step's time: this many seconds after the step before it was taken, or after the launch."""

    def __init__(self, seconds):
        self.seconds = seconds


class More:
    """A step's time: this many frame records after the step before it was taken."""

    def __init__(self, frames):
        self.frames = frames


Run = namedtuple("Run", "code log taken left")

# What a launch that is read in step finds in its environment (play). Such a launch is a stand-in's: a twin
# asks for it with its context, and a case allows it for a launch whose steps a late command would miss.
IN_STEP = "STAND_IN_READ_IN_STEP"


def text_of(run):
    return "".join(line for _, line in run.log)


def play(args, env, steps=(), patience=300, first=None, in_step=False):
    """One launch, read to its end.

    `steps` are (when, act) pairs, each taken once, in the order given. `when` is a number of frame records
    the run has printed in all; More(n), that many since the step before; After(s), that many seconds after the
    step before; a text a line begins with, where one that ends in a newline is the whole line; or a function
    of a line that returns something true for it. A line answers one step. `act` is nothing, a text that is
    sent as a line, or a function of the process and of what `when` found, which may return such a text.
    `first` is written to the run's input before anything is read.

    `in_step` is for a stand-in's launch alone: the launch is told in its environment that it is read in step
    (IN_STEP), and behind each line the case has read, and behind what that line made it send, it is told how
    many of its lines have been read (`#read N`). A stand-in stands behind each line it says until it is read,
    so what a step's command finds of the run does not hang on how soon the case sends it. A program's launch
    is never read in step: it has the environment and the input it had.

    Returns the exit code; every line with the time it was read at; for each step taken the time, the lines
    read by then and the frame records among them; and the processes the launch left behind: it is started
    in a session of its own, and whatever is still in that session when it has ended is one. A run that
    outlives `patience` seconds is killed, and that fails. A launch ends with the test that made it
    (AmdProgramLifecycleTest.py, launched_apart).
    """
    if in_step:
        env = dict(env, **{IN_STEP: "1"})
    process = lifecycle().launched_apart(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()

    def say(text):
        try:
            process.stdin.write(text)
            process.stdin.flush()
        except (OSError, ValueError):
            # The run has ended and closed its input: the case fails on what it printed.
            pass

    if first:
        say(first)
    began = time.monotonic()
    log, taken, frames, pending = [], [], 0, list(steps)
    last, since = began, 0

    def due(when, line):
        if isinstance(when, After):
            return time.monotonic() - last >= when.seconds
        if isinstance(when, More):
            return frames - since >= when.frames
        if isinstance(when, int):
            return frames >= when
        if line is None:
            return None
        return line.startswith(when) if isinstance(when, str) else when(line)

    try:
        while True:
            assert time.monotonic() - began < patience, ("no end", "".join(text for _, text in log)[-3000:])
            try:
                line = lines.get(timeout=0.05)
            except queue.Empty:
                line = ""
            if line is None:
                break
            if line:
                log.append((time.monotonic() - began, line))
                frames += line.startswith("HSTREAM_AMD_FRAME ")
            fresh = line or None
            while pending:
                when, act = pending[0]
                found = due(when, fresh)
                if not found:
                    break
                if not isinstance(when, (After, More, int)):
                    fresh = None
                pending.pop(0)
                taken.append((time.monotonic() - began, len(log), frames))
                told = act(process, found) if callable(act) else act
                last, since = time.monotonic(), frames
                if told:
                    say(told + "\n")
            if in_step and line:
                say("#read %d\n" % len(log))
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
            try:
                os.kill(process.pid, signal.SIGCONT)
            except OSError:
                pass
            process.kill()
            process.wait()
        reader.join(timeout=2)
        process.stdout.close()
        try:
            process.stdin.close()
        except OSError:
            pass
    left = subprocess.run(["pgrep", "-s", str(process.pid)], capture_output=True, text=True).stdout.split()
    return Run(code, log, taken, left)


def stand_still(seconds):
    """A step's act: the process is stopped, as its desktop stops it, stands for that long and goes on. A
    launch that has ended when its case comes to stop it cannot stand: that is an expectation of the case,
    not an error of its test."""
    def act(process, _):
        os.kill(process.pid, signal.SIGSTOP)
        _, status = os.waitpid(process.pid, os.WUNTRACED)
        if not os.WIFSTOPPED(status):
            # The launch had ended, and this wait took its status: the launch's own object is given it.
            process.returncode = os.waitstatus_to_exitcode(status)
            raise AssertionError(("the launch had ended when it was to stand still", process.returncode))
        time.sleep(seconds)
        os.kill(process.pid, signal.SIGCONT)
    return act


def prepared(generation):
    return "HSTREAM_PROCESS_PAUSE status=prepared generation=%d\n" % generation


def resumed(generation):
    return "HSTREAM_PROCESS_PAUSE status=resumed generation=%d\n" % generation


def drawn_squares(first, second, index):
    """How many squares of one picture, counted from nought, two archives of the same pairs differ in: the
    lifecycle harness's measure of a drawing, a square of eight pixels counted where enough of its pixels are
    changed by more than a compression leaves them."""
    harness = lifecycle()
    _, _, squares = harness.tile_levels(first, second, harness.PLAYER_DRAWING_TILE, harness.PLAYER_DRAWING_OVER)
    return sum(value >= harness.PLAYER_DRAWING_LEVEL for value in squares[index])


def late_level(archive, index):
    """The mean luma of one picture of an archive, counted from nought, in 8-bit levels."""
    width, height = 256, 64
    pixels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(archive), "-vf",
         "select=eq(n\\,%d),scale=%d:%d:flags=area" % (index, width, height), "-frames:v", "1", "-f", "rawvideo",
         "-pix_fmt", "gray", "-"], stdout=subprocess.PIPE, check=True, timeout=300).stdout
    assert len(pixels) == width * height, (str(archive), index, len(pixels))
    return sum(pixels) / len(pixels)


class Context:
    """What the cases are played with: the program and its role, the game, where to write, and how the
    archives are read. A stand-in's test gives its own readers, rate and pace, and says with `in_step` that
    its launches may be read in step (play); a program's context never says so."""

    def __init__(self, cli, application, game, start, directory, rate=None, pace=PACE, archive=None, level=None,
                 drawn=None, in_step=False):
        harness = lifecycle()
        self.cli, self.application, self.in_step = cli, application, in_step
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.period = Fraction(10**9) / self.rate
        self.pace = pace
        # An archive holds this many pictures, and is whole: the harness's own reading of a clip.
        self.archive = archive or (lambda path, frames, audio=True: harness.verify_clip(path, frames, audio=audio))
        self.level = level or late_level
        self.drawn = drawn or drawn_squares
        self.cache = harness.program_fake_cache(self.directory)


class Case:
    """One case's private copy of the game, and the launches made on it."""

    def __init__(self, context, name):
        harness = lifecycle()
        self.context, self.name = context, name
        self.root = harness.private_game(context.game, context.directory / (name + "-" + context.role))
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0

    def line(self, sinks, *more, start=True):
        """A launch's line: at the cases' start, at another one where `start` names it, or at none."""
        context = self.context
        place = context.start if start is True else start
        return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                *(["--start-time=" + place] if place else []), lifecycle().PROGRAM_FAKE_DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more]

    def environment(self, more=None):
        env = lifecycle().clean_environment()
        env["HM_GAME_DIR"] = str(self.root)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing.
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        if not self.context.application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env.update(more or {})
        return env

    def recording_end(self):
        """The recording's synchronized end, in seconds: the cases' start and the length a run with no bound
        says in a playback record, after which the run is told to end. The application says its records as a
        desktop's child alone, so it is launched as this process's child with the desktop's variable."""
        context = self.context
        known = lambda line: line.startswith("HSTREAM_PROGRESS processed_ns=") and " total_ns=unknown" not in line
        child = {"HSTREAM_UI_PARENT_PID": str(os.getpid())} if context.answers["records"] == "interval" else None
        run = self.launch(self.line("FAKE"), [(known, "q")], env=child)
        self.held(run, None, 1)
        record = next(line for _, line in run.log if known(line))
        total = next(word[9:] for word in record.split() if word.startswith("total_ns="))
        return Decimal(context.start) + Decimal(int(total)) / 10**9

    def launch(self, args, steps=(), first=None, env=None, in_step=False):
        """A launch of the case. With `in_step` the case allows a stand-in's launch to be read in step, which
        it is where the context is a stand-in's test's; a program's launch is played as it was."""
        run = play(args, self.environment(env), steps, self.context.pace.patience, first,
                   in_step and self.context.in_step)
        self.keep(text_of(run))
        return run

    def keep(self, text):
        """What a launch printed, kept where HSTREAM_AMD_TEST_LOGS names a directory."""
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%s-%s-%d.log" % (self.name, self.context.role, self.kept)).write_text(text)

    def held(self, run, bounded=None, steps=None, status=0, start=None):
        """What every launch is held to. Returns its pairs: each one's place and time. `start` is the
        launch's own start where it is not the cases'."""
        context, name = self.context, self.name
        start = context.start if start is None else start
        text = text_of(run)
        tail = text[-3000:]
        # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
        assert run.code == status, (name, "the status", run.code, tail)
        assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
        # (2) Every step of the case was taken.
        assert steps is None or len(run.taken) == steps, (
            name, "the run stopped answering at step", len(run.taken), tail)
        # (3) The frame records count from nought with no gap, and one last record has their number.
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                   if line.startswith("HSTREAM_AMD_FRAME ")]
        frames = [(int(record["sequence"]), int(record["time-ns"])) for record in records]
        assert frames and [sequence for sequence, _ in frames] == list(range(len(frames))), (name, frames[:5], tail)
        complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(complete) == 1 and re.fullmatch(
            r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % len(frames), complete[0]), (
                name, "the last record", complete, len(frames), tail)
        # (4) The first pair lies at or after the start and less than one period after it, and each pair one
        # period after the one before it: both programs play the same pairs.
        times = [moment for _, moment in frames]
        assert 0 <= times[0] - Fraction(start) * 10**9 < context.period, (name, times[0], start)
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * context.period)) <= 1000, (name, index, moment, times[0])
        # (5) A bounded run holds the pairs whose time from the first is less than its length.
        if bounded is not None:
            assert len(frames) == math.ceil(bounded * context.rate), (name, len(frames), bounded, context.rate)
        # (6) The game is not claimed any more, and no process of the launch is left.
        assert not (self.root / context.game / "_hockeymon" / "game-operation.yaml").exists(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)
        return frames

    def quiet(self, run, since, until, tail=None):
        """No pair is reported between two steps: from the line that took the first to the moment the
        second was taken; with `tail`, in the last `tail` seconds before that moment."""
        began = None if tail is None else run.taken[until][0] - tail
        between = [line for moment, line in run.log[run.taken[since][1]:run.taken[until][1]]
                   if line.startswith("HSTREAM_AMD_FRAME ") and (began is None or moment >= began)]
        assert not between, (self.name, "a pair was reported while the run was paused", len(between), between[:2])

    def close(self):
        """What the case's launches left in the game: what a playback writes, and no artifact of the
        calibration among it. Then the copy goes."""
        harness, context = lifecycle(), self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (self.name, "an artifact of the calibration changed", artifacts)
        strangers = harness.program_fake_strangers(changed, context.application)
        assert not strangers, (self.name, "changed in the game", strangers)
        shutil.rmtree(self.root, ignore_errors=True)
        return changed


def acknowledgments(run):
    return [line for _, line in run.log if line.startswith("HSTREAM_PROCESS_PAUSE ")]


def pause_case(context, name):
    """A run into an archive is paused as its desktop pauses it: asked, and stopped once it has said that it
    is prepared.

    Held in every case: the acknowledgment; that no pair is reported from it until the next thing the run is
    told; a run that ends with status 0, a last record and an archive of as many pictures as pairs reported.
    """
    case, pace = Case(context, name), context.pace
    path = context.directory / (name + "-" + context.role + ".mp4")
    words = ["--options=video_out.output_video_path=" + str(path)]
    sinks, first, bounded, noted, others, tail = "ENCODE_FILE", None, None, {}, [], None
    interrupt = lambda process, _: process.send_signal(signal.SIGINT)
    if name == "pause_quit":
        steps = [(20, "@process-pause 9"), (prepared(9), None), (After(pace.quiet), "q")]
        quiet, said = (1, 2), [prepared(9)]
    elif name == "pause_desktop_quit":
        steps = [(20, "@process-pause 9"), (prepared(9), stand_still(0)), (After(pace.quiet), "q")]
        quiet, said = (1, 2), [prepared(9)]
    elif name == "pause_sigint":
        steps = [(20, "@process-pause 9"), (prepared(9), stand_still(0)), (After(pace.quiet), interrupt)]
        quiet, said = (1, 2), [prepared(9)]
    elif name in ("pause_long", "pause_four"):
        # The process stands still for longer than the operation timeout, then goes on for ten pairs: no
        # deadline of the run may have been running while it stood.
        steps = [(20, "@process-pause 9"), (prepared(9), stand_still(pace.long_stop)),
                 (After(pace.quiet), "@process-resume 9"), (resumed(9), None), (More(10), "q")]
        quiet, said = (1, 2), [prepared(9), resumed(9)]
        if name == "pause_four":
            # The same with the four archives at once: every output is paused, and none has a clock that
            # runs while the process stands.
            sinks = "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE"
            others = [context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
                      for kind in ("4k", "mobile", "stitched")]
            words += ["--options=pipeline.sink6.output-file=" + str(others[0]),
                      "--options=pipeline.sink7.output-file=" + str(others[1]),
                      "--options=pipeline.sink5.output-file=" + str(others[2]),
                      "--options=pipeline.sink5.interpolation-method=default"]
    elif name == "pause_twice":
        # The stitched archive alone: no output takes Program's picture. Paused, stopped for a second and
        # resumed; ten pairs on paused again, and at that acknowledgment resumed and asked to end in one
        # write. The clip's end, far off, makes the run say why it ended.
        sinks = "ENCODE_STITCHED_FILE"
        stitched = context.directory / (name + "-" + context.role + "-stitched.mp4")
        words += ["--options=pipeline.sink5.output-file=" + str(stitched),
                  "--options=pipeline.sink5.interpolation-method=default",
                  "--clip-end-time=" + str(Decimal(context.start) + 20)]
        path = stitched
        # Program's picture has no output here. A program that does not settle reports the pairs that were
        # under way when its cameras were held, after its acknowledgment, and then none: it is watched for
        # three times as long, and held quiet for the last third.
        watched = pace.quiet if context.answers["settles"] else 3 * pace.quiet
        tail = None if context.answers["settles"] else pace.quiet
        steps = [(12, "@process-pause 9"), (prepared(9), stand_still(1)), (After(watched), "@process-resume 9"),
                 (resumed(9), None), (More(10), "@process-pause 10"), (prepared(10), "@process-resume 10\nq")]
        quiet, said = (1, 2), [prepared(9), resumed(9), prepared(10)]
    elif name == "pause_before_first":
        # The pause is in the run's input when it is launched. Where it is taken before a pair is
        # reported, nothing of the archive is written until the resume: no output opens while the run is
        # paused. The launcher always takes it there.
        first = "@process-pause 3\n"

        def resume(process, _):
            noted["bytes"] = path.stat().st_size if path.exists() else 0
            return "@process-resume 3"
        steps = [(prepared(3), None), (After(pace.settle), resume), (resumed(3), None), (20, "q")]
        quiet, said = (0, 1), [prepared(3), resumed(3)]
    elif name == "pause_at_end":
        # The pause is sent when the last pair of a bounded run is reported: whether it is taken or comes
        # too late, the run ends well with every pair.
        bounded = Fraction("0.251")
        words.append("-t=0.251")
        steps = [(math.ceil(bounded * context.rate), "@process-pause 4")]
        quiet, said = None, None
    else:
        raise AssertionError(("pause", "no such case", name))
    run = case.launch(case.line(sinks, *words), steps, first)
    try:
        frames = case.held(run, bounded, len(steps))
        told = acknowledgments(run)
        if said is None:
            # At its end a run takes the pause or does not: it never refuses it.
            assert told in ([], [prepared(4)]), (name, "the acknowledgments", told)
        else:
            # A resume sent with the stop, in one write, is acknowledged or overtaken by the stop.
            last = [resumed(10)] if name == "pause_twice" else []
            assert told in (said, said + last), (name, "the acknowledgments", told, said)
        if quiet:
            case.quiet(run, *quiet, tail=tail)
        if name in ("pause_long", "pause_four"):
            assert len(frames) >= run.taken[3][2] + 10, (name, "the run did not go on", len(frames), run.taken[3][2])
        if name == "pause_twice":
            at = run.taken[5][2]
            assert 22 <= at <= len(frames) <= at + 60, (name, "the run did not end at its stop", at, len(frames))
            reasons = [line.strip() for _, line in run.log if line.startswith("HSTREAM_CLIP_RESULT ")]
            assert reasons == ["HSTREAM_CLIP_RESULT reason=interrupted"], (name, "the clip's reason", reasons)
        if name == "pause_before_first":
            before = run.taken[0][2]
            assert before == 0 or not context.answers["at_launch"], (
                name, "a pair was reported before the pause was taken", before)
            assert before or noted["bytes"] == 0, (name, "an output wrote while the run was paused", noted["bytes"])
        context.archive(path, len(frames))
        for other in others:
            context.archive(other, len(frames))
        changed = case.close()
        # How long the run took from the pause it was sent to its acknowledgment: a desktop waits five
        # seconds for it, and resumes a run that has not answered by then.
        asked = [index for index, (_, act) in enumerate(steps) if act == "@process-pause 9"]
        after = round(run.taken[asked[0] + 1][0] - run.taken[asked[0]][0], 3) if asked else None
        assert after is None or after < pace.acknowledge, (name, "the pause was acknowledged late", after)
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames),
                              acknowledged=len(told), acknowledged_after=after, changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def key_pause_case(context, name):
    """The key `p` pauses the application's pipeline and `r` resumes it: no pair is reported while it is
    paused, and the run goes on after it. The launcher has no such keys, says so, and plays on."""
    case, pace = Case(context, name), context.pace
    if context.answers["key"] is None:
        steps = [(20, "p"), (After(pace.settle), None), (After(pace.key_quiet), "r"), (More(10), "q")]
    else:
        steps = [(20, "p"), (context.answers["key"], None), (More(10), "q")]
    run = case.launch(case.line("FAKE"), steps)
    try:
        frames = case.held(run, None, len(steps))
        if context.answers["key"] is None:
            case.quiet(run, 1, 2)
            assert REFUSED_COMMAND not in text_of(run), (name, "the key was refused")
        assert len(frames) >= run.taken[-1][2], (name, len(frames))
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames), changed=changed)),
              flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def key_pause_quit_case(context, name):
    """The key `p` and then `q`, with no `r` between: a stop behind a pause of the application's pipeline. The
    application plays a paused pipeline again where it stops a graph that has neither ended nor failed, and
    the run ends as any stopped run does:
    by 0, with no error and with its one last record, whose number is the pairs it said; no pair is reported
    while it is paused. The launcher has no such key, says so, plays on, and ends at its `q`."""
    case, pace = Case(context, name), context.pace
    if context.answers["key"] is None:
        steps = [(20, "p"), (After(pace.settle), None), (After(pace.key_quiet), "q")]
    else:
        steps = [(20, "p"), (context.answers["key"], None), (More(10), "q")]
    run = case.launch(case.line("FAKE"), steps)
    try:
        frames = case.held(run, None, len(steps))
        if context.answers["key"] is None:
            case.quiet(run, 1, 2)
            assert REFUSED_COMMAND not in text_of(run), (name, "the key was refused")
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames), changed=changed)),
              flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


# GStreamer's own log of its bins, asked for through a launch's environment, as it speaks of the sinks' bin:
# the end the bin is given by a branch, the ends it forgets on its way to PAUSED, and its own end. The words
# are the same in GStreamer 1.24 and 1.28.
BIN_LOG = {"GST_DEBUG": "bin:5", "GST_DEBUG_NO_COLOR": "1"}
BIN_LINE = re.compile(r"^\d+:\d\d:\d\d\.\d+\s+\d+\s+\S+\s+DEBUG\s+bin\s+gstbin\.c:\d+:\w+:<sink_bin>\s+(.*)$")
BIN_END = re.compile(r"\[msg 0x[0-9a-f]+\] handling child (\S+) message of type eos")


def bin_says(line):
    """What a line of GStreamer's log says of the sinks' bin: ("end", the branch whose end it was given),
    ("forgets",), ("own",) for its own end, or nothing."""
    found = BIN_LINE.match(line)
    if not found:
        return None
    given = BIN_END.search(found.group(1))
    if given:
        return ("end", given.group(1))
    if found.group(1).startswith("clearing EOS elements"):
        return ("forgets",)
    if found.group(1).startswith("all sinks posted EOS"):
        return ("own",)
    return None


def forgotten_between(run):
    """The branches whose ends the sinks' bin had been given when it forgot them, before its own end: the
    keys fell between two branches' ends. Nothing where they did not."""
    given = []
    for _, line in run.log:
        said = bin_says(line)
        if said == ("own",) or (said == ("forgets",) and given):
            return given if said == ("forgets",) else []
        if said and said[0] == "end":
            given.append(said[1])
    return []


def last_pair(end, period):
    """A step's time: the last pair of a run that plays to the recording's end."""
    found = {}

    def match(line):
        if not line.startswith("HSTREAM_AMD_FRAME "):
            return False
        record = dict(word.split("=", 1) for word in line.split()[1:])
        if not found:
            found["pairs"] = round((Fraction(end) * 10**9 - int(record["time-ns"])) / period)
        return int(record["sequence"]) == found["pairs"] - 1
    return match


def key_pause_at_end_case(context, name):
    """The keys `p` and `r` between the ends of two branches of a run's sinks.

    A run that plays to the recording's own end reads its keys until its pipeline's end has come; a bounded
    run does not, the application ends it itself once its pairs are delivered. So a first launch asks the
    recording's end, and each launch after it starts `tail` seconds before that end with no bound.

    The application is given the key `p` when its sinks' bin is first given a branch's end, which GStreamer's
    own log of the bin says, and `r` after `key_quiet`; a key is taken up to 40 ms after it is sent. Where it
    is taken between two branches' ends, the bin forgets on its way to PAUSED the end it was given, and is
    given it again when the pipeline plays: the run ends by the stream's end, with every pair to the
    recording's end, its last record and every archive whole.

    Two lines. The stitched archive alone has the sink that drops Program's pictures beside the archive in
    its bin: that sink ends when the stream's end reaches it, and the archive only when its file is whole,
    which its output finishes behind the stream's end, so a key can be taken between the two ends. A launch
    whose keys came too late for the bin to forget an end between the two is played again, `tries` times in
    all, and one of them has to have them there. Program into its four archives has no such sink: the four
    files are finished alike, and all four can be whole before a key that was sent at the first is taken, so
    the keys fall between two of their ends in some launches and not in others. That line is played three
    times at most, each launch held to its end by the stream's end, its four whole archives and no key
    refused, and the case says whether the keys fell between two ends: it does not ask that they did.

    The launcher has no such keys: it is given them at its last pair, says of each one it still reads that it
    has no such command, and ends as it does without them.
    """
    case, pace = Case(context, name), context.pace
    application = context.answers["key"] is None
    runs, told = [], {}
    try:
        end = case.recording_end()
        start = str(end - Decimal(str(pace.tail)))
        for label, sinks, kinds, between, most in (
                ("archives", "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE",
                 ("program", "4k", "mobile", "stitched"), False, min(3, pace.tries)),
                ("stitched", "ENCODE_STITCHED_FILE", ("stitched",), True, pace.tries)):
            given, tries = [], most if application else 1
            for attempt in range(1, tries + 1):
                paths = {kind: context.directory / ("%s-%s-%s-%d-%s.mp4" % (name, context.role, label, attempt, kind))
                         for kind in kinds}
                option = {"program": "video_out.output_video_path", "4k": "pipeline.sink6.output-file",
                          "mobile": "pipeline.sink7.output-file", "stitched": "pipeline.sink5.output-file"}
                words = ["--options=%s=%s" % (option[kind], path) for kind, path in paths.items()]
                if "stitched" in paths:
                    words.append("--options=pipeline.sink5.interpolation-method=default")
                if application:
                    steps = [(lambda line: (bin_says(line) or ("",))[0] == "end", "p"), (After(pace.key_quiet), "r"),
                             (After(pace.end_wait), "q")]
                else:
                    steps = [(last_pair(end, context.period), "p"), (After(pace.key_quiet), "r")]
                run = case.launch(case.line(sinks, *words, start=start), steps, env=BIN_LOG if application else None)
                runs.append(run)
                text = text_of(run)
                assert not application or len(run.taken) < 3, (
                    name, label, "the run did not end by the stream's end: it was told to end", text[-3000:])
                frames = case.held(run, None, None, start=start)
                fit = (Fraction(end) * 10**9 - frames[0][1]) / context.period
                assert abs(fit - len(frames)) <= Fraction(1, 1000), (
                    name, label, "the pairs to the recording's end", len(frames), float(fit))
                for path in paths.values():
                    context.archive(path, len(frames))
                refused = text.count(REFUSED_COMMAND)
                assert refused <= (0 if application else len(run.taken)), (name, label, "the key was refused", refused)
                given = forgotten_between(run)
                if given or not application:
                    break
            assert given or not between or not application, (
                name, label, "the keys did not fall between two ends in any of %d launches" % tries)
            told[label] = dict(frames=len(frames), launches=attempt, keys=len(run.taken), refused=refused,
                               between=bool(given), forgotten=given)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, end=str(end), lines=told, changed=changed)), flush=True)
    except BaseException:
        for run in runs[-2:]:
            print(text_of(run), file=sys.stderr)
        raise


INSPECTOR = "HSTREAM_PIPELINE_INSPECTOR "


def record(name, kind, request, status="ok", session=(0, 1)):
    """A step's `when`: the inspector's record of that kind, request and session, parsed. The desktop keeps a
    record only while it belongs to the session it asked in, so the stage and the generation are part of
    what is waited for; a stale answer carries the session of the request that was refused."""
    def match(line):
        if not line.startswith(INSPECTOR):
            return None
        parsed = json.loads(line[len(INSPECTOR):])
        wanted = parsed["version"] == 1 and parsed["kind"] == kind and parsed["requestId"] == request
        if not (wanted and parsed["status"] == status):
            return None
        if kind == "session":
            return parsed if (parsed["stage"], parsed["generation"]) == session else None
        assert (parsed["stage"], parsed["generation"]) == session, (name, kind, request, parsed)
        return parsed
    return match


def token(text):
    return base64.b64encode(text.encode()).decode()


def controls_case(context, name):
    """A running graph takes the desktop's property commands, its player drawing and its Pipeline tab: the
    lifecycle harness's dialogue of `runtime_controls`, to the step before its seek. Each step waits for one
    answer and sends the next command, as the desktop does."""
    case, answers, found = Case(context, name), context.answers, {}
    properties = "@inspect-properties %d 0 1 0 "

    def graph(_, parsed):
        # The three shared elements are in the graph under the names the desktop addresses, and are linked.
        nodes = {node["name"]: node for node in parsed["nodes"]}
        assert {"hmstitcher0", "dsplaytracker0", "playcropper0"} <= set(nodes), (name, sorted(nodes))
        assert all(node["id"] == "0:" + node["path"] and node["appIndex"] == 0 for node in nodes.values()), name
        linked = {edge["source"] for edge in parsed["edges"]} | {edge["sink"] for edge in parsed["edges"]}
        assert {nodes[element]["id"] for element in ("hmstitcher0", "dsplaytracker0", "playcropper0")} <= linked, name
        found["stitcher"] = nodes["hmstitcher0"]["path"]
        return (properties % 2) + token(found["stitcher"])

    def exposure(parsed, value=None):
        listed = {entry["name"]: entry for entry in parsed["properties"]}
        entry = listed["exposure"]
        assert entry["kind"] == "float" and entry["applyMode"] == "playing" and entry["editable"], (name, entry)
        assert value is None or abs(float(entry["value"]) - value) < 1e-6, (name, "exposure", entry["value"], value)
        return listed

    def first_properties(_, parsed):
        listed = exposure(parsed, 0)
        # A text property is listed, is not sent, and is not offered for editing.
        assert listed["config-file"]["value"] == "[redacted]" and not listed["config-file"]["editable"], name
        return "@inspect-set-property 3 0 1 0 %s %s %s" % (token(found["stitcher"]), token("exposure"), token("0.5"))

    def reads(value, command):
        """A step's act: the stitcher's exposure reads `value`, then `command` is sent."""
        def act(_, parsed):
            exposure(parsed, value)
            return command
        return act

    stitcher = lambda request: lambda _, parsed: (properties % request) + token(found["stitcher"])

    def stale(request):
        def act(_, parsed):
            assert parsed["message"].startswith("Stale pipeline inspector"), (name, parsed)
            return stitcher(request)(_, parsed)
        return act
    steps = [
        # The run says its precision, which tells the desktop that the tone controls are the stitcher's.
        (answers["precision"], None),
        (record(name, "session", 0), "@inspect-pipeline 1 0 1"),
        (record(name, "graph", 1), graph),
        (record(name, "properties", 2), first_properties),
        (record(name, "set-result", 3), stitcher(4)),
        # The Pipeline tab's set is what the element then holds. A batch of two is acknowledged one by one.
        (record(name, "properties", 4),
         reads(0.5, "@set-properties hmstitcher0 exposure=0.2;hmstitcher0 shadow-lift=10")),
        ("runtime property hmstitcher0 exposure=0.2\n", None),
        ("runtime property hmstitcher0 shadow-lift=10\n",
         "@set-properties hmstitcher0 exposure=0.1;hmstitcher0 nothing=1"),
        # A batch with a property the element does not have changes nothing.
        (answers["no_property"], (properties % 5) + token("x")),
        (record(name, "properties", 5, "error"), stitcher(6)),
        (record(name, "properties", 6), reads(0.2, "@set-property playcropper0 exposure=0.4")),
        # A tone edit addressed to the cropper is acknowledged under the name the command named. Where it
        # is applied is each program's own.
        ("runtime property playcropper0 exposure=0.4\n", stitcher(11)),
        (record(name, "properties", 11), reads(answers["cropper_tone"], "@set-property playcropper0 exposure=0")),
        ("runtime property playcropper0 exposure=0\n", "@set-property hmstitcher0 exposure=0.2"),
        ("runtime property hmstitcher0 exposure=0.2\n",
         "@set-property playcropper0 scoreboard-perspective-polygon=1,1,9,1,9,5,1,5"),
        # The scoreboard's corners as a command, and a value outside a property's range.
        (answers["corners"], "@set-property hmstitcher0 exposure=9"),
        (answers["out_of_range"], "@set-property dsplaytracker0 dynamic-acceleration-scaling=1.5"),
        ("runtime property dsplaytracker0 dynamic-acceleration-scaling=1.5\n", "@set-player-drawing 1 1"),
        ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", "@set-player-drawing 1 0"),
        ("HSTREAM_PLAYER_DRAWING status=failed generation=1 layers=0 reason=stale-generation\n",
         "@inspect-pipeline 7 0 9"),
        # A request of a session that is not the run's is stale. What the element holds at the end is what
        # the last accepted command gave it.
        (record(name, "graph", 7, "error", (0, 9)), stale(13)),
        (record(name, "properties", 13), reads(0.2, None)),
        # The application answers before its first pair is out: the run is stopped once it has reported one.
        (1, "q"),
    ]
    run = case.launch(case.line("FAKE", "--options=video_out.tone.exposure=0"), steps)
    try:
        frames = case.held(run, None, len(steps))
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames), steps=len(steps),
                              changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


TONE = "HSTREAM_TONE_CONTROLS "


def tone_typed_case(context, name):
    """The typed tone transaction, which names a control and not an element: a query says which element holds
    the tone and what the three controls read; a set is applied there and answered once; a request that is
    said again is stale, and so is one of another session. The launcher has no such command and says so."""
    case, found = Case(context, name), {}

    def reply(request, kind, status="ok"):
        def match(line):
            if not line.startswith(TONE):
                return None
            parsed = json.loads(line[len(TONE):])
            wanted = (parsed["requestId"], parsed["kind"], parsed["status"]) == (request, kind, status)
            return parsed if wanted else None
        return match

    def described(_, parsed):
        # Under a ten-bit stitch the stitcher holds the tone.
        assert parsed["element"] == "hmstitcher0" and parsed["highBitDepth"] is True, (name, parsed)
        controls = {control["id"]: control for control in parsed["controls"]}
        assert sorted(controls) == ["Bring_Up_Shadows", "Exposure_x100", "Lift_Shadow_Black_Point"], (name, parsed)
        assert controls["Exposure_x100"]["value"] == 0 and controls["Exposure_x100"]["divisor"] == 100, (name, parsed)
        return "@set-tone-controls 2 0 1 Exposure_x100=30"

    def applied(_, parsed):
        assert parsed["element"] == "hmstitcher0" and parsed["controls"] == [{"id": "Exposure_x100", "value": 30}], (
            name, parsed)
        return "@inspect-pipeline 1 0 1"

    def graph(_, parsed):
        found["stitcher"] = {node["name"]: node["path"] for node in parsed["nodes"]}["hmstitcher0"]
        return "@inspect-properties 2 0 1 0 " + token(found["stitcher"])

    def reads(command):
        def act(_, parsed):
            value = {entry["name"]: entry for entry in parsed["properties"]}["exposure"]["value"]
            assert abs(float(value) - 0.3) < 1e-6, (name, "the stitcher's exposure", value)
            return command
        return act

    def refused(reason, command):
        def act(_, parsed):
            assert parsed["reason"] == reason, (name, parsed)
            return command() if callable(command) else command
        return act

    if context.answers["typed_tone"]:
        steps = [
            (record(name, "session", 0), "@query-tone-controls 1 0 1"),
            (reply(1, "descriptor"), described),
            (reply(2, "set-result"), applied),
            (record(name, "graph", 1), graph),
            (record(name, "properties", 2), reads("@set-tone-controls 2 0 1 Exposure_x100=50")),
            # The same request again is not applied a second time, and a request of another session is none:
            # the stitcher still reads what the one accepted request gave it.
            (reply(2, "set-result", "error"), refused("stale-request", "@set-tone-controls 3 0 9 Exposure_x100=50")),
            (reply(3, "set-result", "error"),
             refused("stale-session", lambda: "@inspect-properties 4 0 1 0 " + token(found["stitcher"]))),
            (record(name, "properties", 4), reads(None)),
            (1, "q"),
        ]
    else:
        steps = [(record(name, "session", 0), "@query-tone-controls 1 0 1"), (REFUSED_COMMAND, None), (1, "q")]
    run = case.launch(case.line("FAKE", "--options=video_out.tone.exposure=0"), steps)
    try:
        frames = case.held(run, None, len(steps))
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames), steps=len(steps),
                              changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def tone_command_case(context, name):
    """An exposure sent to the running graph is the one the launch would have set.

    Three archives of the same pairs: a plain one, one whose run is sent the stitcher's exposure once it has
    reported its first pair, and one launched with that exposure. The last picture of each is measured: the
    command has reached every picture stitched after it. The plain run is the control: the tone must do
    something to this footage, or the pair proves nothing.
    """
    case, bounded = Case(context, name), Fraction(1)
    pairs = math.ceil(bounded * context.rate)

    def archive(kind, steps=(), exposure=0):
        path = context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
        run = case.launch(case.line("ENCODE_FILE", "-t=1", "--options=video_out.output_video_path=" + str(path),
                                    "--options=video_out.tone.exposure=" + str(exposure)), steps)
        try:
            case.held(run, bounded, len(steps))
            context.archive(path, pairs)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return run, context.level(path, pairs - 1)

    _, plain = archive("plain")
    run, toned = archive("toned", [(1, "@set-properties hmstitcher0 exposure=0.3"),
                                   ("runtime property hmstitcher0 exposure=0.3\n", None)])
    _, launched = archive("launched", exposure=0.3)
    levels = dict(plain=plain, toned=toned, launched=launched)
    assert launched - plain > 1, (name, "the exposure does not show in this footage", levels)
    assert abs(toned - launched) < 0.25 * (launched - plain), (
        name, "the exposure sent to the running graph is not the one the launch sets", levels)
    changed = case.close()
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=pairs,
                          levels={kind: round(level, 2) for kind, level in levels.items()}, changed=changed)),
          flush=True)


DRAWINGS_OFF = ["--options=plot.debug_play_tracker=false", "--options=plot.plot_moving_boxes=false",
                "--options=plot.plot_individual_player_tracking=false"]

# The bitrate of the drawing case's archives, bits a second. An archive nobody names a rate for has its
# program's own, and the two programs read the cameras' rate each its own way (29,506 and 29,372 kilobits a
# second for the reference recording's Program picture): the encoder then carries a stroke a pixel further
# across the edge of a square in one program's archive than in the other's, and the reading counts squares.
DRAWING_BITRATE = 110000000


def drawing_command_case(context, name):
    """The players' drawing sent to the running graph shows in the pictures made after it.

    Three archives of the same pairs, launched with every drawing off and one bitrate (`DRAWING_BITRATE`): two
    plain ones, and one whose run is told to draw the players' boxes once it has reported its first pair. The
    last picture of each is compared square by square. The two plain runs are the control: the drawing has to
    change more of the picture than a second run of the same launch does, or the pair proves nothing.

    That the boxes are drawn is held, not their colour: the launcher has the play tracker give each track
    its own with the cropper's layers, and the application's cropper draws a player in the colour the
    detector's bin gave the player's object.
    """
    case, bounded = Case(context, name), Fraction(1)
    pairs = math.ceil(bounded * context.rate)

    def archive(kind, steps=()):
        path = context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
        run = case.launch(case.line("ENCODE_FILE", "-t=1", "--options=video_out.output_video_path=" + str(path),
                                    "--options=video_out.bit_rate=%d" % DRAWING_BITRATE, *DRAWINGS_OFF), steps)
        try:
            case.held(run, bounded, len(steps))
            context.archive(path, pairs)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return run, path

    _, plain = archive("plain")
    _, again = archive("again")
    run, told = archive("told", [(1, "@set-player-drawing 1 1"),
                                 ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", None)])
    squares = dict(again=context.drawn(plain, again, pairs - 1), told=context.drawn(plain, told, pairs - 1))
    assert squares["told"] > 4 * squares["again"] + 16, (
        name, "the players' drawing does not show in the picture", squares)
    changed = case.close()
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=pairs, squares=squares,
                          changed=changed)), flush=True)


def progress_records_case(context, name):
    """The playback records, and the reset of their rates.

    The launcher prints a record a pair. The application prints one an interval, and only as a desktop's
    child or under a browser: it is launched as this process's child with the desktop's variable. Held of each
    record: the fields in their order, a position that never falls and never passes the length. A reset of a
    higher generation is acknowledged and the records carry it from then on; one of a lower is stale.
    """
    harness = lifecycle()
    case, interval = Case(context, name), context.answers["records"] == "interval"
    fields = harness.PROGRESS_FIELDS + (["topology"] if interval else [])
    progress = lambda line: line.startswith("HSTREAM_PROGRESS processed_ns=")
    steps = [(progress, None), (progress, "@reset-progress-rate 2"),
             ("HSTREAM_PROGRESS status=reset generation=2 stage=0 instance=aggregate instances=1\n", None),
             (lambda line: progress(line) and " generation=2" in line, "@reset-progress-rate 1"),
             ("HSTREAM_PROGRESS status=stale-reset generation=1 active_generation=2 stage=0 instance=aggregate "
              "instances=1\n", "q")]
    run = case.launch(case.line("FAKE"), steps, env={"HSTREAM_UI_PARENT_PID": str(os.getpid())} if interval else None)
    try:
        frames = case.held(run, None, len(steps))
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log if progress(line)]
        position = 0
        for told in records:
            assert list(told) == fields, (name, "a record's fields", list(told))
            assert (told["stage"], told["instance"], told["instances"]) == ("0", "aggregate", "1"), (name, told)
            processed = int(told["processed_ns"])
            assert position <= processed, (name, "the position fell", position, told)
            assert told["total_ns"] == "unknown" or processed <= int(told["total_ns"]), (name, "past the length", told)
            position = processed
        reset = run.taken[2][1]
        generations = [dict(word.split("=", 1) for word in line.split()[1:])["generation"]
                       for _, line in run.log[reset:] if progress(line)]
        assert generations and set(generations) == {"2"}, (name, "the records after the reset", generations[:5])
        # A record a pair is the launcher's own; an interval's records are fewer than the pairs.
        assert (len(records) == len(frames)) == (not interval), (name, "the records", len(records), len(frames))
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(frames),
                              records=len(records), changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def terminal(args, env, act=None, patience=300):
    """A launch on a pseudo-terminal of 140 columns and 50 rows: everything it drew, and its exit code. `act`
    is given the process and what it has drawn so far, each time something is drawn, until it returns
    something true."""
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 50, 140, 0, 0))
    process = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=slave, env=env, close_fds=True)
    os.close(slave)
    drawn, acted, began = b"", act is None, time.monotonic()
    try:
        while time.monotonic() - began < patience:
            ready, _, _ = select.select([master], [], [], 0.2)
            if ready:
                try:
                    chunk = os.read(master, 65536)
                except OSError:
                    # The terminal's other side is closed: the run has ended.
                    break
                if not chunk:
                    break
                drawn += chunk
                acted = acted or act(process, drawn)
            elif process.poll() is not None:
                break
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)
    return code, drawn, acted


def progress_screen_case(context, name):
    """`--progress-ui` draws the terminal screen where stderr is a terminal, and says so where it is not.

    A run that writes nothing, launched on pipes, half a second long, and on a terminal, as long as the
    program's screen needs for its rows; then an unbounded one that is interrupted once the screen has the
    terminal and its rows are drawn: the terminal is put back and no claim is left.
    """
    case, answers = Case(context, name), context.answers
    screen = ["--progress-ui", "--progress-ui-refresh-ms=100"]
    args = case.line("FAKE", "-t=0.5", *screen)
    run = case.launch(args)
    try:
        frames = case.held(run, Fraction("0.5"))
        assert any(line.startswith(answers["notice"]) for _, line in run.log), (name, "no notice", answers["notice"])
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    environment = case.environment({"TERM": "xterm"})
    args = case.line("FAKE", "-t=" + answers["screen"], *screen)
    code, drawn, _ = terminal(args, environment, patience=context.pace.patience)
    text = drawn.decode(errors="replace")
    case.keep(text)
    claim = case.root / context.game / "_hockeymon" / "game-operation.yaml"
    assert code == 0, (name, code, text[-2000:])
    assert not claim.exists(), (name, "claimed")
    # The screen's title is the game, and its rows are the application's.
    for shown in lifecycle().PROGRESS_SCREEN_SHOWS + (context.game,) + tuple(answers["panel"]):
        assert shown in text, (name, "the screen never drew", shown, text[-1500:])
    assert answers["notice"] not in text, (name, "the screen did not start")

    def interrupt(process, so_far):
        # The alternate screen is entered and the run plays: the terminal is the screen's to put back.
        if b"\x1b[?1049h" in so_far and b"Output FPS" in so_far:
            process.send_signal(signal.SIGINT)
            return True
        return False
    unbounded = [word for word in args if not word.startswith("-t=")]
    code, interrupted, sent = terminal(unbounded, environment, interrupt, context.pace.patience)
    case.keep(interrupted.decode(errors="replace"))
    assert sent, (name, "the screen never took the terminal", interrupted[-800:])
    assert code == 0, (name, "the interrupted run's status", code, interrupted[-800:])
    assert b"\x1b[?1049l" in interrupted, (name, "the alternate screen was not left", interrupted[-800:])
    assert b"\x1b[?25h" in interrupted, (name, "the cursor was not put back", interrupted[-800:])
    assert not claim.exists(), (name, "the interrupted run left its claim")
    changed = case.close()
    print(json.dumps(dict(case=name, role=context.role, exit=code, frames=len(frames), drawn=len(drawn),
                          interrupted=len(interrupted), changed=changed)), flush=True)


def play_case(context, name):
    if name.startswith("pause_"):
        pause_case(context, name)
    elif name == "key_pause":
        key_pause_case(context, name)
    elif name == "key_pause_quit":
        key_pause_quit_case(context, name)
    elif name == "key_pause_at_end":
        key_pause_at_end_case(context, name)
    elif name == "controls":
        controls_case(context, name)
    elif name == "tone_typed":
        tone_typed_case(context, name)
    elif name == "tone_command":
        tone_command_case(context, name)
    elif name == "drawing_command":
        drawing_command_case(context, name)
    elif name == "progress_records":
        progress_records_case(context, name)
    elif name == "progress_screen":
        progress_screen_case(context, name)
    else:
        raise AssertionError(("pause and commands", "no such case", name))


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in rest
    cases = [word for word in rest if word != "--one"] or CASES
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-pause-commands-") as directory:
        context = Context(cli, application, game, start, directory)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
