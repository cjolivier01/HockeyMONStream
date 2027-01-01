#!/usr/bin/env python3
"""The recording cases of the AMD lifecycle list, and the cases of the rink map, of rink framing, of a
detector's interval and of the launcher's bitrate key, for the AMD launcher and for the one application.

    AmdRestCases.py CLI [--one] [--settings] [--launcher=PATH] [--finalizer=PATH] [--plan=PATH] [--probe=PATH]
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

A start that names no case plays those eight. With `--settings` it plays seven others, which have rules of their
own in the build file so that each set stands inside its rule's time: the harness's `rink_map`, `rink_framing`
and `detector_interval` by role, with what the harness has not. They are
`rink_map` and `rink_map_unavailable` (the game's rink map on the archives of a launch, and the same
launch of a game whose map's file is gone), `rink_map_managed` (the map on a managed run's published
archive), `rink_framing` and `rink_framing_unmapped` (a camera framed by the rink map, and the framed launch
of a game without a usable map), `detector_interval` (a detector that passes frames by) and `bitrate_key`
(an archive at the launcher's own bitrate key, `runtime.amd.output.bitrate_kbps`). With `--one
--launcher=PATH` each makes its launch by both programs under one compiled detector and the same bitrates,
and holds the one application's archives to the launcher's by the archive comparer and its recordings to the
launcher's to the bit. They need a game with a reviewed rink map (`_hockeymon/rink-map.yaml`) and Hugin's
`pano_trafo`, with which a program prepares the map.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

With `--one --launcher=PATH` the replay cases also hold the one application to the launcher: the launcher makes
a recording, both programs replay it, and the two replays have to be the same to the bit
(amd_sides/CameraRectangles.py). No detector runs in a replay, so no compiled detector stands between them.

`--finalizer=PATH` is `hstream-finalize`, for the managed runs; `--plan=PATH` is `look_ahead_camera_plan`, the
tool that plans the camera over a recording with the bundled baseline's settings, for the planned camera;
`--probe=PATH` is `clip_probe`, with which the archives of the two programs' managed replays are compared
(amd_sides/ArchivePairs.py).

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR, ffprobe and ffmpeg, and PyYAML. Every case plays a private copy of the game. The model cache
is HSTREAM_AMD_TEST_MODEL_CACHE where that is set, so that a second run compiles nothing. With
HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.

amd_rest_case_test plays every one of the eight against a stand-in program (AmdRestStandIn.py), and
amd_rest_settings_case_test every one of the seven: no GPU.

AmdRestPreviewCases.py plays these launches beside a preview, with the helpers of this file: where a case
or a helper here takes `beside`, that is its preview (the words of its line, its environment, its sinks and
what is held of what it shows).
"""

import contextlib
from fractions import Fraction
import importlib.util
import io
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


CASES = ["telemetry", "telemetry_abort", "telemetry_only_managed", "replay_tracks", "replay_detections",
         "look_ahead", "replay_managed", "look_ahead_managed"]

# Unit 31b's cases, which a start plays with `--settings` where it names none: the rink map on an archive, a
# camera framed by the rink map, a detector that passes frames by, an archive at the launcher's own bitrate
# key. Four settings of a launch; the build file gives their cases rules of their own.
SETTINGS_CASES = ["rink_map", "rink_map_unavailable", "rink_map_managed", "rink_framing", "rink_framing_unmapped",
                  "detector_interval", "bitrate_key"]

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
#   refused       a launch a program refuses for what it asks (unit 31b's cases): the launcher once it has
#                 started, with status 1 and its words; the application at its start-up, before the game is
#                 claimed, with status 78 and one line, its sentence around the same words, and nothing else
#   stale_map     a framed launch of a game whose rink map is of another calibration, which both refuse once
#                 the game is claimed: the status each ends with
#   container, profile
#                 the words an archive in a container that is not MP4 is refused with, and one of a profile
#                 the outputs do not write: the launcher has one sentence for both, the application names
#                 the sink's key ({} is the sink's section)
#   encoder       a key's number that no encoder takes: the launcher ends the launch where it opens the archive,
#                 the application where its sinks are made, each with its own status and its own line around
#                 the launcher's sentence
#   replay_seek   a seek sent into a replay that records nothing, which neither program carries out: the
#                 launcher refuses it with its own reason for a run that replays; the application's admission
#                 of a seek, the one NVIDIA has, takes none in a run that replays and answers as it does for
#                 every run a seek is not local to
LOOK_AHEAD_REFUSED = "AMD Program does not yet support the look-ahead camera; disable rink.camera.look_ahead.enabled"
ENCODER_REFUSES = "Archive bitrate or key interval exceeds the selected encoder's limits"
START_UP_REFUSES = "The AMD application does not yet support %s (hm::application::StartUp)\n"
ANSWERS = {
    "launcher": dict(
        envelope=dict(first_sample=True, files=True, defaults=True, documents=False),
        terminated=dict(code=143, archive=False, claimed=False, complete=0, outcome="failed"),
        planned=LOOK_AHEAD_REFUSED,
        refused=dict(code=1, before_the_claim=False),
        stale_map=dict(code=1),
        container="AMD archives currently require Main10 HEVC in MP4",
        profile="AMD archives currently require Main10 HEVC in MP4",
        encoder=dict(code=1, words="hstream-cli: INVALID_ARGUMENT: " + ENCODER_REFUSES),
        replay_seek="HSTREAM_SEEK status=failed generation=%d reason=historical-telemetry"),
    "one": dict(
        envelope=dict(first_sample=False, files=False, defaults=False, documents=True),
        terminated=dict(code=-signal.SIGTERM, archive=True, claimed=True, complete=0, outcome="incomplete"),
        planned=None,
        refused=dict(code=78, before_the_claim=True),
        stale_map=dict(code=9),
        container="an archive in a container other than MP4 (pipeline.{}.container)",
        profile="an archive's profile that the AMD outputs do not write (pipeline.{}.profile)",
        encoder=dict(code=13, words="The sinks' bin could not be made: " + ENCODER_REFUSES + " (create_sink_bin)"),
        replay_seek="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active"),
}
# What the application's start-up says before the words of a refusal that is the launcher's resolver's, and
# before one that is the launcher's admission's.
LAUNCHER_REFUSES = "a Program launch the AMD launcher refuses: "
ADMISSION_REFUSES = "what the AMD launcher's admission refuses: "

# What a publication leaves in a game's state beside its receipt: its lock's file, of no bytes.
PUBLICATION_LOCK = ".hm-output-publication.lock"
# The archive a managed replay writes: the 4K copy, by its sink, its kind in a receipt and in the archive
# comparison, and its name in a published file's.
MANAGED_SINK, MANAGED_KIND, MANAGED_NAME = "ENCODE_PROGRAM_4K_FILE", "program-4k", "program_4k_output"
# What a program says of an archive it opens, and the launcher's own key for an archive's bitrate, which both
# programs write the Program archive and the 4K copy at where it decides (the one application from unit 31b
# on: where no layer names the key its archives take their sink's).
ARCHIVE_RECORD = re.compile(r"^HSTREAM_AMD_ARCHIVE sink=\d+ width=\d+ height=\d+ bitrate-kbps=(\d+)$")
LAUNCHERS_BITRATE = "--options=runtime.amd.output.bitrate_kbps="
# The word a run that planned its camera is published under (docs/output-labels.md).
PLANNED_LABEL = "lookahead"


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


def spelled(limit):
    """A length of time as a launch's option takes it: a decimal number of seconds, which a ratio is not."""
    thousandths, rest = divmod(limit * 1000, 1)
    assert not rest, ("a length of time finer than a thousandth of a second", limit)
    text = "%d.%03d" % divmod(int(thousandths), 1000)
    return text.rstrip("0").rstrip(".")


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
                 probe=None, rate=None, patience=600, archive=None, structural=None, compare=None,
                 map_measures=None, header_bitrate=None, encoded_apart=None, compiles=True, lost_frames=30):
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
        # Unit 31b's cases. What an archive with the rink map shows against the same launch's without it, the
        # bit rate an archive's own header states, and whether two directories' archives are encoded
        # differently, kind by kind; whether the programs compile a detector, which two
        # programs that are compared are given one of (a stand-in compiles none); and the tracker's lost-frame
        # budget, the baseline's `runtime.amd.tracker.keep_lost_frames`, which bounds a detector's interval.
        self.map_measures = map_measures or globals()["map_measures"]
        self.header_bitrate = header_bitrate or globals()["header_bitrate"]
        self.encoded_apart = encoded_apart or (lambda one, other, kinds: globals()["encoded_apart"](
            self, one, other, kinds))
        self.compiles = compiles
        self.lost_frames = lost_frames
        # A preview that every launch of a case stands beside (AmdRestPreviewCases.py sets one for the cases
        # it plays), or nothing: it gives a line its sinks and its words and a launch its environment, and
        # says what is held of what a launch that played to its end showed.
        self.beside = None


class Case:
    """One case's private copy of the game, and the launches made on it."""

    def __init__(self, context, name):
        harness = lifecycle()
        self.context, self.name = context, name
        self.root = harness.private_game(context.game, context.directory / (name + "-" + context.role))
        self.game = self.root / context.game
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0
        # Which program made each launch, for what is held of a launch by its role.
        self.roles = {}

    def line(self, cli, sinks, *more, start=True):
        context = self.context
        beside = context.beside
        return [cli, "-g", context.game, "--enable-sources=URI-MULTIPLE",
                "--enable-sinks=" + (beside.sinks(sinks) if beside else sinks),
                *(["--start-time=" + context.start] if start else []), lifecycle().PROGRAM_FAKE_DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more,
                *(beside.words if beside else [])]

    def environment(self, application, more=None):
        env = lifecycle().clean_environment()
        env["HM_GAME_DIR"] = str(self.root)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing.
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        if not application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env.update(more or {})
        return env

    def launch(self, args, steps=(), application=None, env=None):
        application = self.context.application if application is None else application
        if self.context.beside:
            env = self.context.beside.env(self, env)
        began = time.monotonic()
        run = launches().play(args, self.environment(application, env), steps, self.context.patience)
        # How long the launch lasted, from just before it was started until it had ended and been read.
        self.lasted = time.monotonic() - began
        self.roles[id(run)] = "one" if application else "launcher"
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
        # (6) Beside a preview, what the preview showed.
        if context.beside:
            context.beside.shown(name, [line for _, line in run.log], self.roles.get(id(run), context.role))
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


def encoded_apart(context, one, other, kinds):
    """For each kind, whether the archives two directories hold are a comparison and their encoded pictures
    are not the same bytes: the archive comparer's own answer (amd_sides/ArchivePairs.py --json). A pair that
    could not be compared is no answer."""
    assert context.probe, ("the archives' comparison needs the clip probe: --probe=PATH")
    comparer = Path(__file__).with_name("amd_sides") / "ArchivePairs.py"
    with tempfile.TemporaryDirectory(prefix="archive-pairs-") as scratch:
        told = Path(scratch) / "pairs.json"
        done = subprocess.run([sys.executable, "-B", str(comparer), "--probe", context.probe, "--kinds", kinds,
                               "--json", str(told), str(one), str(other)], capture_output=True, text=True, timeout=1800)
        assert done.returncode in (0, 1) and told.exists(), (
            "the archives could not be compared", done.returncode, done.stdout[-1500:], done.stderr[-500:])
        compared = json.loads(told.read_text())["kinds"]
    assert sorted(compared) == sorted(kinds.split(",")), ("the kinds compared", sorted(compared), kinds)
    return {kind: not compared[kind]["encoded_pictures_the_same"] for kind in compared}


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


def look_ahead_case(context, name, beside=None):
    """A camera planned over a recording (`rink.camera.look_ahead.enabled`) in a run that replays its tracks.

    The launcher's admission refuses the key by name, with nothing played and nothing left. The one
    application plans: it says so once, with the run it planned over, and the `program` frame it records for a
    sample is, to a hundredth of a pixel, the frame the plan's tool gives for that frame of the recording; the
    follower's own frame is recorded beside it as `program-native`. With `beside`, a preview, the launch has
    the render sink and the planned run shows Program in its window.
    """
    case = Case(context, name)
    key = ["--options=rink.camera.look_ahead.enabled=true"] + (beside.words if beside else [])
    preview = dict(sinks=beside.sinks("FAKE"), env=beside.env(case)) if beside else {}
    replays = Replays(case, context.cli, context.application)
    source, run_id = replays.record()
    run, recordings = replays.replay(source, run_id, "tracks", *key, **preview)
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
            if beside:
                told["draws"] = beside.shown(name, [line for _, line in run.log], context.role)
        if context.application and context.launcher and context.answers["planned"] is None:
            # The launcher's own answer, beside the application's: its admission refuses the key.
            other, their_recordings = replays.replay(
                source, run_id, "tracks", *key, cli=context.launcher, application=False, **preview)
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
    and detects. With `beside`, a preview, the line has the render sink among its sinks and the preview's
    environment (its words are among `more`). `limit` is the run's length in seconds, and with `stop` the run
    is told to stop that many pairs after its preview's first picture."""

    def __init__(self, case, cli, application, source, source_run, *more, alone=False, mode=None, limit=REPLAYED,
                 beside=None, stop=None):
        context = case.context
        assert context.finalizer, (case.name, "the case needs the finalizer: --finalizer=PATH")
        self.case, self.application, self.alone = case, application, alone
        self.mode = mode or ("detections" if alone else "tracks")
        self.replays, self.beside, self.limit, self.stop = source is not None, beside, limit, stop
        self.role = "one" if application else "launcher"
        self.run_id = "replay-" + uuid.uuid4().hex
        work_root = context.directory / ("%s-%s-work-%s" % (case.name, context.role, self.role))
        self.work = work_root / context.game / "runs" / self.run_id
        private = "--options=pipeline.ds-playtracker.private-properties."
        sinks = "FAKE" if alone else MANAGED_SINK
        if beside:
            sinks = beside.sinks(sinks)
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
        told = [(beside.stopped(self.role, stop), "q")] if stop is not None else []
        with Followed(self.work / "pipeline.log", told) as followed:
            self.run = case.launch(args, [(launches().After(0), followed.hand)] if told else (),
                                   application=application, env=beside.env(case) if beside else None)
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
            if self.beside:
                # The preview's first picture; the run's last lines go with its working directory.
                self.beside.shown(name, self.printed.lines(), self.role, whole=False)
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


def kept_apart(context, case, role, artifacts):
    """A published archive in a directory of its own, where the archive comparer reads it: the game's holds
    the cameras' files beside it."""
    directory = context.directory / ("%s-%s-archive-%s" % (case.name, context.role, role))
    directory.mkdir()
    shutil.copy2(artifacts[MANAGED_KIND], directory / artifacts[MANAGED_KIND].name)
    return directory


def replay_managed_case(context, name, beside=None):
    """A recorded game played again under the finalizer: a managed run that replays a recording's tracks into
    the 4K copy, and one for the telemetry alone that replays its detections into the sink that discards.

    The finalizer publishes the archive, its sidecar and the run's own recording under the game's next number
    and leaves no claim and no working directory; the published recording is the replayed one's own for the
    part played, to the bit, and the archive holds a picture for each pair. The run for the telemetry alone
    publishes its recording and nothing else, under the next number again. With the launcher beside the one
    application the launcher records, both programs replay its recording under the finalizer, the launcher's
    archive at the bitrate the application says it writes at, and the two published archives and the
    published recordings of each kind of run are the same: the archives by the archive comparer, the
    recordings to the bit. With `beside`, a preview, the runs have the render sink beside the 4K copy, and
    alone in the run for the telemetry alone, and each shows Program in its window.
    """
    case = Case(context, name)
    words = beside.words if beside else []
    held_to_launcher = context.application and context.launcher
    recorder = Replays(case, context.launcher, False) if held_to_launcher else Replays(
        case, context.cli, context.application)
    source, source_run = recorder.record()
    own = ManagedReplay(case, context.cli, context.application, source, source_run, *words, beside=beside)
    artifacts, number = own.published(source, source_run, " (by the %s)" % context.role)
    told = dict(case=name, role=context.role, exit=own.run.code, number=number,
                published=sorted(path.name for path in artifacts.values()))
    leaves = own.leaves()
    if held_to_launcher:
        # The launcher's archive at the application's bitrate, by the launcher's own key.
        bitrate = own.bitrate()
        theirs = ManagedReplay(case, context.launcher, False, source, source_run, LAUNCHERS_BITRATE + str(bitrate),
                               *words, beside=beside)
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
                          beside=beside)
    recorded, alone_number = alone.published(source, source_run, " (for the telemetry alone, by the %s)" % context.role)
    told.update(alone=recorded["telemetry"].name, alone_number=alone_number)
    leaves += alone.leaves()
    artifacts["alone"] = recorded["telemetry"]
    if held_to_launcher:
        theirs = ManagedReplay(case, context.launcher, False, source, source_run, *words, alone=True,
                               beside=beside)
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


def look_ahead_managed_case(context, name, beside=None):
    """A recorded game played again with the planned camera: the managed replay of a recording's tracks into
    the 4K copy, with `rink.camera.look_ahead.enabled`.

    The launcher's admission refuses the key under the finalizer too: the run fails with the launcher's
    status, nothing is published and no claim is left. The one application plans: it says so once, with the
    run it planned over, and the finalizer publishes the run's outputs under the word a planned run has
    (`lookahead`), with the game's next number; the published recording holds the plan's frames as `program`
    and the follower's as `program-native`. With `beside`, a preview, the run has the render sink beside the
    4K copy.
    """
    import yaml
    case = Case(context, name)
    key = ["--options=rink.camera.look_ahead.enabled=true"] + (beside.words if beside else [])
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

    own = ManagedReplay(case, context.cli, context.application, source, source_run, *key, beside=beside)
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
            theirs = ManagedReplay(case, context.launcher, False, source, source_run, *key, beside=beside)
            leaves += refused(theirs, " (the launcher beside the application)")
            told["launcher_refuses"] = True
    for path in [source, *artifacts.values()]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


# ---------------------------------------------------------------------------------------------------------
# Unit 31b: the rink map on an archive, a camera framed by the rink map, a detector that passes frames by,
# and an archive at the AMD launcher's own bitrate key.

# The archives the comparer knows, by kind: the sink a line names for each and the file's name in a directory
# the comparer reads (amd_sides/ArchivePairs.py).
ARCHIVE_SINKS = {"program": "ENCODE_FILE", "program-4k": "ENCODE_PROGRAM_4K_FILE",
                 "program-mobile": "ENCODE_PROGRAM_MOBILE_FILE", "stitched": "ENCODE_STITCHED_FILE"}
ARCHIVE_FILES = {"program": "program_8k_output.mp4", "program-4k": "program_4k_output.mp4",
                 "program-mobile": "program_mobile_output.mp4", "stitched": "stitched_output.mp4"}
# The structural file's sinks, by the archive each writes.
ARCHIVE_SECTIONS = {"program": "sink2", "program-4k": "sink6", "program-mobile": "sink7", "stitched": "sink5"}
# A key's number that no encoder takes: the VA encoders' own bound is 2,048,000 kbit/s.
PAST_EVERY_ENCODER = 4000000
# The bitrates both programs are given where their archives are compared: each program reads the cameras' bits
# a pixel its own way, so the Program archive and the 4K copy are written at the launcher's own key, which both
# honour, and the stitched archive at its sink's own, in kbit/s and in bit/s.
PROGRAM_KBPS, STITCHED_BPS = 30000, 60000000
RINK_CAMERA = "pipeline.ds-playtracker.private-properties.rink-camera-"
NO_ADJUSTMENT = "Select a rink-framing adjustment or turn off rink-aware framing"
NO_MAP = ("Rink-aware framing cannot start: Save a reviewed rink map before using rink-aware framing or the "
          "mini-map. Open Rink map and goals to review and save the map, or turn off rink-aware framing.")
MAP_RECORD = "HSTREAM_OUTPUT_RINK_MAP "
MAP_UNAVAILABLE = ("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=FAILED_PRECONDITION: Save a reviewed rink map "
                   "before using rink-aware framing or the mini-map")


def archive_words(directory, kinds, bitrates=True):
    """The options that name each archive's file in `directory` by the comparer's names, the stitched
    archive's filter, which the launcher's standard program has to be given, and the bitrates made one."""
    words = []
    for kind in kinds:
        path = Path(directory) / ARCHIVE_FILES[kind]
        if kind == "program":
            words.append("--options=video_out.output_video_path=" + str(path))
        else:
            words.append("--options=pipeline.%s.output-file=%s" % (ARCHIVE_SECTIONS[kind], path))
    if "stitched" in kinds:
        words.append("--options=pipeline.sink5.interpolation-method=default")
        if bitrates:
            words.append("--options=pipeline.sink5.bitrate=%d" % STITCHED_BPS)
    if bitrates and ("program" in kinds or "program-4k" in kinds):
        words.append(LAUNCHERS_BITRATE + str(PROGRAM_KBPS))
    return words


def sinks_of(kinds):
    return ",".join(ARCHIVE_SINKS[kind] for kind in kinds)


def map_words(enabled):
    """The options of a launch with the rink map on its archives, or off, at the size and the place the map's
    measures are taken for."""
    return ["--options=output.rink-map.enable=" + ("true" if enabled else "false"),
            "--options=output.rink-map.size=compact", "--options=output.rink-map.position=upper-right"]


def model_keys(run):
    """The keys a launch asked its model cache for, in its order."""
    found = [lifecycle().MODEL_CACHE_LINE.match(line.strip()) for _, line in run.log]
    return [match.group(2) for match in found if match]


def one_detector(case, launchers_keys, said, what=""):
    """Holds a launch of the one application to the compiled detector the launcher's launch made or found, in
    the cache both are launched with (the harness's one_compiled_detector says why): `launchers_keys` are the
    keys the launcher's launch asked its cache for, and `said` the lines the application's launch printed,
    which have the cache's line once, a hit by the launcher's key. A stand-in compiles nothing."""
    if not case.context.compiles:
        return
    assert launchers_keys, (case.name + what, "the launcher said no key of its compiled detector")
    lifecycle().one_compiled_detector(
        case.name + what, launchers_keys, {"log": [(None, line) for line in said], "text": "\n".join(said)})


def said_by(run):
    """The lines a launch printed."""
    return [line for _, line in run.log]


def refused_launch(case, args, words, what, application=None, made=(), env=None, lead=LAUNCHER_REFUSES):
    """A launch each program refuses for what it asks: the launcher once it has started, with status 1 and
    its words; the one application at its start-up, with status 78 and one line and no other, its sentence
    around `lead` and the same words, and the game's saved state as it was to the byte: it is refused before
    the game is claimed. Neither plays a pair, opens an archive, makes one of `made`, or leaves a claim or a
    process; what the launcher changed in the game is no more than a playback writes. Returns the launch."""
    harness, context, name = lifecycle(), case.context, case.name + what
    application = context.application if application is None else application
    answers = ANSWERS["one" if application else "launcher"]["refused"]
    before = harness.saved_state(case.root, context.game)
    run = case.launch(args, application=application, env=env)
    text = text_of(run)
    try:
        assert run.code == answers["code"], (name, "the status of a refused launch", run.code, text[-2000:])
        assert words in text, (name, "the words of the refusal", words, text[-2000:])
        assert not case.pairs(run), (name, "a refused launch played", len(case.pairs(run)))
        assert not any(line.startswith(("HSTREAM_OUTPUT type=archive", "HSTREAM_AMD_ARCHIVE "))
                       for _, line in run.log), (name, "a refused launch opened an archive")
        assert not case.claimed() and not run.left, (name, "what a refused launch left", run.left)
        for path in made:
            assert not Path(path).exists(), (name, "a refused launch made", str(path))
        after = harness.saved_state(case.root, context.game)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        if answers["before_the_claim"]:
            assert not changed, (name, "a launch refused before the claim changed the game", changed)
            assert text == START_UP_REFUSES % (lead + words), (name, "the start-up's one line", text[-1500:])
        else:
            strangers = harness.program_fake_strangers(changed, application)
            assert not strangers, (name, "a refused launch changed in the game", strangers)
    except BaseException:
        print(text, file=sys.stderr)
        raise
    return run


@contextlib.contextmanager
def without_the_map(case):
    """The case's game without its rink map's file, for as long as the block lasts. The file is put beside the
    game, not in it, and put back as the file it was: the game's saved state is read by size, time and bytes.
    Gives the place the file is kept at."""
    saved = case.game / "_hockeymon" / "rink-map.yaml"
    aside = case.root / (case.name + "-rink-map.aside")
    saved.rename(aside)
    try:
        yield aside
    finally:
        if saved.exists():
            saved.unlink()
        aside.rename(saved)


def rink_dimensions(case):
    """The rink's length and width and the blue line's distance, as the game's saved map states them."""
    import yaml
    saved = case.game / "_hockeymon" / "rink-map.yaml"
    assert saved.exists(), (case.name, "the case needs a game with a reviewed rink map", str(saved))
    return tuple(yaml.safe_load(saved.read_text())["dimensions_m"][:3])


def map_measures(mapped, plain, dimensions):
    """What an archive with the rink map shows against the same launch's without it, as the lifecycle
    harness's rink_map case measures it: the greatest difference of a square that lies outside the map's
    panel; the share of the panel's ground that is nearly white with the map and without; the red of the
    centre line and the blue of a blue line against the ground between them; and, inside the rink's rectangle,
    the least and the greatest share of pixels in which a later frame differs from the first: the players,
    which come with the second frame."""
    harness = lifecycle()
    length, across, blue = dimensions
    tile = 48
    video = harness.video_stream(mapped)
    width, height = int(video["width"]), int(video["height"])
    panel, rink, scale = harness.rink_map_panel(width, height, length, across)
    columns, rows, least, greatest = harness.tile_differences(mapped, plain, tile)
    outside = max(greatest[row * columns + column] for row in range(rows) for column in range(columns)
                  if (column + 1) * tile <= panel[0] or column * tile >= panel[2] or row * tile >= panel[3])

    def even(value):
        return int(value) // 2 * 2
    middle, line = (rink[0] + rink[2]) / 2, (rink[2] - rink[0]) * blue / length
    low, rows_high = even(rink[1] + 0.72 * (rink[3] - rink[1])), even(0.2 * (rink[3] - rink[1]))
    clear = (even(line - 8 * scale), rows_high, even(middle + 4 * scale), low)
    ground = (245, 250, 255)
    white = harness.colour_share(mapped, clear, ground, 40)[0]
    before = harness.colour_share(plain, clear, ground, 40)[1]
    thick = max(2, even(1.5 * scale + 1))

    def tint(x):
        red, green, bluish = harness.region_colour(mapped, (thick, rows_high, even(x - thick / 2 + 1), low))
        return red - green, bluish - red
    centre, right, beside = tint(middle), tint(middle + line), tint(middle + line / 2)
    within = (even(rink[2] - rink[0] - 8 * scale), even(rink[3] - rink[1] - 8 * scale),
              even(rink[0] + 4 * scale), even(rink[1] + 4 * scale))
    pictures = harness.region_pixels(mapped, within)
    first = pictures[0]
    shares = [sum(1 for pixel in range(0, len(first), 3)
                  if max(abs(first[pixel + channel] - later[pixel + channel]) for channel in range(3)) > 60
                  ) / (len(first) // 3) for later in pictures[1:]]
    return dict(size=[width, height], frames=len(pictures), outside=outside, white=round(white, 3),
                before=round(before, 3), centre=[round(value) for value in centre],
                blue=[round(value) for value in right], beside=[round(value) for value in beside],
                players=[round(min(shares), 4), round(max(shares), 4)] if shares else [])


def map_held(name, kind, measured, drawn=True):
    """What an archive's measures are held to: with the map, its panel, its lines and, on a Program archive,
    players on every frame after the first; on the stitched archive, which is taken before the players are
    tracked, none. Without the map (`drawn` false), nothing of it: the picture is the plain launch's."""
    assert measured["outside"] < 16, (name, kind, "the picture changed outside the map", measured)
    if not drawn:
        assert measured["white"] <= 0.25, (name, kind, "a map's ground where no map is drawn", measured)
        return
    assert measured["white"] >= 0.75 and measured["before"] <= 0.25, (name, kind, "the map's ground", measured)
    assert measured["centre"][0] - measured["beside"][0] > 20 and measured["blue"][1] - measured["beside"][1] > 20, (
        name, kind, "the map's lines", measured)
    assert measured["players"], (name, kind, "an archive of one frame", measured)
    if kind == "stitched":
        assert measured["players"][1] < 0.002, (name, kind, "players on the panorama's map", measured)
    else:
        assert measured["players"][0] > 0.01, (name, kind, "no players on a later frame's map", measured)


def header_bitrate(path):
    """The bit rate an archive's own header states for its video, in kbit/s."""
    return int(lifecycle().video_stream(path)["bit_rate"]) / 1000


def rink_map_case(context, name):
    """The game's reviewed rink map on the archives of a launch (`output.rink-map`).

    The same launch runs without the map and with it, into the Program archive, the mobile copy and the
    stitched archive. With the map, neither says that it is unavailable; each archive has the map's panel in
    its corner and nothing else changed; the Program archives' maps have the tracked players from the second
    frame on, and the stitched archive's has none. With the launcher beside the one application, both make
    the launch with the map under one compiled detector and the same bitrates, and the three archives of the
    two are the same by the archive comparer.

    `rink_map_unavailable` is the launch with the map on of a game whose map's file is gone: each program
    says once that the map is unavailable, in the same words, and writes its archives without it.
    """
    case = Case(context, name)
    unavailable = name == "rink_map_unavailable"
    dimensions = rink_dimensions(case)
    kinds = ["program", "program-mobile", "stitched"]
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.1")

    def run(cli, application, tag, enabled):
        directory = context.directory / ("%s-%s-%s" % (name, context.role, tag))
        directory.mkdir()
        line = case.line(cli, sinks_of(kinds), "-t=" + spelled(limit), *archive_words(directory, kinds),
                         *map_words(enabled))
        launched = case.launch(line, application=application)
        try:
            case.held(launched, limit, " (%s)" % tag)
            for kind in kinds:
                assert (directory / ARCHIVE_FILES[kind]).exists(), (name, tag, "no archive", kind)
            said = [line.strip() for _, line in launched.log if line.startswith(MAP_RECORD)]
            if enabled and unavailable:
                assert said == [MAP_UNAVAILABLE], (name, tag, "what is said of a map that cannot be loaded", said)
            else:
                assert not said, (name, tag, "a map that could be drawn was said unavailable", said)
            context.archive(directory / ARCHIVE_FILES["program"], len(case.pairs(launched)))
        except BaseException:
            print(text_of(launched), file=sys.stderr)
            raise
        return directory, launched, line

    def mapped_run(cli, application, tag):
        # The launch with the map on: of the game as it is, or of the game without its map's file.
        if not unavailable:
            return run(cli, application, tag, True)
        with without_the_map(case):
            return run(cli, application, tag, True)

    told = dict(case=name, role=context.role)
    their_mapped = None
    if held_to_launcher:
        # The launcher first: its compiled detector is the one both are compared under.
        their_mapped, theirs, _ = mapped_run(context.launcher, False, "launcher-on")
    plain, off, _ = run(context.cli, context.application, "off", False)
    mapped, on, _ = mapped_run(context.cli, context.application, "on")
    if held_to_launcher:
        for ours, tag in ((off, " (off)"), (on, " (on)")):
            one_detector(case, model_keys(theirs), said_by(ours), tag)
    for kind in kinds:
        measured = context.map_measures(mapped / ARCHIVE_FILES[kind], plain / ARCHIVE_FILES[kind], dimensions)
        map_held(name, kind, measured, drawn=not unavailable)
        told[kind] = measured
    if held_to_launcher:
        differ = context.compare(mapped, their_mapped, ",".join(kinds))
        assert differ is None, (name, "the two programs' archives are not the same", differ)
        told["equal_to_the_launchers"] = True
    told.update(exit=on.code, frames=len(case.pairs(on)), changed=case.close())
    print(json.dumps(told), flush=True)


def rink_map_managed_case(context, name):
    """A managed run with the rink map on its archive: Program into the 4K copy under the finalizer, with
    `output.rink-map` on.

    The finalizer publishes the archive, its sidecar and the run's recording under the game's next number
    and leaves no claim and no working directory; the published archive has the map's panel in its corner,
    with players from the second frame on. With the launcher beside the one application both make the run
    under one compiled detector and one bitrate, and the two published archives are the same by the archive
    comparer.
    """
    import yaml
    assert context.finalizer, (name, "the case needs the finalizer: --finalizer=PATH")
    case = Case(context, name)
    dimensions = rink_dimensions(case)
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.251")
    private = "--options=pipeline.ds-playtracker.private-properties."

    def managed(cli, application, enabled):
        role = "one" if application else "launcher"
        run_id = "mapped-" + uuid.uuid4().hex
        work_root = context.directory / ("%s-%s-work-%s-%s" % (name, context.role, role, "on" if enabled else "off"))
        work = work_root / context.game / "runs" / run_id
        line = case.line(cli, MANAGED_SINK, "-t=" + spelled(limit), "--options=hstream_ui.job.capture_telemetry=true",
                         "--options=pipeline.hmaudio.enable=1", LAUNCHERS_BITRATE + str(PROGRAM_KBPS),
                         *map_words(enabled),
                         private + "telemetry-db-dir=" + str(work_root / context.game),
                         private + "telemetry-game-id=" + context.game)
        args = [context.finalizer, "--game-dir", str(case.game), "--work-root", str(work_root), "--run-id", run_id,
                "--", *line]
        before = set(case.game.iterdir())
        with Followed(work / "pipeline.log") as followed:
            run = case.launch(args, application=application)
        case.keep(followed.text, role + "-program")
        text = text_of(run) + followed.text
        try:
            assert run.code == 0, (name, "the finalizer's status", run.code, text[-3000:])
            assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
            assert not case.claimed() and not run.left, (name, "what the run left", run.left)
            assert not any(line.startswith(MAP_RECORD) for line in followed.lines()), (name, "the map was unavailable")
            if context.beside:
                context.beside.shown(name, followed.lines(), role, whole=False)
            receipt_name = "hstream-job-" + run_id + ".yaml"
            receipt = yaml.safe_load((case.game / "_hockeymon" / receipt_name).read_text())
            assert receipt["state"] == "complete" and not work.exists(), (name, receipt["state"], str(work))
            artifacts = {item["kind"]: Path(item["destination"]) for item in receipt["artifacts"]}
            assert set(artifacts) == {MANAGED_KIND, "sidecar", "telemetry"}, (
                name, "what was published", sorted(artifacts))
            assert set(artifacts.values()) == set(case.game.iterdir()) - before, (name, "what the game gained")
            context.archive(artifacts[MANAGED_KIND], math.ceil(limit * context.rate), True)
        except BaseException:
            print(text, file=sys.stderr)
            raise
        return artifacts, run, [receipt_name, PUBLICATION_LOCK], line, followed

    leaves, kept = [], []
    their_artifacts = None
    if held_to_launcher:
        their_artifacts, _, left, _, printed = managed(context.launcher, False, True)
        leaves += left
        kept += list(their_artifacts.values())
        keys = [match.group(2)
                for match in (lifecycle().MODEL_CACHE_LINE.match(line) for line in printed.lines()) if match]
    plain, _, left, _, printed_off = managed(context.cli, context.application, False)
    leaves += left
    kept += list(plain.values())
    artifacts, run, left, _, printed_on = managed(context.cli, context.application, True)
    leaves += left
    kept += list(artifacts.values())
    if held_to_launcher:
        for ours, tag in ((printed_off, " (off)"), (printed_on, " (on)")):
            one_detector(case, keys, ours.lines(), tag)
    measured = context.map_measures(artifacts[MANAGED_KIND], plain[MANAGED_KIND], dimensions)
    map_held(name, MANAGED_KIND, measured)
    told = dict(case=name, role=context.role, exit=run.code, map=measured,
                published=sorted(path.name for path in artifacts.values()))
    if held_to_launcher:
        differ = context.compare(kept_apart(context, case, "one", artifacts),
                                 kept_apart(context, case, "launcher", their_artifacts), MANAGED_KIND)
        assert differ is None, (name, "the two programs' published archives are not the same", differ)
        told["equal_to_the_launchers"] = True
    for path in kept:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


def framed_recordings_differ(one, other):
    """Why two recordings of a framed run are not the same to the bit, or nothing: the comparer's own account
    (amd_sides/CameraRectangles.py), as the harness's `recordings_differ` reads it for a run that does not
    frame, with the one thing a framed run's recording has more: the native policy's rectangles
    (`program-native`), which have to be in both and equal too."""
    told = io.StringIO()
    with contextlib.redirect_stderr(told):
        status = lifecycle().camera_rectangles().main(["--show", "3", str(one), str(other)], out=told)
    text = told.getvalue()
    equal = sorted(line.split(":")[0] for line in text.splitlines() if line.endswith(", equal to the bit"))
    if status == 0 and equal == ["detections", "fast", "frames", "program", "program-native", "tracks"]:
        return None
    return text or "the comparison ended with status %d and said nothing" % status


def framed_recording(case, database, frames, name):
    """What the recording of a framed run holds: the camera the run framed with as `program` and the native
    policy's beside it as `program-native`, for the same samples; the settings the play tracker framed with,
    once; and the directory it read the map from, the game's own. Returns the samples that have both and how
    far apart the two cameras are at most."""
    held = recording(database)
    assert (held.completed, held.outcome) == (1, "end-of-stream") and len(held.frames()) == frames, (
        name, held.told(), frames)
    program, native = held.rectangles("program"), held.rectangles("program-native")
    assert program and set(program) == set(native), (name, "the framed and the native cameras", len(program),
                                                     len(native))
    chosen = [row[0] for row in held.query(
        "SELECT value FROM config_events WHERE run_id = ? AND kind = 'rink-camera' AND key = 'settings'", held.run)]
    assert chosen == ["anticipate=1;frame-goals=1;adaptive-zoom=1"], (name, "the settings framed with", chosen)
    configuration = stored_configuration(case, database)
    private = configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
    assert Path(private["rink-camera-game-directory"]).resolve() == case.game.resolve(), (
        name, "the directory the map was read from", private.get("rink-camera-game-directory"), str(case.game))
    apart = max(sum(abs(one - other) for one, other in zip(program[place], native[place])) for place in program)
    return len(program), apart


def rink_framing_case(context, name):
    """A camera framed by the game's reviewed rink map (the play tracker's `rink-camera-enable`).

    Framing with every adjustment off is refused by each program in its own way, in the same words, and makes
    neither its archive nor its recording. With all three adjustments the run says that the map is prepared
    and then that its frames are of the map's calibration, writes its archive and records, for every sample
    with a camera, the frame it framed with as `program` and the native policy's as `program-native`. With the
    launcher beside the one application both make that launch under one compiled detector and one bitrate:
    the two recordings are the same to the bit, the native cameras with them, and the two archives are the
    same by the archive comparer.

    `rink_framing_unmapped` is the framed launch of a game without a usable map. Without the map's file each
    program refuses it in the launcher's sentence: the launcher once it has claimed the game, the one
    application before. With a map that is there and is of another calibration, both refuse it once the game
    is claimed, and what each leaves in the game is listed: no more than a playback writes, and for the one
    application the paths the launcher's refusal leaves, each on a copy of the game of its own.
    """
    case = Case(context, name)
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.251")
    label = "lifecycle-framing"
    private = "--options=pipeline.ds-playtracker.private-properties."
    adjusted = lambda value: ["--options=" + RINK_CAMERA + setting + "=" + value
                              for setting in ("anticipate", "frame-goals", "adaptive-zoom")]
    framed = ["--options=" + RINK_CAMERA + "enable=1"]

    def line(cli, tag, *more):
        directory = context.directory / ("%s-%s-%s" % (name, context.role, tag))
        directory.mkdir(exist_ok=True)
        recordings = directory / "recordings"
        words = case.line(cli, "ENCODE_FILE", "-t=" + spelled(limit), *archive_words(directory, ["program"]),
                          private + "telemetry-db-dir=" + str(recordings),
                          private + "telemetry-game-id=" + label, *more)
        return directory, recordings, words

    told = dict(case=name, role=context.role)
    if name == "rink_framing_unmapped":
        harness = lifecycle()
        # Without the map's file.
        with without_the_map(case):
            directory, recordings, words = line(context.cli, "no-map", *framed, *adjusted("1"))
            refused_launch(case, words, NO_MAP, " (no map's file)",
                           made=[directory / ARCHIVE_FILES["program"], recordings])
            if held_to_launcher:
                directory, recordings, words = line(context.launcher, "no-map-launcher", *framed, *adjusted("1"))
                refused_launch(case, words, NO_MAP, " (no map's file, by the launcher)", application=False,
                               made=[directory / ARCHIVE_FILES["program"], recordings])
        # A map that is there and is of another calibration: both programs ask the map's load once the game is
        # claimed, and each ends in the launcher's sentence around the load's reason. The game's own map is
        # put aside meanwhile, and the map in its place is the same text with another revision.
        stale = ("Rink-aware framing cannot start: The rink map belongs to an older calibration; review and save "
                 "it again. Open Rink map and goals to review and save the map, or turn off rink-aware framing.")

        def refused_after_the_claim(on, cli, application, tag):
            # The launch on the copy of the game `on` has, whose own map is put aside meanwhile.
            role = "one" if application else "launcher"
            answers = ANSWERS[role]["stale_map"]
            directory, recordings, words = line(cli, tag, *framed, *adjusted("1"))
            with without_the_map(on) as aside:
                whole = aside.read_text()
                revision = re.search(r"^calibration_revision: (\S+)$", whole, re.M)
                assert revision, (name, "the saved map names no calibration's revision", whole[:200])
                (on.game / "_hockeymon" / "rink-map.yaml").write_text(
                    whole.replace(revision.group(0), "calibration_revision: " + "0" * len(revision.group(1))))
                before = harness.saved_state(on.root, context.game)
                run = on.launch(words, application=application)
                text = text_of(run)
                try:
                    assert run.code == answers["code"] and stale in text, (
                        name, tag, "the refusal of a map of another calibration", run.code, text[-2000:])
                    assert not on.pairs(run) and not on.claimed() and not run.left, (
                        name, tag, "what it left", run.left)
                    assert not (directory / ARCHIVE_FILES["program"]).exists() and not recordings.exists(), (
                        name, tag, "a refused launch made its archive or its recordings")
                    after = harness.saved_state(on.root, context.game)
                    changed = sorted(
                        path for path in set(before) | set(after) if before.get(path) != after.get(path))
                    strangers = harness.program_fake_strangers(changed, application)
                    assert not strangers, (name, tag, "a refused launch changed in the game", strangers)
                except BaseException:
                    print(text, file=sys.stderr)
                    raise
            return changed

        changed = refused_after_the_claim(case, context.cli, context.application, "stale")
        told["stale_map_left"] = changed
        if held_to_launcher:
            # The launcher's refusal, on a copy of the game of its own: the first launch on a copy binds the
            # generation's identity to that copy, whichever program makes it, and a second launch leaves the
            # identity as it finds it. What the application's refusal leaves in the game is what the
            # launcher's leaves: the same paths, and so neither the settings nor a generated play tracker
            # configuration, which the application's configurator writes behind that refusal.
            theirs_on = Case(context, name + "-launchers")
            theirs = refused_after_the_claim(theirs_on, context.launcher, False, "stale-launcher")
            theirs_on.close()
            assert changed == theirs, (
                name, "the application's refusal left in the game other paths than the launcher's", changed, theirs)
            told["launchers_stale_map_left"] = theirs
        told["changed"] = case.close()
        print(json.dumps(told), flush=True)
        return

    # Framing with every adjustment off: both launches name all three, so neither depends on what the game
    # saved for them.
    directory, recordings, words = line(context.cli, "unadjusted", *framed, *adjusted("0"))
    refused_launch(case, words, NO_ADJUSTMENT, " (no adjustment)",
                   made=[directory / ARCHIVE_FILES["program"], recordings])

    def play(cli, application, tag):
        directory, recordings, words = line(cli, tag, *framed, *adjusted("1"))
        run = case.launch(words, application=application)
        try:
            times, _ = case.held(run, limit, " (%s)" % tag)
            said = [line.split()[1] for _, line in run.log if line.startswith("HSTREAM_RINK_CAMERA ")]
            assert said == ["status=prepared", "status=ready"], (
                name, tag, "what the play tracker said of the map", said)
            database = recordings / (label + "_telemetry-1.db")
            assert case.announced(run) == database, (name, tag, "the database", database)
            paired, apart = framed_recording(case, database, len(times), name + " (%s)" % tag)
            context.archive(directory / ARCHIVE_FILES["program"], len(times))
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return directory, database, run, words, len(times), paired, apart

    their = None
    if held_to_launcher:
        their = play(context.launcher, False, "launcher")
    directory, database, run, _, frames, paired, apart = play(context.cli, context.application, "framed")
    if held_to_launcher:
        one_detector(case, model_keys(their[2]), said_by(run))
    told.update(exit=run.code, frames=frames, framed=paired, apart=apart)
    if held_to_launcher:
        differ = framed_recordings_differ(database, their[1])
        assert differ is None, (name, "the two programs' recordings of a framed run are not the same", differ)
        differ = context.compare(directory, their[0], "program")
        assert differ is None, (name, "the two programs' archives of a framed run are not the same", differ)
        told["equal_to_the_launchers"] = True
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def detector_interval_case(context, name):
    """A detector that passes frames by (`pipeline.primary-gie.interval`).

    With an interval of one the detector reads every other pair and the tracker carries its tracks over the
    rest: the run's recording has detections on every other sample and none between, and tracks on every
    sample from the fourth on. An interval below nought, and one of the tracker's lost-frame budget, are
    refused by each program in its own way, in the launcher's admission's words. With the launcher beside the
    one application both make the launch with the interval under one compiled detector and one bitrate: the
    two recordings are the same to the bit and the two archives the same by the archive comparer.
    """
    case = Case(context, name)
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.251")
    label = "lifecycle-interval"
    private = "--options=pipeline.ds-playtracker.private-properties."

    def line(cli, tag, *more):
        directory = context.directory / ("%s-%s-%s" % (name, context.role, tag))
        directory.mkdir(exist_ok=True)
        recordings = directory / "recordings"
        words = case.line(cli, "ENCODE_FILE", "-t=" + spelled(limit), *archive_words(directory, ["program"]),
                          private + "telemetry-db-dir=" + str(recordings),
                          private + "telemetry-game-id=" + label, *more)
        return directory, recordings, words

    for interval, words, what in (
            ("-1", "pipeline.primary-gie.interval must not be negative", " (an interval below nought)"),
            (str(context.lost_frames), "pipeline.primary-gie.interval=%d waits %d frames for the next detection, which "
             "runtime.amd.tracker.keep_lost_frames=%d does not let a track that missed one live" % (
                 context.lost_frames, context.lost_frames + 1, context.lost_frames),
             " (an interval of the tracker's budget)")):
        directory, recordings, launch = line(context.cli, "refused" + interval,
                                             "--options=pipeline.primary-gie.interval=" + interval)
        refused_launch(case, launch, words, what, made=[directory / ARCHIVE_FILES["program"], recordings],
                       lead=ADMISSION_REFUSES)

    def play(cli, application, tag):
        directory, recordings, words = line(cli, tag, "--options=pipeline.primary-gie.interval=1")
        run = case.launch(words, application=application)
        try:
            times, _ = case.held(run, limit, " (%s)" % tag)
            frames = len(times)
            database = recordings / (label + "_telemetry-1.db")
            assert case.announced(run) == database, (name, tag, "the database", database)
            held = recording(database)
            assert (held.completed, held.outcome) == (1, "end-of-stream") and frames >= 8, (name, tag, held.told())
            counted = held.query(
                "SELECT sample_id, detection_count, track_count FROM frames WHERE run_id = ? ORDER BY sample_id",
                held.run)
            assert [sample for sample, _, _ in counted] == list(range(1, frames + 1)), (name, tag, counted)
            # Every other pair is passed by. Which of the two the first sample is comes from the graph, so the
            # phase is read from the first sample that carries detections: a pair the detector read may find
            # nobody, a pair it passed by has no detection at all, and the two kinds alternate.
            phase = next((sample % 2 for sample, detections, _ in counted if detections), None)
            assert phase is not None, (name, tag, "no sample carries a detection", counted)
            read = [detections for sample, detections, _ in counted if sample % 2 == phase]
            passed_by = [detections for sample, detections, _ in counted if sample % 2 != phase]
            assert max(passed_by) == 0 and max(read) > 0, (name, tag, "the pairs passed by", counted)
            # The tracker has its tracks from the second pair it was given detections for, and keeps them over
            # each pair after that, read or passed by.
            kept = [tracks for sample, _, tracks in counted if sample >= 4]
            assert kept and min(kept) > 0, (name, tag, "the tracks over the pairs passed by", counted)
            context.archive(directory / ARCHIVE_FILES["program"], frames)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return directory, database, run, frames, len(read), len(passed_by), [min(kept), max(kept)]

    their = None
    if held_to_launcher:
        their = play(context.launcher, False, "launcher")
    directory, database, run, frames, read, passed_by, tracks = play(context.cli, context.application, "interval")
    if held_to_launcher:
        one_detector(case, model_keys(their[2]), said_by(run))
    told = dict(case=name, role=context.role, exit=run.code, frames=frames, read=read, passed=passed_by, tracks=tracks)
    if held_to_launcher:
        differ = lifecycle().recordings_differ(database, their[1])
        assert differ is None, (name, "the two programs' recordings with an interval are not the same", differ)
        differ = context.compare(directory, their[0], "program")
        assert differ is None, (name, "the two programs' archives with an interval are not the same", differ)
        told["equal_to_the_launchers"] = True
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def bitrate_key_case(context, name):
    """An archive at the AMD launcher's own bitrate key (`runtime.amd.output.bitrate_kbps`).

    A launch into the Program archive and the 4K copy that names the key says, for each, that it opens the
    archive at the key's number: the outputs' own record of what an archive is opened with
    (`HSTREAM_AMD_ARCHIVE ... bitrate-kbps=K`). A second launch at four times the number says that number,
    and its archives are not the first's: their encoded pictures differ, by the archive comparer, and their
    own headers state a higher bit rate. A bitrate of the copy's own sink beside the key is the copy's: the
    copy is opened at it and the Program archive at the key. A container that is not MP4, and a profile the
    outputs do not write, named for an archive's sink, are refused by each program in its own words; the key
    beside an H.264 archive is refused by both in the launcher's. With the launcher beside the one
    application both make the two launches under one compiled detector, and at each key the two programs'
    archives are the same by the archive comparer, which has no tolerance: the key reached the encoder in the
    one as in the other.
    """
    case = Case(context, name)
    held_to_launcher = context.application and context.launcher
    limit = Fraction(1)
    kinds = ["program", "program-4k"]
    low, high, copys = 6000, 24000, 12000

    def play(cli, application, tag, key, *more):
        directory = context.directory / ("%s-%s-%s" % (name, context.role, tag))
        directory.mkdir()
        line = case.line(cli, sinks_of(kinds), "-t=" + spelled(limit), *archive_words(directory, kinds, bitrates=False),
                         LAUNCHERS_BITRATE + str(key), *more)
        run = case.launch(line, application=application)
        try:
            times, _ = case.held(run, limit, " (%s)" % tag)
            said = {}
            for _, text in run.log:
                match = re.match(
                    r"^HSTREAM_AMD_ARCHIVE sink=(\d+) width=\d+ height=\d+ bitrate-kbps=(\d+)$", text.strip())
                if match:
                    said[int(match.group(1))] = int(match.group(2))
            assert len(said) == 2, (name, tag, "what the program said of its two archives", said)
            for kind in kinds:
                context.archive(directory / ARCHIVE_FILES[kind], len(times))
            rates = {kind: context.header_bitrate(directory / ARCHIVE_FILES[kind]) for kind in kinds}
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return directory, run, line, sorted(said.values()), rates

    def at_two_keys(first, second, whose):
        # The archives at the two keys are not the same archives, and the higher key's state the higher rate.
        apart = context.encoded_apart(first[0], second[0], ",".join(kinds))
        assert apart == {kind: True for kind in kinds}, (
            name, whose, "the archives at two keys are encoded the same", apart)
        for kind in kinds:
            assert second[4][kind] > first[4][kind], (
                name, whose, kind, "the archive's own header states no higher bit rate at four times the key",
                first[4], second[4])

    their = their_high = None
    if held_to_launcher:
        their = play(context.launcher, False, "launcher-low", low)
        assert their[3] == [low, low], (name, "the launcher's archives at the key", their[3])
        their_high = play(context.launcher, False, "launcher-high", high)
        assert their_high[3] == [high, high], (name, "the launcher's archives at four times the key", their_high[3])
        at_two_keys(their, their_high, "the launcher")
    first = play(context.cli, context.application, "low", low)
    assert first[3] == [low, low], (name, "both archives are opened at the key's number", first[3], low)
    second = play(context.cli, context.application, "high", high)
    assert second[3] == [high, high], (name, "and at four times the number", second[3], high)
    at_two_keys(first, second, context.role)
    # The copy's own bitrate beside the key outranks it for the copy alone.
    third = play(context.cli, context.application, "copys-own", low,
                 "--options=pipeline.%s.bitrate=%d" % (ARCHIVE_SECTIONS["program-4k"], copys * 1000))
    assert third[3] == sorted([low, copys]), (name, "the copy at its own bitrate and the Program archive at the key",
                                              third[3])
    if held_to_launcher:
        for ours, tag in ((first, " (low)"), (second, " (high)"), (third, " (the copy's own)")):
            one_detector(case, model_keys(their[1]), said_by(ours[1]), tag)
    told = dict(case=name, role=context.role, exit=first[1].code, low=first[4], high=second[4], said=[low, high])
    if held_to_launcher:
        for mine, theirs, key in ((first, their, low), (second, their_high, high)):
            differ = context.compare(mine[0], theirs[0], ",".join(kinds))
            assert differ is None, (name, "the two programs' archives at the key are not the same", key, differ)
        told.update(equal_to_the_launchers=True, launchers_low=their[4], launchers_high=their_high[4])
    # The two refusals of what the outputs do not write, each program's own words, and the launcher's
    # resolver's refusal of an archive it does not write beside the key.
    section = ARCHIVE_SECTIONS["program"]
    for setting, value, words, lead, what in (
            ("container", "2", context.answers["container"].format(section), "", " (a container that is not MP4)"),
            ("profile", "0", context.answers["profile"].format(section), "", " (a profile the outputs do not write)"),
            ("codec", "1", "AMD archives require a nonnegative sink ID and hardware HEVC", LAUNCHER_REFUSES,
             " (the key beside an H.264 archive)")):
        directory = context.directory / ("%s-%s-refused-%s" % (name, context.role, setting))
        directory.mkdir()
        line = case.line(context.cli, sinks_of(["program"]), "-t=" + spelled(limit),
                         *archive_words(directory, ["program"], bitrates=False), LAUNCHERS_BITRATE + str(low),
                         "--options=pipeline.%s.%s=%s" % (section, setting, value))
        refused_launch(case, line, words, what, made=[directory / ARCHIVE_FILES["program"]], lead=lead)
    # A number no encoder takes. The launcher hands the key's number to its encoder when it opens the
    # archive, and ends the launch there; the application's sinks refuse the number in the same sentence
    # when they are made. Neither plays a pair, leaves a file under the archive's name or a claim, or changes
    # in the game more than a playback does.
    harness = lifecycle()
    directory = context.directory / ("%s-%s-refused-encoder" % (name, context.role))
    directory.mkdir()
    line = case.line(context.cli, sinks_of(["program"]), "-t=" + spelled(limit),
                     *archive_words(directory, ["program"], bitrates=False),
                     LAUNCHERS_BITRATE + str(PAST_EVERY_ENCODER))
    before = harness.saved_state(case.root, context.game)
    run = case.launch(line)
    text = text_of(run)
    try:
        answer = context.answers["encoder"]
        assert run.code == answer["code"], (name, "the status of a launch whose key no encoder takes", run.code,
                                            text[-2000:])
        assert answer["words"] in text, (name, "the words for a key no encoder takes", answer["words"], text[-2000:])
        assert not case.pairs(run), (name, "a launch whose key no encoder takes played", len(case.pairs(run)))
        assert not (directory / ARCHIVE_FILES["program"]).exists(), (name, "an archive at a key no encoder takes")
        assert not case.claimed() and not run.left, (name, "what a launch whose key no encoder takes left", run.left)
        after = harness.saved_state(case.root, context.game)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        strangers = harness.program_fake_strangers(changed, context.application)
        assert not strangers, (name, "a launch whose key no encoder takes changed in the game", strangers)
    except BaseException:
        print(text, file=sys.stderr)
        raise
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def play_case(context, name):
    if name in ("telemetry", "telemetry_abort"):
        telemetry_case(context, name)
    elif name == "telemetry_only_managed":
        telemetry_only_managed_case(context, name)
    elif name in ("replay_tracks", "replay_detections"):
        replay_case(context, name)
    elif name == "look_ahead":
        look_ahead_case(context, name)
    elif name == "replay_managed":
        replay_managed_case(context, name)
    elif name == "look_ahead_managed":
        look_ahead_managed_case(context, name)
    elif name in ("rink_map", "rink_map_unavailable"):
        rink_map_case(context, name)
    elif name == "rink_map_managed":
        rink_map_managed_case(context, name)
    elif name in ("rink_framing", "rink_framing_unmapped"):
        rink_framing_case(context, name)
    elif name == "detector_interval":
        detector_interval_case(context, name)
    elif name == "bitrate_key":
        bitrate_key_case(context, name)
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
    cases = [word for word in rest if word != "--one" and not word.startswith("--")]
    # A start that names no case plays the recording cases, or with `--settings` unit 31b's seven.
    cases = cases or (SETTINGS_CASES if "--settings" in rest else CASES)
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-rest-") as directory:
        context = Context(cli, application, game, start, directory, **named)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
