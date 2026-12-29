#!/usr/bin/env python3
"""The recording cases of the AMD lifecycle list, for the AMD launcher and for the one application.

    AmdRestCases.py CLI [--one] [--launcher=PATH] [--finalizer=PATH] [--plan=PATH] [--probe=PATH] [--preview]
        [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it, or, with `--one`, the one application
(`hstream-cli-one`), which plays that graph and is asked nothing. The cases are the lifecycle harness's
`telemetry` and `telemetry_abort` (AmdProgramLifecycleTest.py), the managed telemetry test's run for the
telemetry alone (AmdManagedTelemetryTest.py), and five the harness has not: a replay of a recording's tracks,
a replay of its detections, a camera planned over the recording, and the two a recorded game is played again
by: a managed run that replays a recording's tracks into an archive, and the same run with the planned camera,
each as a function of a program and its role. The replay of a recording's tracks is also sent a seek, in a
launch of its own that records nothing: neither program carries it out, and each says so in its own words.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

With `--one --launcher=PATH` the replay cases also hold the one application to the launcher: the launcher makes
a recording, both programs replay it, and the two replays have to be the same to the bit
(amd_sides/CameraRectangles.py). No detector runs in a replay, so no compiled detector stands between them.

The cases beside a preview (PREVIEW_CASES) are those launches with the render sink on their line, as the
desktop's Play makes them: a recording the launch makes, a replay in either mode and at the source's pace, a
replay that is stopped and one that is paused, a planned camera, a replay of a recording that ends before the
cameras do, a desktop's launch whose recording is switched off, and the managed runs: for the telemetry
alone, into the 4K copy, a recorded game played again with the planned camera and without, and runs that are
stopped at the source's pace; and a recording beside a preview and the sink that discards, which the launcher
plays and the one application refuses by name. Every preview draws into no window and plays to a device that
plays nothing, as the preview cases' do (AmdPreviewCases.py). `--preview` plays them all where no case is named.

`--finalizer=PATH` is `hstream-finalize`, for the managed runs; `--plan=PATH` is `look_ahead_camera_plan`, the
tool that plans the camera over a recording with the bundled baseline's settings, for the planned camera;
`--probe=PATH` is `clip_probe`, with which the archives of the two programs' managed replays are compared
(amd_sides/ArchivePairs.py).

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR, ffprobe and ffmpeg, and PyYAML. Every case plays a private copy of the game. The model cache
is HSTREAM_AMD_TEST_MODEL_CACHE where that is set, so that a second run compiles nothing. With
HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.

amd_rest_case_test plays every case against a stand-in program (AmdRestStandIn.py): no GPU.
"""

from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import uuid


def module(name):
    """A file beside this one, loaded once: the lifecycle harness (AmdProgramLifecycleTest.py), whose helpers
    the cases share, and the pause cases (AmdPauseCommandCases.py), whose reader of a launch they use."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}


def lifecycle():
    return module("AmdProgramLifecycleTest")


def launches():
    return module("AmdPauseCommandCases")


def previews():
    """The preview cases (AmdPreviewCases.py), whose words, environment and readers of a preview's records
    the cases beside a preview share."""
    return module("AmdPreviewCases")


CASES = ["telemetry", "telemetry_abort", "telemetry_only_managed", "replay_tracks", "replay_detections",
         "look_ahead", "replay_managed", "look_ahead_managed"]
# The cases beside a preview: `--preview` plays them all, and each can be named on the command line.
PREVIEW_CASES = ["telemetry_preview", "replay_preview_tracks", "replay_preview_detections", "replay_preview_paced",
                 "replay_preview_stop", "replay_preview_pause", "look_ahead_preview", "recording_ends_early",
                 "recording_off_preview", "telemetry_only_preview_managed", "archives_preview_managed",
                 "replay_managed_preview", "look_ahead_managed_preview", "paced_stop", "preview_discard",
                 "replay_preview_seek", "telemetry_preview_seek"]

# How long a recording is that a case makes to replay, and how much of it the replay plays, in seconds: the
# replay ends inside the recording, which has to cover the replay's end.
RECORDED = Fraction(2)
REPLAYED = Fraction(1)

# What each program says where the answer is the launcher's own.
#   envelope      what the configuration a run stores with its recording holds beside what both store: the
#                 launcher's has the time of the first sample, the three configuration files the launch read
#                 and a layer of defaults; the application's is the configurator's, with the documents it read
#   terminated    a run that is terminated while it records into an archive: the launcher cancels, with status
#                 143, nothing under the archive's name, the game unclaimed and the database marked failed; the
#                 application has no handler for the signal in a playing stage: the process dies by it, the
#                 archive's file stands as far as it was written, the game's claim is left, and the database
#                 is as its writer left it, not marked complete
#   planned       a camera planned over a recording: the launcher's admission refuses the key, in these words,
#                 with status 1 and nothing played; the application plans it (None)
#   replay_seek   a seek sent into a replay that records nothing, which neither program carries out: the
#                 launcher refuses it with its own reason for a run that replays; the application's admission
#                 of a seek, the one NVIDIA has, takes none in a run that replays and answers as it does for
#                 every run a seek is not local to
#   preview_seek  a seek sent into a run beside a preview that replays a recording or records, which neither
#                 program carries out. The launcher looks first at whether the run records, and refuses with
#                 its reason for a run that records (`records`, `replays_and_records`); a replay that records
#                 nothing has `replay_seek` above. The application's admission of a seek, the one NVIDIA has,
#                 takes none in a run that replays, whatever its sinks, and answers as for every run a seek is
#                 not local to; under a preview alone in a run that replays nothing it comes to the recording,
#                 and refuses for that
#   ends_early    a replay with no limit of a recording that ends before the cameras do: the status the run
#                 ends with, the words it says, and the recording of its own it had begun by then, as what
#                 that database says of its run (whether it is complete, its outcome, its samples), or
#                 nothing where the program had begun none
#   switched_off  a desktop's launch whose own layer switches its recording off: whether the program says in
#                 one line that the launch records nothing (the application; the launcher says nothing of it)
#   discards      a recording beside a preview and the sink that discards (`RENDER,FAKE`): the launcher plays
#                 it (None); the application's start-up refuses the line before it claims the game, in these
#                 words by what the launch asks: a telemetry directory, a replay, a managed run
LOOK_AHEAD_REFUSED = "AMD Program does not yet support the look-ahead camera; disable rink.camera.look_ahead.enabled"
ENDS_EARLY = "Telemetry replay: recording does not cover the requested end"
SWITCHED_OFF = ("AMD session: this launch records no telemetry, as its own settings say "
                "(hstream_ui.job.capture_telemetry): the directory %s is not written.")
REFUSED_AT_THE_START = "The AMD application does not yet support %s (hm::application::StartUp)"
DISCARDED = dict(
    recorded="a preview and the sink that discards beside a recording the launch names (a telemetry directory "
             "with RENDER and FAKE)",
    replayed="a preview and the sink that discards beside a recording's replay (telemetry.reuse.mode with RENDER "
             "and FAKE)",
    managed="a preview and the sink that discards in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)")
ANSWERS = {
    "launcher": dict(
        envelope=dict(first_sample=True, files=True, defaults=True, documents=False),
        terminated=dict(code=143, archive=False, claimed=False, complete=0, outcome="failed"),
        planned=LOOK_AHEAD_REFUSED,
        replay_seek="HSTREAM_SEEK status=failed generation=%d reason=historical-telemetry",
        preview_seek=dict(records="HSTREAM_SEEK status=failed generation=%d reason=recording-telemetry",
                          replays_and_records="HSTREAM_SEEK status=failed generation=%d reason=recording-telemetry"),
        ends_early=dict(code=1, words=ENDS_EARLY, recording=(0, "failed", 0)), switched_off=False, discards=None),
    "one": dict(
        envelope=dict(first_sample=False, files=False, defaults=False, documents=True),
        terminated=dict(code=-signal.SIGTERM, archive=True, claimed=True, complete=0, outcome="incomplete"),
        planned=None,
        replay_seek="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active",
        preview_seek=dict(
            records="HSTREAM_SEEK status=rejected generation=%d reason=telemetry-capture-active",
            replays_and_records="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active"),
        ends_early=dict(code=1, words=ENDS_EARLY, recording=None), switched_off=True, discards=DISCARDED),
}

# What a publication leaves in a game's state beside its receipt: its lock's file, of no bytes.
PUBLICATION_LOCK = ".hm-output-publication.lock"
# The archive a managed replay writes: the 4K copy, by its sink, its kind in a receipt and in the archive
# comparison, and its name in a published file's.
MANAGED_SINK, MANAGED_KIND, MANAGED_NAME = "ENCODE_PROGRAM_4K_FILE", "program-4k", "program_4k_output"
# What a program says of an archive it opens, and the launcher's own key for an archive's bitrate, which the
# one application has not: its archives take their sink's.
ARCHIVE_RECORD = re.compile(r"^HSTREAM_AMD_ARCHIVE sink=\d+ width=\d+ height=\d+ bitrate-kbps=(\d+)$")
LAUNCHERS_BITRATE = "--options=runtime.amd.output.bitrate_kbps="
# The word a run that planned its camera is published under (docs/output-labels.md).
PLANNED_LABEL = "lookahead"
# A preview on a line: the desktop's one window, for Program, shown from the launch on; and the source's pace,
# which the desktop's playback at normal speed asks for. The recorded sound is switched on by its own key,
# as a managed run's line has it, and goes to the device a case defines for the run (AmdPreviewCases.py).
PREVIEW = ("--ui-preview-windows=program:1001", "--ui-preview-active=program")
PACED = "--render-realtime"
SOUND_ON = "--options=pipeline.hmaudio.enable=1"
# How many pairs after its preview's first picture a run that is stopped is told to stop.
STOPPED_AFTER = 30
REPLAY_RECORD = re.compile(r"^HSTREAM_TELEMETRY_REPLAY mode=(tracks|detections) run=([0-9a-f-]{36})$")
PLANNED_RECORD = re.compile(r"^HSTREAM_LOOK_AHEAD_CAMERA status=planned run=([0-9a-f-]{36}) ms=\d+$")
# The seek a replay is sent, half a second into the run, and its generation.
REPLAY_SEEK, REPLAY_SEEK_GENERATION = "@seek 500000000 %d", 1


def structural_file(cli):
    """The one structural file a launch that names none reads: `ds_hockey_app_config.yaml` of the
    configuration's directory, found as the programs find that directory (common/BaselineConfig.cpp,
    resolve_root): the first of these that holds the baseline."""
    places = []
    if os.environ.get("HM_CONFIG_ROOT"):
        places.append(Path(os.environ["HM_CONFIG_ROOT"]))
    else:
        if os.environ.get("TEST_SRCDIR"):
            places.append(Path(os.environ["TEST_SRCDIR"]) / (os.environ.get("TEST_WORKSPACE") or "_main") / "configs")
        if os.environ.get("BUILD_WORKSPACE_DIRECTORY"):
            places.append(Path(os.environ["BUILD_WORKSPACE_DIRECTORY"]) / "configs")
        program = Path(os.path.realpath(cli))
        places.append(program.parent.parent / "configs")
        places += [directory / "configs" for directory in [program.parent, *program.parent.parents]]
        places.append(Path(str(program) + ".runfiles") / "_main" / "configs")
        here = Path.cwd()
        places += [directory / "configs" for directory in [here, *here.parents]]
        places.append(Path("/opt/hstream/configs"))
    for place in places:
        if (place / "baseline.yaml").is_file():
            return place / "ds_hockey_app_config.yaml"
    raise AssertionError(("no configuration directory", [str(place) for place in places[:6]]))


def text_of(run):
    return "".join(line for _, line in run.log)


def bits(value):
    """A number as it is stored: two reals are equal only where their bits are."""
    return struct.pack("<d", value) if isinstance(value, float) else value


def recording(database):
    """One run's recording, as the comparison of two recordings reads it (amd_sides/CameraRectangles.py)."""
    return lifecycle().camera_rectangles().Recording(database)


def first_samples_differ(one, other, count, planned=False):
    """Why the first `count` samples of a replay's recording are not its recording's to the bit, or nothing:
    the samples' times and places, the `program` and the `fast` rectangles, the detections and the tracks, as
    the comparison of two whole recordings holds them. A replay that plays a part of a recording is held to
    that part. A replay whose camera is `planned` records the plan's frame as `program` and the follower's as
    `program-native`: the follower's is what the recording's `program` is held to there."""
    comparer = lifecycle().camera_rectangles()
    first, second = recording(one), recording(other)
    follower = "program-native" if planned else "program"
    kinds = [("frames", lambda held, replay: held.frames()),
             ("program", lambda held, replay: held.rectangles(follower if replay else "program")),
             ("fast", lambda held, replay: held.rectangles("fast"))]
    kinds += [(table, lambda held, replay, table=table, place=place, columns=columns: held.rows(table, place, columns))
              for table, place, columns in comparer.OTHERS]
    for kind, rows in kinds:
        mine = {place: tuple(map(bits, row)) for place, row in rows(first, True).items() if place[0] <= count}
        theirs = {place: tuple(map(bits, row)) for place, row in rows(second, False).items() if place[0] <= count}
        if kind in ("frames", "program", "fast", "tracks") and not mine:
            return "%s: the first recording has none in its first %d samples" % (kind, count)
        if mine != theirs:
            places = sorted(place for place in set(mine) | set(theirs) if mine.get(place) != theirs.get(place))
            return "%s: %d and %d rows, %d of them not the same, from sample %d" % (
                kind, len(mine), len(theirs), len(places), places[0][0])
    return None


class Context:
    """What the cases are played with: the program and its role, the game, where to write, the launcher the
    one application is held to, the finalizer and the plan's tool, and how an archive is read. A stand-in's
    test gives its own reader, rate and patience."""

    def __init__(self, cli, application, game, start, directory, launcher=None, finalizer=None, plan=None,
                 probe=None, rate=None, patience=600, archive=None, structural=None, compare=None, compiles=True):
        harness = lifecycle()
        self.cli, self.application = cli, application
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.launcher, self.finalizer, self.plan, self.probe = launcher, finalizer, plan, probe
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.period = Fraction(10**9) / self.rate
        self.patience = patience
        # An archive holds this many pictures, and is whole: the harness's own reading of a clip, of one a
        # launch wrote or of one a publication remuxed.
        self.archive = archive or (lambda path, frames, published=False: harness.verify_clip(
            path, frames, remuxed=published))
        # Why two programs' archives of one kind are not the same, or nothing: the archive comparer's account.
        self.compare = compare or (lambda one, other, kind: archives_differ(self, one, other, kind))
        self.structural = Path(structural) if structural else structural_file(cli)
        self.cache = harness.program_fake_cache(self.directory)
        # Whether a program compiles a detector into the model cache and says its entry: a stand-in does not.
        self.compiles = compiles


class Case:
    """One case's private copy of the game, and the launches made on it."""

    def __init__(self, context, name):
        harness = lifecycle()
        self.context, self.name = context, name
        self.root = harness.private_game(context.game, context.directory / (name + "-" + context.role))
        self.game = self.root / context.game
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0

    def line(self, cli, sinks, *more, start=True):
        context = self.context
        return [cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                *(["--start-time=" + context.start] if start else []), lifecycle().PROGRAM_FAKE_DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more]

    def environment(self, application, more=None):
        env = lifecycle().clean_environment()
        env["HM_GAME_DIR"] = str(self.root)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application refuses a launch under a runner's name.
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        if not application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env.update(more or {})
        return env

    def launch(self, args, steps=(), application=None, env=None):
        application = self.context.application if application is None else application
        began = time.monotonic()
        run = launches().play(args, self.environment(application, env), steps, self.context.patience)
        # How long the launch lasted, from just before it was started until it had ended and been read.
        self.lasted = time.monotonic() - began
        self.keep(text_of(run), "one" if application else "launcher")
        return run

    def keep(self, text, role):
        """What a launch printed, kept where HSTREAM_AMD_TEST_LOGS names a directory."""
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%s-%s-%d-%s.log" % (self.name, self.context.role, self.kept, role)).write_text(text)

    def claimed(self):
        return (self.game / "_hockeymon" / "game-operation.yaml").exists()

    def pairs(self, run):
        """The pairs a launch reported: each one's place and time."""
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                   if line.startswith("HSTREAM_AMD_FRAME ")]
        return [(int(record["sequence"]), int(record["time-ns"])) for record in records]

    def held(self, run, bounded=None, what=""):
        """What every launch that plays to its end is held to. Returns its pairs' times and the track
        observations its last record says."""
        context, name = self.context, self.name + what
        text = text_of(run)
        tail = text[-3000:]
        # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
        assert run.code == 0, (name, "the status", run.code, tail)
        assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
        # (2) The frame records count from nought with no gap, and one last record has their number.
        frames = self.pairs(run)
        assert frames and [sequence for sequence, _ in frames] == list(range(len(frames))), (name, frames[:5], tail)
        complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(complete) == 1 and re.fullmatch(
            r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % len(frames), complete[0]), (
                name, "the last record", complete, len(frames), tail)
        # (3) The first pair lies at or after the start and less than one period after it, and each pair one
        # period after the one before it: both programs play the same pairs.
        times = [moment for _, moment in frames]
        assert 0 <= times[0] - Fraction(context.start) * 10**9 < context.period, (name, times[0], context.start)
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * context.period)) <= 1000, (
                name, "a pair is not one period after the one before it", index, moment, times[0])
        # (4) A bounded run holds the pairs whose time from the first is less than its length.
        if bounded is not None:
            assert len(frames) == math.ceil(bounded * context.rate), (name, len(frames), bounded, context.rate)
        # (5) The game is not claimed any more, and no process of the launch is left.
        assert not self.claimed(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)
        return times, int(complete[0].rsplit("=", 1)[1])

    def announced(self, run, what=""):
        """The one database a launch said it records into."""
        said = [line.split("manifest=", 1)[1].strip() for _, line in run.log
                if line.startswith("HSTREAM_TELEMETRY manifest=")]
        assert len(said) == 1 and Path(said[0]).is_file(), (self.name + what, "the recording it announced", said)
        return Path(said[0])

    def close(self, claimed=False, also=()):
        """What the case's launches left in the game: what a playback writes, with what the case names
        `also`, and no artifact of the calibration among it. Then the copy goes."""
        harness, context = lifecycle(), self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (self.name, "an artifact of the calibration changed", artifacts)
        allowed = (["game-operation.yaml"] if claimed else []) + list(also)
        strangers = [path for path in harness.program_fake_strangers(changed, True) if path not in allowed]
        assert not strangers, (self.name, "changed in the game", strangers)
        shutil.rmtree(self.root, ignore_errors=True)
        return changed


def archives_differ(context, one, other, kind):
    """Why the archives two directories hold of one kind are not the same, or nothing: the archive comparer's
    own account (amd_sides/ArchivePairs.py), which has no tolerance: the container's and the streams' facts,
    every picture's time, every picture decoded and the sound sample for sample."""
    assert context.probe, ("the archives' comparison needs the clip probe: --probe=PATH")
    comparer = Path(__file__).with_name("amd_sides") / "ArchivePairs.py"
    done = subprocess.run([sys.executable, "-B", str(comparer), "--probe", context.probe, "--kinds", kind,
                           str(one), str(other)], capture_output=True, text=True, timeout=1800)
    logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
    if logs:
        # The comparer's own lines, kept with the launches' output.
        Path(logs, "archive-pairs-%s.log" % kind).write_text(done.stdout + done.stderr)
    if done.returncode == 0:
        return None
    return "ArchivePairs exits %d: %s%s" % (done.returncode, done.stdout[-1500:], done.stderr[-500:])


class Followed:
    """What a managed run's program printed, read while it runs, and what the run is told at a line of it.

    The finalizer keeps its program's output in the run's working directory (`pipeline.log`), which goes with
    the publication: the file is read every few hundredths of a second, and the longest reading is kept. What
    a run prints as it begins is in it; its last lines need not be. Each whole line is kept with the time it
    was first read at, in seconds from when the reading began.

    `steps` are (when, told) pairs, each taken once, in their order: `when` is a function of the lines read so
    far, and `told` a line that is then written to the launch's input, which the finalizer hands on to its
    program. That input is given to this reader by a step of the launch's own (`hand`), taken as the launch
    starts. A step waits no longer than the launch lasts, which the launch's own patience bounds.
    """

    def __init__(self, path, steps=()):
        self.path, self.text = Path(path), ""
        self.began = time.monotonic()
        self.log, self.taken, self.pending = [], [], list(steps)
        self.input, self.grew = None, None
        self.done = threading.Event()
        self.reader = threading.Thread(target=self.read, daemon=True)

    def hand(self, process, _found):
        """A step's act of the launch: the launch's input, by which this tells the run what its steps say."""
        self.input = process.stdin

    def read(self):
        while True:
            try:
                text = self.path.read_text(errors="replace")
            except OSError:
                text = ""
            now = time.monotonic() - self.began
            if len(text) > len(self.text):
                whole = text[:text.rfind("\n") + 1].splitlines()
                self.log += [(now, line.strip()) for line in whole[len(self.log):]]
                self.text, self.grew = text, now
            while self.pending and self.input is not None and self.pending[0][0]([line for _, line in self.log]):
                _, told = self.pending.pop(0)
                self.taken.append((now, len(self.log)))
                try:
                    self.input.write(told + "\n")
                    self.input.flush()
                except (OSError, ValueError):
                    # The run has ended and closed its input: the case fails on what it left.
                    pass
            if self.done.is_set():
                return
            time.sleep(0.02)

    def __enter__(self):
        self.reader.start()
        return self

    def __exit__(self, *_):
        self.done.set()
        self.reader.join(timeout=10)

    def lines(self):
        return [line.strip() for line in self.text.splitlines()]


def beside_a_preview(case, more=None):
    """The environment of a launch with a preview: no window to draw into, and the device that plays
    nothing, as the preview cases give them (AmdPreviewCases.py)."""
    return previews().preview_environment(case, more)


def first_request(role):
    """The request a program answers its launch's own selection of a channel under (AmdPreviewCases.py)."""
    return previews().ANSWERS[role]["first"]


def stop_steps(role, after=STOPPED_AFTER):
    """The steps of a launch that is stopped: the preview's first picture, and `q` so many pairs after it."""
    return [(previews().ready("program", first_request(role)), None), (launches().More(after), "q")]


def stopped_once(role, after=STOPPED_AFTER):
    """The same stop for a managed run, whose program's lines its reader has (Followed): true once the
    preview has said its first picture and so many pairs were reported after that."""
    ready = previews().ready("program", first_request(role))

    def when(lines):
        said = next((index for index, line in enumerate(lines) if line.startswith(ready)), None)
        return said is not None and sum(line.startswith("HSTREAM_AMD_FRAME ") for line in lines[said:]) >= after
    return when


def shown(name, lines, role, whole=True, selected=None, windows=("program",)):
    """What a launch beside a preview is held to of its preview, from the lines it printed: Program's channel
    said once that its window drew a first picture, under the request the program answers the launch's own
    selection by, and each channel the launch `selected` after that, as (channel, request), said so once
    under its request; and, where the run's last lines are among them (`whole`, or the record is there), that
    the run said what each of its `windows` drew, and that each channel that was shown drew pictures. Returns
    what Program's draws did, how many drew a picture and how many cleared the window instead; nothing where
    the run's last lines were not read."""
    view = previews()
    ready = [line for line in lines if line.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in line]
    wanted = [view.ready(channel, request) for channel, request in [("program", first_request(role))] + list(
        selected or [])]
    assert len(ready) == len(wanted) and all(line.startswith(text) for line, text in zip(ready, wanted)), (
        name, "the preview's first pictures", ready[:4], wanted)
    draws = {}
    for line in lines:
        if line.startswith("HSTREAM_AMD_PREVIEW_DRAWN "):
            words = dict(word.split("=", 1) for word in line.split()[1:])
            draws[words["channel"]] = (int(words["pictures"]), int(words["cleared"]))
    if whole or draws:
        assert set(draws) == set(windows), (name, "the windows' draws", draws)
        for channel in {"program"} | {channel for channel, _ in selected or []}:
            assert draws[channel][0] > 0, (name, "a channel that was shown drew nothing", channel, draws)
    return draws.get("program")


def ahead_of_source(log):
    """How far a run played ahead of its source, in seconds, from its lines and the times they were read at:
    the video since its first pair less the time that passed since that pair was reported, at its most. A run
    that plays no faster than its source stays at nought or under it, but for the pictures an output holds
    ready; a host that works slower than the source stays under it whatever the run's pace."""
    first, ahead = None, None
    for moment, line in log:
        if not line.startswith("HSTREAM_AMD_FRAME "):
            continue
        at = int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
        first = first or (moment, at)
        ahead = max(ahead if ahead is not None else -math.inf, (at - first[1]) / 1e9 - (moment - first[0]))
    return ahead


def stored_configuration(case, database, what=""):
    """The one configuration a recording stores with its run, as a document."""
    import yaml  # Only the hardware suite and the stand-in's test read a recording.
    _, _, _, _, configurations = lifecycle().telemetry_run(database)
    assert len(configurations) == 1, (case.name + what, "the stored configurations", len(configurations))
    configuration = yaml.safe_load(configurations[0])
    assert configuration["schema"] == "hstream-run-configuration-v1", (case.name + what, configuration.get("schema"))
    return configuration


def envelope_held(case, configuration, role, times, what=""):
    """What a run's stored configuration says of its launch, by the program that wrote it."""
    context, name = case.context, case.name + what
    answers = ANSWERS[role]["envelope"]
    launch = configuration["launch"]
    # Both say where the launch asked the run to begin.
    requested = int(Fraction(context.start) * 10**9)
    assert launch["start-time-ns"] == requested, (name, "the start", launch.get("start-time-ns"), requested)
    # The launcher adds the time of its first sample, the first pair it reported; the application has none.
    if answers["first_sample"]:
        assert launch.get("first-sample-time-ns") == times[0], (name, "the first sample", launch, times[:1])
    else:
        assert "first-sample-time-ns" not in launch, (name, "a first sample's time", launch)
    # The launcher names the three configuration files the launch read; the application does not.
    if answers["files"]:
        read = launch.get("configuration-files") or {}
        assert set(read) == {"application", "play-tracker", "detector"}, (name, "the files the launch read", read)
        assert Path(read["application"]).resolve() == context.structural.resolve(), (name, read, context.structural)
    else:
        assert "configuration-files" not in launch, (name, "the files the launch read", launch)
    layers = configuration.get("input-layers") or {}
    assert ("defaults" in layers) == answers["defaults"], (name, "the layers", sorted(layers))
    assert ("input-documents" in configuration) == answers["documents"], (name, "the documents", sorted(configuration))
    # Both store the camera files the recording was made from, by which a replay finds them unchanged.
    assert set(configuration.get("source-files") or {}) == {"left", "right"}, (name, "the camera files")


def telemetry_case(context, name):
    """A run that is given a telemetry directory records the play tracker's database there.

    A run that completes closes a complete database: one sample for each pair, at that pair's time. A run that
    is terminated leaves its database not complete; what else it leaves is each program's own answer.
    """
    case = Case(context, name)
    path = context.directory / (name + "-" + context.role + ".mp4")
    recordings = context.directory / (name + "-" + context.role + "-recordings")
    # The database is named by the game name the launch gives it, which is not the game's own here.
    label = "lifecycle-recording"
    private = "--options=pipeline.ds-playtracker.private-properties."
    words = ["--options=video_out.output_video_path=" + str(path), private + "telemetry-db-dir=" + str(recordings),
             private + "telemetry-game-id=" + label]
    aborted = name == "telemetry_abort"
    if aborted:
        # A limit of twenty seconds, far past the twentieth pair, at which the run is terminated.
        terminate = lambda process, _: process.send_signal(signal.SIGTERM)
        run = case.launch(case.line(context.cli, "ENCODE_FILE", *words, "-t=20"), [(20, terminate)])
    else:
        run = case.launch(case.line(context.cli, "ENCODE_FILE", *words, "-t=0.251"))
    try:
        harness = lifecycle()
        database = recordings / (label + "_telemetry-1.db")
        if aborted:
            answers = context.answers["terminated"]
            text = text_of(run)
            assert len(run.taken) == 1, (name, "the run ended before its twentieth pair", text[-2000:])
            assert run.code == answers["code"], (name, "the status of a terminated run", run.code, text[-2000:])
            assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
            assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for _, line in run.log), (name, "a last record")
            assert not run.left, (name, "a process is left", run.left)
            # The archive: nothing under its name, or what was written of it.
            assert path.exists() == answers["archive"], (name, "the archive's file", path.exists())
            assert not path.exists() or path.stat().st_size > 0, (name, "an archive of no bytes")
            assert case.claimed() == answers["claimed"], (name, "the game's claim", case.claimed())
            assert case.announced(run) == database, (name, "the database", database)
            (recorded_game, complete, outcome, _), samples, _, _, _ = harness.telemetry_run(database)
            assert recorded_game == label, (name, recorded_game)
            assert (complete, outcome) == (answers["complete"], answers["outcome"]), (
                name, "what the database says of a terminated run", complete, outcome)
            frames = len(case.pairs(run))
            assert frames >= 20, (name, frames)
            # A claim that is left is what the next launch is refused by: the case removes the copy with it.
            changed = case.close(claimed=answers["claimed"])
        else:
            times, observed = case.held(run, Fraction("0.251"))
            assert case.announced(run) == database, (name, "the database", database)
            (recorded_game, complete, outcome, sample_count), samples, tracks, program, _ = harness.telemetry_run(database)
            frames = len(times)
            assert recorded_game == label, (name, recorded_game)
            assert (complete, outcome, sample_count) == (1, "end-of-stream", frames), (
                name, complete, outcome, sample_count, frames)
            # One sample for each pair the run completed, at that pair's time from the first.
            assert samples == [moment - times[0] for moment in times], (name, samples, times)
            assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
            # The Program camera's rectangle is recorded with the pairs that have one: some, and no more than all.
            assert 0 < program <= frames, (name, program, frames)
            # The run's configuration is stored with it: the telemetry directory and name in effect, and what
            # each program says of its launch.
            configuration = stored_configuration(case, database)
            settings = configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
            assert settings["telemetry-db-dir"] == str(recordings) and settings["telemetry-game-id"] == label, (
                name, settings)
            envelope_held(case, configuration, context.role, times)
            # What the stored configuration holds, by name, for whoever reads the two programs' side by side.
            stored = dict(top=sorted(configuration), launch=sorted(configuration["launch"]),
                          layers=sorted(configuration.get("input-layers") or {}))
            context.archive(path, frames)
            changed = case.close()
        told = dict(case=name, role=context.role, exit=run.code, frames=frames, samples=len(samples),
                    outcome=outcome, published=path.exists(), changed=changed)
        if not aborted:
            told["stored"] = stored
        print(json.dumps(told), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def telemetry_only_managed_case(context, name):
    """A managed run for the telemetry alone: Program into the sink that discards under the finalizer, which
    publishes the play tracker's database into the game and nothing else, and leaves no claim and no working
    directory. The line names the one structural file, as the desktop's does."""
    import yaml
    assert context.finalizer, (name, "the case needs the finalizer: --finalizer=PATH")
    case, harness = Case(context, name), lifecycle()
    run_id = "telemetry-only-" + uuid.uuid4().hex
    work_root = context.directory / (name + "-" + context.role + "-work")
    work = work_root / context.game / "runs" / run_id
    private = "--options=pipeline.ds-playtracker.private-properties."
    args = [context.finalizer, "--game-dir", str(case.game), "--work-root", str(work_root), "--run-id", run_id,
            "--telemetry-only", "--",
            *case.line(context.cli, "FAKE", "-c", str(context.structural), "-t=0.251",
                       "--options=hstream_ui.job.capture_telemetry=true", "--options=pipeline.hmaudio.enable=1",
                       private + "telemetry-db-dir=" + str(work_root / context.game),
                       private + "telemetry-game-id=" + context.game)]
    before = set(case.game.iterdir())
    run = case.launch(args)
    try:
        text = text_of(run)
        assert run.code == 0, (name, "the finalizer's status", run.code, text[-3000:])
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
        assert not case.claimed(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)
        receipt = yaml.safe_load((case.game / "_hockeymon" / ("hstream-job-" + run_id + ".yaml")).read_text())
        assert receipt["state"] == "complete" and not work.exists(), (name, receipt["state"], str(work))
        assert receipt["telemetry_required"] is True and receipt["telemetry_only"] is True, (name, receipt)
        artifacts = {item["kind"]: Path(item["destination"]) for item in receipt["artifacts"]}
        assert set(artifacts) == {"telemetry"} and len(receipt["artifacts"]) == 1, (name, "what was published", artifacts)
        assert set(artifacts.values()) == set(case.game.iterdir()) - before, (name, artifacts)
        (recorded_game, complete, outcome, frames), pts, _, cameras, _ = harness.telemetry_run(artifacts["telemetry"])
        assert (recorded_game, complete, outcome) == (context.game, 1, "end-of-stream"), (
            name, recorded_game, complete, outcome)
        assert frames == math.ceil(Fraction("0.251") * context.rate), (name, "the samples", frames)
        assert len(pts) == frames and pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), (name, pts[:5])
        assert 0 < cameras <= frames, (name, frames, cameras)
        configuration = stored_configuration(case, artifacts["telemetry"])
        assert configuration["resolved"]["hstream_ui"]["job"]["capture_telemetry"] is True, name
        # The times of a managed run's pairs are in its own log, which goes with its working directory: the
        # launcher's first sample is held to the start alone here.
        requested = int(Fraction(context.start) * 10**9)
        first = configuration["launch"].get("first-sample-time-ns", requested)
        envelope_held(case, configuration, context.role, [first])
        assert 0 <= first - requested < context.period, (name, "the first sample", first, requested)
        # The published database, its receipt and the publication's lock are what the run leaves in the game
        # beside a playback's.
        artifacts["telemetry"].unlink()
        receipt_name = "hstream-job-" + run_id + ".yaml"
        changed = case.close(also=[receipt_name, PUBLICATION_LOCK])
        assert receipt_name in changed, (name, "the receipt", changed)
        changed = [path for path in changed if path != receipt_name]
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=frames, published=["telemetry"],
                              changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


class Replays:
    """A recording made on a case's game, and replays of it.

    The recording lies in the game's own directory under the game's name, as a published one does, and a
    replay names it by its file's name and its run: the plan's tool reads a recording where it lies beside
    the game's cameras.
    """

    def __init__(self, case, cli, application):
        self.case, self.cli, self.application = case, cli, application
        self.role = "one" if application else "launcher"
        self.count = 0

    def record(self, seconds=RECORDED):
        """Program into the sink that discards for RECORDED seconds, or for `seconds`, recorded into the
        game's directory. Returns the database and its run."""
        case, context = self.case, self.case.context
        private = "--options=pipeline.ds-playtracker.private-properties."
        what = " (the recording by the %s)" % self.role
        run = case.launch(
            case.line(self.cli, "FAKE", "-t=%s" % seconds, private + "telemetry-db-dir=" + str(case.game),
                      private + "telemetry-game-id=" + context.game),
            application=self.application)
        try:
            times, _ = case.held(run, seconds, what)
            database = case.announced(run, what)
            assert database.parent == case.game, (case.name + what, "where the recording lies", database)
            held = recording(database)
            assert (held.game, held.completed, held.outcome) == (context.game, 1, "end-of-stream"), (
                case.name + what, held.told())
            assert len(held.frames()) == len(times), (case.name + what, held.told(), len(times))
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return database, held.run

    def replay(self, database, run_id, mode, *more, cli=None, application=None, status=0, records=True, steps=(),
               sinks="FAKE", limit=REPLAYED, env=None):
        """Program for REPLAYED seconds, or for `limit`, with the recording's detections or tracks in the
        detector's place, recorded into a directory of its own, or, with `records` false, with no telemetry
        directory on its line: into the sink that discards, or into `sinks`; `steps` are what the launch is
        sent (the launches' reader's) and `env` what is added to its environment. Returns the launch and where it
        recorded."""
        case, context = self.case, self.case.context
        cli = self.cli if cli is None else cli
        application = self.application if application is None else application
        self.count += 1
        recordings = context.directory / ("%s-%s-replayed-%d" % (case.name, context.role, self.count))
        private = "--options=pipeline.ds-playtracker.private-properties."
        recorded = [private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + context.game]
        run = case.launch(
            case.line(cli, sinks, "-t=%s" % limit, "--require-telemetry-replay",
                      "--options=telemetry.reuse.mode=" + mode, "--options=telemetry.reuse.database=" + database.name,
                      "--options=telemetry.reuse.run_id=" + run_id, *(recorded if records else []), *more),
            steps, application=application, env=env)
        return run, recordings


def replay_held(case, run, recordings, source, run_id, mode, what, planned=False, bounded=REPLAYED):
    """What a replay that plays is held to: one that plays REPLAYED seconds, or `bounded` seconds, or, with
    none, as far as it was let. Returns its recording."""
    name = case.name + what
    try:
        times, observed = case.held(run, bounded, what)
        said = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        assert len(said) == 1 and said[0] and said[0].groups() == (mode, run_id), (
            name, "the replay's record", [line for _, line in run.log if line.startswith("HSTREAM_TELEMETRY_REPLAY")])
        # A replay runs no detector: it asks the model cache for nothing.
        text = text_of(run)
        assert "MIGraphX cache" not in text, (name, "a replay asked the model cache")
        database = case.announced(run, what)
        assert database.parent == recordings, (name, "where the replay recorded", database)
        held = recording(database)
        assert (held.completed, held.outcome) == (1, "end-of-stream") and held.run != run_id, (name, held.told())
        frames = len(times)
        assert len(held.frames()) == frames, (name, held.told(), frames)
        tracks = held.query("SELECT count(*) FROM tracks WHERE run_id = ?", held.run)[0][0]
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        # What was replayed is what was recorded: the replay's samples, detections, tracks and camera are the
        # recording's own for the part it played, to the bit.
        differ = first_samples_differ(database, source, frames, planned)
        assert differ is None, (name, "the replay is not its recording's first samples", differ)
        return database
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def last_counts(run):
    """The pictures and the track observations a launch's last record says; nothing where it says none."""
    said = [re.fullmatch(r"HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)", line.strip())
            for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    return (int(said[-1].group(1)), int(said[-1].group(2))) if said and said[-1] else None


def replay_seek_held(case, replays, source, run_id, plain):
    """A seek sent into a replay that records nothing: neither program carries it out.

    The recording's tracks are replayed once more for the same part, into the sink that discards and with no
    telemetry directory on the line, and the launch is sent a seek at its fourth pair. The program answers
    it once, in its own words (ANSWERS), and says nothing else of a seek. The run plays on as a replay that is
    sent nothing does: its pairs from nought with no gap, each one period after the one before, to the end of
    its part; the replay's record once; nothing asked of the model cache; no recording; and a last record
    with the counts of `plain`, the replay of the same part that was sent no seek.
    """
    context, what = case.context, " (a seek in a replay that records nothing)"
    name = case.name + what
    seek = REPLAY_SEEK % REPLAY_SEEK_GENERATION
    run, _ = replays.replay(source, run_id, "tracks", records=False, steps=[(4, seek)])
    try:
        case.held(run, REPLAYED, what)
        text = text_of(run)
        assert len(run.taken) == 1, (name, "the seek was not sent", run.taken)
        seeks = [line.strip() for _, line in run.log if line.startswith("HSTREAM_SEEK")]
        assert seeks == [context.answers["replay_seek"] % REPLAY_SEEK_GENERATION], (
            name, "what the run says of the seek", seeks)
        said = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        assert len(said) == 1 and said[0] and said[0].groups() == ("tracks", run_id), (
            name, "the replay's record", [line for _, line in run.log if line.startswith("HSTREAM_TELEMETRY_REPLAY")])
        assert "MIGraphX cache" not in text, (name, "a replay asked the model cache")
        assert "HSTREAM_TELEMETRY manifest=" not in text, (name, "a recording by a launch that names no directory")
        counts, unsought = last_counts(run), last_counts(plain)
        assert counts and counts == unsought and counts[1] > 0, (
            name, "the last record's counts and those of the replay that was sent no seek", counts, unsought)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    return run


def replay_case(context, name):
    """Program with a recording's tracks, or its detections, in the detector's place.

    The program records a part of the game and replays the first half of it: the replay says which run it
    replays, compiles and loads no detector, and records the same samples, detections, tracks and camera
    rectangles as the recording holds for that part, to the bit. With the launcher beside the one application,
    the launcher records too and both programs replay its recording: their two recordings of the replay are
    the same to the bit. The tracks are replayed a second time by the program itself with a seek sent into
    the replay (replay_seek_held).
    """
    mode = "tracks" if name == "replay_tracks" else "detections"
    case = Case(context, name)
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record()
    run, recordings = own.replay(source, run_id, mode)
    replayed = replay_held(case, run, recordings, source, run_id, mode, " (its own recording)")
    told = dict(case=name, role=context.role, exit=run.code, frames=len(recording(replayed).frames()))
    if mode == "tracks":
        replay_seek_held(case, own, source, run_id, run)
        told["seek"] = context.answers["replay_seek"] % REPLAY_SEEK_GENERATION
    if context.application and context.launcher:
        # The launcher's recording takes the place of the application's under the game's name.
        source.unlink()
        theirs = Replays(case, context.launcher, False)
        source, run_id = theirs.record()
        run, recordings = own.replay(source, run_id, mode, cli=context.launcher, application=False)
        by_launcher = replay_held(case, run, recordings, source, run_id, mode, " (the launcher's, by the launcher)")
        run, recordings = own.replay(source, run_id, mode)
        by_one = replay_held(case, run, recordings, source, run_id, mode, " (the launcher's, by the one application)")
        differ = lifecycle().recordings_differ(by_one, by_launcher)
        assert differ is None, (name, "the two programs' replays of one recording are not the same", differ)
        told["equal_to_the_launchers"] = True
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def planned_frames(context, database, run_id):
    """The plan the bundled baseline's settings make for a recording: for each of its frames, counted from
    nought, the planned frame's left, top, width and height, or nothing for a frame without a play target."""
    assert context.plan, ("look_ahead", "the case needs the plan's tool: --plan=PATH")
    done = subprocess.run([context.plan, str(database), context.game, run_id], capture_output=True, text=True,
                          timeout=600)
    assert done.returncode == 0, ("look_ahead", "the plan's tool", done.returncode, done.stderr[-2000:])
    lines = done.stdout.splitlines()
    assert lines and lines[0] == "frame,left,top,width,height", ("look_ahead", "the plan's heading", lines[:1])
    plan = {}
    for line in lines[1:]:
        frame, *box = line.split(",")
        plan[int(frame)] = tuple(float(number) for number in box) if all(box) else None
    return plan


def look_ahead_case(context, name):
    """A camera planned over a recording (`rink.camera.look_ahead.enabled`) in a run that replays its tracks.

    The launcher's admission refuses the key by name, with nothing played and nothing left. The one
    application plans: it says so once, with the run it planned over, and the `program` frame it records for a
    sample is, to a hundredth of a pixel, the frame the plan's tool gives for that frame of the recording; the
    follower's own frame is recorded beside it as `program-native`. `look_ahead_preview` is the same launch
    with the render sink: the planned run shows Program in the desktop's window.
    """
    case = Case(context, name)
    preview = name == "look_ahead_preview"
    key = ["--options=rink.camera.look_ahead.enabled=true"] + ([*PREVIEW, previews().SOUND] if preview else [])
    beside = dict(sinks="RENDER", env=beside_a_preview(case)) if preview else {}
    replays = Replays(case, context.cli, context.application)
    source, run_id = replays.record()
    run, recordings = replays.replay(source, run_id, "tracks", *key, **beside)
    refused = context.answers["planned"]
    try:
        text = text_of(run)
        told = dict(case=name, role=context.role, exit=run.code)
        if refused:
            assert run.code == 1 and refused in text, (name, "the admission's refusal", run.code, text[-2000:])
            assert not case.pairs(run) and not recordings.exists(), (name, "a refused launch played or recorded")
            assert not any(line.startswith("HSTREAM_LOOK_AHEAD_CAMERA") for _, line in run.log), (name, "a plan")
            assert not case.claimed() and not run.left, (name, "what a refused launch left", run.left)
        else:
            replay_held(case, run, recordings, source, run_id, "tracks", " (planned)", planned=True)
            said = [PLANNED_RECORD.match(line.strip()) for _, line in run.log
                    if line.startswith("HSTREAM_LOOK_AHEAD_CAMERA ")]
            assert len(said) == 1 and said[0] and said[0].group(1) == run_id, (
                name, "the plan's record", [line for _, line in run.log if line.startswith("HSTREAM_LOOK_AHEAD")])
            plan = planned_frames(context, source, run_id)
            held = recording(case.announced(run))
            program, native = held.rectangles("program"), held.rectangles("program-native")
            assert program and set(program) == set(native), (name, "the planned and the follower's frames",
                                                             len(program), len(native))
            # A replay begins at the recording's first frame, so its sample N is the recording's frame N - 1.
            worst = 0.0
            for (sample,), box in sorted(program.items()):
                planned = plan.get(sample - 1)
                assert planned is not None, (name, "a frame recorded where the plan has none", sample)
                worst = max([worst] + [abs(one - other) for one, other in zip(box, planned)])
            assert worst <= 0.01, (name, "the recorded frames are not the plan's", worst)
            missing = [frame + 1 for frame, box in plan.items() if box is not None and frame < len(held.frames())
                       and (frame + 1,) not in program]
            assert not missing, (name, "the plan has a frame the run did not record", missing[:5])
            assert any(program[place] != native[place] for place in program), (
                name, "the planned frame is the follower's own in every sample")
            told.update(frames=len(held.frames()), planned=len(program), worst=round(worst, 6))
            if preview:
                told["draws"] = shown(name, [line for _, line in run.log], context.role)
        if context.application and context.launcher and context.answers["planned"] is None:
            # The launcher's own answer, beside the application's: its admission refuses the key.
            other, their_recordings = replays.replay(
                source, run_id, "tracks", *key, cli=context.launcher, application=False, **beside)
            their_text = text_of(other)
            assert other.code == 1 and LOOK_AHEAD_REFUSED in their_text, (
                name, "the launcher's refusal", other.code, their_text[-2000:])
            assert not their_recordings.exists() and not case.claimed(), (name, "what the launcher's refusal left")
            told["launcher_refuses"] = True
        source.unlink()
        told["changed"] = case.close()
        print(json.dumps(told), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


class ManagedReplay:
    """One managed run: the finalizer, the program under it, what the program printed while it ran, and what
    the run left in the game. It replays a recording's tracks into the 4K copy, or, `alone`, its detections
    into the sink that discards under a manifest for the telemetry alone.

    `mode` names what it replays where that is not its kind's own, and with no `source` it replays nothing
    and detects. With `preview` the line has the render sink beside the 4K copy, or alone, and the preview's
    words and environment; with `discards` too, beside the sink that discards. `limit` is the run's length in
    seconds, and with `stop` the run is told to stop that many pairs after its preview's first picture."""

    def __init__(self, case, cli, application, source, source_run, *more, alone=False, mode=None, preview=False,
                 limit=REPLAYED, stop=None, discards=False):
        context = case.context
        assert context.finalizer, (case.name, "the case needs the finalizer: --finalizer=PATH")
        self.case, self.application, self.alone = case, application, alone
        self.mode = mode or ("detections" if alone else "tracks")
        self.replays, self.preview, self.limit, self.stop = source is not None, preview, limit, stop
        self.role = "one" if application else "launcher"
        self.run_id = "replay-" + uuid.uuid4().hex
        work_root = context.directory / ("%s-%s-work-%s" % (case.name, context.role, self.role))
        self.work = work_root / context.game / "runs" / self.run_id
        private = "--options=pipeline.ds-playtracker.private-properties."
        sinks = "FAKE" if alone else MANAGED_SINK
        if preview:
            sinks = "RENDER" if alone and not discards else "RENDER," + sinks
        replayed = ["--require-telemetry-replay", "--options=telemetry.reuse.mode=" + self.mode,
                    "--options=telemetry.reuse.database=" + source.name,
                    "--options=telemetry.reuse.run_id=" + source_run] if self.replays else []
        args = [context.finalizer, "--game-dir", str(case.game), "--work-root", str(work_root), "--run-id",
                self.run_id, *(["--telemetry-only"] if alone else []), "--",
                *case.line(cli, sinks, "-t=%s" % limit, *replayed,
                           "--options=hstream_ui.job.capture_telemetry=true", "--options=pipeline.hmaudio.enable=1",
                           private + "telemetry-db-dir=" + str(work_root / context.game),
                           private + "telemetry-game-id=" + context.game, *more)]
        self.before = set(case.game.iterdir())
        # A run that is stopped is told so by its program's own lines, which the finalizer keeps in a file.
        told = [(stopped_once(self.role, stop), "q")] if stop is not None else []
        with Followed(self.work / "pipeline.log", told) as followed:
            self.run = case.launch(args, [(launches().After(0), followed.hand)] if told else (),
                                   application=application, env=beside_a_preview(case) if preview else None)
        self.printed = followed
        case.keep(followed.text, self.role + "-program")
        self.receipt_name = "hstream-job-" + self.run_id + ".yaml"

    def text(self):
        return text_of(self.run) + self.printed.text

    def bitrate(self):
        """The bitrate the program said it opens its archive at, in kbit/s."""
        said = [ARCHIVE_RECORD.match(line) for line in self.printed.lines() if line.startswith("HSTREAM_AMD_ARCHIVE ")]
        assert len(said) == 1 and said[0], (self.case.name, "what the program said of its archive",
                                            [line for line in self.printed.lines() if "HSTREAM_AMD_ARCHIVE" in line])
        return int(said[0].group(1))

    def published(self, source, source_run, what, label=None, planned=False):
        """What a managed run that publishes is held to. Returns what it published, by kind, and its number."""
        import yaml
        case, context, name = self.case, self.case.context, self.case.name + what
        text = self.text()
        try:
            assert self.run.code == 0, (name, "the finalizer's status", self.run.code, text[-3000:])
            assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
            assert not case.claimed(), (name, "claimed")
            assert not self.run.left, (name, "a process is left", self.run.left)
            said = [REPLAY_RECORD.match(line) for line in self.printed.lines()
                    if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
            if self.replays:
                # The program said which run it replays, once, and asked the model cache for nothing.
                assert len(said) == 1 and said[0] and said[0].groups() == (self.mode, source_run), (
                    name, "the replay's record",
                    [line for line in self.printed.lines() if "TELEMETRY_REPLAY" in line])
                assert "MIGraphX cache" not in text, (name, "a replay asked the model cache")
            else:
                assert not said, (name, "a run that replays nothing said a replay", said)
            if self.preview:
                # The preview's first picture; the run's last lines go with its working directory.
                shown(name, self.printed.lines(), self.role, whole=False)
            if self.stop is not None:
                assert self.printed.taken, (name, "the run ended before it was told to stop", text[-3000:])
            receipt = yaml.safe_load((case.game / "_hockeymon" / self.receipt_name).read_text())
            assert receipt["state"] == "complete" and not self.work.exists(), (name, receipt["state"], str(self.work))
            assert receipt["telemetry_required"] is True and receipt["telemetry_only"] is self.alone, (
                name, "the receipt's kind", receipt.get("telemetry_required"), receipt.get("telemetry_only"))
            assert bool(receipt.get("planned_camera", False)) == planned, (
                name, "the receipt's mark of a planned camera", receipt.get("planned_camera"))
            artifacts = {item["kind"]: Path(item["destination"]) for item in receipt["artifacts"]}
            kinds = {"telemetry"} if self.alone else {MANAGED_KIND, "sidecar", "telemetry"}
            assert set(artifacts) == kinds and len(receipt["artifacts"]) == len(kinds), (
                name, "what was published", sorted(artifacts))
            assert set(artifacts.values()) == set(case.game.iterdir()) - self.before, (
                name, "what the game's directory gained", sorted(path.name for path in artifacts.values()))
            # The names: the game's, the kind's, the label a planned run is published under, and one number
            # for all of a run's outputs, the game's next.
            numbers = [int(match.group(1)) for path in self.before
                       for match in [re.search(r"-(\d+)\.(?:mp4|db|jsonl)$", path.name)] if match]
            number = max(numbers, default=0) + 1
            suffix = ("--" + label if label else "") + "-%d" % number
            video = "%s-%s-with-audio%s.mp4" % (context.game, MANAGED_NAME, suffix)
            names = {MANAGED_KIND: video, "sidecar": video + ".hstream-archive.json",
                     "telemetry": "%s_telemetry%s.db" % (context.game, suffix)}
            names = {kind: named for kind, named in names.items() if kind in kinds}
            assert {kind: path.name for kind, path in artifacts.items()} == names, (
                name, "the published names", sorted(path.name for path in artifacts.values()), names)
            if not self.alone:
                sidecar = json.loads(artifacts["sidecar"].read_text())
                assert sidecar["game_id"] == context.game and sidecar["kind"] == "program_4k", (name, sidecar)
            # The published recording: complete, one sample a pair, and the recording's own for the part played.
            # A run that was stopped played as far as it was let: no fewer pairs than it was stopped after.
            held = recording(artifacts["telemetry"])
            assert (held.game, held.completed, held.outcome) == (context.game, 1, "end-of-stream"), (
                name, "the published recording is not closed complete", held.told())
            if self.stop is None:
                frames = math.ceil(self.limit * context.rate)
                assert len(held.frames()) == frames, (name, held.told(), frames)
            else:
                frames = len(held.frames())
                assert self.stop <= frames < math.ceil(self.limit * context.rate), (
                    name, "the samples of a run that was stopped", held.told(), self.stop)
            self.frames = frames
            if self.replays:
                assert held.run != source_run, (name, held.told())
                differ = first_samples_differ(artifacts["telemetry"], source, frames, planned)
                assert differ is None, (name, "the replay is not its recording's first samples", differ)
            # The archive holds a picture for each pair, with the camera's sound.
            if not self.alone:
                context.archive(artifacts[MANAGED_KIND], frames, True)
            return artifacts, number
        except BaseException:
            print(text, file=sys.stderr)
            raise

    def leaves(self):
        """What the run left in the game's state beside a playback's: its receipt and the publication's lock."""
        return [self.receipt_name, PUBLICATION_LOCK]

    def left(self):
        """What the run left, read and held to nothing: the finalizer's status, the receipt's state and what
        it lists, whether the working directory and the claim stand, and what the program's lines say."""
        import yaml
        record = self.case.game / "_hockeymon" / self.receipt_name
        receipt = (yaml.safe_load(record.read_text()) or {}) if record.exists() else {}
        return dict(status=self.run.code, receipt=receipt.get("state"),
                    kinds=sorted(item["kind"] for item in receipt.get("artifacts") or []),
                    work=self.work.exists(), claimed=self.case.claimed(), **self.told())

    def told(self):
        """What the program's own lines say of a run beside a preview, as far as they were read: the pairs it
        reported; its last record's, where that was read; for a run that was stopped, the pairs reported when
        it was told and the seconds from then to the last line read of it; and how far it played ahead of its
        source."""
        log = self.printed.log
        pairs = sum(line.startswith("HSTREAM_AMD_FRAME ") for _, line in log)
        last = [line for _, line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        told = dict(pairs_read=pairs, last_record=last[0] if last else None)
        if self.printed.taken:
            moment, lines = self.printed.taken[0]
            told.update(stopped_at=sum(line.startswith("HSTREAM_AMD_FRAME ") for _, line in log[:lines]),
                        within=round(self.printed.grew - moment, 3))
        ahead = ahead_of_source(log)
        if ahead is not None:
            told["ahead"] = round(ahead, 3)
        return told


def kept_apart(context, case, role, artifacts):
    """A published archive in a directory of its own, where the archive comparer reads it: the game's holds
    the cameras' files beside it."""
    directory = context.directory / ("%s-%s-archive-%s" % (case.name, context.role, role))
    directory.mkdir()
    shutil.copy2(artifacts[MANAGED_KIND], directory / artifacts[MANAGED_KIND].name)
    return directory


def replay_managed_case(context, name):
    """A recorded game played again under the finalizer: a managed run that replays a recording's tracks into
    the 4K copy, and one for the telemetry alone that replays its detections into the sink that discards.

    The finalizer publishes the archive, its sidecar and the run's own recording under the game's next number
    and leaves no claim and no working directory; the published recording is the replayed one's own for the
    part played, to the bit, and the archive holds a picture for each pair. The run for the telemetry alone
    publishes its recording and nothing else, under the next number again. With the launcher beside the one
    application the launcher records, both programs replay its recording under the finalizer, the launcher's
    archive at the bitrate the application says it writes at, and the two published archives and the
    published recordings of each kind of run are the same: the archives by the archive comparer, the
    recordings to the bit. `replay_managed_preview` is the same runs with the render sink beside the 4K copy,
    and alone in the run for the telemetry alone: each shows Program in the desktop's window.
    """
    case = Case(context, name)
    preview = name == "replay_managed_preview"
    words = [*PREVIEW, previews().SOUND] if preview else []
    held_to_launcher = context.application and context.launcher
    recorder = Replays(case, context.launcher, False) if held_to_launcher else Replays(
        case, context.cli, context.application)
    source, source_run = recorder.record()
    own = ManagedReplay(case, context.cli, context.application, source, source_run, *words, preview=preview)
    artifacts, number = own.published(source, source_run, " (by the %s)" % context.role)
    told = dict(case=name, role=context.role, exit=own.run.code, number=number,
                published=sorted(path.name for path in artifacts.values()))
    leaves = own.leaves()
    if held_to_launcher:
        # The launcher's archive at the application's bitrate: its own key, which the application has not.
        bitrate = own.bitrate()
        theirs = ManagedReplay(case, context.launcher, False, source, source_run, LAUNCHERS_BITRATE + str(bitrate),
                               *words, preview=preview)
        their_artifacts, their_number = theirs.published(source, source_run, " (by the launcher)")
        assert their_number == number + 1 and theirs.bitrate() == bitrate, (
            name, "the launcher's run", their_number, number, theirs.bitrate(), bitrate)
        differ = lifecycle().recordings_differ(artifacts["telemetry"], their_artifacts["telemetry"])
        assert differ is None, (name, "the two programs' published recordings are not the same", differ)
        differ = context.compare(kept_apart(context, case, "one", artifacts),
                                 kept_apart(context, case, "launcher", their_artifacts), MANAGED_KIND)
        assert differ is None, (name, "the two programs' published archives are not the same", differ)
        told.update(equal_to_the_launchers=True, bitrate_kbps=bitrate,
                    launchers=sorted(path.name for path in their_artifacts.values()))
        leaves += theirs.leaves()
        artifacts = dict(artifacts, **{"their " + kind: path for kind, path in their_artifacts.items()})
    # The run for the telemetry alone, which replays the recording's detections.
    alone = ManagedReplay(case, context.cli, context.application, source, source_run, *words, alone=True,
                          preview=preview)
    recorded, alone_number = alone.published(source, source_run, " (for the telemetry alone, by the %s)" % context.role)
    told.update(alone=recorded["telemetry"].name, alone_number=alone_number)
    leaves += alone.leaves()
    artifacts["alone"] = recorded["telemetry"]
    if held_to_launcher:
        theirs = ManagedReplay(case, context.launcher, False, source, source_run, *words, alone=True,
                               preview=preview)
        their_recorded, _ = theirs.published(source, source_run, " (for the telemetry alone, by the launcher)")
        differ = lifecycle().recordings_differ(recorded["telemetry"], their_recorded["telemetry"])
        assert differ is None, (name, "the two programs' recordings of the run for the telemetry alone", differ)
        told["alone_equal_to_the_launchers"] = True
        leaves += theirs.leaves()
        artifacts["their alone"] = their_recorded["telemetry"]
    for path in [source, *artifacts.values()]:
        path.unlink()
    changed = case.close(also=leaves)
    assert all(left in changed for left in leaves), (name, "the receipts and the publication's lock", changed)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


def look_ahead_managed_case(context, name):
    """A recorded game played again with the planned camera: the managed replay of a recording's tracks into
    the 4K copy, with `rink.camera.look_ahead.enabled`.

    The launcher's admission refuses the key under the finalizer too: the run fails with the launcher's
    status, nothing is published and no claim is left. The one application plans: it says so once, with the
    run it planned over, and the finalizer publishes the run's outputs under the word a planned run has
    (`lookahead`), with the game's next number; the published recording holds the plan's frames as `program`
    and the follower's as `program-native`. `look_ahead_managed_preview` is the same run with the render sink
    beside the 4K copy.
    """
    import yaml
    case = Case(context, name)
    preview = name == "look_ahead_managed_preview"
    key = ["--options=rink.camera.look_ahead.enabled=true"] + ([*PREVIEW, previews().SOUND] if preview else [])
    held_to_launcher = context.application and context.launcher
    recorder = Replays(case, context.launcher, False) if held_to_launcher else Replays(
        case, context.cli, context.application)
    source, source_run = recorder.record()
    told = dict(case=name, role=context.role)
    leaves = []

    def refused(replay, what):
        """The launcher's answer: its admission's words, its status through the finalizer, nothing published."""
        text = replay.text()
        try:
            assert replay.run.code == 1 and LOOK_AHEAD_REFUSED in text, (
                name + what, "the admission's refusal", replay.run.code, text[-2000:])
            assert not any(line.startswith(("HSTREAM_LOOK_AHEAD_CAMERA", "HSTREAM_AMD_FRAME"))
                           for line in replay.printed.lines()), (name + what, "a refused launch planned or played")
            assert set(case.game.iterdir()) == replay.before, (name + what, "a refused run published")
            assert not case.claimed() and not replay.run.left, (name + what, "what a refused run left", replay.run.left)
            record = case.game / "_hockeymon" / replay.receipt_name
            state = yaml.safe_load(record.read_text())["state"] if record.exists() else None
            assert state != "complete", (name + what, "the receipt of a refused run", state)
        except BaseException:
            print(text, file=sys.stderr)
            raise
        return [replay.receipt_name, PUBLICATION_LOCK]

    own = ManagedReplay(case, context.cli, context.application, source, source_run, *key, preview=preview)
    artifacts = {}
    if context.answers["planned"]:
        leaves += refused(own, " (by the launcher)")
        told.update(exit=own.run.code, refused=True)
    else:
        artifacts, number = own.published(source, source_run, " (planned)", label=PLANNED_LABEL, planned=True)
        try:
            said = [PLANNED_RECORD.match(line) for line in own.printed.lines()
                    if line.startswith("HSTREAM_LOOK_AHEAD_CAMERA ")]
            assert len(said) == 1 and said[0] and said[0].group(1) == source_run, (
                name, "the plan's record", [line for line in own.printed.lines() if "LOOK_AHEAD" in line])
            plan = planned_frames(context, source, source_run)
            held = recording(artifacts["telemetry"])
            program, native = held.rectangles("program"), held.rectangles("program-native")
            assert program and set(program) == set(native), (name, "the planned and the follower's frames",
                                                             len(program), len(native))
            worst = 0.0
            for (sample,), box in sorted(program.items()):
                planned = plan.get(sample - 1)
                assert planned is not None, (name, "a frame recorded where the plan has none", sample)
                worst = max([worst] + [abs(one - other) for one, other in zip(box, planned)])
            assert worst <= 0.01, (name, "the recorded frames are not the plan's", worst)
            assert any(program[place] != native[place] for place in program), (
                name, "the planned frame is the follower's own in every sample")
        except BaseException:
            print(own.text(), file=sys.stderr)
            raise
        leaves += own.leaves()
        told.update(exit=own.run.code, number=number, planned=len(program), worst=round(worst, 6),
                    published=sorted(path.name for path in artifacts.values()))
        if held_to_launcher:
            theirs = ManagedReplay(case, context.launcher, False, source, source_run, *key, preview=preview)
            leaves += refused(theirs, " (the launcher beside the application)")
            told["launcher_refuses"] = True
    for path in [source, *artifacts.values()]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


# How long the recording is that the stopped replays play from, in seconds: a replay ends inside its
# recording, and a run that is stopped STOPPED_AFTER pairs after its first picture ends well inside this.
STOP_RECORDED = Fraction(4)


def stop_held(case, run, recordings, what, source=None, source_run=None, mode=None, limit=None):
    """What a run that was told to stop beside a preview is held to, where no finalizer runs it: the status
    and the last record, whose pairs are the pairs reported, fewer than its `limit` of seconds holds; the
    preview's first picture and its draws; and a recording that is closed complete with a sample for each
    pair reported, each the replayed recording's own where the run replays. Returns what the run tells: its
    pairs, the pairs reported when it was told to stop, the seconds from then to the launch's end, and how
    far it played ahead of its source."""
    name, role = case.name + what, case.context.role
    # What the run left, said before it is held to anything.
    last = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    said = [line.split("manifest=", 1)[1].strip() for _, line in run.log if line.startswith("HSTREAM_TELEMETRY manifest=")]
    told = dict(status=run.code, steps=len(run.taken), pairs=len(case.pairs(run)), last_record=last[:1],
                claimed=case.claimed())
    if len(run.taken) == 2:
        told.update(stopped_at=run.taken[1][2], within=round(case.lasted - run.taken[1][0], 3))
    ahead = ahead_of_source(run.log)
    if ahead is not None:
        told["ahead"] = round(ahead, 3)
    if len(said) == 1 and Path(said[0]).is_file():
        held = recording(said[0])
        told.update(completed=held.completed, outcome=held.outcome, samples=len(held.frames()))
    print(json.dumps(dict(left=name, **told)), file=sys.stderr, flush=True)
    try:
        times, observed = case.held(run, None, what)
        assert len(run.taken) == 2, (name, "the run ended before it was told to stop", text_of(run)[-2000:])
        told["draws"] = shown(name, [line for _, line in run.log], role)
        replayed = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                    if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        if mode:
            assert len(replayed) == 1 and replayed[0] and replayed[0].groups() == (mode, source_run), (
                name, "the replay's record", replayed)
        else:
            assert not replayed, (name, "a run that replays nothing said a replay")
        database = case.announced(run, what)
        assert database.parent == recordings, (name, "where the run recorded", database)
        held = recording(database)
        assert (held.completed, held.outcome) == (1, "end-of-stream"), (
            name, "the recording is not closed complete", held.told())
        # A sample for each pair the run reported: the stream's end came through behind the last of them.
        assert len(held.frames()) == len(times) >= STOPPED_AFTER, (
            name, "the samples are not the pairs reported", held.told(), len(times))
        assert limit is None or len(times) < math.ceil(limit * case.context.rate), (
            name, "the run played on to its limit", len(times), limit)
        tracks = held.query("SELECT count(*) FROM tracks WHERE run_id = ?", held.run)[0][0]
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        if mode:
            differ = first_samples_differ(database, source, len(times))
            assert differ is None, (name, "the replay is not its recording's first samples", differ)
        return told
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def paced_stop_case(context, name):
    """A run beside a preview at the source's pace is told to stop while it records or is managed.

    A run is told to stop (`q`) so many pairs after its preview's first picture. The stream's end then has to
    come through the graph behind the pictures that are still under way, the preview's among them, before the
    program takes its graph down. Played by a run that detects, one that replays a recording's tracks and one
    that replays its detections, each three times: with a telemetry directory and no manifest; under the
    finalizer for the telemetry alone; and under the finalizer into the 4K copy. Held: the status; a
    recording that is closed complete, with a sample for each pair, each the replayed recording's own where
    the run replays; with no manifest the last record, whose pairs are the pairs reported, and the preview's
    draws; under the finalizer the receipt complete, the recording published, the archive whole with a
    picture for each sample, no working directory and no claim.
    """
    case = Case(context, name)
    role, cli, application = context.role, context.cli, context.application
    recorder = Replays(case, cli, application)
    source, source_run = recorder.record(STOP_RECORDED)
    private = "--options=pipeline.ds-playtracker.private-properties."
    preview = [*PREVIEW, PACED, previews().SOUND]
    kinds = (("detects", None), ("tracks", "tracks"), ("detections", "detections"))
    told = dict(case=name, role=role, runs={})
    for kind, mode in kinds:
        what = " (%s, no manifest)" % kind
        if mode is None:
            recordings = context.directory / ("%s-%s-recorded" % (name, role))
            run = case.launch(
                case.line(cli, "RENDER", "-t=20", *preview, SOUND_ON, private + "telemetry-db-dir=" + str(recordings),
                          private + "telemetry-game-id=" + context.game),
                stop_steps(role), env=beside_a_preview(case))
            told["runs"][kind] = stop_held(case, run, recordings, what, limit=20)
        else:
            run, recordings = recorder.replay(source, source_run, mode, *preview, SOUND_ON, sinks="RENDER",
                                              limit=STOP_RECORDED, steps=stop_steps(role), env=beside_a_preview(case))
            told["runs"][kind] = stop_held(case, run, recordings, what, source, source_run, mode, STOP_RECORDED)
    leaves, published = [], []
    for alone in (True, False):
        for kind, mode in kinds:
            what = " (%s, %s)" % (kind, "for the telemetry alone" if alone else "into the 4K copy")
            managed = ManagedReplay(case, cli, application, source if mode else None, source_run, *preview,
                                    alone=alone, mode=mode, preview=True, limit=STOP_RECORDED if mode else 20,
                                    stop=STOPPED_AFTER)
            print(json.dumps(dict(left=name + what, **managed.left())), file=sys.stderr, flush=True)
            artifacts, number = managed.published(source, source_run, what)
            told["runs"]["%s %s" % (kind, "alone" if alone else "archive")] = dict(
                number=number, samples=managed.frames, published=sorted(artifacts), **managed.told())
            leaves += managed.leaves()
            published += artifacts.values()
    for path in [source, *published]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


# How long the recording is that the replays beside a preview play from, and how much of it they play, in
# seconds: the replay ends inside the recording, with pairs enough for a launch's steps.
PREVIEW_RECORDED = Fraction(4)
PREVIEW_REPLAYED = Fraction(2)


def telemetry_preview_case(context, name):
    """A recording the launch makes beside a preview, with no manifest.

    A run with the render sink that is given a telemetry directory records the play tracker's database there
    as a run without the preview does, a sample for each pair at the pair's time, and shows Program in the
    desktop's window while it plays: the window says once that it drew its first picture and, at the run's
    end, that it drew pictures.
    """
    case, harness = Case(context, name), lifecycle()
    recordings = context.directory / (name + "-" + context.role + "-recordings")
    label = "lifecycle-recording"
    private = "--options=pipeline.ds-playtracker.private-properties."
    run = case.launch(
        case.line(context.cli, "RENDER", "-t=%s" % REPLAYED, *PREVIEW, previews().SOUND,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + label),
        env=beside_a_preview(case))
    try:
        times, observed = case.held(run, REPLAYED)
        draws = shown(name, [line for _, line in run.log], context.role)
        database = recordings / (label + "_telemetry-1.db")
        assert case.announced(run) == database, (name, "the database", database)
        (recorded_game, complete, outcome, sample_count), samples, tracks, program, _ = harness.telemetry_run(database)
        frames = len(times)
        assert recorded_game == label, (name, recorded_game)
        assert (complete, outcome, sample_count) == (1, "end-of-stream", frames), (
            name, complete, outcome, sample_count, frames)
        assert samples == [moment - times[0] for moment in times], (name, samples, times)
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        assert 0 < program <= frames, (name, program, frames)
        configuration = stored_configuration(case, database)
        settings = configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
        assert settings["telemetry-db-dir"] == str(recordings) and settings["telemetry-game-id"] == label, (
            name, settings)
        envelope_held(case, configuration, context.role, times)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=frames, samples=len(samples),
                              outcome=outcome, draws=draws, changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def channels_script(role):
    """The steps of a launch under the desktop's three windows that shows Program, asks for the Players layer,
    shows Stitched and shows Program again, each once its window has drawn; and the channels it selects after
    the launch's own, as (channel, request)."""
    view = previews()
    first = first_request(role)
    script = view.Script()
    script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=%d\n" % first)
    script.wait(view.answer("program", "activated", first) + "message=" + view.ANSWERS[role]["armed"] + "\n")
    script.wait(view.ready("program", first), then="@set-preview-overlays 2 1 0 0")
    script.wait(view.layers("applied", 2, 1, 0, 0), then="@set-preview-active stitched %d" % (first + 1))
    script.wait(view.answer("program", "deactivated", first + 1))
    script.wait(view.answer("stitched", "activated", first + 1))
    script.wait(view.ready("stitched", first + 1), then="@set-preview-active program %d" % (first + 2))
    script.wait(view.answer("stitched", "deactivated", first + 2))
    script.wait(view.answer("program", "activated", first + 2))
    script.wait(view.ready("program", first + 2))
    return script, [("stitched", first + 1), ("program", first + 2)]


def replay_preview_case(context, name):
    """Program with a recording's tracks, or its detections, in the detector's place, beside a preview.

    The program records a part of the game and replays the first half of it with the render sink on its line:
    the replay says which run it replays, compiles and loads no detector, shows Program in the desktop's
    window, and records the same samples, detections, tracks and camera rectangles as the recording holds for
    that part, to the bit. `replay_preview_tracks` replays the tracks under the desktop's three windows and
    takes the desktop's commands while it replays: the Players layer, then Stitched, which stands behind the
    play tracker, then Program again; each channel's window draws, and the channels' answers are the steps'
    own. `replay_preview_detections` replays the detections under Program's window alone.
    `replay_preview_paced` replays the tracks at the source's pace with the recorded sound, and plays no
    faster than its source. With the launcher beside the one application the launcher records too, both
    programs replay its recording beside their previews, and the two replays are the same to the bit.
    """
    view = previews()
    kind = name.rsplit("_", 1)[1]
    mode = "detections" if kind == "detections" else "tracks"
    case = Case(context, name)

    def replayed(replays, source, run_id, cli, application, what):
        role = "one" if application else "launcher"
        words, steps, selected, windows = [*PREVIEW, view.SOUND], [], None, ("program",)
        if kind == "tracks":
            script, selected = channels_script(role)
            words = [view.WINDOWS, "--ui-preview-active=program", view.SOUND]
            steps, windows = script.steps, ("program", "stitched", "source0")
        elif kind == "paced":
            words = [*PREVIEW, PACED, view.SOUND]
        run, recordings = replays.replay(source, run_id, mode, *words, cli=cli, application=application,
                                         sinks="RENDER", limit=PREVIEW_REPLAYED, steps=steps,
                                         env=beside_a_preview(case))
        database = replay_held(case, run, recordings, source, run_id, mode, what, bounded=PREVIEW_REPLAYED)
        told = {}
        try:
            assert len(run.taken) == len(steps), (
                case.name + what, "the preview stopped answering at step", len(run.taken), text_of(run)[-2000:])
            told["draws"] = shown(case.name + what, [line for _, line in run.log], role, selected=selected,
                                  windows=windows)
            if kind == "tracks":
                answered = view.answers_of(run)
                assert answered == script.answers, (
                    case.name + what, "the channels' answers are not the steps' own", answered, script.answers)
            if kind == "paced":
                ahead = ahead_of_source(run.log)
                assert ahead is not None and ahead < 0.5, (
                    case.name + what, "the run played ahead of the source by", ahead)
                told["ahead"] = round(ahead, 3)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return database, told

    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    replay, said = replayed(own, source, run_id, context.cli, context.application, " (its own recording)")
    told = dict(case=name, role=context.role, exit=0, frames=len(recording(replay).frames()), **said)
    if context.application and context.launcher:
        # The launcher's recording takes the place of the application's under the game's name.
        source.unlink()
        theirs = Replays(case, context.launcher, False)
        source, run_id = theirs.record(PREVIEW_RECORDED)
        by_launcher, _ = replayed(own, source, run_id, context.launcher, False, " (the launcher's, by the launcher)")
        by_one, _ = replayed(own, source, run_id, context.cli, True, " (the launcher's, by the one application)")
        differ = lifecycle().recordings_differ(by_one, by_launcher)
        assert differ is None, (name, "the two programs' replays of one recording are not the same", differ)
        told["equal_to_the_launchers"] = True
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def replay_preview_stop_case(context, name):
    """A replay beside a preview is told to stop, in either mode.

    The replay is told to stop (`q`) so many pairs after its preview's first picture, far inside its
    recording. Held: status 0; the last record, whose pairs are the pairs reported; a recording of the replay
    that is closed complete with a sample for each of those pairs, each the replayed recording's own to the
    bit; the preview's draws; no claim.
    """
    case, role = Case(context, name), context.role
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(STOP_RECORDED)
    told = dict(case=name, role=role, runs={})
    for mode in ("tracks", "detections"):
        run, recordings = own.replay(source, run_id, mode, *PREVIEW, previews().SOUND, sinks="RENDER",
                                     limit=STOP_RECORDED, steps=stop_steps(role), env=beside_a_preview(case))
        told["runs"][mode] = stop_held(case, run, recordings, " (%s)" % mode, source, run_id, mode, STOP_RECORDED)
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def replay_preview_pause_case(context, name):
    """The key `p` in a replay of tracks beside a preview at the source's pace, with the recorded sound.

    The application takes its pipeline to PAUSED at `p` and plays again at `r`: no pair is reported while it
    waits, and the replay then plays on to its limit. The launcher has no such keys: it says so and plays on.
    For either program the replay holds the pairs its length holds, each one period after the one before it,
    and records the recording's own samples for them, to the bit: no sample is lost or doubled across the
    wait.
    """
    base, view = launches(), previews()
    case, role = Case(context, name), context.role
    key, pace = base.ANSWERS[role]["key"], base.PACE
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    if key is None:
        steps = [(20, "p"), (base.After(pace.settle), None), (base.After(pace.key_quiet), "r")]
    else:
        steps = [(20, "p"), (key, None)]
    run, recordings = own.replay(source, run_id, "tracks", *PREVIEW, PACED, view.SOUND, sinks="RENDER",
                                 limit=PREVIEW_REPLAYED, steps=steps, env=beside_a_preview(case))
    replay = replay_held(case, run, recordings, source, run_id, "tracks", "", bounded=PREVIEW_REPLAYED)
    try:
        text = text_of(run)
        assert len(run.taken) == len(steps), (name, "the run ended before its steps were taken", len(run.taken),
                                              text[-2000:])
        draws = shown(name, [line for _, line in run.log], role)
        waited = None
        if key is None:
            # No pair is reported from the line after which the pipeline has stood to the key that lets it go.
            between = [line for _, line in run.log[run.taken[1][1]:run.taken[2][1]]
                       if line.startswith("HSTREAM_AMD_FRAME ")]
            assert not between, (name, "a pair was reported while the run waited", len(between), between[:2])
            assert base.REFUSED_COMMAND not in text, (name, "the key was refused")
            waited = round(run.taken[2][0] - run.taken[0][0], 3)
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    source.unlink()
    changed = case.close()
    print(json.dumps(dict(case=name, role=role, exit=run.code, frames=len(recording(replay).frames()),
                          waited=waited, draws=draws, changed=changed)), flush=True)


def seek_steps(role):
    """The steps of a launch beside a preview that is sent a seek once its window has drawn its first picture,
    and waits for the program's answer to it."""
    ready = previews().ready("program", first_request(role))
    return [(ready, REPLAY_SEEK % REPLAY_SEEK_GENERATION), ("HSTREAM_SEEK ", None)]


def seek_refused(case, run, what, answer):
    """A seek that a run beside a preview was sent and did not carry out: sent once the preview had drawn,
    answered once in the program's own words, and nothing else said of a seek. Returns the answer."""
    name = case.name + what
    assert len(run.taken) == 2, (name, "the seek was not sent or not answered", run.taken, text_of(run)[-2000:])
    seeks = [line.strip() for _, line in run.log if line.startswith("HSTREAM_SEEK")]
    assert seeks == [answer % REPLAY_SEEK_GENERATION], (name, "what the run says of the seek", seeks)
    return seeks[0]


def replay_preview_seek_case(context, name):
    """A seek sent into a replay beside a preview, which neither program carries out.

    The program records a part of the game and replays the first half of its tracks twice under Program's
    window, each launch sent a seek once its window has drawn: once recording the replay into a directory of
    its own, and once with no telemetry directory on its line. Each program answers each seek once, in its
    own words (ANSWERS), and says nothing else of a seek. Both runs play on as a replay that is sent nothing
    does: the pairs from nought with no gap, each one period after the one before, to the end of the part;
    the replay's record once; nothing asked of the model cache; Program shown in the desktop's window. The
    run that records holds the recording's own samples for the part, to the bit; the one that does not makes
    no recording, and its last record has the pictures and the track observations of the other.
    """
    case, role = Case(context, name), context.role
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    words = [*PREVIEW, previews().SOUND]
    told = dict(case=name, role=role, seeks={})
    # The replay that records.
    what = " (a seek in a replay that records)"
    recorded, recordings = own.replay(source, run_id, "tracks", *words, sinks="RENDER", limit=PREVIEW_REPLAYED,
                                      steps=seek_steps(role), env=beside_a_preview(case))
    replay_held(case, recorded, recordings, source, run_id, "tracks", what, bounded=PREVIEW_REPLAYED)
    try:
        told["seeks"]["replays_and_records"] = seek_refused(
            case, recorded, what, context.answers["preview_seek"]["replays_and_records"])
        shown(name + what, [line for _, line in recorded.log], role)
    except BaseException:
        print(text_of(recorded), file=sys.stderr)
        raise
    # The replay that records nothing.
    what = " (a seek in a replay that records nothing)"
    run, _ = own.replay(source, run_id, "tracks", *words, records=False, sinks="RENDER", limit=PREVIEW_REPLAYED,
                        steps=seek_steps(role), env=beside_a_preview(case))
    try:
        case.held(run, PREVIEW_REPLAYED, what)
        text = text_of(run)
        told["seeks"]["replays"] = seek_refused(case, run, what, context.answers["replay_seek"])
        said = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        assert len(said) == 1 and said[0] and said[0].groups() == ("tracks", run_id), (
            name + what, "the replay's record",
            [line for _, line in run.log if line.startswith("HSTREAM_TELEMETRY_REPLAY")])
        assert "MIGraphX cache" not in text, (name + what, "a replay asked the model cache")
        assert "HSTREAM_TELEMETRY manifest=" not in text, (
            name + what, "a recording by a launch that names no directory")
        counts, unsought = last_counts(run), last_counts(recorded)
        assert counts and counts == unsought and counts[1] > 0, (
            name + what, "the last record's counts and those of the replay that records", counts, unsought)
        told["draws"] = shown(name + what, [line for _, line in run.log], role)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def telemetry_preview_seek_case(context, name):
    """A seek sent into a run beside a preview that records, which neither program carries out.

    A run with the render sink that detects and is given a telemetry directory is sent a seek once its window
    has drawn. The program answers once, in its own words (ANSWERS), and says nothing else of a seek. The
    run plays on to its limit: the pairs from nought with no gap, each one period after the one before, and
    one recording that is closed complete, with a sample for each pair at the pair's time: a recording holds
    one run from its start to its end.
    """
    case, harness, role = Case(context, name), lifecycle(), context.role
    recordings = context.directory / (name + "-" + role + "-recordings")
    private = "--options=pipeline.ds-playtracker.private-properties."
    run = case.launch(
        case.line(context.cli, "RENDER", "-t=%s" % PREVIEW_REPLAYED, *PREVIEW, previews().SOUND,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + context.game),
        seek_steps(role), env=beside_a_preview(case))
    try:
        times, observed = case.held(run, PREVIEW_REPLAYED)
        answer = seek_refused(case, run, "", context.answers["preview_seek"]["records"])
        draws = shown(name, [line for _, line in run.log], role)
        database = case.announced(run)
        assert database.parent == recordings, (name, "where the run recorded", database)
        (_, complete, outcome, sample_count), samples, tracks, _, _ = harness.telemetry_run(database)
        assert (complete, outcome, sample_count) == (1, "end-of-stream", len(times)), (
            name, "the recording is not one complete run of the pairs reported", complete, outcome, sample_count,
            len(times))
        assert samples == [moment - times[0] for moment in times], (name, "the samples' times", samples[:4], times[:4])
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        changed = case.close()
        print(json.dumps(dict(case=name, role=role, exit=run.code, frames=len(times), seek=answer, draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def recording_ends_early_case(context, name):
    """A replay with no limit, of a recording that ends before the cameras do, beside a preview.

    The desktop's Play gives a replay no limit. The program opens the recording once it has claimed the game,
    and a recording that does not reach the cameras' end is refused there, by the reader both programs share:
    the run ends with the program's status and the reader's words, plays no pair, records nothing and leaves
    no claim, and the game holds what a playback leaves in it and nothing else.
    """
    case, role = Case(context, name), context.role
    answers = context.answers["ends_early"]
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record()
    recordings = context.directory / ("%s-%s-replayed" % (name, role))
    private = "--options=pipeline.ds-playtracker.private-properties."
    # The game as the recording left it, before the launch that is refused: its saved state, path by path, and
    # the names its own directory holds.
    harness = lifecycle()
    state_before = harness.saved_state(case.root, context.game)
    names_before = sorted(path.name for path in case.game.iterdir())
    run = case.launch(
        case.line(context.cli, "RENDER", "--require-telemetry-replay", "--options=telemetry.reuse.mode=tracks",
                  "--options=telemetry.reuse.database=" + source.name, "--options=telemetry.reuse.run_id=" + run_id,
                  *PREVIEW, previews().SOUND, private + "telemetry-db-dir=" + str(recordings),
                  private + "telemetry-game-id=" + context.game),
        env=beside_a_preview(case))
    try:
        text = text_of(run)
        # What the run left, said before it is held to anything.
        announced = [line.split("manifest=", 1)[1].strip() for _, line in run.log
                     if line.startswith("HSTREAM_TELEMETRY manifest=")]
        left = {}
        for database in sorted(recordings.glob("*.db")) if recordings.is_dir() else []:
            try:
                held = recording(database)
                left[database.name] = [held.completed, held.outcome, len(held.frames())]
            except Exception as error:  # A file that is no recording yet is said as what the reader says of it.
                left[database.name] = str(error)[:200]
        said = [line.strip() for _, line in run.log if "Telemetry replay" in line or line.startswith("ERROR from")]
        state_after = harness.saved_state(case.root, context.game)
        names_after = sorted(path.name for path in case.game.iterdir())
        state_changed = sorted(path for path in set(state_before) | set(state_after)
                               if state_before.get(path) != state_after.get(path))
        print(json.dumps(dict(left=name, role=role, status=run.code, said=said[:4], pairs=len(case.pairs(run)),
                              announced=len(announced), recordings=left, claimed=case.claimed(),
                              state_changed=state_changed,
                              game_new=sorted(set(names_after) - set(names_before)),
                              game_gone=sorted(set(names_before) - set(names_after)),
                              directory_made=recordings.is_dir(),
                              lines=[line.strip()[:160] for _, line in run.log
                                     if line.startswith(("HSTREAM_TELEMETRY", "HSTREAM_PREVIEW", "HSTREAM_AMD_"))][:12])),
              file=sys.stderr, flush=True)
        assert run.code == answers["code"], (name, "the status of a replay that ends early", run.code, text[-2000:])
        assert answers["words"] in text, (name, "the reader's words", answers["words"], text[-2000:])
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
        assert not case.pairs(run), (name, "a refused replay played", len(case.pairs(run)))
        assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for _, line in run.log), (
            name, "a refused replay said a last record")
        # The run's own recording: begun before the reader refuses, or not, by the program; where it was
        # begun it holds no sample and is not marked complete.
        assert len(announced) == (1 if answers["recording"] else 0), (
            name, "the recording a refused replay announced", announced)
        assert sorted(left.values()) == ([list(answers["recording"])] if answers["recording"] else []), (
            name, "the recording a refused replay left", left)
        assert not case.claimed() and not run.left, (name, "what a refused replay left", case.claimed(), run.left)
        source.unlink()
        changed = case.close()
        print(json.dumps(dict(case=name, role=role, exit=run.code, recordings=left, changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def recording_off_preview_case(context, name):
    """A desktop's launch that switches its recording off, beside a preview.

    The desktop's Play with the recording's box unchecked sends its own choice
    (`hstream_ui.job.capture_telemetry=false`) with a line that still names a telemetry directory, or over a
    game whose settings hold one. Played twice, once with the directory in a layer of settings the line
    names and once with it on the line: the run plays its pairs and shows Program in the desktop's window,
    says no recording, and makes neither a database nor the directory. The one application says in one line
    that the launch records nothing, with the key and the directory; the launcher says nothing of it.
    """
    case, role = Case(context, name), context.role
    private = "--options=pipeline.ds-playtracker.private-properties."
    told = dict(case=name, role=role, runs={})
    # The desktop's kind of launch: its number is this process's, which is the launch's parent, and it sends
    # its selection of layers.
    env = beside_a_preview(case, {"HSTREAM_UI_PARENT_PID": str(os.getpid()), "HSTREAM_UI_PREVIEW_OVERLAYS": ""})
    for kind in ("saved", "named"):
        directory = context.directory / ("%s-%s-%s-recordings" % (name, role, kind))
        words = ["--options=hstream_ui.job.capture_telemetry=false", private + "telemetry-game-id=" + context.game]
        if kind == "saved":
            overlay = context.directory / ("%s-%s-saved.yaml" % (name, role))
            overlay.write_text(json.dumps({
                "hstream_ui": {"job": {"capture_telemetry": True}},
                "pipeline": {"ds-playtracker": {"private-properties": {"telemetry-db-dir": str(directory)}}}}) + "\n")
            words = ["--settings-overlay", str(overlay)] + words
        else:
            words.append(private + "telemetry-db-dir=" + str(directory))
        run = case.launch(case.line(context.cli, "RENDER", "-t=%s" % REPLAYED, *PREVIEW, previews().SOUND, *words),
                          env=env)
        what = " (a directory %s)" % kind
        try:
            times, _ = case.held(run, REPLAYED, what)
            draws = shown(name + what, [line for _, line in run.log], role)
            lines = [line.strip() for _, line in run.log]
            assert not any(line.startswith("HSTREAM_TELEMETRY manifest=") for line in lines), (
                name + what, "a launch that records nothing said a recording")
            assert not directory.exists(), (name + what, "the directory was made", str(directory))
            said = [line for line in lines if line.startswith("AMD session: this launch records no telemetry")]
            wanted = [SWITCHED_OFF % directory] if context.answers["switched_off"] else []
            assert said == wanted, (name + what, "what the launch says of its recording", said, wanted)
            told["runs"][kind] = dict(exit=run.code, frames=len(times), draws=draws, said=len(said))
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def telemetry_only_preview_managed_case(context, name):
    """A managed run for the telemetry alone under a preview: the desktop's Play with every export off and
    the recording's box checked.

    Program with the render sink alone under the finalizer, which publishes the play tracker's database into
    the game and nothing else, and leaves no claim and no working directory. The line names the one
    structural file, as the desktop's does, and the preview shows Program in the desktop's window.
    """
    case = Case(context, name)
    managed = ManagedReplay(case, context.cli, context.application, None, None, "-c", str(context.structural),
                            *PREVIEW, previews().SOUND, alone=True, preview=True)
    print(json.dumps(dict(left=name, **managed.left())), file=sys.stderr, flush=True)
    artifacts, number = managed.published(None, None, "")
    try:
        configuration = stored_configuration(case, artifacts["telemetry"])
        assert configuration["resolved"]["hstream_ui"]["job"]["capture_telemetry"] is True, name
        told = dict(case=name, role=context.role, exit=managed.run.code, number=number, frames=managed.frames,
                    published=sorted(artifacts), **managed.told())
        artifacts["telemetry"].unlink()
        changed = case.close(also=managed.leaves())
        told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
        print(json.dumps(told), flush=True)
    except BaseException:
        print(managed.text(), file=sys.stderr)
        raise


def archives_preview_managed_case(context, name):
    """A managed run into an archive beside a preview: the desktop's Play with an export on.

    Program that detects and records, into the 4K copy under the finalizer, with the render sink beside the
    archive. The finalizer publishes the archive, its sidecar and the run's recording under the game's next
    number and leaves no claim and no working directory; the archive holds a picture for each sample, with
    the camera's sound, and the preview shows Program in the desktop's window. With the launcher beside the
    one application both play the same run under one compiled detector, the launcher's archive at the
    bitrate the application says it writes at: the two published archives are the same by the archive
    comparer, and the two published recordings the same to the bit.
    """
    case, harness = Case(context, name), lifecycle()
    words = [*PREVIEW, previews().SOUND]
    held_to_launcher = context.application and context.launcher
    told = dict(case=name, role=context.role)
    if held_to_launcher and context.compiles:
        # The launcher's compiled detector is the one both play with: a launch of the launcher's that says
        # its entry, then that entry under the application's own key (the lifecycle harness's account of why).
        private = "--options=pipeline.ds-playtracker.private-properties."
        probe = case.launch(case.line(context.launcher, "FAKE", "-t=0.02"), application=False)
        keys = [match.group(2) for match in (harness.MODEL_CACHE_LINE.match(line.strip()) for _, line in probe.log)
                if match]
        assert probe.code == 0 and len(keys) == 1, (name, "the launcher's model cache key", probe.code, keys,
                                                    text_of(probe)[-2000:])
        harness.one_compiled_detector(
            context.cache, keys[0],
            case.line(context.cli, "RENDER," + MANAGED_SINK, "-t=%s" % REPLAYED, *words,
                      private + "telemetry-db-dir=" + str(context.directory / (name + "-key-telemetry")),
                      private + "telemetry-game-id=" + context.game),
            case.environment(True, beside_a_preview(case)), context.game, context.directory / (name + "-key"))
    own = ManagedReplay(case, context.cli, context.application, None, None, *words, preview=True)
    print(json.dumps(dict(left=name, **own.left())), file=sys.stderr, flush=True)
    artifacts, number = own.published(None, None, " (by the %s)" % context.role)
    told.update(exit=own.run.code, number=number, frames=own.frames,
                published=sorted(path.name for path in artifacts.values()), **own.told())
    leaves = own.leaves()
    if held_to_launcher:
        if context.compiles:
            # The application loaded what the launcher compiled: it found its entry, and compiled nothing.
            found = [match.group(1) for match in (harness.MODEL_CACHE_LINE.match(line) for line in own.printed.lines())
                     if match]
            assert found == ["hit"], (name, "the application's detector was not the cache's", found)
        bitrate = own.bitrate()
        theirs = ManagedReplay(case, context.launcher, False, None, None, LAUNCHERS_BITRATE + str(bitrate), *words,
                               preview=True)
        their_artifacts, their_number = theirs.published(None, None, " (by the launcher)")
        assert their_number == number + 1 and theirs.bitrate() == bitrate, (
            name, "the launcher's run", their_number, number, theirs.bitrate(), bitrate)
        differ = harness.recordings_differ(artifacts["telemetry"], their_artifacts["telemetry"])
        assert differ is None, (name, "the two programs' published recordings are not the same", differ)
        differ = context.compare(kept_apart(context, case, "one", artifacts),
                                 kept_apart(context, case, "launcher", their_artifacts), MANAGED_KIND)
        assert differ is None, (name, "the two programs' published archives are not the same", differ)
        told.update(equal_to_the_launchers=True, bitrate_kbps=bitrate,
                    launchers=sorted(path.name for path in their_artifacts.values()))
        leaves += theirs.leaves()
        artifacts = dict(artifacts, **{"their " + kind: path for kind, path in their_artifacts.items()})
    for path in artifacts.values():
        path.unlink()
    changed = case.close(also=leaves)
    assert all(left in changed for left in leaves), (name, "the receipts and the publication's lock", changed)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


def preview_discard_case(context, name):
    """A recording beside a preview and the sink that discards (`RENDER,FAKE`), a line the desktop does not send.

    Three launches: one that names a telemetry directory, one that replays a recording's tracks, and a
    managed run for the telemetry alone. The launcher plays each as it plays the same launch with the render
    sink alone. The one application's start-up refuses each by name before it claims the game: status 78,
    the refusal's one line, no pair, no recording, no claim; and for the two launches that no finalizer runs
    the game's saved state is as it was, by every path's bytes and time.
    """
    case, harness, role = Case(context, name), lifecycle(), context.role
    refuses = context.answers["discards"]
    private = "--options=pipeline.ds-playtracker.private-properties."
    words = [*PREVIEW, previews().SOUND]
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record()
    told = dict(case=name, role=role, runs={})

    def refused(run, kind, text):
        wanted = REFUSED_AT_THE_START % refuses[kind]
        assert run.code == 78, (name, kind, "the status of a line the start-up refuses", run.code, text[-2000:])
        assert wanted in [line.strip() for line in text.splitlines()], (name, kind, "the refusal's line", wanted,
                                                                         text[-2000:])
        assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_TELEMETRY manifest=" not in text, (
            name, kind, "a refused line played or recorded")
        assert not case.claimed() and not run.left, (name, kind, "what a refused line left", case.claimed(), run.left)

    # A telemetry directory the launch names.
    recordings = context.directory / ("%s-%s-recordings" % (name, role))
    before = harness.saved_state(case.root, context.game)
    run = case.launch(
        case.line(context.cli, "RENDER,FAKE", "-t=%s" % REPLAYED, *words,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + context.game),
        env=beside_a_preview(case))
    try:
        if refuses:
            refused(run, "recorded", text_of(run))
            assert not recordings.exists(), (name, "a refused line made its directory")
            assert harness.saved_state(case.root, context.game) == before, (name, "the game is not as it was")
            told["runs"]["recorded"] = dict(exit=run.code, refused=True)
        else:
            times, observed = case.held(run, REPLAYED, " (a telemetry directory)")
            shown(name, [line for _, line in run.log], role)
            held = recording(case.announced(run))
            assert (held.completed, held.outcome) == (1, "end-of-stream") and len(held.frames()) == len(times), (
                name, held.told(), len(times))
            told["runs"]["recorded"] = dict(exit=run.code, frames=len(times))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    # A replay of the recording's tracks.
    before = harness.saved_state(case.root, context.game)
    run, recordings = own.replay(source, run_id, "tracks", *words, sinks="RENDER,FAKE", env=beside_a_preview(case))
    try:
        if refuses:
            refused(run, "replayed", text_of(run))
            assert not recordings.exists(), (name, "a refused line made its directory")
            assert harness.saved_state(case.root, context.game) == before, (name, "the game is not as it was")
            told["runs"]["replayed"] = dict(exit=run.code, refused=True)
        else:
            replay_held(case, run, recordings, source, run_id, "tracks", " (a replay)")
            shown(name, [line for _, line in run.log], role)
            told["runs"]["replayed"] = dict(exit=run.code, frames=len(case.pairs(run)))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    # A managed run for the telemetry alone.
    managed = ManagedReplay(case, context.cli, context.application, None, None, *words, alone=True, preview=True,
                            discards=True)
    leaves, published = managed.leaves(), []
    if refuses:
        text = managed.text()
        try:
            refused(managed.run, "managed", text)
            assert set(case.game.iterdir()) == managed.before, (name, "a refused run published")
            import yaml
            record = case.game / "_hockeymon" / managed.receipt_name
            state = yaml.safe_load(record.read_text())["state"] if record.exists() else None
            assert state != "complete", (name, "the receipt of a refused run", state)
        except BaseException:
            print(text, file=sys.stderr)
            raise
        told["runs"]["managed"] = dict(exit=managed.run.code, refused=True)
    else:
        artifacts, number = managed.published(None, None, " (a managed run)")
        published += artifacts.values()
        told["runs"]["managed"] = dict(exit=managed.run.code, number=number, frames=managed.frames)
    for path in [source, *published]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


def play_case(context, name):
    if name in ("telemetry", "telemetry_abort"):
        telemetry_case(context, name)
    elif name == "telemetry_only_managed":
        telemetry_only_managed_case(context, name)
    elif name in ("replay_tracks", "replay_detections"):
        replay_case(context, name)
    elif name in ("look_ahead", "look_ahead_preview"):
        look_ahead_case(context, name)
    elif name in ("replay_managed", "replay_managed_preview"):
        replay_managed_case(context, name)
    elif name in ("look_ahead_managed", "look_ahead_managed_preview"):
        look_ahead_managed_case(context, name)
    elif name == "paced_stop":
        paced_stop_case(context, name)
    elif name == "telemetry_preview":
        telemetry_preview_case(context, name)
    elif name in ("replay_preview_tracks", "replay_preview_detections", "replay_preview_paced"):
        replay_preview_case(context, name)
    elif name == "replay_preview_stop":
        replay_preview_stop_case(context, name)
    elif name == "replay_preview_pause":
        replay_preview_pause_case(context, name)
    elif name == "recording_ends_early":
        recording_ends_early_case(context, name)
    elif name == "recording_off_preview":
        recording_off_preview_case(context, name)
    elif name == "telemetry_only_preview_managed":
        telemetry_only_preview_managed_case(context, name)
    elif name == "archives_preview_managed":
        archives_preview_managed_case(context, name)
    elif name == "preview_discard":
        preview_discard_case(context, name)
    elif name == "replay_preview_seek":
        replay_preview_seek_case(context, name)
    elif name == "telemetry_preview_seek":
        telemetry_preview_seek_case(context, name)
    else:
        raise AssertionError(("recordings", "no such case", name))


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in rest
    named = {}
    for word in rest:
        for option in ("--launcher=", "--finalizer=", "--plan=", "--probe="):
            if word.startswith(option):
                named[option[2:-1]] = os.path.abspath(word[len(option):])
    cases = [word for word in rest if not word.startswith("--")] or (
        PREVIEW_CASES if "--preview" in rest else CASES)
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-rest-") as directory:
        context = Context(cli, application, game, start, directory, **named)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
