#!/usr/bin/env python3
"""The seek cases of the AMD lifecycle list, for the AMD launcher and for the one application.

    AmdSeekCases.py CLI [--one] [--launcher=LAUNCHER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it, or, with `--one`, the one application
(`hstream-cli-one`), which plays that graph and is asked nothing. LAUNCHER is the launcher's program beside
the one application: where a case needs the recording's length, the launcher is asked, whose playback
record says it. The cases are the lifecycle harness's
(AmdProgramLifecycleTest.py: the three launches of `seek_discard`, `seek_clip`, `seek_camera`, the queued seek
to the recording's end, and the seek an archive's run refuses) and six it does not have (twenty seeks in one
run, a seek under a generation that is not new, a seek while the process is paused, a pause sent behind a
seek, a seek and a jump that are in the input at the launch, a seek to the last pair as a case of its own),
as functions of a program and its role. Two cases seek nothing: `start_at_end` launches a run where the
recording has no pair, which no seek can ask for and a launch can, and `quit_at_launch` stops a run before
its cameras have handed a pair on. `seek_then_quit` is the same stop behind a seek, written with it, which
finds the new place's source before its first pair.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two at a seek, and nothing else is.
Three things hold for every case in the application's role. No case but `seek_at_launch`, which takes both
orders, sends a seek with the launch. A run of pairs is told from the one before it by the frame records'
own count, which starts at nought again, never by where a seek's answer stands among them. And a seek is
sent only behind the answer of the one before it: the application answers once it has seen the new place's
first picture and takes no seek until then.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS, of at least one second, for a saved,
unrotated, calibrated game under HM_GAME_DIR that has its rink mask, with a second and a half and more of
recording behind the start; ffprobe and ffmpeg; and PyYAML. Every case plays a private copy of the game. The
model cache is HSTREAM_AMD_TEST_MODEL_CACHE where that is set, so that a second run compiles nothing. With
HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.

amd_seek_case_test plays every case against a stand-in program (AmdSeekStandIn.py): no GPU.
"""

from collections import namedtuple
from decimal import Decimal
from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import queue
import re
import shutil
import signal
import subprocess
import sys
import tempfile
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


CASES = ["seek_discard", "seek_recording", "seek_clip", "seek_archive", "seek_stale", "seek_paused",
         "seek_then_pause", "seek_at_launch", "seek_twenty", "seek_camera", "seek_last_pair", "seek_end",
         "start_at_end", "quit_at_launch", "seek_then_quit"]

DETECTOR = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"

# What each program says where the answer is the launcher's own.
#   past          a seek to a place past the run: the launcher refuses it; the application moves the run to
#                 the last place a seek can go to
#   margin        how far short of the run's horizon that last place lies, in nanoseconds: the launcher has
#                 none, a seek goes to the last pair and to the horizon itself, where no pair is
#   in_turn       two seeks in one write: the launcher answers them in turn; the application refuses the
#                 second while the first is under way
#   position      the place a seek's answer names: the launcher's is the place of the first pair it found,
#                 up to one pair after the place asked for; the application's is the place asked for
#   limit         what a time limit or a clip's end counts after a seek: the launcher counts every run of
#                 pairs, and a clip ends at its last place; the application's run ends by its position
#   answer_first  whether a seek's answer comes before the first frame record of the new place: the
#                 launcher's does; nothing orders the application's two
#   at_launch     whether a seek that is in the input when the run is launched always moves the run before
#                 its first pair. The launcher reads its input first. The application reads it once its
#                 pipeline plays, which nothing orders against the first pair: read before it, a seek to a
#                 place is carried out and a jump is refused, for a run that has no position yet
#   recording     the answer of a run that records its telemetry
#   archive       the answer of a run that writes an archive
#   paused        the answer while the process's pause stands
#   paused_why    the line the program says of itself before that answer. The application's answer is the
#                 one word it has for every run a seek does not move, so its sources say why, on the
#                 standard error; the launcher's answer says it
#   pause_behind  a pause of the process sent behind a seek in one write: the launcher answers the seek and
#                 then takes the pause; the application refuses a pause while a seek is pending, on the
#                 standard error, and takes one again once the seek is answered
#   stale         a seek under a generation that is not newer than the last: the launcher refuses it, the
#                 application compares no generation and carries it out
#   before        why a recording that began after the place is passed over for the camera
#   phases        whether a seek that is carried out says its phases, its publication and its time
#   board         whether the three seeks' launch draws a recorded scoreboard camera, which the cropper has
#                 to find again at each new place: either program's does, the application's since it plays
#                 that camera (the scoreboard's cases, CAMERA_CASES)
#   no_pair       what a launch says of a start at the recording's end or behind its last pair, where no
#                 pair is, and its status: the launcher's own line; the application's is its source's error
#   past_end      the same for a start past the recording's end
#   stopped_program  a Program launch that is given its stop with the launch: the launcher's shared graph
#                 cancels it, with a line and a status of its own, and plays nothing; the application ends
#                 in order behind the pairs it has played, which are one at least
#   stopped_seek  the answer of a seek that a stop in the same write came behind: the launcher carries the
#                 seek out and answers it; the application says that its pipeline was stopped. Both end
#                 in order behind the pairs of the new place they show (stop_counted)
#   stopped_first a stitched playback that is stopped before its first pair: how many pairs it plays, and
#                 what it says beside its last record. The launcher plays none and says that its playback
#                 did not start. The application's source ends no stream before its first pair: it plays
#                 one at least (stop_counted), and says, as of any run that ended in order, that it was
#                 successful
#   stop_counted  whether the pairs a program shows behind a stop are a number its own order makes. The
#                 launcher plays every launch of the two stop cases on its shared graph
#                 (RunStreamingProgram), in one loop on the thread that hands the cameras' pairs on. A turn
#                 reads the input first (ProgramRuntimeControl::Service, which returns once a command has
#                 moved the run), then asks the cameras for room for a pair
#                 (VaStereoGraphSource::AwaitRoom) and hands one on where there is room; a turn that finds
#                 none goes back to the input with no pair played. The first ask behind a seek finds room:
#                 the seek has put new cameras in the place of the old (VaStereoGraphSource::Replace),
#                 room is their two queues below a limit of one pair at least (VaStereoSourcePump), the
#                 queues are new and empty, and only this thread fills them. So the launcher shows no pair
#                 before a stop it is launched with, and one of the new place before a stop written with a
#                 seek. The application reads its input every 40 ms, and not while its sources are
#                 replaced; a stop ends its main loop, and its sources are stopped behind that. It shows
#                 the pairs that come out until then, which is a time and no count: one at least, since
#                 its source ends no stream before its first pair
REFUSED = "HSTREAM_SEEK status=%s generation=%%d reason=%s\n"
ANSWERS = {
    "launcher": dict(
        past="refused", margin=0, in_turn=True, position="found", limit="pairs", answer_first=True,
        at_launch=True, recording=REFUSED % ("failed", "recording-telemetry"),
        archive=REFUSED % ("failed", "local-render-required"), paused=REFUSED % ("failed", "playback-paused"),
        paused_why=None, pause_behind=True,
        stale=REFUSED % ("failed", "stale-generation"), before="it began after the position", phases=False,
        board=True,
        no_pair=("hstream-cli: FAILED_PRECONDITION: The requested start has no complete stereo frame\n", 1),
        past_end=("hstream-cli: OUT_OF_RANGE: Seek exceeds the synchronized video duration\n", 1),
        stopped_first=(0, "HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start\n"),
        stopped_program=("hstream-cli: CANCELLED: Program stopped before its first completed frame\n", 130),
        stopped_seek=None, stop_counted=True),
    "one": dict(
        past="moved", margin=10**9, in_turn=False, position="asked", limit="position", answer_first=None,
        at_launch=False, recording=REFUSED % ("rejected", "telemetry-capture-active"),
        archive=REFUSED % ("rejected", "nonlocal-output-active"),
        paused=REFUSED % ("rejected", "nonlocal-output-active"),
        paused_why="A seek is not taken while the process is paused: the cameras are held until it goes on\n",
        pause_behind=False, stale=None, before="seek precedes recording", phases=True, board=True,
        no_pair=("ERROR from multi_src_bin: The requested start has no complete stereo frame\n", 13),
        past_end=("ERROR from multi_src_bin: Seek exceeds the synchronized video duration\n", 13),
        stopped_first=(1, "App run successful\n"), stopped_program=("App run successful\n", 0),
        stopped_seek="HSTREAM_SEEK status=failed generation=%d reason=pipeline-stopped", stop_counted=False),
}
# The cases that are the launcher's alone: a seek to the last pair and one to the recording's end cannot be
# asked of the application, whose last place lies `margin` before the horizon.
LAUNCHER_ONLY = ("seek_last_pair", "seek_end")

# How a run's files are read, where a stand-in's test gives readers of its own: a play tracker's database
# as whether it is complete, how it ended and how many samples it holds; an archive, which holds this many
# pictures and is whole; and the settings that turn a recorded scoreboard camera on.
Reads = namedtuple("Reads", "telemetry archive board")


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


def telemetry_of(database):
    """A play tracker's database, as the harness reads it: complete, how it ended, its samples."""
    (_, complete, outcome, samples), *_ = lifecycle().telemetry_run(database)
    return complete, outcome, samples


class Context:
    """What the cases are played with: the program and its role, the game, where to write, and how a run's
    files are read. A stand-in's test gives its own readers, rate and patience, and says with `in_step` that
    its launches may be read in step (play); a program's context never says so."""

    def __init__(self, cli, application, game, start, directory, rate=None, patience=600, reads=None,
                 launcher=None, in_step=False):
        harness = lifecycle()
        self.cli, self.application, self.launcher, self.in_step = cli, application, launcher, in_step
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.period = Fraction(10**9) / self.rate
        self.origin = Fraction(start) * 10**9
        self.patience = patience
        self.reads = reads or Reads(
            telemetry_of, lambda path, frames: harness.verify_clip(path, frames),
            harness.scoreboard_camera_settings)
        # The model cache the launches are given: the directory HSTREAM_AMD_TEST_MODEL_CACHE names, so that
        # a second run of the cases compiles nothing, else one of the run's own. Never the account's.
        kept = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        self.cache = Path(kept) if kept else self.directory / "model-cache"
        self.cache.mkdir(mode=0o700, parents=True, exist_ok=True)


def pair_time(line):
    return int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))


def answers_of(run):
    """The seeks' answers a run printed, in the order it printed them."""
    return [line for _, line in run.log if line.startswith("HSTREAM_SEEK ")]


def answer_of(name, run, generation):
    """The one answer a run gave under a generation, without its line end."""
    found = [line.strip() for line in answers_of(run) if (" generation=%d " % generation) in line]
    assert len(found) == 1, (name, "the answers under generation %d" % generation, found, answers_of(run))
    return found[0]


def moved_to(name, run, generation):
    """The place the seek of a generation was carried out to, as its one answer names it."""
    accepted = "HSTREAM_SEEK status=ok generation=%d position_ns=" % generation
    said = answer_of(name, run, generation)
    assert said.startswith(accepted) and said[len(accepted):].isdigit(), (name, "the seek was not carried out", said)
    return int(said[len(accepted):])


class Case:
    """One case's private copy of the game, and the launches made on it."""

    def __init__(self, context, name):
        harness = lifecycle()
        self.context, self.name = context, name
        self.root = harness.private_game(context.game, context.directory / (name + "-" + context.role))
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0

    def line(self, sinks, *more, start=None):
        context = self.context
        return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                "--start-time=" + (context.start if start is None else start), DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more]

    def stitched(self, start=None):
        """A stitched playback into the sink that discards: no detector, so nothing to make ready."""
        context = self.context
        return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--stitching-calibration-only", "--start-time=" + (context.start if start is None else start)]

    def environment(self):
        env = lifecycle().clean_environment()
        env["HM_GAME_DIR"] = str(self.root)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing.
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        if not self.context.application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        return env

    def launch(self, args, steps=(), first=None, in_step=False):
        """A launch of the case. With `in_step` the case allows a stand-in's launch to be read in step, which
        it is where the context is a stand-in's test's; a program's launch is played as it was."""
        run = play(args, self.environment(), steps, self.context.patience, first, in_step and self.context.in_step)
        self.keep(text_of(run))
        return run

    def keep(self, text):
        """What a launch printed, kept where HSTREAM_AMD_TEST_LOGS names a directory."""
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%s-%s-%d.log" % (self.name, self.context.role, self.kept)).write_text(text)

    def held(self, run, steps=None, status=0, timelines=1, bounded=None, complete=True, first=None):
        """What every launch is held to. Returns its pairs' times, a list for each run of pairs: a seek that
        is carried out starts another, whose frame records count from nought again. `first` is the time the
        run's first pair lies at or after where that is not the cases' start, and False where the case says
        itself where the first pair lies."""
        context, name = self.context, self.name
        text = text_of(run)
        tail = text[-3000:]
        # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
        assert run.code == status, (name, "the status", run.code, tail)
        assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
        # (2) Every step of the case was taken.
        assert steps is None or len(run.taken) == steps, (
            name, "the run stopped answering at step", len(run.taken), tail)
        # (3) In each run of pairs the frame records count from nought with no gap.
        runs = []
        for _, line in run.log:
            if not line.startswith("HSTREAM_AMD_FRAME "):
                continue
            record = dict(word.split("=", 1) for word in line.split()[1:])
            if int(record["sequence"]) == 0:
                runs.append([])
            assert runs and int(record["sequence"]) == len(runs[-1]), (
                name, "the pairs do not count from nought", line.strip(), tail)
            runs[-1].append(int(record["time-ns"]))
        assert timelines is None or len(runs) == timelines, (
            name, "the runs of pairs", len(runs), timelines, [len(times) for times in runs], tail)
        # (4) One last record has the number of the pairs of every run of pairs.
        pairs = sum(len(times) for times in runs)
        last = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        if complete:
            assert len(last) == 1 and re.fullmatch(
                r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % pairs, last[0]), (
                    name, "the last record", last, pairs, tail)
        elif complete is not None:
            assert not last, (name, "a run that did not end in order said its last record", last)
        # (5) The first pair lies at or after the start and less than one period after it, and in a run of
        # pairs each pair lies one period after the one before it: both programs play the same pairs.
        origin = context.origin if first is None else first
        if runs and first is not False:
            assert 0 <= runs[0][0] - origin < context.period, (name, "the first pair", runs[0][0], float(origin))
        for times in runs:
            for index, moment in enumerate(times):
                assert abs(moment - (times[0] + index * context.period)) <= 1000, (
                    name, "a pair off its place", index, moment, times[0], [len(run) for run in runs])
        # (6) A bounded run that was not moved holds the pairs whose time from the first is less than its
        # length.
        if bounded is not None:
            assert pairs == math.ceil(bounded * context.rate), (name, "the bounded run's pairs", pairs, bounded)
        # (7) The game is not claimed any more, and no process of the launch is left.
        assert not (self.root / context.game / "_hockeymon" / "game-operation.yaml").exists(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)
        return runs

    def refused(self, run, words, status, what):
        """A launch that plays nothing and says why: the words, as a line of their own, and the status; no
        frame record and no last record; a kernel cache MIOpen could keep; no claim on the game and no
        process left."""
        context, name = self.context, self.name
        text = text_of(run)
        tail = text[-3000:]
        assert words in ["%s\n" % line.rstrip("\n") for _, line in run.log], (name, what, "the words", words, tail)
        assert run.code == status, (name, what, "the status", run.code, status, tail)
        played = [line.strip() for _, line in run.log
                  if line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
        assert not played, (name, what, "a start with no pair played", played[:3], tail)
        assert "MIOpen Error" not in text, (name, what, "MIOpen could not keep its kernels", tail)
        assert not (self.root / context.game / "_hockeymon" / "game-operation.yaml").exists(), (name, what, "claimed")
        assert not run.left, (name, what, "a process is left", run.left)

    def recording_end(self):
        """The recording's synchronized end, in seconds, and the run that said it: the cases' start and the
        length an unbounded run says in its first playback record, after which the run is told to end. The
        launcher is asked where the cases were given one beside the one application."""
        context = self.context
        progress = "HSTREAM_PROGRESS processed_ns="
        line, env = self.line("FAKE"), self.environment()
        if context.launcher:
            line[0] = context.launcher
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        run = play(line, env, [(progress, lambda process, _: process.terminate())], context.patience)
        self.keep(text_of(run))
        tail = text_of(run)[-2000:]
        record = next((text for _, text in run.log if text.startswith(progress)), None)
        assert record, (self.name, "no playback record", tail)
        total = next(word[9:] for word in record.split() if word.startswith("total_ns="))
        assert total.isdigit(), (self.name, "the playback record does not say the recording's length", record.strip())
        assert not (self.root / context.game / "_hockeymon" / "game-operation.yaml").exists(), (self.name, "claimed")
        assert not run.left, (self.name, "a process is left", run.left)
        return Decimal(context.start) + Decimal(int(total)) / 10**9, run

    def phases(self, run, carried):
        """A seek that is carried out says what it did, where the program says such things: that many times
        each of its three phases, its publication and its time. The launcher says none of them."""
        said = {begin: sum(line.startswith(begin) for _, line in run.log) for begin in (
            "HSTREAM_SEEK_PHASE phase=sources-stop", "HSTREAM_SEEK_PHASE phase=sources-create",
            "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=",
            "HSTREAM_SEEK_RECREATION status=published generation=", "HSTREAM_SEEK_TIMING generation=")}
        expected = carried if self.context.answers["phases"] else 0
        assert set(said.values()) == {expected}, (self.name, "the seeks' own records", said, expected)

    def close(self):
        """What the case's launches left in the game: no artifact of the calibration among it. Then the
        copy goes."""
        harness, context = lifecycle(), self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (self.name, "an artifact of the calibration changed", artifacts)
        shutil.rmtree(self.root, ignore_errors=True)
        return changed


def at_or_after(context, place):
    """The window the first pair at or after a place of the run lies in: from the place to one period on."""
    return context.origin + place, context.origin + place + context.period


def twelfth():
    return "HSTREAM_AMD_FRAME sequence=11 "


def seek_discard_case(context, name):
    """A run that writes nothing is sent three seeks under a time limit of a second and a half: at its twelfth
    pair one past the run's length and one to the start in one write, then, twelve pairs behind the answer of
    the one that moved it, one a second forward of where the run stands.

    The launcher refuses the first for its place, goes back to the first pair for the second and forward for
    the third, and its limit ends the run when the pairs of its three runs of pairs add up to it. The
    application moves the run for the first to the last place a seek can go to, refuses the second while the
    first is under way, and goes to that last place again for the third, which is as far forward as a seek
    goes there; its run ends where its position reaches the limit. Each run of pairs starts at the first pair
    at or after its place and goes on one period at a time, and one last record counts them all.

    A stand-in's launch is read in step (play): each stretch stands at the pair its seek is sent at until the
    seek is in, so a stand-in's short run does not run out before a seek that comes late.
    """
    case, answers = Case(context, name), context.answers
    limit = Decimal("1.5")
    length = int(limit * 10**9)
    words = ["-t=" + str(limit)]
    if answers["board"]:
        words += ["--settings-overlay", str(context.reads.board(context.directory, context.start))]
    # The jump is sent twelve pairs behind the answer of the seek that moved the run: the application takes
    # no seek while one is under way, and answers once it has seen the new place's first picture.
    moved = "HSTREAM_SEEK status=ok generation=%d " % (2 if answers["past"] == "refused" else 1)
    steps = [(twelfth(), "@seek 1600000000 1\n@seek 0 2"), (moved, None), (More(12), "@seek-relative 1000000000 3")]
    run = case.launch(case.line("FAKE", *words), steps, in_step=True)
    try:
        runs = case.held(run, steps=len(steps), timelines=3)
        assert len(answers_of(run)) == 3, (name, "the answers", answers_of(run))
        period, origin = context.period, context.origin
        last_place = length - answers["margin"]
        if answers["past"] == "refused":
            assert answer_of(name, run, 1) == "HSTREAM_SEEK status=failed generation=1 reason=position-out-of-range", (
                name, "a place past the run", answers_of(run))
            first = moved_to(name, run, 2)
            # The seek to the start finds the run's first pair again, and answers with its place.
            assert runs[1][0] == runs[0][0] and first == runs[0][0] - origin, (name, "the start", first, runs[1][0])
        else:
            assert answers["in_turn"] is False and answer_of(name, run, 2) == (
                "HSTREAM_SEEK status=rejected generation=2 reason=seek-in-progress"), (
                    name, "the second of two seeks in one write", answers_of(run))
            first = moved_to(name, run, 1)
            assert first == last_place, (name, "a place past the run", first, last_place)
            low, high = at_or_after(context, first)
            assert low <= runs[1][0] < high, (name, "the pair after the first seek", runs[1][0], float(low))
        reached = moved_to(name, run, 3)
        if answers["position"] == "found":
            # The jump counts a second from where the second run of pairs stood, the end of its last pair,
            # and lands inside the run's horizon, which here is the limit: the place of the first pair
            # at or after that.
            assert runs[2][0] - origin == reached, (name, "the answer's place", runs[2][0], reached)
            target = min(runs[1][-1] + period - origin + 10**9, Fraction(length))
            assert target - 1000 <= reached < target + period + 1000, (name, "the jump", reached, float(target))
        else:
            assert reached == last_place, (name, "the jump", reached, last_place)
            low, high = at_or_after(context, reached)
            assert low <= runs[2][0] < high, (name, "the pair after the jump", runs[2][0], float(low))
        for index, pairs in enumerate(runs[:2]):
            assert len(pairs) >= 12, (name, "a run of pairs before its seek", index, len(pairs))
        frames = sum(len(pairs) for pairs in runs)
        if answers["limit"] == "pairs":
            # The limit counts the video of all three runs: the last pair is the first whose end completes it.
            assert frames == math.ceil(Fraction(limit) * context.rate), (
                name, "the limit", frames, [len(pairs) for pairs in runs])
        else:
            # The run ends where its position reaches the limit: its last pair ends at the limit or after
            # it, and the pairs that were under way then are no more than a second of video.
            end = runs[2][-1] + period - origin
            assert length <= end < length + 10**9, (name, "the limit", float(end), length)
        if answers["answer_first"]:
            # Each run of pairs a seek starts comes after that seek's answer.
            order = ["answer" if line.startswith("HSTREAM_SEEK ") else "pairs" for _, line in run.log
                     if line.startswith(("HSTREAM_SEEK status=ok ", "HSTREAM_AMD_FRAME sequence=0 "))]
            assert order == ["pairs", "answer", "pairs", "answer", "pairs"], (
                name, "an answer after its run of pairs", order)
        case.phases(run, 2)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=frames,
                          runs=[len(pairs) for pairs in runs], reached=reached, changed=changed)), flush=True)


def seek_recording_case(context, name):
    """A run that records its telemetry holds one run from its start to its end, and does not seek: a seek
    sent after its second pair is refused in the program's words, the run goes on from where it was, and its
    database is complete with every pair of its limit. A stand-in's launch is read in step (play): its run
    stands at its second pair until the seek is in."""
    case, answers = Case(context, name), context.answers
    limit = Decimal("0.5")
    recordings = context.directory / (name + "-" + context.role + "-recordings")
    settings = "--options=pipeline.ds-playtracker.private-properties."
    refusal = answers["recording"] % 1
    steps = [(2, "@seek 50000000 1"), (refusal, None)]
    run = case.launch(case.line("FAKE", "-t=" + str(limit), settings + "telemetry-db-dir=" + str(recordings),
                                settings + "telemetry-game-id=lifecycle-seek"), steps, in_step=True)
    try:
        runs = case.held(run, steps=len(steps), timelines=1, bounded=Fraction(limit))
        assert answers_of(run) == [refusal], (name, "the answers", answers_of(run))
        complete, outcome, samples = context.reads.telemetry(recordings / "lifecycle-seek_telemetry-1.db")
        assert (complete, outcome, samples) == (1, "end-of-stream", len(runs[0])), (
            name, "the recording", complete, outcome, samples, len(runs[0]))
        case.phases(run, 0)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(runs[0]), recorded=samples,
                          changed=changed)), flush=True)


def seek_clip_case(context, name):
    """A clip of a second and a half, and a seek to a second into it.

    A first launch shows where the run's first pair lies. In the launcher's role the seek is in the input at
    the launch: the run delivers the pairs from the first one at or after that second to the clip's last
    place, which lies on the frame grid from the run's first pair, and none after it; a third launch seeks to
    the clip's very end, where no pair of the clip is left, and ends at the boundary. In the application's
    role the seek is sent after the second pair and goes to the last place a seek can go to, half a second
    in; the run ends where its position reaches the clip's end. Both say the clip's result.
    """
    case, answers = Case(context, name), context.answers
    length = Decimal("1.5")
    count = math.ceil(Fraction(length) * context.rate)
    clip = "--clip-end-time=" + str(Decimal(context.start) + length)
    result = "HSTREAM_CLIP_RESULT reason=end-boundary\n"
    period = context.period
    runs = []
    try:
        runs.append(case.launch(case.line("FAKE", "-t=0.001")))
        (first,), = case.held(runs[-1], bounded=Fraction("0.001"))
        if answers["at_launch"]:
            runs.append(case.launch(case.line("FAKE", clip), first="@seek 1000000000 1\n"))
            moved, = case.held(runs[-1], first=False)
            reached = moved_to(name, runs[-1], 1)
        else:
            runs.append(case.launch(case.line("FAKE", clip), [(2, "@seek 1000000000 1")]))
            before, moved = case.held(runs[-1], steps=1, timelines=2)
            reached = moved_to(name, runs[-1], 1)
            assert before[0] == first, (name, "the run's first pair", before[0], first)
        assert text_of(runs[-1]).count(result) == 1, (name, "the moved run's clip result")
        # The seek lands inside the clip, on the grid of the run's first pair.
        place = round(Fraction(moved[0] - first) / period)
        assert 0 < place < count, (name, "the seek's place", place, count, moved[0], first)
        for index, moment in enumerate(moved):
            assert abs(moment - (first + (place + index) * period)) <= 1000, (name, index, moment, first, place)
        if answers["position"] == "found":
            assert reached == moved[0] - context.origin, (name, "the answer's place", reached, moved[0])
        else:
            assert reached == int(length * 10**9) - answers["margin"], (name, "the answer's place", reached)
            low, high = at_or_after(context, reached)
            assert low <= moved[0] < high, (name, "the pair after the seek", moved[0], float(low))
        at_end = None
        if answers["limit"] == "pairs":
            # The clip's last pair lies count - 1 places after the run's first pair, wherever the seek began.
            assert place + len(moved) == count, (name, "the clip's last place", place, len(moved), count)
            runs.append(case.launch(case.line("FAKE", clip), first="@seek %d 1\n" % int(length * 10**9)))
            last = case.held(runs[-1], timelines=None, complete=None, first=False)
            moved_to(name, runs[-1], 1)
            # The seek finds the first pair at or after the clip's end. For a start on the frame grid, and for
            # most others, that pair lies at the clip's count or past it and is not delivered.
            end_place = math.ceil((context.origin + Fraction(length) * 10**9 - first) / period)
            at_end = sum(len(pairs) for pairs in last)
            assert at_end == max(0, count - end_place), (name, "pairs at the clip's end", last, end_place, count)
            assert text_of(runs[-1]).count(result) == 1, (name, "the clip result at the clip's end")
        else:
            # The run ends where its position reaches the clip's end: its last pair lies at the clip's last
            # place, one before it or after it, and the pairs that were under way then are no more than a
            # second of video.
            assert count - 2 <= place + len(moved) - 1 < count + context.rate, (
                name, "the clip's last place", place, len(moved), count)
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, clip_frames=count, seek_place=place, delivered=len(moved),
                          at_end=at_end, changed=changed)), flush=True)


def seek_archive_case(context, name):
    """A run that writes an archive holds the run from its start to its end, and does not seek: a seek sent
    after its second pair is refused in the program's words, and the archive holds every pair of the limit. A
    stand-in's launch is read in step (play): its run stands at its second pair until the seek is in."""
    case, answers = Case(context, name), context.answers
    limit = Decimal("0.251")
    path = context.directory / (name + "-" + context.role + ".mp4")
    refusal = answers["archive"] % 1
    steps = [(2, "@seek 0 1"), (refusal, None)]
    run = case.launch(
        case.line("ENCODE_FILE", "-t=" + str(limit), "--options=video_out.output_video_path=" + str(path)), steps,
        in_step=True)
    try:
        runs = case.held(run, steps=len(steps), timelines=1, bounded=Fraction(limit))
        assert answers_of(run) == [refusal], (name, "the answers", answers_of(run))
        context.reads.archive(path, len(runs[0]))
        case.phases(run, 0)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(runs[0]), changed=changed)),
          flush=True)


def seek_stale_case(context, name):
    """A seek to the start under generation 5, and six pairs behind its answer a seek to half a second in
    under generation 5 again. The launcher refuses the second: its generation is not newer than the last. The
    application compares no generation and carries it out. The run is then asked to end."""
    case, answers = Case(context, name), context.answers
    first = "HSTREAM_SEEK status=ok generation=5 "
    second = answers["stale"] % 5 if answers["stale"] else "HSTREAM_SEEK status=ok generation=5 position_ns=500000000\n"
    steps = [(twelfth(), "@seek 0 5"), (first, None), (More(6), "@seek 500000000 5"), (second, None), (More(6), "q")]
    run = case.launch(case.line("FAKE", "-t=20"), steps)
    try:
        runs = case.held(run, steps=len(steps), timelines=2 if answers["stale"] else 3)
        said = [line.strip() for line in answers_of(run)]
        assert len(said) == 2 and said[1] == second.strip(), (name, "the answers", said)
        accepted = "HSTREAM_SEEK status=ok generation=5 position_ns="
        assert said[0].startswith(accepted), (name, "the first seek", said)
        low, high = at_or_after(context, 0)
        assert low <= runs[1][0] < high, (name, "the pair after the seek to the start", runs[1][0])
        if not answers["stale"]:
            low, high = at_or_after(context, 500000000)
            assert low <= runs[2][0] < high, (name, "the pair after the second seek", runs[2][0])
        case.phases(run, len(runs) - 1)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, runs=[len(pairs) for pairs in runs],
                          changed=changed)), flush=True)


def seek_paused_case(context, name):
    """A seek while the process's pause stands: the run is asked for a pause at its twelfth pair and, once it
    has said that it is prepared, for a seek to the start. The seek is refused in the program's words and
    moves nothing: the run is resumed, plays on in the one run of pairs it had and is asked to end. Where
    the program's answer does not say why, the program says so itself, once, before the answer."""
    case, answers = Case(context, name), context.answers
    refusal = answers["paused"] % 5
    why = "A seek is not taken while the process is paused"
    prepared = "HSTREAM_PROCESS_PAUSE status=prepared generation=9\n"
    resumed = "HSTREAM_PROCESS_PAUSE status=resumed generation=9\n"
    steps = [(12, "@process-pause 9"), (prepared, "@seek 0 5"), (refusal, "@process-resume 9"), (resumed, None),
             (More(6), "q")]
    run = case.launch(case.line("FAKE", "-t=20"), steps)
    try:
        runs = case.held(run, steps=len(steps), timelines=1)
        assert answers_of(run) == [refusal], (name, "the answers", answers_of(run))
        said = [line for _, line in run.log if line.startswith((why, "HSTREAM_SEEK "))]
        expected = [answers["paused_why"], refusal] if answers["paused_why"] else [refusal]
        assert said == expected, (name, "why a seek is refused while the process is paused", said, expected)
        case.phases(run, 0)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(runs[0]), changed=changed)),
          flush=True)


def seek_then_pause_case(context, name):
    """A pause of the process sent behind a seek to the start, in one write, at the run's twelfth pair.

    The launcher carries the seek out, answers it and then takes the pause. The application refuses a pause
    while a seek is pending, in a line on the standard error, and never says that it is prepared for it; once
    the seek is answered it takes a pause as ever. Either run is resumed, plays on in its second run of pairs
    and is asked to end."""
    case, answers = Case(context, name), context.answers
    refused = "runtime process pause failed: seek still pending\n"
    prepared = "HSTREAM_PROCESS_PAUSE status=prepared generation=%d\n"
    resumed = "HSTREAM_PROCESS_PAUSE status=resumed generation=%d\n"
    both = "@seek 0 1\n@process-pause 7"
    if answers["pause_behind"]:
        steps = [(twelfth(), both), (prepared % 7, "@process-resume 7"), (resumed % 7, None), (More(6), "q")]
        expected = [prepared % 7, resumed % 7]
    else:
        steps = [(twelfth(), both), (refused, None), ("HSTREAM_SEEK status=ok generation=1 ", "@process-pause 8"),
                 (prepared % 8, "@process-resume 8"), (resumed % 8, None), (More(6), "q")]
        expected = [refused, prepared % 8, resumed % 8]
    run = case.launch(case.line("FAKE", "-t=20"), steps)
    try:
        runs = case.held(run, steps=len(steps), timelines=2)
        assert len(answers_of(run)) == 1, (name, "the answers", answers_of(run))
        moved_to(name, run, 1)
        low, high = at_or_after(context, 0)
        assert low <= runs[1][0] < high, (name, "the pair after the seek", runs[1][0], float(low))
        pauses = [line for _, line in run.log
                  if line.startswith(("HSTREAM_PROCESS_PAUSE ", "runtime process pause failed"))]
        assert pauses == expected, (name, "a pause sent behind a seek", pauses, expected)
        case.phases(run, 1)
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, runs=[len(pairs) for pairs in runs],
                          changed=changed)), flush=True)


def seek_at_launch_case(context, name):
    """A seek that is in the run's input when it is launched: in one launch a seek to two seconds in, in a
    second a jump of a second. Each run is asked to end at its fortieth pair.

    The launcher reads its input before its first pair: either moves the run, which begins at the new place
    and has one run of pairs. The application reads its input once its pipeline plays, and under the sink
    that discards it plays at once: nothing orders that against the first pair. Read before the first pair,
    the seek to a place is carried out, and the run begins at the new place; the jump is refused, for a run
    that has no position yet, and the run plays from its start. Read behind it, either is carried out as any
    seek is, in a second run of pairs. The case takes both orders from the application and holds each."""
    case, answers = Case(context, name), context.answers
    place = 2 * 10**9
    unavailable = "HSTREAM_SEEK status=failed generation=1 reason=position-unavailable"
    runs, shown = [], {}
    try:
        for kind, command in (("place", "@seek %d 1\n" % place), ("jump", "@seek-relative 1000000000 1\n")):
            runs.append(case.launch(case.line("FAKE", "-t=20"), [(40, "q")], first=command))
            pairs = case.held(runs[-1], steps=1, timelines=None, first=False)
            said = answer_of(name, runs[-1], 1)
            start = (context.origin, context.origin + context.period)
            assert len(answers_of(runs[-1])) == 1 and 1 <= len(pairs) <= 2, (
                name, kind, "one answer, and one run of pairs or two", answers_of(runs[-1]), len(pairs))
            if answers["at_launch"]:
                assert len(pairs) == 1, (name, kind, "the run was not moved before its first pair", len(pairs))
            if len(pairs) == 2:
                # Read behind the first pair: the run began at its start, and was moved as by any seek.
                assert start[0] <= pairs[0][0] < start[1], (name, kind, "the run's first pair", pairs[0][0])
            if kind == "jump" and len(pairs) == 1 and not answers["at_launch"]:
                # Read before the first pair: a run that has no position yet takes no jump.
                assert said == unavailable, (name, "a jump before the first pair", said)
                assert start[0] <= pairs[0][0] < start[1], (name, "a refused jump moved the run", pairs[0][0])
                case.phases(runs[-1], 0)
                shown[kind] = "refused"
                continue
            reached = moved_to(name, runs[-1], 1)
            moved = pairs[-1]
            if kind == "place":
                low, high = at_or_after(context, place)
            else:
                # A second on from where the run stood when the jump was read: its start, or a pair of its
                # first run of pairs.
                stood = 0 if len(pairs) == 1 else pairs[0][-1] + context.period - context.origin
                low, high = context.origin + 10**9, context.origin + stood + 10**9 + context.period
            assert low <= moved[0] < high, (name, kind, "the pair after the seek", moved[0], float(low), float(high))
            expected = moved[0] - context.origin if answers["position"] == "found" else (
                place if kind == "place" else None)
            assert expected is None or abs(reached - expected) <= 2, (
                name, kind, "the place the answer names", reached, float(expected))
            if expected is None:
                # A jump's answer names the place the application reckoned, which the new run begins at.
                assert 0 <= moved[0] - context.origin - reached < context.period, (
                    name, kind, "the place the answer names", reached, moved[0])
            case.phases(runs[-1], 1)
            shown[kind] = [len(times) for times in pairs]
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, runs=shown, changed=changed)), flush=True)


# The places of the twenty seeks, in nanoseconds from the run's start, in the order they are sent: forward
# and backward, by more than a second and by less than a pair's time.
TWENTY = [2000000000, 0, 3000000000, 2990000000, 1000000000, 4000000000, 500000000, 3500000000, 1500000000,
          0, 2500000000, 2510000000, 4500000000, 250000000, 3250000000, 1750000000, 750000000, 4250000000,
          1250000000, 0]


def seek_twenty_case(context, name):
    """Twenty seeks in one run, forward and backward: the first at the run's sixth pair, each of the others
    six pairs behind the answer of the one before it. Each is carried out and answered once under its
    generation; each run of pairs starts at the first pair at or after its place; the answer names that
    pair's place in the launcher's role and the place asked for in the application's. The run is asked to end
    six pairs behind the last answer."""
    case, answers = Case(context, name), context.answers
    answered = "HSTREAM_SEEK status=ok generation=%d "
    steps = [("HSTREAM_AMD_FRAME sequence=5 ", "@seek %d 1" % TWENTY[0])]
    for index, place in enumerate(TWENTY[1:], 2):
        steps += [(answered % (index - 1), None), (More(6), "@seek %d %d" % (place, index))]
    steps += [(answered % len(TWENTY), None), (More(6), "q")]
    run = case.launch(case.line("FAKE", "-t=600"), steps)
    try:
        runs = case.held(run, steps=len(steps), timelines=len(TWENTY) + 1)
        assert len(answers_of(run)) == len(TWENTY), (name, "the answers", answers_of(run))
        for index, place in enumerate(TWENTY):
            reached = moved_to(name, run, index + 1)
            low, high = at_or_after(context, place)
            assert low <= runs[index + 1][0] < high, (
                name, "the pair after seek %d" % (index + 1), runs[index + 1][0], float(low))
            expected = runs[index + 1][0] - context.origin if answers["position"] == "found" else place
            assert abs(reached - expected) <= 2, (
                name, "the place seek %d names" % (index + 1), reached, float(expected))
        case.phases(run, len(TWENTY))
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, runs=[len(pairs) for pairs in runs],
                          changed=changed)), flush=True)


def seek_camera_case(context, name):
    """At a seek the camera comes from a recording of the game that fits, and the run says which.

    A first run records one second of telemetry under the game's own name. Its database is put into the
    game's directory under a recording's name. A second run, which writes nothing, starts one second earlier
    and is sent three seeks: into the recording, before its beginning, and past its end. The case reads what
    the run says of each. It does not read the camera after a seek: a run that seeks records nothing.
    """
    case, answers = Case(context, name), context.answers
    game = context.game
    recordings = context.directory / (name + "-" + context.role + "-recordings")
    settings = "--options=pipeline.ds-playtracker.private-properties."
    runs = []
    try:
        runs.append(case.launch(case.line("FAKE", "-t=1", settings + "telemetry-db-dir=" + str(recordings),
                                          settings + "telemetry-game-id=" + game)))
        recorded_pairs, = case.held(runs[-1], bounded=Fraction(1))
        recorded = recordings / (game + "_telemetry-1.db")
        complete, outcome, samples = context.reads.telemetry(recorded)
        assert (complete, outcome, samples) == (1, "end-of-stream", len(recorded_pairs)), (
            name, "the recording", complete, outcome, samples)
        # The name is a recording's, one version past the game's newest, so the seed tries it first.
        newest = 0
        for existing in (case.root / game).glob(game + "_telemetry-*.db"):
            version = existing.stem.rsplit("-", 1)[-1]
            if version.isdigit():
                newest = max(newest, int(version))
        published = case.root / game / (game + "_telemetry-%d.db" % (newest + 1))
        earlier = Decimal(context.start) - 1
        assert earlier >= 0, "The case needs a start of at least one second"
        took = "HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=" % published
        passed = "HSTREAM_SEEK_TRACKER skipped=%s reason=" % published
        kept = "HSTREAM_SEEK_TRACKER source=last-position"
        ok = "HSTREAM_SEEK status=ok generation=%d position_ns="
        steps = [
            (4, "@seek 1500000000 1"),
            # A place half a second into the recording: the recording's camera is taken.
            (took, None),
            (ok % 1, None),
            (More(4), "@seek 0 2"),
            # The run's own start is a second before the recording's beginning: no recording has that place.
            (passed + answers["before"], None),
            (kept, None),
            (ok % 2, None),
            (More(4), "@seek 8000000000 3"),
            # A place six seconds past the recording's end: the recording has no sample there.
            (passed, None),
            (kept, None),
            (ok % 3, None),
            (More(4), "q"),
        ]
        shutil.copyfile(recorded, published)
        try:
            runs.append(case.launch(case.line("FAKE", "-t=20", start=str(earlier)), steps))
        finally:
            published.unlink(missing_ok=True)
        case.held(runs[-1], steps=len(steps), timelines=4, first=Fraction(earlier) * 10**9)
        said = [line.rstrip("\n") for _, line in runs[-1].log if line.startswith("HSTREAM_SEEK_TRACKER ")]
        # Each seek is answered once: three records that say where the camera came from, the first of them the
        # recording. No other recording of the game was taken.
        sources = [line for line in said if " source=" in line]
        assert len(sources) == 3 and sources[0].startswith(took) and sources[1:] == [kept, kept], (
            name, "where the camera came from", said)
        reasons = [line[len(passed):] for line in said if line.startswith(passed)]
        assert len(reasons) == 2 and reasons[0] == answers["before"] and reasons[1], (name, "the reasons", said)
        case.phases(runs[-1], 3)
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, samples=samples, past=reasons[1], changed=changed)),
          flush=True)


def seek_last_pair_case(context, name):
    """The launcher's own: a seek to the recording's last pair, with a pause queued behind it. The run shows
    that pair, finds the recording's end before its next command, and ends without taking the pause.

    A first launch, with no bound, says how long the recording is in its first playback record and is then
    told to end. A second plays the recording's last 0.4 s, whose last frame record is the last pair's. The
    third is launched with the seek and the pause in its input.
    """
    case = Case(context, name)
    runs = []
    try:
        progress = "HSTREAM_PROGRESS processed_ns="
        runs.append(case.launch(case.line("FAKE"), [(progress, lambda process, _: process.terminate())]))
        case.held(runs[-1], steps=1, status=143, timelines=None, complete=None)
        record = next(line for _, line in runs[-1].log if line.startswith(progress))
        total = int(next(word[9:] for word in record.split() if word.startswith("total_ns=")))
        tail_start = str(Decimal(context.start) + Decimal(total) / 10**9 - Decimal("0.4"))
        tail_origin = Fraction(tail_start) * 10**9
        runs.append(case.launch(case.line("FAKE", start=tail_start)))
        times, = case.held(runs[-1], first=tail_origin)
        assert len(times) >= 2, (name, "the recording's last 0.4 s has fewer than two pairs", times)
        # A place a microsecond before the last pair, counted from this run's start.
        place = times[-1] - int(Decimal(tail_start) * 10**9) - 1000
        runs.append(case.launch(case.line("FAKE", start=tail_start), first="@seek %d 1\n@process-pause 2\n" % place))
        last = case.held(runs[-1], timelines=1, first=times[-1])
        assert last == [[times[-1]]], (name, "the last pair", last, times[-1])
        # The answer names the last pair's place. The run counts it from its own reading of the start,
        # which can differ from this one's by the rounding of a nanosecond.
        found = moved_to(name, runs[-1], 1)
        assert abs(found - (place + 1000)) <= 2, (name, "the seek did not find the last pair", found, place + 1000)
        assert "HSTREAM_PROCESS_PAUSE status=prepared" not in text_of(runs[-1]), (
            name, "a run at the recording's end took a pause")
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, tail=len(times), found=found, changed=changed)), flush=True)


def seek_end_case(context, name):
    """The launcher's own: a jump to the recording's end and a pause behind it, both in the input at the
    launch. The seek is carried out, no pair is there, and the run ends without taking the pause."""
    case = Case(context, name)
    run = case.launch(case.line("FAKE"), first="@seek-relative 9223372036854775807 1\n@process-pause 2\n")
    try:
        runs = case.held(run, timelines=0, complete=None)
        reached = moved_to(name, run, 1)
        assert len(answers_of(run)) == 1, (name, "the answers", answers_of(run))
        assert "HSTREAM_PROCESS_PAUSE status=prepared" not in text_of(run), (
            name, "a run at the recording's end took a pause")
        changed = case.close()
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=len(runs), reached=reached,
                          changed=changed)), flush=True)


def start_at_end_case(context, name):
    """A start where the recording has no pair. No seek asks for such a place; a launch can.

    A first launch, with no bound, says how long the recording is and is then told to end. A launch 0.4 s
    before the recording's end plays to its last pair and says its last record. Three launches play
    nothing: one at the recording's length, one 5 ms before it, which is behind the last pair, and one a
    whole second past the recording's last second. Each is refused by name, with the program's own words
    and status, and says no frame record and no last record.
    """
    case = Case(context, name)
    runs = []
    try:
        end, run = case.recording_end()
        runs.append(run)
        tail_start = str(end - Decimal("0.4"))
        runs.append(case.launch(case.line("FAKE", start=tail_start)))
        times, = case.held(runs[-1], first=Fraction(tail_start) * 10**9)
        fit = (Fraction(end) * 10**9 - times[0]) / context.period
        assert abs(fit - len(times)) <= Fraction(1, 1000), (
            name, "the pairs to the recording's end", len(times), float(fit))
        refused = {}
        for where, start, answer in (("at the recording's length", str(end), "no_pair"),
                                     ("behind the last pair", str(end - Decimal("0.005")), "no_pair"),
                                     ("past the recording's end", str(int(end) + 1), "past_end")):
            runs.append(case.launch(case.line("FAKE", start=start)))
            words, status = context.answers[answer]
            case.refused(runs[-1], words, status, where)
            refused[where] = start
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, tail=len(times), end=str(end), refused=refused,
                          changed=changed)), flush=True)


def quit_at_launch_case(context, name):
    """A stop given with the launch: `q` and a line end in the input of a stitched playback into the sink
    that discards. Such a launch has no model to make ready, so the run reads the stop where its cameras
    have handed no pair on yet: the place a stop behind a seek finds a new source in. The run ends in order
    and by itself: the pairs its program plays at such a stop, one last record with their number, the
    program's own word beside it, and nothing that says the stream's end did not come. The launcher reads
    its input before it plays a pair: none. The application's source ends no stream before its first pair,
    and plays on until the stop has reached it: one run of pairs from the launch's start, the first and as
    many more as came out by then (ANSWERS, stop_counted). The launcher is asked for no runner here.

    Then the same stop given with a Program launch. The launcher's shared graph cancels such a launch: its
    own line and status, no pair and no last record. The application ends in order behind the pairs it has
    played: one where the stop is read before the first, more where pairs were under way by then.
    """
    case = Case(context, name)
    env = case.environment()
    env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
    runs = [play(case.stitched(), env, (), context.patience, "q\n")]
    case.keep(text_of(runs[0]))
    try:
        pairs = case.held(runs[0], timelines=None, first=False)
        text = text_of(runs[0])
        assert not stood_at_its_end(text), (name, "the stream's end did not come", text[-2000:])
        frames = sum(len(times) for times in pairs)
        played, word = context.answers["stopped_first"]
        assert frames == played if context.answers["stop_counted"] else frames >= played, (
            name, "the pairs of a run stopped before its first pair", frames, played)
        if not context.answers["stop_counted"]:
            # Pairs whose number is a time are one run of pairs all the same: their count does not start
            # again, and the first lies at the launch's start.
            assert len(pairs) == 1, (name, "the runs of pairs", [len(times) for times in pairs])
            assert 0 <= pairs[0][0] - context.origin < context.period, (
                name, "the first pair", pairs[0][0], float(context.origin))
        assert word in [line for _, line in runs[0].log], (
            name, "the program's word for a run stopped before its first pair", text[-2000:])
        runs.append(case.launch(case.line("FAKE"), first="q\n"))
        word, status = context.answers["stopped_program"]
        text = text_of(runs[1])
        if status:
            case.refused(runs[1], word, status, "a Program launch given its stop with the launch")
            program = 0
        else:
            program = sum(len(times) for times in case.held(runs[1], timelines=None, first=False))
            assert program >= 1, (name, "a stream has a pair before its end", program, text[-2000:])
            assert word in [line for _, line in runs[1].log] and not stood_at_its_end(text), (
                name, "the stream's end did not come", text[-2000:])
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, exit=[run.code for run in runs], frames=frames,
                          program_frames=program, changed=changed)), flush=True)


def stood_at_its_end(text):
    """Whether a run says that its stream's end did not come, or that its stop stood."""
    return any(words in text for words in ("did not post EOS", "finalization timed out", "shutdown is wedged"))


def seek_then_quit_case(context, name):
    """A stop behind a seek: after thirty pairs a seek two seconds into the run and `q`, in one write, in
    a Program launch and in a stitched playback, both into the sink that discards. Either program reads the
    stop where the new place's source stands before its first pair. The launcher's turn that has served the
    seek (ProgramRuntimeControl::Service) asks the new place's cameras for room for a pair
    (VaStereoGraphSource::AwaitRoom), which cameras that a seek has just made have, and hands one pair on
    before the next turn reads on (ANSWERS, stop_counted). The application reads no input while its sources
    are replaced, and the call that publishes the replacement reads the input next: the stop is in it, so
    the application reads it before it can have seen a picture of the new place. (A stop that is a signal
    reaches the application while the sources are still being replaced: that is another path, on which it
    discards its pipeline without an end, and the case sends none.)

    Either program ends in order, with the new place's pairs from the first at or after it and with one
    last record of every pair. The seek's answer and the pairs' number are its program's (ANSWERS,
    stopped_seek and stop_counted). The launcher carries the seek out, answers with the place of the one
    pair it shows, and shows no other. The application says that its pipeline was stopped; its sources are
    stopped some time behind that, and it shows the pairs that came out by then: the first, since its
    source ends no stream before it, and as many more as there were.
    """
    case, answers = Case(context, name), context.answers
    place = 2 * 10**9
    runs, shown = [], {}
    try:
        for kind in ("Program", "stitched"):
            env = case.environment()
            line = case.line("FAKE")
            if kind == "stitched":
                env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
                line = case.stitched()
            steps = [(30, "@seek %d 1\nq" % place)]
            runs.append(play(line, env, steps, context.patience))
            case.keep(text_of(runs[-1]))
            pairs = case.held(runs[-1], steps=len(steps), timelines=2)
            text = text_of(runs[-1])
            assert not stood_at_its_end(text), (name, kind, "the stream's end did not come", text[-2000:])
            assert len(pairs[0]) >= 30, (name, kind, "the pairs before the seek", [len(times) for times in pairs])
            assert len(pairs[1]) == 1 if answers["stop_counted"] else len(pairs[1]) >= 1, (
                name, kind, "the pairs of the new place", [len(times) for times in pairs])
            low, high = at_or_after(context, place)
            assert low <= pairs[1][0] < high, (name, kind, "the pair after the seek", pairs[1][0], float(low))
            if answers["stopped_seek"]:
                assert answer_of(name, runs[-1], 1) == answers["stopped_seek"] % 1, (
                    name, kind, "the answer of a seek that a stop came behind", answers_of(runs[-1]))
            else:
                assert moved_to(name, runs[-1], 1) == pairs[1][0] - context.origin, (
                    name, kind, "the answer of a seek that a stop came behind", answers_of(runs[-1]), pairs[1][0])
            case.phases(runs[-1], 1)
            shown[kind] = [len(times) for times in pairs]
        changed = case.close()
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise
    print(json.dumps(dict(case=name, role=context.role, runs=shown, changed=changed)), flush=True)


def play_case(context, name):
    played = {"seek_discard": seek_discard_case, "seek_recording": seek_recording_case,
              "seek_clip": seek_clip_case, "seek_archive": seek_archive_case, "seek_stale": seek_stale_case,
              "seek_paused": seek_paused_case, "seek_then_pause": seek_then_pause_case,
              "seek_at_launch": seek_at_launch_case,
              "seek_twenty": seek_twenty_case, "seek_camera": seek_camera_case,
              "seek_last_pair": seek_last_pair_case, "seek_end": seek_end_case,
              "start_at_end": start_at_end_case, "quit_at_launch": quit_at_launch_case,
              "seek_then_quit": seek_then_quit_case}
    if name not in played:
        raise AssertionError(("seeks", "no such case", name))
    if context.application and name in LAUNCHER_ONLY:
        raise AssertionError(("seeks", "the launcher's own case", name))
    played[name](context, name)


def cases_of(application):
    return [name for name in CASES if not (application and name in LAUNCHER_ONLY)]


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    application = "--one" in rest
    launcher = next((os.path.abspath(word[len("--launcher="):]) for word in rest if word.startswith("--launcher=")),
                    None)
    cases = [word for word in rest if word != "--one" and not word.startswith("--launcher=")] or cases_of(
        application)
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-seeks-") as directory:
        context = Context(cli, application, game, start, directory, launcher=launcher)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
