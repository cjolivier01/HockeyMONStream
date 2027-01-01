#!/usr/bin/env python3
"""The rotation's cases, for the AMD launcher and for the one application.

    AmdRotationCases.py CLI SNAPSHOT DESK [--one [--launcher=LAUNCHER]] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT is the user configuration every launch is given
(HSTREAM_USER_CONFIG_SNAPSHOT), and DESK the program that stands in for the desktop
(`//src/libs/program:live_rotation_desk`): it makes the calls the desktop makes for a rotation during Play
(authorize, commit, roll back), owns the authorizations it writes, and claims the game for as long as its
runs play, as the desktop does.

The cases are those of the launcher's own two tests of a turned output, as functions of a program and its
role: the rotation during Play (AmdLiveRotationTest.py) and a game whose settings or whose line turn its
stitched output (AmdSavedRotationTest.py); and one case more that neither test has, a rotation in a run that
replays a recording. One game is made for an invocation, a private recording that holds the two cameras and
a saved rotation and nothing else, made of links; it is calibrated by the program under test, which is the
first thing held (a new game whose settings turn it calibrates and plays), and the cases then play it in the
order they are listed, each on the game the one before it left: every case launches at the rotation the
saved mask is of, or says which other.

A GAME WHOSE CALIBRATION IS SAVED UNDER AN OWNER. The launcher saves the state of a calibration it makes
(`hstream_ui.stitching_calibration`: complete, under an owner), as the desktop does; the one application
saves none for a solve of its own. So the game of an invocation in the application's role has no saved
state, and what the application does with one is not shown there. With `--launcher=LAUNCHER` the
application's invocation plays a game that LAUNCHER, the AMD launcher, calibrated: a game with a saved state
under an owner, as every game the launcher or a desktop calibrated has. What a launch leaves of that state
is the game's and no program's own answer: with a state saved under an owner, either program leaves it
complete under that owner behind a launch at another rotation, and marks the mask pending where such a
launch is stopped in its mask's pass; a game without a saved state has none afterwards. The cases that hold
it (`saved_another`, `saved_stopped`) and the rotation during Play (`turned`) say the state they found in
what they return.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case
names what each program says (ANSWERS): those are the differences between the two, and nothing else is.
The seven cases that open or answer the scoreboard's selector, the launches with the overlay on, and the
case of the launcher's default runner are not among these: the launcher's own tests keep them.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game whose saved settings list the two cameras'
recordings (only that list is read), HSTREAM_AMD_TEST_START_SECONDS, Hugin's tools, the rink model, ffmpeg,
ffprobe and PyYAML. With HSTREAM_AMD_TEST_MODEL_CACHE, a directory, the launches keep their compiled detector
there; with HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.
Without a case's name every case of the program's role is played, and the test fails at its end with the
cases that failed.

amd_rotation_case_test plays every case against a stand-in program and a stand-in desk
(AmdRotationStandIn.py): no GPU.
"""

from collections import namedtuple
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import traceback

import yaml

from AmdLiveRotationTest import (
    CORNERS, EPOCH, MASK_MADE, MASK_PUBLISHED, RETIRED, Desk, Game, after_frames, frames, line_starting,
    mask_published, masks_made, said)
from AmdOnePassCalibrationTest import launch as calibration_line, set_saved_scalar
from AmdProgramLifecycleTest import clean_environment, dialogue
from AmdSavedRotationTest import save_rotation

# The rotation the game's own settings ask for before anything is calibrated.
ROTATION = 2

# The rotation during Play, in the order the launcher's test plays it, and then the saved rotation's.
LIVE = ["turned", "refused", "superseded", "stopped", "stitched", "unchanged", "abandoned", "rink_layer",
        "recorded", "seek_camera", "replayed", "dropped", "dropped_then_sought", "same_again", "same_again_later",
        "at_start", "end_deadline", "archive_turned_twice", "captured_in_mask", "captured_when_paused",
        "automatic_mask"]
SAVED = ["saved_again", "saved_another", "saved_refused", "saved_stopped", "saved_preset", "saved_panorama",
         "saved_forced", "saved_digits", "saved_keys", "saved_unowned"]
CASES = LIVE + SAVED

# The launcher's words for an epoch it refuses, and the line every run says for an epoch it took.
EPOCH_REFUSED = "runtime command failed: hmstitcher0 stitched-output-epoch: "
# What both programs say of a rotation in a run that replays a recording: the launcher with its refusal of the
# epoch, the application as the error its run ends with.
TURNED_UNDER_A_REPLAY = ("The stitched output is not turned while a recording is replayed: its detections are of "
                         "the output it was recorded from")
SEEK = "HSTREAM_SEEK status=%s generation=%%d reason=%s"
# The preview's first picture of Program: the launcher shows its channel under the first selection, and the
# application, whose route owner selects the channel the launch names, under its second.
PREVIEW_READY = "HSTREAM_PREVIEW channel=program status=ready generation="
# The run's record of the pairs its stitcher dropped under a superseded publication, said with its last one.
DROPPED = re.compile(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", re.M)
COMPLETE = re.compile(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", re.M)
# What the launcher says where a launch's rotation is not the saved mask's and it makes the mask again.
LAUNCHER_TURNS = "rotated by %s degrees and the game's rink mask was made for"
# The start-up's refusal of the one application: its status, and the words every refusal of it begins with.
REFUSED_AT_START = 78
NOT_YET = "The AMD application does not yet support "

# What each program says where the answer is the launcher's own.
#   restart        the records of a calibration's end and of the playback that follows it, in their order:
#                  the launcher says that its playback starts and that it has restarted; the application
#                  says the second alone, as NVIDIA's does
#   shared_graph   the line a launch on the launcher's shared graph says once, which tells it from the
#                  launcher's default runner; the application has one graph and no such line
#   admitted       whether the run says `HSTREAM_AMD_ROTATION status=admitted ...` for each epoch its stitcher
#                  is given, with what its check of the game and its wait took: the launcher's admission; the
#                  application sets the stitcher's property as its command names it and checks nothing
#   ready          the line a rotation "as the run starts" is sent behind: the launcher's record that its
#                  models are ready; the application has none, and the epoch is sent behind its first line
#   start_gate     whether an epoch as the run starts waits for the run's first frame to have its mask, with
#                  the wait's two refusals: the launcher's gate (three launches of `at_start`); the
#                  application has none
#   seek_pending   a seek while a turn is pending: the launcher's own refusal; the application's sinks' side
#                  admits none, in the application's words, and says why on the standard error
#   paused_epoch   an epoch during a pause of the process: the launcher refuses it by name; the application
#                  takes it
#   pause_settles  whether a pause is acknowledged once every pair the cameras gave has come out, as the
#                  launcher's is, so that no pair comes out between the acknowledgment and the resume; or
#                  at once, with the pairs under way left in the graph, as the application's: behind a
#                  paused output they wait, and where Program's picture has no output they come out, the
#                  ones past the stitcher at once and the ones behind its worker behind the mask
#   stale_epoch    an epoch of an authorization that a newer one superseded: the launcher refuses it by name.
#                  The application would set it, and its stitcher then drops every pair until a newer epoch
#                  reaches it: that part of `refused` is not played by it
#   epoch_in_batch an epoch that is not the last assignment of its command: the launcher refuses the command
#                  by name; the application applies the command, and the output is turned
#   failed_batch   what a command says whose first assignment cannot be applied and whose second is an
#                  epoch: nothing of it is applied by either
#   stop_in_mask   a Stop while a rotation's mask is made: the launcher lets the mask finish, publishes it,
#                  counts the pairs behind it as dropped and ends in order (`finishes`); the application
#                  gives the stream's end its five seconds, as on NVIDIA, and ends the run with an error
#                  where the mask outlasts them (`ends`)
#   seek_after     the recorded camera of a seek once the output is turned, where a recording of the launch's
#                  output is published: the launcher passes the recording over, for the output the run is on
#                  then; the application holds a recording to the launch's own output and takes it
#   replay_turn    a rotation in a run that replays a recording, whose detections and tracks are of the output
#                  it was recorded from: the launcher refuses the epoch by name and plays on (`refuses`); the
#                  application sets the epoch its command names, the watch at its stitcher gives the stitcher
#                  back the epoch it had before that set returns, and the run ends by name (`ends`). Neither
#                  begins a mask, and the game is as it was once the desk has taken its authorization back
#   stale_record   a launch at the rotation the saved mask is of, where a rotation during Play made that mask
#                  and the record of the rotation the last launch's mask was made for is still the old one:
#                  the launcher goes by the saved output's name and plays (`plays`); the application's
#                  configurator goes by its record first, as on NVIDIA, drops the mask and the launch makes
#                  it again (`masks`). Each case begins on a game whose record is its mask's: a launch of
#                  that kind is made ahead of it where the game needs one
#   another        what a launch at another rotation than the saved mask's says before it makes the mask
#                  again: the launcher's own sentence, with both angles; the application's configurator's,
#                  where it drops the mask by the saved output's name, and nothing where it drops by its
#                  record
#   panorama       the stitched panorama alone at another rotation: the launcher plays it and leaves the game
#                  as it was (`leaves`); the application's configurator drops the saved mask, the still and
#                  the corners for it, as on NVIDIA (`drops`)
#   stitched_restart  whether the stitched panorama of a saved game says the records of a calibration's end
#                  and of the playback that follows before it plays: the launcher says them for every
#                  stitched playback; the application says none for a game it has nothing to calibrate of
#   refused_first  how a launch at another rotation is refused where it would replay a recording, where its
#                  mask's frame would be kept under a limit of nought, where its angle is of more than six
#                  digits, and where a key of the stitcher's own names another angle: the status, and for
#                  each the words, or none where only the status and the game are held. The launcher's own
#                  words; the application's start-up's, before the game is claimed. `reserved`: the
#                  launcher refuses the limit behind its reservation, and says the calibration's failure
#                  record with it; the application says no record of a calibration for any of them
#   unowned        a game whose saved calibration names no owner, at another rotation: the launcher refuses
#                  it with both angles; the application's configurator asks for no owner and turns it
ANSWERS = {
    "launcher": dict(
        restart=[("calibration", "complete"), ("playback-restart", "started"), ("playback-restart", "complete")],
        shared_graph="HSTREAM_HIGH_BIT_DEPTH mode=forced-on", admitted=True,
        ready="HSTREAM_AMD_PREPARATION state=ready", start_gate=True,
        seek_pending=(SEEK % ("failed", "rotation-pending"), None),
        paused_epoch=("refused", "the stitched output is not turned while the run is paused"), pause_settles=True,
        stale_epoch="superseded", epoch_in_batch=("refused", "the last of its command"),
        failed_batch="runtime command failed: hmstitcher0 exposure",
        stop_in_mask="finishes", seek_after="passed", replay_turn="refuses", stale_record="plays",
        another="sentence",
        panorama="leaves", stitched_restart=True,
        refused_first=dict(
            status=1, reserved=True,
            replay="Historical telemetry requires its original completed calibration",
            limit="stitching.rink_mask_input requires positive byte limits",
            digits=("A rink mask is not made for a stitched output rotated by 12.345678 degrees",
                    "Set the rotation to 12.3457 degrees"),
            keys="asks for another rotation, where the AMD runners do not read it"),
        unowned=("refuses", 1, "saved for one rotated by")),
    "one": dict(
        restart=[("calibration", "complete"), ("playback-restart", "complete")],
        shared_graph=None, admitted=False, ready=None, start_gate=False,
        seek_pending=(SEEK % ("rejected", "nonlocal-output-active"),
                      "A seek is not taken while the stitched output is being turned"),
        paused_epoch=("taken", None), pause_settles=False, stale_epoch=None, epoch_in_batch=("taken", None),
        failed_batch="runtime command failed: ",
        stop_in_mask="ends", seek_after="taken", replay_turn="ends", stale_record="masks", another="configurator",
        panorama="drops", stitched_restart=False,
        refused_first=dict(
            status=REFUSED_AT_START, reserved=False, replay=None, limit=None,
            digits=("turning the stitched output by an angle of more than six digits",
                    "12.3457 for this one"),
            keys="asks for another rotation, where the AMD runners do not read it"),
        unowned=("turns",)),
}

# The cases a role does not play, each with why. Named by hand such a case fails with that sentence.
NOT_PLAYED = {
    "one": dict(end_deadline="the wait for a mask without a deadline, its record `status=ending` and the drain's "
                             "own deadline behind it are the launcher's mechanism: the application gives the "
                             "stream's end five seconds, which `stopped` holds"),
}

# How a run's files are read, where a stand-in's test gives readers of its own: an archive, as how many
# pictures it holds, whether it has sound, each stream's length, one picture's length and each picture's
# times, decoded whole; and a play tracker's database, as its runs, each run's name, its geometries and the
# geometry of each frame in the frames' order.
Reads = namedtuple("Reads", "archive recording")


def read_archive(path):
    streams = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(path)], text=True, timeout=20))["streams"]
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    packets = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts_time,dts_time", "-of",
         "json", str(path)], text=True, timeout=20))["packets"]
    subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-f", "null", "-"],
                   stdout=subprocess.DEVNULL, check=True, timeout=120)
    numerator, denominator = (int(part) for part in video["r_frame_rate"].split("/"))
    return dict(frames=int(video["nb_frames"]),
                audio=any(stream["codec_type"] == "audio" for stream in streams),
                lengths={stream["codec_type"]: float(stream["duration"]) for stream in streams},
                frame=denominator / numerator,
                shown=sorted(float(packet["pts_time"]) for packet in packets),
                decoded=sorted(float(packet["dts_time"]) for packet in packets))


def read_recording(database):
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        return dict(
            runs=connection.execute("SELECT completed, outcome, sample_count FROM runs").fetchall(),
            ids=[row[0] for row in connection.execute("SELECT run_id FROM runs")],
            geometries=connection.execute(
                "SELECT geometry_id, revision, mask_sha256 FROM geometries ORDER BY geometry_id").fetchall(),
            order=[row[0] for row in connection.execute("SELECT geometry_id FROM frames ORDER BY sample_id")])
    finally:
        connection.close()


def records(log, role_restart):
    """A launch that calibrated and then played: the records of a calibration's end and of the playback that
    follows, in their order and each once, as the program says them; and its last record. Returns the track
    observations."""
    found = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", log, re.M)
    assert found == role_restart, ("the restart's records", found)
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", log, re.M)
    assert summary and int(summary[1]) > 0, ("the last record", log[-4000:])
    return int(summary[2])


def counted(log, what):
    """The last record of a run counts the pairs it said: how many."""
    complete = COMPLETE.search("".join(log))
    assert complete and int(complete[1]) == frames(log), (
        what, "the last record's pairs", complete and complete[1], frames(log))
    return int(complete[1])


class Run:
    """What the cases are played with: the program and its role, the desk, the invocation's game with the
    environment its launches are given, the second a launch starts at, and how a run's files are read."""

    def __init__(self, cli, application, desk_tool, source, start, directory, snapshot, reads=None, patience=900,
                 quiet=None, launcher=None, marks=False):
        self.cli, self.application, self.desk_tool = cli, application, desk_tool
        # Whether the program is a stand-in that takes the two marks of a mask (mask_stands, mask_may_end).
        self.marks = marks
        # The AMD launcher, where it calibrates the application's game in the place of the program under test.
        self.launcher = launcher if application else None
        # Whether the game's calibration is saved under an owner: known once the game is calibrated.
        self.owned = None
        # How long a run that is talked to may let pass between two steps before it is ended, where a test of
        # the cases wants one that has stopped answering known in seconds; none: the dialogue's own limit.
        self.quiet = quiet
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.start, self.root, self.patience = start, Path(directory), patience
        self.reads = reads or Reads(read_archive, read_recording)
        self.game = Game(self.root / "turned-game")
        source = Path(source)
        cameras = yaml.safe_load((source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
        for side in ("left", "right"):
            for chapter in cameras[side]:
                path = source / chapter
                destination = self.game.directory / (
                    path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        self.env = clean_environment()
        for name in ("HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_INVALIDATION_ID",
                     "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_AMD_PROGRAM_RUNNER", "HM_NO_SCOREBOARD"):
            self.env.pop(name, None)
        self.env.update(HM_GAME_DIR=str(self.root), HM_OUTPUT_WORK_DIR=str(self.root / "output"),
                        HSTREAM_USER_CONFIG_SNAPSHOT=snapshot)
        self.owner, self.kept = None, 0

    # The lines.
    def named(self):
        """What every line names beside the launcher's own test line: the model cache of the test's rule, and
        the solve's one frame pair by the setting the application reads, as the calibration's cases name it."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        return (["--options=runtime.amd.model_cache.directory=" + cache] if cache else []) + [
            "--options=stitching.calibration_frame_count=1"]

    def line(self, *extra, start=None):
        """The launcher's own test line on this game: Program into the sink that discards, a quarter of a
        second, a rink mask of a selected time."""
        return calibration_line(self.cli, self.game.directory, self.start if start is None else start,
                                *self.named(), *extra)

    def live(self, *extra, sinks="FAKE", seconds=90):
        """That line at the rotation the saved mask is of, long enough to be talked to."""
        line = self.line("--stitch-rotate-degrees=%g" % self.game.rotation(), *extra)
        assert line.count("--enable-sinks=FAKE") == 1 and line.count("-t=0.25") == 1, line
        return ["--enable-sinks=" + sinks if word == "--enable-sinks=FAKE" else "-t=%d" % seconds
                if word == "-t=0.25" else word for word in line]

    # The launches.
    def keep(self, text):
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%03d-%s.log" % (self.kept, self.role)).write_text(text)

    def launch(self, args, env=None, succeeds=True):
        """One launch that nobody talks to, read to its end: what it printed. It leaves the game unclaimed
        by itself: the desk's claim stands."""
        done = subprocess.run(args, env=dict(self.env, **(env or {})), stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=self.patience)
        self.keep(done.stdout)
        assert (done.returncode == 0) == succeeds, ("the status", done.returncode, done.stdout[-6000:])
        assert "MIOpen Error" not in done.stdout, "MIOpen could not keep its kernels"
        self.code = done.returncode
        return done.stdout

    def mask_stands(self):
        """Ahead of a turn whose mask something has to land in (a seek, a pause, a capture, a stop, a newer
        epoch): what goes before the turn's command, in the same text. A program makes its mask in the
        model's seconds, which is long against a command, and is told nothing. A stand-in's mask is as
        short as its test wants, and on a host that is busy beside the test a command came behind it: a
        stand-in is told that its mask stands until it is told otherwise (mask_may_end), or stopped."""
        return "#mask-stands\n" if self.marks else ""

    def mask_may_end(self):
        """Once what had to land in a mask has been answered: what a stand-in is told then, as a step's
        command; nothing for a program."""
        return "#mask-may-end" if self.marks else None

    def talk(self, args, steps, env=None, **more):
        """One launch that is talked to as the desktop talks to a run (AmdProgramLifecycleTest.dialogue): the
        exit code, the lines and the steps taken."""
        more.setdefault("quiet", self.quiet)
        result = dialogue(args, dict(self.env, **(env or {})), steps, **more)
        self.keep("".join(result[1]))
        assert "MIOpen Error" not in "".join(result[1]), "MIOpen could not keep its kernels"
        return result

    def played(self, result, steps, what):
        """A run that was talked to its end: every step taken, status 0, the launcher's shared graph where
        the program has two, and no record of a calibration behind an epoch: a playing stitcher announces
        nothing of a calibration for a rotation's mask."""
        code, log, taken = result
        text = "".join(log)
        assert taken == len(steps), (what, "stopped at step", taken, text[-5000:])
        assert code == 0, (what, "the status", code, text[-5000:])
        self.on_shared_graph(text, what)
        announced = self.announced_after_a_turn(log)
        assert not announced, (what, "a turned run printed a calibration's record", announced)
        return log

    def on_shared_graph(self, text, what):
        if self.answers["shared_graph"]:
            assert self.answers["shared_graph"] in text, (what, "did not run the shared graph")

    @staticmethod
    def announced_after_a_turn(log):
        """The calibration's records a run printed from the first epoch it answered. The records of a launch's
        own calibration come before the launch plays, and so before any epoch."""
        for index, line in enumerate(log):
            if line.startswith("runtime property " + EPOCH):
                return [later.rstrip("\n") for later in log[index:] if later.startswith("HSTREAM_CALIBRATION ")]
        return []

    def admission(self, log, degrees, name):
        """What the launcher said of the one epoch it admitted under `name`: the milliseconds its check of the
        game took, and the milliseconds it then waited before the stitcher was given the epoch. The
        application says no such record, and none is asked of it: (None, None)."""
        found = said(log, "HSTREAM_AMD_ROTATION status=admitted ")
        if not self.answers["admitted"]:
            assert not found, ("a record of the launcher's admission", found)
            return None, None
        record = "HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=%s " % (degrees, name)
        named = [line for line in found if line.startswith(record)]
        assert len(named) == 1, (name, "the admission's record", found)
        times = re.fullmatch(r".* checked-ms=(\d+) waited-ms=(\d+)", named[0])
        assert times, named
        return int(times[1]), int(times[2])

    # The game.
    def write_corners(self):
        self.game.config.write_text(
            set_saved_scalar(self.game.config.read_text(), ["rink", "scoreboard", "perspective_polygon"], CORNERS))

    def desk(self):
        return Desk(self.desk_tool, self.game.directory, self.env)

    def acknowledged(self, state, key):
        """A step's first part: the run's answer to the epoch kept under `key`, the line every run says for an
        epoch its stitcher was given."""
        return lambda line: line == "runtime property " + EPOCH + state[key] + "\n"

    def calibrate(self):
        """The invocation's game: its own settings ask for the rotation before anything is calibrated, as a
        saved preset does, and the program under test calibrates it, makes the rink mask of the rotated output
        and plays Program. Where the application's invocation is given the launcher, the launcher calibrates
        the game with that line, and is held to its own answers for it. Then the desk claims the game, and
        every launch from here on is given that claim."""
        self.game.state.mkdir(parents=True)
        self.game.config.write_text("stitching:\n  post_stitch_rotate_degrees: %s\n" % ROTATION)
        line, answers = self.line(), self.answers
        if self.launcher:
            assert line[0] == self.cli, line
            line, answers = [self.launcher] + line[1:], ANSWERS["launcher"]
        log = self.launch(line)
        assert records(log, answers["restart"]) > 0, "the calibrated game tracked nothing"
        if answers["shared_graph"]:
            assert answers["shared_graph"] in log, ("the game's calibration", "did not run the shared graph")
        saved = self.game.saved()
        # The launcher saves its calibration's state under an owner; the application saves none for a solve
        # of its own.
        self.owned = bool(calibration_state(saved).get("invalidation_id"))
        assert self.owned == (not self.application or bool(self.launcher)), (
            "the calibrated game's saved state", calibration_state(saved))
        assert self.game.rotation() == ROTATION and not self.game.pending(), saved["rink"]
        # The mask is the rotated output's: its name holds the angle, and so does the record of the angle a
        # mask was made for, which is what keeps a launch from making it again.
        assert saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == ROTATION, saved["stitching"]
        assert saved["stitching"]["post_stitch_rotate_degrees"] == ROTATION, saved["stitching"]
        assert self.game.mask.is_file(), "the calibration made no mask"
        self.owner = Desk(self.desk_tool, self.game.directory, self.env, claim=True)
        self.env.update(HSTREAM_GAME_OPERATION_GAME=str(self.game.directory),
                        HSTREAM_GAME_OPERATION_TOKEN=self.owner.token)

    def settle(self):
        """Ahead of a case: the game's record of the rotation its mask was made for is its mask's. A rotation
        during Play publishes a mask and writes no record. The launcher plays that mask at its rotation
        whatever the record says; a program whose configurator goes by the record first makes the mask again
        at its next launch, which is made here and held: the mask's own records, the rotation kept and the
        record written. The mask it makes is of the output the game had, from the frame the game kept: the
        same picture, where the mask is of a selected time."""
        game = self.game
        recorded = game.saved()["stitching"].get("generated_field_mask_post_stitch_rotate_degrees")
        if self.answers["stale_record"] != "masks" or recorded == game.rotation():
            return False
        rotation = game.rotation()
        log = self.launch(self.live(seconds=1))
        assert "HSTREAM_CALIBRATION stage=rink-mask status=complete" in log, (
            "a stale record made no mask", log[-4000:])
        now = game.saved()["stitching"].get("generated_field_mask_post_stitch_rotate_degrees")
        assert game.rotation() == rotation == now and game.mask.is_file(), (rotation, now, game.saved()["rink"])
        return True

    def release(self):
        if self.owner:
            code = self.owner.close()
            self.owner = None
            assert code == 0 and not self.game.claimed(), "the game's claim was not released"


# ---- The rotation during Play ----

def during_a_pause(run, held):
    """The pause's stretch of a run's text, from the pause's acknowledgment to the answer that ends it, in which
    the rotation's mask was finished. A program whose pause settles takes no pair before the resume. One that
    acknowledges at once has the pairs under way in its graph, and where Program's picture has no output
    they come out during the pause: nothing is held of them here."""
    assert MASK_PUBLISHED.search(held), ("The mask was not finished during the pause", held)
    if run.answers["pause_settles"]:
        assert "HSTREAM_AMD_FRAME " not in held, ("A paused output took a frame", held)


def turned(run):
    """A rotation is committed while the run plays, and the run answers while the mask is made: a seek, a
    property, a pause and an epoch during the pause."""
    game, answers = run.game, run.answers
    run.write_corners()
    before, own = game.picture(), game.saved()["stitching"]["post_stitch_rotate_degrees"]
    saved_before = calibration_state(game.saved())
    desk, state = run.desk(), {}
    seek_pending, why = answers["seek_pending"]
    paused, words = answers["paused_epoch"]

    def turn(_):
        state["epoch"], authorized = desk.authorize(5, "a1")
        assert authorized, state
        return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit a1")
        return "@seek 0 4"

    def pause(_):
        state["asked"] = time.monotonic()
        return "@process-pause 3"

    def prepared(line):
        assert not line.startswith(MASK_MADE), "The pause waited for the mask"
        if line.startswith("HSTREAM_PROCESS_PAUSE status=prepared generation=3"):
            state["prepared"] = time.monotonic()
            return True
        return False

    def turn_again(_):
        # Long enough for a frame of the changed output to reach an output, were a paused one to take it.
        time.sleep(1.5)
        return "@set-properties " + EPOCH + state["epoch"]

    def answered_while_paused(line):
        if paused == "refused":
            assert words in line, line
        return "@process-resume 3"

    # What ends the pause's stretch of the run's text: the launcher's refusal of the epoch, or the answer
    # of a run that takes it.
    during_pause = (line_starting(EPOCH_REFUSED) if paused == "refused"
                    else line_starting("runtime property " + EPOCH))
    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        # The stitcher's worker is making the mask of the changed output. The run refuses a seek, takes
        # another property and is paused, each answered while the worker works.
        (seek_pending % 4, "@set-properties hmstitcher0 exposure=0.1"),
        ("runtime property hmstitcher0 exposure=0.1", pause),
        (prepared, run.mask_may_end()),
        # The mask is finished during the pause. The changed output's frames wait for the outputs, which
        # take none before the resume.
        (mask_published, turn_again),
        (during_pause, answered_while_paused),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=3", None),
        # A frame of the changed output has left the stitcher: the run seeks again.
        ("HSTREAM_AMD_FRAME ", "@seek 0 5"),
        ("HSTREAM_SEEK status=ok generation=5 ", None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "a committed rotation")
    finally:
        desk.close()
    text = "".join(log)
    assert text.index(seek_pending % 4) < MASK_PUBLISHED.search(text).start(), "The mask was made first"
    if why:
        assert why in text, ("the seek's refusal does not say why", text[-3000:])
    assert state["prepared"] - state["asked"] < 3, ("A pause during the mask pass waited", state)
    ended = EPOCH_REFUSED if paused == "refused" else "runtime property " + EPOCH
    start = text.index("HSTREAM_PROCESS_PAUSE status=prepared generation=3")
    held = text[start:text.index(ended, start)]
    during_a_pause(run, held)
    assert game.rotation() == 5 and game.picture() != before, "The changed output's mask was not saved"
    assert not game.pending() and game.corners() is None, (
        "the corners of the output the run left stayed", game.pending(), game.corners())
    assert game.retired() is True, "The retired corners are not marked as the NVIDIA run marks them"
    assert game.saved()["stitching"]["post_stitch_rotate_degrees"] == own, "A live rotation was saved"
    assert not DROPPED.search(text), said(log, "HSTREAM_AMD_ROTATION ")
    checked, waited = run.admission(log, 5, "a1")
    if checked is not None:
        assert checked + waited < 2000, ("The epoch's answer took", checked, waited)
        # The run was playing: the mask's reader held the output's mask, and no frame had a mask to read.
        assert waited < 200, ("An epoch asked of a playing run waited", waited)
    return dict(frames=frames(log), checked_ms=checked, waited_ms=waited,
                pause_s=round(state["prepared"] - state["asked"], 3), owned=run.owned,
                state=dict(before=saved_before, after=calibration_state(game.saved())))


def refused(run):
    """An epoch the game does not back, one that is not the last of its command, and one whose command cannot
    be applied. The launcher refuses each and changes nothing. The application sets the epoch its command
    names: one that is not the last of its command turns the output with its command, the command that
    cannot be applied applies nothing, and an epoch the game does not back is not sent to it."""
    game, answers = run.game, run.answers
    run.write_corners()
    before, rotation = game.picture(), game.rotation()
    desk, state = run.desk(), {}
    batch, batch_words = answers["epoch_in_batch"]

    def superseded(_):
        state["old"], _ = desk.authorize(7, "b1")
        state["new"], _ = desk.authorize(8, "b2")
        return "@set-properties " + EPOCH + state["old"]

    def rolled_back(line):
        assert answers["stale_epoch"] in line, line
        assert desk.ask("rollback b2") == "rolled-back b2 restored=b1"
        assert desk.ask("rollback b1") == "rolled-back b1 restored=none"
        return in_a_batch(line)

    def in_a_batch(_):
        # An angle no case behind this one begins with: the application's run is left on it.
        state["first"], _ = desk.authorize(27, "b3")
        return "@set-properties %s%s;hmstitcher0 exposure=0.2" % (EPOCH, state["first"])

    def not_last(line):
        assert batch_words in line, line
        assert desk.ask("rollback b3") == "rolled-back b3 restored=none"
        return unapplied(line)

    def taken_with_its_command(_):
        desk.ask("commit b3")
        return None

    def unapplied(_):
        # An epoch the game backs, behind an assignment that cannot be applied: the stitcher is not given it.
        state["unapplied"], authorized = desk.authorize(9, "b4")
        assert authorized, state
        return "@set-properties hmstitcher0 exposure=much;%s%s" % (EPOCH, state["unapplied"])

    def forgotten(line):
        assert line.startswith(answers["failed_batch"]), line
        assert desk.ask("rollback b4") == "rolled-back b4 restored=none"
        # A run that still held the epoch would refuse a seek, as it does while a rotation is pending.
        return "@seek 0 7"

    steps = [("HSTREAM_AMD_FRAME sequence=10 ", superseded if answers["stale_epoch"] else in_a_batch)]
    if answers["stale_epoch"]:
        steps.append((line_starting(EPOCH_REFUSED), rolled_back))
    if batch == "refused":
        steps.append((line_starting(EPOCH_REFUSED), not_last))
    else:
        steps += [(run.acknowledged(state, "first"), taken_with_its_command),
                  (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 27, unapplied)]
    steps += [
        (line_starting("runtime command failed: "), forgotten),
        ("HSTREAM_SEEK status=ok generation=7 ", None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "a refused rotation")
    finally:
        desk.close()
    text = "".join(log)
    assert not game.pending(), game.saved()["rink"]
    assert "runtime property hmstitcher0 exposure=much" not in text, "An unusable value was applied"
    assert "runtime property " + EPOCH + state["unapplied"] not in text, "An epoch of a refused command was taken"
    if batch == "refused":
        assert game.rotation() == rotation and game.picture() == before, game.saved()["rink"]
        assert game.corners() == yaml.safe_load(CORNERS), "A refused rotation did not leave the corners"
        assert MASK_MADE not in text and not said(log, "HSTREAM_AMD_ROTATION "), "A refused epoch did something"
        assert "runtime property hmstitcher0 exposure=0.2" not in text, "Part of a refused command was applied"
    else:
        # The command was applied whole: the exposure, and the turn, which retired the corners.
        assert "runtime property hmstitcher0 exposure=0.2" in text, "The command's other assignment was not applied"
        assert game.rotation() == 27 and game.picture() != before and masks_made(log) == 1, game.saved()["rink"]
        assert game.corners() is None, game.corners()
    return dict(frames=frames(log), batch=batch)


def superseded(run):
    """A second rotation asked for while the first one's mask is on its way: the run ends on the second."""
    game = run.game
    before = game.picture()
    desk, state = run.desk(), {}

    def first(_):
        state["first"], _ = desk.authorize(7, "c1")
        return "@set-properties " + EPOCH + state["first"]

    def second(_):
        desk.ask("commit c1")
        # The desktop authorizes under the artifact lock, which a mask pass holds: this returns before the
        # first rotation's mask is published or after it, never during.
        state["second"], _ = desk.authorize(9, "c2")
        return "@set-properties " + EPOCH + state["second"]

    def both(_):
        desk.ask("commit c2")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", first),
        (run.acknowledged(state, "first"), second),
        (run.acknowledged(state, "second"), both),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 9, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "a superseded rotation")
    finally:
        desk.close()
    assert game.rotation() == 9 and game.picture() != before and not game.pending(), game.saved()["rink"]
    lost = DROPPED.search("".join(log))
    return dict(frames=frames(log), masks=masks_made(log), dropped=int(lost[1]) if lost else 0)


def stopped(run):
    """A Stop while the mask is being made. The launcher publishes the mask, plays none of the pairs behind
    it, counts them and ends in order. The application gives the stream's end five seconds, as on NVIDIA:
    where the mask outlasts them the run ends with an error, and the rotation is the desk's to take back or
    the next launch's to settle."""
    game, answers = run.game, run.answers
    archive = run.root / "stopped.mp4"
    rotation = game.rotation()
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], _ = desk.authorize(11, "d1")
        return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

    def stop(_):
        desk.ask("commit d1")
        state["asked"] = time.monotonic()
        return "q"

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), stop),
    ]
    try:
        result = run.talk(run.live("--options=video_out.output_video_path=" + str(archive), sinks="ENCODE_FILE"),
                          steps)
        took = time.monotonic() - state["asked"]
        if answers["stop_in_mask"] == "finishes":
            log = run.played(result, steps, "a stop during a rotation")
            text = "".join(log)
            assert MASK_PUBLISHED.search(text) and game.rotation() == 11 and not game.pending(), game.saved()["rink"]
            # The run's end reaches the outputs ahead of the pairs that waited behind the mask. None of them
            # is played, the archive ends at the last frame of the output the run was on, and they are counted.
            assert "HSTREAM_AMD_FRAME " not in text[MASK_PUBLISHED.search(text).start():], \
                "A pair behind the mask was played"
            lost = DROPPED.search(text)
            assert lost and int(lost[1]) > 0, "The pairs behind the mask were not counted"
            complete = COMPLETE.search(text)
            assert complete and int(complete[1]) >= 10 and int(complete[1]) == frames(log), text[-3000:]
            # The desktop ends a run that has not stopped after thirty seconds.
            assert took < 25, ("The stop took", took)
            read = run.reads.archive(archive)
            assert read["frames"] == int(complete[1]), (read["frames"], complete[1])
            return dict(frames=int(complete[1]), dropped=int(lost[1]), stop_s=round(took, 1))
        code, log, taken = result
        text = "".join(log)
        assert taken == len(steps), ("a stop during a rotation", "stopped at step", taken, text[-5000:])
        # The application's own deadlines: five seconds for the stream's end, and its watchdog behind them.
        assert took < 20, ("The stop took", took)
        if MASK_PUBLISHED.search(text) and code == 0:
            # A mask that was made within the five seconds: the run ended in order on the turned output.
            assert game.rotation() == 11 and not game.pending(), game.saved()["rink"]
            return dict(status=code, stop_s=round(took, 1), mask="in time")
        assert code != 0 and not COMPLETE.search(text), ("the status of a run stopped in its mask", code, text[-3000:])
        # The rotation the run did not finish is the desk's to take back.
        if game.pending():
            assert desk.ask("rollback d1") == "rolled-back d1 restored=none"
        assert not game.pending(), game.saved()["rink"]
        assert game.rotation() in (rotation, 11), game.saved()["rink"]
        return dict(status=code, stop_s=round(took, 1), mask="cut")
    finally:
        desk.close()


def stitched(run):
    """Stitched playback turns its picture, and makes no mask: nothing is bound to its output."""
    game = run.game
    before, rotation = game.picture(), game.rotation()
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], authorized = desk.authorize(13, "e1")
        assert authorized
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit e1")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        (after_frames(10), "q"),
    ]
    try:
        code, log, taken = run.talk(run.live("--stitching-calibration-only"), steps)
        text = "".join(log)
        assert taken == len(steps) and code == 0, (taken, code, text[-5000:])
        # A mask made here would be a rotation's, which the stitcher does not announce: its own line would
        # say it. The launch's own records are another matter and are left alone.
        assert MASK_MADE not in text, "Stitched playback made a mask"
        assert "HSTREAM_CALIBRATION stage=rink-mask" not in text, "Stitched playback announced a mask"
        assert game.rotation() == rotation and game.picture() == before, "Stitched playback replaced the mask"
        # The authorization is the desktop's to take back when the run has ended.
        assert game.pending(), "The authorization was retired without a mask"
        assert desk.ask("rollback e1") == "rolled-back e1 restored=none"
    finally:
        desk.close()
    assert not game.pending(), game.pending()
    return dict(frames=frames(log))


def unchanged(run):
    """The rotation the game already has needs no authorization, and makes nothing."""
    game = run.game
    before, settings = game.picture(), game.saved()
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], authorized = desk.authorize("%g" % game.rotation(), "f1")
        assert not authorized, state
        return "@set-properties " + EPOCH + state["epoch"]

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "the same rotation")
    finally:
        desk.close()
    assert "HSTREAM_CALIBRATION " not in "".join(log), "The same rotation made a mask"
    assert MASK_MADE not in "".join(log), "The same rotation made a mask"
    assert game.picture() == before and game.saved() == settings, "The same rotation changed the game"
    return dict(frames=frames(log))


def abandoned(run):
    """A desktop that ended in the middle of a rotation: the next launch puts the corners back."""
    game = run.game
    run.write_corners()
    rotation = game.rotation()
    desk = run.desk()
    desk.authorize(15, "g1")
    desk.ask("commit g1")
    desk.close(kill=True)
    assert game.pending() and game.corners() is None, (game.pending(), game.corners())
    log = run.launch(run.live(seconds=1))
    assert "HSTREAM_CALIBRATION " not in log, log[-4000:]
    run.on_shared_graph(log, "a launch behind an abandoned rotation")
    assert not game.pending() and game.corners() == yaml.safe_load(CORNERS), (
        "the abandoned rotation was not settled", game.pending(), game.corners())
    assert game.rotation() == rotation
    return dict(frames=len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M)))


def rink_layer(run):
    """The preview's Rink layer takes the changed output's mask."""
    game = run.game
    preview = dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
    desk, state = run.desk(), {"loaded": 0, "applied": False}
    loaded = "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask="

    def tinted(line):
        if line.startswith(loaded) and line.rstrip().endswith("status=loaded"):
            state["loaded"] += 1
        if line.startswith("HSTREAM_PREVIEW_OVERLAYS status=applied generation=2 players=0 play=0 rink=1"):
            state["applied"] = True
        return state["applied"] and state["loaded"] == 1

    def turn(_):
        state["epoch"], _ = desk.authorize(17, "h1")
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit h1")
        return None

    def tinted_again(line):
        if line.startswith(loaded) and line.rstrip().endswith("status=loaded"):
            state["loaded"] += 1
        return state["loaded"] == 2

    steps = [
        (PREVIEW_READY, "@set-preview-overlays 2 0 0 1"),
        (tinted, turn),
        (run.acknowledged(state, "epoch"), committed),
        (mask_published, None),
        (tinted_again, None),
        (after_frames(5), "q"),
    ]
    try:
        log = run.played(
            run.talk(run.live("--ui-preview-windows=program:1001,stitched:1002", "--ui-preview-active=program",
                              "--options=pipeline.hmaudio.enable=0", sinks="RENDER"), steps, env=preview),
            steps, "the Rink layer across a rotation")
    finally:
        desk.close()
    assert game.rotation() == 17 and not game.pending(), game.saved()["rink"]
    assert "status=validation-failed" not in "".join(log), "".join(log)[-3000:]
    return dict(frames=frames(log), masks_on_device=state["loaded"])


def recorded(run):
    """A recording keeps each output's geometry, and every frame under the one it was stitched as."""
    game = run.game
    recordings, name = run.root / "recordings", "live-rotation"
    settings = "--options=pipeline.ds-playtracker.private-properties."
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], _ = desk.authorize(19, "i1")
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit i1")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        (mask_published, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(
            run.talk(run.live(settings + "telemetry-db-dir=" + str(recordings),
                              settings + "telemetry-game-id=" + name), steps),
            steps, "a recorded rotation")
    finally:
        desk.close()
    assert game.rotation() == 19 and not game.pending(), game.saved()["rink"]
    read = run.reads.recording(recordings / (name + "_telemetry-1.db"))
    runs, geometries, order = read["runs"], read["geometries"], read["order"]
    assert len(runs) == 1 and runs[0][0] == 1, runs
    assert len(geometries) == 2, ("the recording's geometries", [row[:2] for row in geometries])
    (first, launch_revision, launch_mask), (second, turned_revision, turned_mask) = geometries
    assert launch_revision.endswith("\n:") and "\npost-stitch-rotate-degrees:19\n" in turned_revision, geometries
    assert turned_revision.endswith("\n:i1") and launch_mask != turned_mask, geometries
    # Frames come under the launch's geometry and then under the turned one, with none back.
    assert order == sorted(order) and set(order) == {first, second}, order
    assert order.count(first) >= 10 and order.count(second) >= 10, (order.count(first), order.count(second))
    assert len(order) == runs[0][2] == frames(log), (len(order), runs, frames(log))
    return dict(frames=frames(log), before=order.count(first), after=order.count(second))


def seek_camera(run):
    """A seek takes a recording's camera where the recording is of the output its program holds it to: the
    launcher the output the run is on then, the application the launch's own."""
    game, answers = run.game, run.answers
    name = game.directory.name
    recordings = run.root / "seek-recordings"
    settings = "--options=pipeline.ds-playtracker.private-properties."
    # A recording names its detector's file once where that file is not the structural file's own: a seek
    # reads the person roles from it, and refuses a recording that names it twice.
    detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
    run.launch(run.live(detector, settings + "telemetry-db-dir=" + str(recordings),
                        settings + "telemetry-game-id=" + name, seconds=2))
    recorded_run = recordings / (name + "_telemetry-1.db")
    assert recorded_run.is_file(), "the launch recorded nothing"
    published = game.directory / (name + "_telemetry-1.db")
    took = "HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=" % published
    passed = "HSTREAM_SEEK_TRACKER skipped=%s reason=it was recorded from another stitched output" % published
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], _ = desk.authorize(21, "j1")
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit j1")
        return None

    steps = [
        # Half a second into the recording, on the output it was recorded from: its camera is taken.
        ("HSTREAM_AMD_FRAME sequence=10 ", "@seek 500000000 1"),
        (took, None),
        ("HSTREAM_SEEK status=ok generation=1 ", None),
        (after_frames(10), turn),
        (run.acknowledged(state, "epoch"), committed),
        (mask_published, None),
        # The same place once the output is turned.
        ("HSTREAM_AMD_FRAME ", "@seek 500000000 2"),
    ]
    if answers["seek_after"] == "passed":
        steps += [(passed, None), ("HSTREAM_SEEK_TRACKER source=last-position", None)]
    else:
        steps.append((took, None))
    steps += [("HSTREAM_SEEK status=ok generation=2 ", None), (after_frames(5), "q")]
    try:
        published.write_bytes(recorded_run.read_bytes())
        log = run.played(run.talk(run.live(detector), steps), steps, "a seek across a rotation")
    finally:
        published.unlink(missing_ok=True)
        desk.close()
    assert game.rotation() == 21 and not game.pending(), game.saved()["rink"]
    if answers["seek_after"] == "taken":
        assert passed not in "".join(log), "The recording was passed over for the output the run is on"
    return dict(frames=frames(log), after=answers["seek_after"])


def started_with(argument):
    """The process this invocation started with `argument`, and the processes that one started. A process's
    children are found by the parent each process names, the field behind the command's name in
    `/proc/PID/stat`, in one reading of every process: a kernel can be built without the file that lists a
    task's children, as the Jetson's is, and these cases' twin runs there."""
    children = {}
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            # The command's name stands in brackets and may hold blanks and brackets: the fields behind its
            # last closing bracket are the state and the parent.
            fields = (entry / "stat").read_text().rpartition(") ")[2].split()
            children.setdefault(int(fields[1]), []).append(int(entry.name))
        except (OSError, ValueError, IndexError):  # A process that has ended.
            pass

    def arguments(pid):
        try:
            return Path("/proc/%d/cmdline" % pid).read_bytes().split(b"\0")
        except OSError:
            return []

    runs = [pid for pid in children.get(os.getpid(), []) if argument.encode() in arguments(pid)]
    assert len(runs) == 1, ("Not one run was started with " + argument, runs)
    family = list(runs)
    for pid in family:
        family += children.get(pid, [])
    return family


def listed(game):
    """Every file of a game's saved state: its size, its time and, for all but the largest, its bytes."""
    found = {}
    for path in sorted(game.state.rglob("*")):
        if path.is_file() and not path.is_symlink():
            status = path.stat()
            found[str(path.relative_to(game.state))] = (
                status.st_size, status.st_mtime_ns,
                hashlib.sha256(path.read_bytes()).hexdigest() if status.st_size <= 32 << 20 else None)
    return found


def changed(before, after):
    """The files of two listings that were made, removed or written between them."""
    return {name for name in set(before) | set(after) if before.get(name) != after.get(name)}


def replayed(run):
    """A rotation in a run that replays a recording. The recording's detections and tracks are of the output it
    was recorded from, so neither program plays another output over them. The launcher refuses the epoch by
    name and plays on. The application sets the epoch its command names; the watch at its stitcher gives the
    stitcher back the epoch it had before that set returns, so that no mask is begun, and ends the run by
    name. The desk takes its authorization back as the desktop does, at the refusal or when its run has ended,
    and the game is then as it was: its settings, its mask, and every file of its saved state but those a
    run that only plays writes. One key of the settings is the desk's own to take out with an authorization:
    the mark of corners an earlier rotation retired, where the game still has it."""
    game, answers = run.game, run.answers
    name, what = game.directory.name, "a rotation under a replay"
    recordings = run.root / "replayed-recordings"
    settings = "--options=pipeline.ds-playtracker.private-properties."
    # One detector's file for the recording and for its replay, named as `seek_camera` names it.
    detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
    before = listed(game)
    run.launch(run.live(detector, settings + "telemetry-db-dir=" + str(recordings),
                        settings + "telemetry-game-id=" + name, seconds=4))
    recorded_run = recordings / (name + "_telemetry-1.db")
    assert recorded_run.is_file(), "the launch recorded nothing"
    ids = run.reads.recording(recorded_run)["ids"]
    assert len(ids) == 1, ("the recording's runs", ids)
    # What a run that only plays writes in the game's saved state, and the game as the replay finds it.
    played = listed(game)
    plays = changed(before, played)

    def settings():
        document = game.saved()
        document["rink"].pop(RETIRED, None)
        return document

    saved, picture, angle = settings(), game.picture(), 23
    assert game.rotation() != angle and not game.pending(), saved["rink"]
    published = game.directory / (name + "_telemetry-1.db")
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], authorized = desk.authorize(angle, "r1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["epoch"]

    def refused_by_name(line):
        assert TURNED_UNDER_A_REPLAY in line, line
        assert desk.ask("rollback r1") == "rolled-back r1 restored=none"
        return None

    def committed(_):
        desk.ask("commit r1")
        return None

    steps = [("HSTREAM_AMD_FRAME sequence=10 ", turn)]
    if answers["replay_turn"] == "refuses":
        steps += [(line_starting(EPOCH_REFUSED), refused_by_name), (after_frames(10), "q")]
    else:
        steps.append((run.acknowledged(state, "epoch"), committed))
    try:
        published.write_bytes(recorded_run.read_bytes())
        result = run.talk(
            run.live(detector, "--require-telemetry-replay", "--options=telemetry.reuse.mode=tracks",
                     "--options=telemetry.reuse.database=" + published.name,
                     "--options=telemetry.reuse.run_id=" + ids[0], seconds=3), steps)
        if answers["replay_turn"] == "refuses":
            log = run.played(result, steps, what)
        else:
            code, log, taken = result
            assert taken == len(steps), (what, "stopped at step", taken, "".join(log)[-5000:])
        text = "".join(log)
        # No mask is begun for an output the run does not play, and none is published.
        begun = [line.rstrip("\n") for line in log
                 if "step=mask-readback" in line or line.startswith((MASK_MADE, "Field-mask publication"))]
        assert not begun, (what, "a mask was begun under a replay", begun)
        if answers["replay_turn"] == "ends":
            # The run ends by name, with no last record; the desktop then takes back the authorization it
            # still holds.
            assert code != 0 and TURNED_UNDER_A_REPLAY in text, (
                what, "the run did not end by name", code, text[-3000:])
            assert not COMPLETE.search(text), (what, "a run that ended by name said its last record")
            assert desk.ask("rollback r1") == "rolled-back r1 restored=none"
    finally:
        for left in game.directory.glob(published.name + "*"):
            left.unlink()
        desk.close()
    assert not said(log, "HSTREAM_AMD_ROTATION "), (what, said(log, "HSTREAM_AMD_ROTATION "))
    assert settings() == saved and game.picture() == picture and not game.pending(), (
        what, "the saved game is not as it was", game.saved()["rink"])
    written = changed(played, listed(game)) - {"config.yaml"}
    assert written <= plays, (what, "the game's saved state is not as it was", sorted(written - plays))
    found = dict(frames=frames(log), turn=answers["replay_turn"], plays=sorted(plays), written=sorted(written))
    if answers["replay_turn"] == "ends":
        found["status"] = code
    return found


def dropped(run):
    """Pairs the stitcher drops under a superseded publication are counted, and the archive holds the rest."""
    game = run.game
    archive = run.root / "dropped.mp4"
    desk, state = run.desk(), {}

    def first(_):
        state["first"], _ = desk.authorize(23, "k1")
        return run.mask_stands() + "@set-properties " + EPOCH + state["first"]

    def committed(_):
        desk.ask("commit k1")
        return None

    def superseded_in_the_pass(_):
        # The stitcher's worker has read the stitched frame back and begins the inference, under the
        # artifacts' lock, which the desktop's own authorization would wait for. A newer one written now has
        # the first mask's publication refused as superseded. Its epoch is sent at once: the run answers
        # while the worker still holds the artifacts, as the desktop needs it to.
        state["second"] = desk.ask("supersede 25 k2").split(" epoch=", 1)[1]
        state["asked"] = time.monotonic()
        return "@set-properties " + EPOCH + state["second"]

    def both(_):
        state["answered"] = time.monotonic()
        desk.ask("commit k2")
        return run.mask_may_end()

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", first),
        (run.acknowledged(state, "first"), committed),
        ("HSTREAM_TIMING scope=calibration step=mask-readback ", superseded_in_the_pass),
        (run.acknowledged(state, "second"), both),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 25, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(
            run.talk(run.live("--options=video_out.output_video_path=" + str(archive), sinks="ENCODE_FILE"), steps),
            steps, "a superseded publication")
    finally:
        desk.close()
    text = "".join(log)
    assert game.rotation() == 25 and not game.pending(), game.saved()["rink"]
    # The newer epoch was answered while the first mask was still being made, and within the three seconds
    # the desktop gives a command.
    answer, refusal = "runtime property " + EPOCH + state["second"] + "\n", "Field-mask publication superseded"
    assert refusal in text and text.index(answer) < text.index(refusal), "The newer epoch waited for the mask"
    assert state["answered"] - state["asked"] < 2, ("The newer epoch's answer took", state)
    lost = DROPPED.search(text)
    assert lost and int(lost[1]) > 0, "No pair was dropped under the superseded publication"
    pictures = counted(log, "a superseded publication")
    # The archive holds the frames that were stitched and decodes whole.
    read = run.reads.archive(archive)
    assert read["frames"] == pictures, ("the archive's pictures", read["frames"], pictures)
    # Each picture is shown at its own pair's time, so the dropped pairs' time is a gap between two pictures,
    # and the sound goes on through it: picture and sound stay together after the gap.
    frame, shown, lengths = read["frame"], read["shown"], read["lengths"]
    pairs = [int(re.search(r" time-ns=(\d+)", line)[1]) for line in said(log, "HSTREAM_AMD_FRAME ")]
    expected = [(pair - pairs[0]) / 1e9 for pair in pairs]
    assert len(shown) == len(expected) and all(abs(a - b) < 0.001 for a, b in zip(shown, expected)), (
        "A picture is not at its pair's time", shown, expected)

    def steps_of(times):
        return [round((b - a) / frame) for a, b in zip(times, times[1:])]

    assert sorted(set(steps_of(shown))) == [1, 1 + int(lost[1])], ("The dropped pairs left no gap", steps_of(shown))
    if read["audio"]:
        assert abs(lengths["audio"] - (expected[-1] + frame)) < 0.001, (
            "The sound does not end with the last picture", lengths, expected[-1] + frame)
    return dict(frames=pictures, dropped=int(lost[1]), lengths=lengths,
                gap_after_picture=steps_of(shown).index(1 + int(lost[1])),
                decode_times_have_the_gap=1 + int(lost[1]) in steps_of(read["decoded"]),
                answer_s=round(state["answered"] - state["asked"], 3))


def dropped_then_sought(run):
    """A seek after dropped pairs: the pairs dropped before it are still counted at the run's end."""
    game = run.game
    desk, state = run.desk(), {}

    def first(_):
        state["first"], _ = desk.authorize(1, "t1")
        return run.mask_stands() + "@set-properties " + EPOCH + state["first"]

    def committed(_):
        desk.ask("commit t1")
        return None

    def superseded_in_the_pass(_):
        state["second"] = desk.ask("supersede 3 t2").split(" epoch=", 1)[1]
        return "@set-properties " + EPOCH + state["second"]

    def both(_):
        desk.ask("commit t2")
        return run.mask_may_end()

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", first),
        (run.acknowledged(state, "first"), committed),
        ("HSTREAM_TIMING scope=calibration step=mask-readback ", superseded_in_the_pass),
        (run.acknowledged(state, "second"), both),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 3, "@seek 0 9"),
        ("HSTREAM_SEEK status=ok generation=9 ", None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "a seek after dropped pairs")
    finally:
        desk.close()
    text = "".join(log)
    assert game.rotation() == 3 and not game.pending(), game.saved()["rink"]
    assert "Field-mask publication superseded" in text, "The first publication was not superseded"
    lost = DROPPED.search(text)
    assert lost and int(lost[1]) > 0, "The pairs dropped before the seek were not counted at the end"
    return dict(frames=counted(log, "a seek after dropped pairs"), dropped=int(lost[1]))


def same_then_other(run, wait, first, second, name):
    game = run.game
    desk, state = run.desk(), {}

    def turn(_):
        state["first"], authorized = desk.authorize(first, name + "1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["first"]

    def committed(_):
        desk.ask("commit %s1" % name)
        return None

    def same(_):
        # The desktop's own call for the angle the completed output has. Its authorization comes back empty,
        # and the desktop then sends the epoch without one.
        state["same"], authorized = desk.authorize(first, name + "2")
        assert not authorized, state
        return "@set-properties " + EPOCH + state["same"]

    def other(_):
        # The desktop authorizes the next change as soon as that command is answered, which is before a frame
        # of the unnamed epoch has reached the mask's reader.
        state["other"], authorized = desk.authorize(second, name + "3")
        assert authorized, state
        time.sleep(wait)
        return "@set-properties " + EPOCH + state["other"]

    def other_committed(_):
        desk.ask("commit %s3" % name)
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "first"), committed),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == first, None),
        (after_frames(10), same),
        (run.acknowledged(state, "same"), other),
        (run.acknowledged(state, "other"), other_committed),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == second, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(), steps), steps, "the same rotation and then another")
    finally:
        desk.close()
    assert game.rotation() == second and not game.pending(), game.saved()["rink"]
    assert masks_made(log) == 2, ("the masks made", said(log, MASK_MADE))
    if run.answers["admitted"]:
        unnamed = said(log, "HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=none " % first)
        assert len(unnamed) == 1, unnamed
    return dict(frames=frames(log), masks=masks_made(log))


def same_again(run):
    """The control set to the angle the output has, and to another at once: the run plays on."""
    return same_then_other(run, 0.0, 4, 6, "n")


def same_again_later(run):
    """The same, with the next epoch a moment after its authorization: frames without an authorization reach
    the mask's reader while that authorization is pending."""
    return same_then_other(run, 0.4, 8, 10, "o")


def at_start(run):
    """A rotation asked for as the run starts. The desktop writes its authorization into the game when its
    control is turned and sends the epoch behind it, and asks only that the run's process is there. The run
    turns: at once and a moment later, and with the queue a stitched archive puts between the stitcher and
    the mask's reader. The launcher holds an epoch back until the run's first frame has its mask: with that
    frame's load made slow the epoch waits for it, and is refused by name where the wait runs out or the run
    is aborted meanwhile."""
    game, answers = run.game, run.answers
    program, panorama = run.root / "start-program.mp4", run.root / "start-stitched.mp4"
    archives = ("--options=video_out.output_video_path=" + str(program),
                "--options=pipeline.sink5.output-file=" + str(panorama),
                "--options=pipeline.sink5.interpolation-method=default")
    # Where the run's process is there: the launcher's record that its models are ready, or the first line
    # of a program that says none.
    ready = answers["ready"] or (lambda line: True)

    def started(degrees, name, wait, *extra, sinks="FAKE", slow_ms=0):
        # Each launch here follows a rotation during Play: a program that makes the mask again for a stale
        # record makes it ahead of the launch that is turned as it starts, not in it.
        run.settle()
        desk, state = run.desk(), {}

        def turn(_):
            state["epoch"], authorized = desk.authorize(degrees, name)
            assert authorized, state
            time.sleep(wait)
            state["sent"] = time.monotonic()
            return "@set-properties " + EPOCH + state["epoch"]

        def committed(_):
            state["answered"] = time.monotonic() - state["sent"]
            desk.ask("commit " + name)
            return None

        steps = [
            (ready, turn),
            (run.acknowledged(state, "epoch"), committed),
            (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == degrees, None),
            (after_frames(10), "q"),
        ]
        # The stitching library's own test delay: each read of the saved mask holds its locks that long.
        slowed = dict(HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms)) if slow_ms else None
        try:
            log = run.played(run.talk(run.live(*extra, sinks=sinks), steps, env=slowed), steps,
                             "a rotation at the start of a run (%s)" % name)
        finally:
            desk.close()
        assert game.rotation() == degrees and not game.pending(), (name, game.saved()["rink"])
        assert masks_made(log) == 1 and not DROPPED.search("".join(log)), (
            name, said(log, MASK_MADE), said(log, "HSTREAM_AMD_ROTATION "))
        checked, waited = run.admission(log, degrees, name)
        return log, round(state["answered"], 3), checked, waited

    times = {}
    # The epoch right behind its authorization, as the desktop sends it, and a moment after it.
    for name, degrees, wait in (("u1", 3, 0.0), ("u2", 9, 0.3)):
        _, answered, checked, waited = started(degrees, name, wait)
        assert answered < 3 or not answers["ready"], (
            "The desktop gives a command three seconds", name, answered, checked, waited)
        times[name] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)
    # With both archives: the frame leaves the stitcher into a queue, and the worker goes on.
    log, answered, checked, waited = started(17, "u3", 0.1, *archives, sinks="ENCODE_FILE,ENCODE_STITCHED_FILE")
    assert answered < 3 or not answers["ready"], (
        "The desktop gives a command three seconds", "u3", answered, checked, waited)
    pictures = counted(log, "a rotation at the start of a run with both archives")
    for archive in (program, panorama):
        read = run.reads.archive(archive)
        assert read["frames"] == pictures, ("the archive's pictures", archive.name, read["frames"], pictures)
    times["u3"] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)
    if not answers["start_gate"]:
        return times
    # The run's first frame held inside the stitcher and at the reader for a second and a half each, with the
    # epoch sent 0.3 s after `ready`: the stitcher is given the epoch once that frame has its mask, and not
    # while the frame is inside the stitcher or on its way.
    slow_ms = 1500
    _, answered, checked, waited = started(7, "u4", 0.3, slow_ms=slow_ms)
    assert waited >= slow_ms, ("The epoch did not wait for the run's first frame to read its mask", waited)
    times["u4"] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)

    def refused_waiting(name, degrees, words, slow_ms, mark, abort_after=None):
        """An epoch sent 0.3 s after `ready` into a run whose first frame is `slow_ms` in the stitcher and as
        long at the mask's reader. The epoch is refused with `words` while it waits, the stitcher is given
        nothing, and the desktop takes its authorization back. `mark` is an option of the launch's own, by
        which the run is found where it is to be aborted, `abort_after` seconds on."""
        before, rotation = game.picture(), game.rotation()
        desk, state = run.desk(), {}

        def turn(_):
            state["epoch"], authorized = desk.authorize(degrees, name)
            assert authorized, state
            time.sleep(0.3)
            if abort_after:
                state["abort"] = threading.Timer(
                    abort_after, lambda: os.kill(started_with(mark)[0], signal.SIGTERM))
                state["abort"].start()
            return "@set-properties " + EPOCH + state["epoch"]

        def taken_back(line):
            assert words in line, line
            assert desk.ask("rollback " + name) == "rolled-back %s restored=none" % name
            return None

        steps = [
            (ready, turn),
            (line_starting(EPOCH_REFUSED), taken_back),
        ] + ([] if abort_after else [(after_frames(10), "q")])
        try:
            code, log, taken = run.talk(
                run.live(mark), steps, env=dict(HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms)))
        finally:
            if "abort" in state:
                state["abort"].join()
            desk.close()
        text = "".join(log)
        assert taken == len(steps), (name, "stopped at step", taken, text[-5000:])
        assert code == (143 if abort_after else 0), (name, code, text[-5000:])
        run.on_shared_graph(text, name)
        assert game.rotation() == rotation and game.picture() == before and not game.pending(), (
            name, game.saved()["rink"])
        assert not masks_made(log) and not said(log, "HSTREAM_AMD_ROTATION "), (
            name, "A refused epoch did something", said(log, MASK_MADE), said(log, "HSTREAM_AMD_ROTATION "))
        assert "runtime property " + EPOCH not in text, (name, "A refused epoch was acknowledged")
        return frames(log)

    # The wait has the run's deadline for an operation. With that at two seconds and the first load at four,
    # the epoch is refused by name when the deadline has run out, and the run plays on.
    times["u5"] = dict(frames=refused_waiting(
        "u5", 11, "the frames before it did not reach the rink mask's reader in time", 4000,
        "--options=runtime.amd.operation_timeout_ms=2000"))
    # A run that is aborted while the epoch waits: the epoch is refused, and neither set nor acknowledged
    # ahead of the run's end. The first load is three seconds here, and the signal comes 4.5 s after `ready`,
    # between the frame's leaving the stitcher and its mask.
    times["u6"] = dict(frames=refused_waiting(
        "u6", 13, "the Program graph has stopped", 3000,
        "--options=runtime.amd.operation_timeout_ms=30002", abort_after=4.2))
    return times


def end_deadline(run):
    """A Stop behind a mask waits for the mask without a deadline, and for the rest of the run within one: the
    launcher's own."""
    assert run.role not in NOT_PLAYED or "end_deadline" not in NOT_PLAYED[run.role], (
        "not played by this program: " + NOT_PLAYED[run.role]["end_deadline"])
    game = run.game
    limit_ms = 3000
    short = "--options=runtime.amd.operation_timeout_ms=%d" % limit_ms
    ending = "HSTREAM_AMD_ROTATION status=ending"

    def stand_still():
        # The run's processes stopped for longer than the deadline: a wait that counts is late after it.
        family = started_with(short)
        for pid in family:
            os.kill(pid, signal.SIGSTOP)
        time.sleep(limit_ms / 1000 + 1)
        for pid in family:
            os.kill(pid, signal.SIGCONT)

    def stopped_behind(degrees, name, during_mask):
        desk, state = run.desk(), {}

        def turn(_):
            state["epoch"], _ = desk.authorize(degrees, name)
            return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

        def committed(_):
            desk.ask("commit " + name)
            return None

        def stop(_):
            # The worker has read the stitched frame back, and the model's seconds are ahead of it.
            if during_mask:
                state["still"] = threading.Timer(0.5, stand_still)
                state["still"].start()
            return "q"

        def mask_made(_):
            if not during_mask:
                stand_still()
            return None

        steps = [
            ("HSTREAM_AMD_FRAME sequence=10 ", turn),
            (run.acknowledged(state, "epoch"), committed),
            ("HSTREAM_TIMING scope=calibration step=mask-readback ", stop),
            (ending, mask_made),
        ]
        try:
            code, log, taken = run.talk(run.live(short), steps)
        finally:
            if "still" in state:
                state["still"].join()
            desk.close()
        text = "".join(log)
        run.on_shared_graph(text, name)
        assert MASK_PUBLISHED.search(text), (name, text[-5000:])
        announced = run.announced_after_a_turn(log)
        assert not announced, (name, "A turned run printed a calibration's record", announced)
        assert game.rotation() == degrees and not game.pending(), game.saved()["rink"]
        return code, text, taken == len(steps)

    late = "Timed out draining streaming Program graph"
    # Stood still while the mask was being made: no deadline was counting, and the run ends as it should.
    code, text, told = stopped_behind(12, "p1", during_mask=True)
    assert late not in text, ("The wait for the mask had a deadline", text[-5000:])
    lost = DROPPED.search(text)
    assert code == 0 and lost and int(lost[1]) > 0, (code, text[-5000:])
    assert told and MASK_PUBLISHED.search(text).start() < text.index(ending), (
        "The mask's end was not said", text[-5000:])
    # Stood still once the changed output's first frame has left the stitcher: the drain is late. The stop
    # can land after the drain where that takes no time at all, and is then tried again.
    for attempt, degrees in enumerate((14, 16, 18)):
        code, text, told = stopped_behind(degrees, "p%d" % (attempt + 2), during_mask=False)
        assert told, ("The mask's end was not said", text[-5000:])
        if code != 0:
            assert late in text, text[-5000:]
            return dict(dropped=int(lost[1]), attempts=attempt + 1)
    raise AssertionError("A drain that stood still for longer than its deadline was not reported")


def archive_turned_twice(run):
    """With a stitched archive a queue stands between the stitcher and the mask's reader. A second rotation
    asked for as the first one's mask is published waits for the first one's frames."""
    game = run.game
    program, panorama = run.root / "twice-program.mp4", run.root / "twice-stitched.mp4"
    desk, state = run.desk(), {}

    def first(_):
        state["first"], _ = desk.authorize(20, "r1")
        return "@set-properties " + EPOCH + state["first"]

    def committed(_):
        desk.ask("commit r1")
        return None

    def second(_):
        # The desktop's authorization waits for the artifacts through the first mask, and lands here.
        state["second"], authorized = desk.authorize(22, "r2")
        assert authorized, state
        return "@set-properties " + EPOCH + state["second"]

    def both(_):
        desk.ask("commit r2")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", first),
        (run.acknowledged(state, "first"), committed),
        (mask_published, second),
        (run.acknowledged(state, "second"), both),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 22, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(
            run.talk(run.live("--options=video_out.output_video_path=" + str(program),
                              "--options=pipeline.sink5.output-file=" + str(panorama),
                              # The scaling filter the launcher's streaming runner's own structural file names.
                              "--options=pipeline.sink5.interpolation-method=default",
                              sinks="ENCODE_FILE,ENCODE_STITCHED_FILE"), steps),
            steps, "two rotations with a stitched archive")
    finally:
        desk.close()
    text = "".join(log)
    assert game.rotation() == 22 and not game.pending(), game.saved()["rink"]
    assert masks_made(log) == 2, ("the masks made", said(log, MASK_MADE))
    pictures = counted(log, "two rotations with a stitched archive")
    for archive in (program, panorama):
        read = run.reads.archive(archive)
        assert read["frames"] == pictures, ("the archive's pictures", archive.name, read["frames"], pictures)
    lost = DROPPED.search(text)
    return dict(frames=pictures, dropped=int(lost[1]) if lost else 0)


def captured(run, paused, to, name, picture):
    """A capture of the preview during a rotation's mask, in a run that plays or in one that is paused."""
    game = run.game
    preview = dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
    desk, state = run.desk(), {}
    answer = "runtime preview frame channel=program path=%s width=" % picture
    prepared_pause = "HSTREAM_PROCESS_PAUSE status=prepared generation=7"

    def turn(_):
        state["epoch"], authorized = desk.authorize("%g" % to, name)
        assert authorized, state
        return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit " + name)
        return None

    def capture(_):
        if paused:
            # Long enough for a frame of the changed output to reach an output, were a paused one to take it.
            time.sleep(1.5)
        state["asked"] = time.monotonic()
        return "@capture-preview-frame program %s" % picture

    def answered(line):
        assert paused or not line.startswith(MASK_MADE), "The capture waited for the mask"
        if line.startswith(answer):
            state["answered"] = time.monotonic() - state["asked"]
            return True
        return False

    def prepared(line):
        assert not line.startswith(MASK_MADE), "The pause waited for the mask"
        return line.startswith(prepared_pause)

    steps = [
        (PREVIEW_READY, None),
        (after_frames(10), turn),
        (run.acknowledged(state, "epoch"), committed),
    ]
    # The worker has read the stitched frame back, and the model's seconds are ahead of it.
    if paused:
        steps += [
            ("HSTREAM_TIMING scope=calibration step=mask-readback ", "@process-pause 7"),
            (prepared, run.mask_may_end()),
            # The mask is finished during the pause, and the changed output's first frame waits for the
            # outputs. Nothing the capture could wait for comes before the resume.
            (mask_published, capture),
            (answered, "@process-resume 7"),
            ("HSTREAM_PROCESS_PAUSE status=resumed generation=7", None),
        ]
    else:
        steps += [("HSTREAM_TIMING scope=calibration step=mask-readback ", capture),
                  (answered, run.mask_may_end())]
    steps += [
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
        (after_frames(5), "q"),
    ]
    try:
        log = run.played(
            run.talk(run.live("--ui-preview-windows=program:1001,stitched:1002", "--ui-preview-active=program",
                              "--options=pipeline.hmaudio.enable=0", sinks="RENDER"), steps, env=preview,
                     limit=240, quiet=60),
            steps, "a capture during a rotation's mask")
    finally:
        desk.close()
    text = "".join(log)
    assert game.rotation() == to and not game.pending(), game.saved()["rink"]
    if paused:
        assert state["answered"] < 5, ("A capture asked of a paused run waited", state["answered"])
        during_a_pause(run, text[text.index(prepared_pause):text.index(answer)])
    else:
        assert text.index(answer) < text.index(MASK_MADE), "The capture was answered after the mask"
    assert picture.is_file() and picture.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "The capture wrote no picture"
    assert "Timed out waiting for the Program outputs before a capture" not in text, text[-3000:]
    return dict(frames=frames(log), answered_s=round(state["answered"], 3))


def captured_in_mask(run):
    """A capture of the preview asked for while a rotation's mask is being made is answered with the picture
    the window shows, while the mask is still being made."""
    return captured(run, False, 19, "y1", run.root / "captured-in-mask.png")


def captured_when_paused(run):
    """A capture of the preview asked of a paused run whose rotation's mask was finished during the pause is
    answered with the picture the window shows: the changed output's first frame waits for the resume, and
    the capture does not wait for it."""
    return captured(run, True, 21, "x1", run.root / "captured-when-paused.png")


def automatic_mask(run):
    """A mask of the first frame the stitcher comes to, not of a selected time: the changed output's mask is
    made from the frame being stitched, and the game keeps no frame for it."""
    game = run.game
    auto = "--options=stitching.rink_mask_frame_time=auto"

    def selection():
        return (game.saved()["rink"].get("mask_frame") or {}).get("selection", "auto")

    # The saved mask is of a selected time. This launch makes the automatic one first.
    run.launch(run.live(auto, seconds=1))
    assert selection() == "auto", selection()
    before, rotation = game.picture(), game.rotation()
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], authorized = desk.authorize(rotation + 3, "s1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit s1")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        (mask_published, None),
        (after_frames(10), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(auto), steps), steps, "a rotation of an automatic mask")
    finally:
        desk.close()
    assert game.rotation() == rotation + 3 and game.picture() != before and not game.pending(), game.saved()["rink"]
    assert selection() == "auto", game.saved()["rink"].get("mask_frame")
    assert "step=mask-reload " not in "".join(log), "An automatic mask was made from a kept frame"
    # The cases behind this one launch with a mask of a selected time again: that launch makes it.
    run.launch(run.live(seconds=1))
    assert selection() != "auto", selection()
    return dict(frames=frames(log))


# ---- A game whose settings, or whose line, turn its stitched output ----

def settled(game):
    """The saved game as far as a launch that calibrates nothing leaves it: its settings and its mask, or
    none where the game has no mask."""
    return game.config.read_bytes(), game.mask.read_bytes() if game.mask.is_file() else None


def left_as_it_was(run, before, changed):
    """The saved game behind a launch that makes nothing of it: its mask, and its settings to the byte. A
    program that reserves a completed calibration before its stitched playback, as the launcher does, writes
    the game's settings again there: no setting differs then but the one its reservation binds, where the
    game did not hold it yet. `changed` is the sentence that says the game is not as it was."""
    game = run.game
    config, mask = before
    now = settled(game)
    assert now[1] == mask, changed
    if now[0] != config:
        assert run.answers["refused_first"]["reserved"], changed
        from AmdSavedRotationTest import leaves
        was, has = leaves(yaml.safe_load(config)), leaves(game.saved())
        differ = sorted(key for key in set(was) | set(has) if was.get(key) != has.get(key))
        assert set(differ) <= {"stitching.auto_input_lens_frozen"}, (changed, differ)


def another_angle(game, *taken):
    """A whole angle that is neither the saved mask's, nor the game's own, nor one of `taken`."""
    saved = game.saved()
    used = {game.rotation(), float(saved["stitching"].get("post_stitch_rotate_degrees") or 0),
            float(saved["stitching"].get("generated_field_mask_post_stitch_rotate_degrees") or 0), *taken}
    return next(angle for angle in (4, 6, 8, 10, 12, 14) if angle not in used)


def no_frames(log, what):
    assert "HSTREAM_AMD_FRAME " not in log and "HSTREAM_AMD_COMPLETE " not in log, (what, "played", log[-3000:])


def calibration_state(saved):
    """The state of the saved calibration in a game's settings (`hstream_ui.stitching_calibration`), or an
    empty map where the game saves none."""
    return dict((saved.get("hstream_ui") or {}).get("stitching_calibration") or {})


def calibrated_nothing(run, log, what):
    assert "HSTREAM_CALIBRATION " not in log and len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M)) > 0, (
        what, log[-4000:])
    run.on_shared_graph(log, what)


def turned_to(run, log, angle, what, alignment, was):
    """A launch at another rotation than the saved mask's made the mask again for its own output, with the
    alignment kept, and played: the mask's records and the restart's as the program says them; the saved
    output of the launch's angle with its record; the launch's angle not saved; the corners gone with the
    output they were chosen on."""
    game, answers = run.game, run.answers
    if answers["another"] == "sentence":
        assert LAUNCHER_TURNS % ("%g" % angle) in log, (what, log[-4000:])
    assert records(log, answers["restart"]) > 0, (what, "tracked nothing")
    assert "HSTREAM_CALIBRATION stage=rink-mask status=complete" in log, (what, "made no mask", log[-4000:])
    assert not re.search(r"^HSTREAM_CALIBRATION stage=(?!rink-mask|calibration|playback-restart)", log, re.M), (
        what, "ran a stage of the alignment", log[-4000:])
    now = game.saved()
    assert game.rotation() == angle, (what, now["rink"])
    assert now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, (what, now["stitching"])
    assert now["stitching"].get("post_stitch_rotate_degrees") == was["stitching"].get("post_stitch_rotate_degrees"), (
        what, "a launch's angle was saved")
    assert game.corners() is None, (what, "the corners stayed", game.corners())
    assert (game.state / "stitching_generation_id").read_bytes() == alignment, (what, "the launch replaced the maps")
    # The saved calibration's state is the game's: one saved under an owner stays complete under that owner,
    # and a game that saves none has none afterwards.
    kept, before = calibration_state(now), calibration_state(was)
    if run.owned:
        assert kept.get("invalidation_id") == before["invalidation_id"], (what, "the saved state's owner", kept)
        assert kept.get("status") == kept.get("rink_mask_status") == "complete", (what, "the saved state", kept)
    else:
        assert kept == before, (what, "a game without a saved state under an owner got one", before, kept)
    return dict(before=before, after=kept)


def stitched_says(run, log, what):
    """What a stitched playback that calibrates nothing says of a calibration: the launcher the records of a
    calibration's end and of the playback that follows, in their order and each once, as it says them for
    every stitched playback; the application nothing. Neither says a stage of a calibration."""
    said = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", log, re.M)
    assert said == (run.answers["restart"] if run.answers["stitched_restart"] else []), (
        what, "the stitched playback's records", said)


def saved_again(run):
    """Played again at the rotation its mask is of, the saved game calibrates nothing: by the option, and by
    its own settings where they are of that rotation."""
    game = run.game
    before = settled(game)
    named = run.launch(run.line("--stitch-rotate-degrees=%g" % game.rotation()))
    calibrated_nothing(run, named, "Play at the saved rotation")
    assert settled(game) == before, "Play at the saved rotation changed the saved game"
    own = game.saved()["stitching"].get("post_stitch_rotate_degrees") or 0
    if own == game.rotation():
        again = run.launch(run.line())
        calibrated_nothing(run, again, "a second Play")
        assert settled(game) == before, "A second Play changed the saved game"
    return dict(frames=len(re.findall(r"^HSTREAM_AMD_FRAME ", named, re.M)), by_its_settings=own == game.rotation())


def saved_another(run):
    """A launch at another rotation than the saved mask's drops that mask and the corners saved with it, makes
    the mask again for its own output with the alignment kept, and plays. The launch's angle is not saved,
    and the same line then calibrates nothing."""
    game = run.game
    run.write_corners()
    angle = another_angle(game)
    alignment, was, picture = (game.state / "stitching_generation_id").read_bytes(), game.saved(), game.picture()
    log = run.launch(run.line("--stitch-rotate-degrees=%g" % angle))
    state = turned_to(run, log, angle, "a launch at another rotation", alignment, was)
    assert game.picture() != picture, "The mask of another rotation is the old one"
    before = settled(game)
    again = run.launch(run.line("--stitch-rotate-degrees=%g" % angle))
    calibrated_nothing(run, again, "a second launch at the other rotation")
    assert settled(game) == before, "A second launch at the other rotation changed the saved game"
    return dict(angle=angle, owned=run.owned, state=state)


def refused_before_the_drop(run, extra, what, words, changed=(), reserved=False):
    """A launch at another rotation that is refused: its status and its words, no stage of a calibration begun
    or completed and no pair, and the saved output as it was: every byte of the settings, or every key but
    `changed`, and the mask. `reserved` says that the launcher refuses it behind its reservation, where it
    says the calibration's failure record with its refusal; no other refusal says a record."""
    game, first = run.game, run.answers["refused_first"]
    config, mask = settled(game)
    log = run.launch(run.line(*extra), succeeds=False)
    assert run.code == first["status"], (what, "the status", run.code, log[-3000:])
    for word in ([words] if isinstance(words, str) else words or []):
        assert word in log, (what, "the refusal's words", word, log[-3000:])
    if first["status"] == REFUSED_AT_START:
        assert NOT_YET in log, (what, "the start-up's refusal", log[-3000:])
    no_frames(log, what)
    said = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", log, re.M)
    failed = [("calibration", "failed")] if reserved and first["reserved"] else []
    assert said == failed, (what, "a refused launch's records of a calibration", said, log[-3000:])
    assert game.mask.is_file() and game.mask.read_bytes() == mask, (what, "a refused launch changed the mask")
    if game.config.read_bytes() != config:
        from AmdSavedRotationTest import leaves
        was, now = leaves(yaml.safe_load(config)), leaves(game.saved())
        differ = sorted(key for key in set(was) | set(now) if was.get(key) != now.get(key))
        assert differ and set(differ) <= set(changed), (what, "a refused launch changed the game", differ)
        game.config.write_bytes(config)
    return log


def saved_refused(run):
    """What a launch at another rotation is refused for before anything of the saved output is dropped: a
    recording it must replay, and byte limits of nought for the frame its mask's pass keeps. The launcher
    refuses the second behind its reservation, which has written the one setting it binds for a completed
    calibration; the application refuses both before the game is claimed."""
    game = run.game
    run.write_corners()
    angle = another_angle(game)
    turn = "--stitch-rotate-degrees=%g" % angle
    first = run.answers["refused_first"]
    refused_before_the_drop(run, (turn, "--require-telemetry-replay"), "a replay at another rotation", first["replay"])
    refused_before_the_drop(run, (turn, "--options=stitching.rink_mask_input.max_raw_bytes=0"),
                            "byte limits of nought at another rotation", first["limit"],
                            changed=("stitching.auto_input_lens_frozen",), reserved=True)
    assert game.corners() == yaml.safe_load(CORNERS), "A refused launch did not leave the corners"
    return dict(angle=angle, status=first["status"])


def saved_stopped(run):
    """A launch at another rotation that is stopped while it makes the mask. It has dropped the old mask, and
    with the same edit written the record of the one it was making: the game is left without a mask and with
    that record, never with a mask its record does not describe. The next launch makes the mask with the
    alignment kept."""
    game, answers = run.game, run.answers
    angle = another_angle(game)
    alignment, was = (game.state / "stitching_generation_id").read_bytes(), game.saved()
    turn = "--stitch-rotate-degrees=%g" % angle
    process = subprocess.Popen(run.line(turn), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, env=run.env)
    log, halted = [], False
    for line in process.stdout:
        log.append(line)
        if not halted and line.startswith("HSTREAM_CALIBRATION stage=rink-mask status=started"):
            process.send_signal(signal.SIGTERM)
            halted = True
    code = process.wait(timeout=300)
    text = "".join(log)
    run.keep(text)
    assert halted and code != 0, ("the launch was not stopped in its mask's pass", halted, code, text[-4000:])
    if answers["another"] == "sentence":
        assert LAUNCHER_TURNS % ("%g" % angle) in text, text[-4000:]
    left = game.saved()
    assert "stitched_output_generation" not in left.get("rink", {}) and not game.mask.exists(), (
        "a stopped launch left the old output", left.get("rink"))
    assert left["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, left["stitching"]
    assert left["stitching"].get("post_stitch_rotate_degrees") == was["stitching"].get("post_stitch_rotate_degrees"), (
        "A launch's angle was saved")
    # The saved calibration's state is the game's: where it is saved under an owner the stopped launch has
    # marked the mask pending; a game that saves none has none.
    state, before = calibration_state(left), calibration_state(was)
    if run.owned:
        assert state.get("rink_mask_status") == "pending", (
            "a launch stopped in its mask's pass left the mask's state", state)
    else:
        assert state == before, ("a game without a saved state under an owner got one", before, state)
    resumed = run.launch(run.line(turn))
    assert records(resumed, answers["restart"]) > 0, "The launch after a stopped one did not play"
    made = game.saved()
    assert game.rotation() == angle and game.mask.is_file(), made["rink"]
    assert made["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, made["stitching"]
    assert (game.state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
    return dict(angle=angle, status=code, owned=run.owned,
                state=dict(before=before, stopped=state, after=calibration_state(made)))


def saved_preset(run):
    """A rotation the desktop saved over the calibrated game: Save Preset has written the angle and dropped
    the old output's mask itself. The next Play makes the mask for the new output with the alignment it has,
    and plays; the Play after it calibrates nothing."""
    game, answers = run.game, run.answers
    # Save Preset retires no corners here: the game has none.
    game.config.write_text(
        set_saved_scalar(game.config.read_text(), ["rink", "scoreboard", "perspective_polygon"], "~"))
    angle = 1.25 if game.rotation() != 1.25 else 1.5
    alignment = (game.state / "stitching_generation_id").read_bytes()
    if (game.saved().get("hstream_ui") or {}).get("stitching_calibration"):
        save_rotation(game.state, angle)
    else:
        # A game whose calibration has no saved state: the same edit without the state's own line.
        text = set_saved_scalar(game.config.read_text(), ["stitching", "post_stitch_rotate_degrees"], str(angle))
        saved = yaml.safe_load(text)
        for name in ("stitched_output_generation", "stitched_output_persisted_rotation_degrees", "mask_frame",
                     "ice_contours_mask_count", "ice_contours_mask_centroid", "ice_contours_combined_bbox"):
            saved["rink"].pop(name, None)
        game.config.write_text(yaml.safe_dump(saved, sort_keys=False))
        for stale in list(game.state.glob("rink_mask_*.png")) + [game.state / "s.png"]:
            stale.unlink(missing_ok=True)
    assert not game.mask.exists() and "stitched_output_generation" not in game.saved()["rink"], game.saved()["rink"]
    log = run.launch(run.line())
    assert records(log, answers["restart"]) > 0, "The saved rotation did not play"
    run.on_shared_graph(log, "a Play of a saved rotation")
    kept = game.saved()
    assert game.rotation() == angle and game.mask.is_file(), kept["rink"]
    assert kept["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, kept["stitching"]
    assert kept["stitching"]["post_stitch_rotate_degrees"] == angle, kept["stitching"]
    assert (game.state / "stitching_generation_id").read_bytes() == alignment, "A saved rotation replaced the maps"
    before = settled(game)
    again = run.launch(run.line())
    calibrated_nothing(run, again, "a Play of the saved rotation")
    assert settled(game) == before, "A Play of the saved rotation changed the saved game"
    return dict(angle=angle)


def saved_panorama(run):
    """The stitched panorama alone. At the rotation the saved mask is of it plays, tracks nothing and leaves
    the game as it was. At another rotation the launcher plays it turned and leaves the game; the
    application's configurator drops the saved mask, the still and the corners for it, as on NVIDIA, and the
    next Program launch at that rotation makes the mask."""
    game, answers = run.game, run.answers
    before = settled(game)
    at = "--stitch-rotate-degrees=%g" % game.rotation()
    same = run.launch(run.line(at, "--stitching-calibration-only"))
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", same, re.M)
    assert summary and int(summary[1]) > 0 and int(summary[2]) == 0, (
        "the panorama at the saved rotation", same[-3000:])
    stitched_says(run, same, "the panorama at the saved rotation")
    left_as_it_was(run, before, "The panorama at the saved rotation changed the saved game")
    run.write_corners()
    before = settled(game)
    angle = another_angle(game)
    turn = "--stitch-rotate-degrees=%g" % angle
    alignment, was = (game.state / "stitching_generation_id").read_bytes(), game.saved()
    other = run.launch(run.line(turn, "--stitching-calibration-only"))
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", other, re.M)
    assert summary and int(summary[1]) > 0 and int(summary[2]) == 0, ("the panorama at another rotation", other[-3000:])
    assert MASK_MADE not in other, "The panorama made a mask"
    stitched_says(run, other, "the panorama at another rotation")
    if answers["panorama"] == "leaves":
        left_as_it_was(run, before, "The panorama at another rotation changed the saved game")
        return dict(angle=angle, answer="leaves")
    left = game.saved()
    assert "stitched_output_generation" not in left.get("rink", {}) and not game.mask.exists(), (
        "the panorama at another rotation left the saved output", left.get("rink"))
    assert not (game.state / "s.png").exists(), "The stitched still of the dropped output stayed"
    assert game.corners() is None, game.corners()
    assert left["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, left["stitching"]
    # The next Program launch at that rotation makes the mask, with the alignment kept.
    made = run.launch(run.line(turn))
    assert records(made, answers["restart"]) > 0, "The launch behind the panorama did not play"
    assert game.rotation() == angle and game.mask.is_file(), game.saved()["rink"]
    assert (game.state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
    assert game.saved()["stitching"].get("post_stitch_rotate_degrees") == was["stitching"].get(
        "post_stitch_rotate_degrees"), "A launch's angle was saved"
    return dict(angle=angle, answer="drops")


def saved_forced(run):
    """Calibrated again at another rotation, the game is that output's: its maps and its mask are made again,
    the record follows, and that rotation plays without calibrating."""
    game, answers = run.game, run.answers
    angle = another_angle(game)
    turn = "--stitch-rotate-degrees=%g" % angle
    alignment, picture = (game.state / "stitching_generation_id").read_bytes(), game.picture()
    forced = run.launch(run.line("--force-reconfigure", turn))
    assert records(forced, answers["restart"]) > 0, "The game did not calibrate again"
    run.on_shared_graph(forced, "a forced calibration at another rotation")
    turned_game = game.saved()
    assert game.rotation() == angle, turned_game["rink"]
    assert turned_game["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, (
        turned_game["stitching"])
    assert game.picture() != picture, "The mask of another rotation is the old one"
    assert (game.state / "stitching_generation_id").read_bytes() != alignment, "The maps were not made again"
    before = settled(game)
    again = run.launch(run.line(turn))
    calibrated_nothing(run, again, "a launch at the forced rotation")
    assert settled(game) == before, "A launch at the forced rotation changed the saved game"
    return dict(angle=angle)


def saved_digits(run):
    """An angle that six significant digits do not hold. NVIDIA's stitcher is given the angle through six
    digits, and no rink mask is made for another one: a launch that would make it over the saved mask is
    refused before anything is dropped, with the angle the stitcher would be given."""
    first = run.answers["refused_first"]
    refused_before_the_drop(run, ("--stitch-rotate-degrees=12.345678",), "a launch at an angle of more than six digits",
                            first["digits"])
    return dict(status=first["status"])


def saved_keys(run):
    """No launch reads the rotation from the stitcher's own maps, and NVIDIA's stitcher takes four keys of its
    private settings and one typed property as this setting. A rotation named under one of them that is not
    the one the stitcher is given is refused before anything is written, in the launcher's words: by Program
    and by the stitched panorama."""
    game, first = run.game, run.answers["refused_first"]
    at = "--stitch-rotate-degrees=%g" % game.rotation()
    asked = another_angle(game)
    for mode, key in (((), "private-properties.post-stitch-rotate-degrees"),
                      ((), "private-properties.stitch_rotate_degrees"),
                      ((), "properties.post_stitch_rotate_degrees"),
                      (("--stitching-calibration-only",), "private-properties.stitch-rotate-degrees")):
        log = refused_before_the_drop(run, (at, *mode, "--options=pipeline.hmstitcher.%s=%g" % (key, asked)),
                                      "a rotation under the stitcher's own key " + key, first["keys"])
        assert "stitching.post_stitch_rotate_degrees" in log and "pipeline.hmstitcher." + key in log, (key, log[-3000:])
    return dict(status=first["status"])


def saved_unowned(run):
    """A game whose saved calibration names no owner, launched at another rotation. The launcher makes the
    mask again only for a game that records its completed calibration, and refuses this one before it drops
    anything, with both angles. The application's configurator asks for no owner: it drops the saved output,
    and the launch makes the mask and plays."""
    game, answers = run.game, run.answers
    state = (game.saved().get("hstream_ui") or {}).get("stitching_calibration") or {}
    settings = game.config.read_bytes()
    if "invalidation_id" in state:
        # The owner's line, taken out of the settings with every other byte kept.
        text, entry = game.config.read_text(), yaml.compose(game.config.read_text())
        for name in ("hstream_ui", "stitching_calibration", "invalidation_id"):
            key, entry = next((key, child) for key, child in entry.value if key.value == name)
        first = text.rfind("\n", 0, key.start_mark.index) + 1
        game.config.write_text(text[:first] + text[text.index("\n", entry.end_mark.index) + 1:])
    assert "invalidation_id" not in ((game.saved().get("hstream_ui") or {}).get("stitching_calibration") or {})
    angle = another_angle(game)
    turn = "--stitch-rotate-degrees=%g" % angle
    answer = answers["unowned"]
    if answer[0] == "refuses":
        unowned, mask = settled(game)
        log = run.launch(run.line(turn), succeeds=False)
        assert run.code == answer[1] and "stitched output is rotated by %g degrees" % angle in log and (
            answer[2] in log), (run.code, log[-4000:])
        no_frames(log, "an unowned game at another rotation")
        assert "HSTREAM_CALIBRATION " not in log, log[-4000:]
        assert settled(game) == (unowned, mask), "A refused launch changed the game"
        game.config.write_bytes(settings)
        return dict(angle=angle, answer="refuses")
    alignment, was = (game.state / "stitching_generation_id").read_bytes(), game.saved()
    log = run.launch(run.line(turn))
    assert records(log, answers["restart"]) > 0, "The launch at another rotation tracked nothing"
    assert game.rotation() == angle and game.mask.is_file(), game.saved()["rink"]
    assert game.saved()["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle
    assert (game.state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
    assert game.saved()["stitching"].get("post_stitch_rotate_degrees") == was["stitching"].get(
        "post_stitch_rotate_degrees"), "A launch's angle was saved"
    return dict(angle=angle, answer="turns")


def play_case(run, name):
    """One case, on the invocation's game as the cases before it left it. Returns what it found."""
    assert name in CASES, ("no such case", name)
    began = time.monotonic()
    found = globals()[name](run)
    found.update(case=name, role=run.role, seconds=round(time.monotonic() - began, 1), rotation=run.game.rotation())
    print(json.dumps(found), flush=True)
    return found


def play(run, names):
    """The invocation: the game calibrated, then the named cases in the order they are listed here, each on
    the game the one before it left, and the claim given back. Returns the cases that failed, each with what
    it failed for."""
    unknown = [name for name in names if name not in CASES]
    assert not unknown, ("no such case", unknown)
    failures = {}
    run.calibrate()
    try:
        for name in [case for case in CASES if case in names]:
            try:
                run.settle()
                play_case(run, name)
            except Exception as error:  # A case that fails does not stop the others; an interrupt does.
                failures[name] = str(error)
                print("=== %s FAILED: %s" % (name, str(error)[:6000]), file=sys.stderr, flush=True)
                traceback.print_exc()
    finally:
        run.release()
    return failures


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launchers = [argument[len("--launcher="):] for argument in arguments if argument.startswith("--launcher=")]
    assert len(launchers) <= 1 and (application or not launchers), (
        "--launcher=LAUNCHER is given once, and to the one application's invocation", launchers)
    launcher = str(Path(launchers[0]).resolve()) if launchers else None
    arguments = [argument for argument in arguments if argument != "--one" and not argument.startswith("--launcher=")]
    cli, snapshot, desk = (str(Path(argument).resolve()) for argument in arguments[:3])
    role = "one" if application else "launcher"
    names = arguments[3:] or [name for name in CASES if name not in NOT_PLAYED.get(role, {})]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    with tempfile.TemporaryDirectory(prefix="amd-rotation-cases-") as scratch:
        run = Run(cli, application, desk, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot,
                  launcher=launcher)
        failures = play(run, names)
    print("%d cases played, %d failed: %s" % (len(names), len(failures), " ".join(failures) or "none"), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
