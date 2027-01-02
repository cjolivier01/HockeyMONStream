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
stitched output (AmdSavedRotationTest.py); and two cases more that neither test has, a rotation in a run
that replays a recording, and an epoch that comes while the run's first frame has its rink mask still to
read, with that frame held back so that the order is certain (`epoch_waits`). One game is made for an
invocation, a private recording that holds the two cameras and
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
The launcher's seven cases that open or answer the scoreboard's selector are among these, four of them with
the overlay on: a rotation under an open page, beside a request, and at the start of a game without corners
(`selector_open`, `selection_and_epoch`, `unselected_at_start`), where the launcher refuses the epoch by name
and the application's handler sets it, so that the cases hold what an operator then meets at the page;
corners chosen on a turned output in the run that turned it (`selected_after_turn`); and a run that reads
the board through a layout: turned and chosen again, its board's levels in the pictures a pause keeps, and
corners chosen just ahead of a turn (`read_through_turn`, `untoned_after_turn`, `selected_then_turned`).
Those are the launcher's seven. The other launches with the overlay on and the case of the launcher's
default runner are not among these: the launcher's own tests keep them.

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

from AmdLiveRotationTest import busiest_rectangle
from AmdLiveRotationTest import (
    CORNERS, EPOCH, MASK_MADE, MASK_PUBLISHED, RETIRED, Desk, Game, after_frames, frames, line_starting,
    mask_published, masks_made, said)
from AmdOnePassCalibrationTest import launch as calibration_line, set_saved_scalar
from AmdProgramLifecycleTest import (
    SCOREBOARD_SELECTOR, board_pictures, clean_environment, dialogue, selector, video_stream)
from AmdSavedRotationTest import save_rotation

# The rotation the game's own settings ask for before anything is calibrated.
ROTATION = 2

# The rotation during Play, in the order the launcher's test plays it, and then the saved rotation's.
LIVE = ["turned", "refused", "superseded", "stopped", "stitched", "unchanged", "abandoned", "rink_layer",
        "recorded", "seek_camera", "replayed", "dropped", "dropped_then_sought", "same_again", "same_again_later",
        "at_start", "epoch_waits", "end_deadline", "archive_turned_twice", "selector_open", "selection_and_epoch",
        "unselected_at_start", "selected_after_turn", "read_through_turn", "untoned_after_turn",
        "selected_then_turned", "captured_in_mask", "captured_when_paused", "automatic_mask"]
SAVED = ["saved_again", "saved_another", "saved_refused", "saved_stopped", "saved_preset", "saved_panorama",
         "saved_forced", "saved_digits", "saved_keys", "saved_unowned"]
CASES = LIVE + SAVED

# The launcher's words for an epoch it refuses, and the line every run says for an epoch it took.
EPOCH_REFUSED = "runtime command failed: hmstitcher0 stitched-output-epoch: "
# The scoreboard's selector in a run that is turned: a request for its page, the launcher's words for an
# epoch while the corners are being chosen, and the selector's for a Save at a page under which a rotation was
# committed: the commit retires the game's corners, so the game's scoreboard is no more the one the page
# opened on. Such a Save is a selection that was not made: the run says so, with that sentence (NOT_SAVED), and
# goes on as behind a Cancel.
RESELECT = "@set-property playcropper0 scoreboard-reselect=1"
CHOOSING = "the stitched output is not turned while the scoreboard's corners are being chosen"
# The shared application's answer to one command that holds the request beside another assignment: a command
# of more than one assignment takes each property's value first, for its rollback, and the request is a
# property nothing reads back (PipelineApp.cpp, set_element_properties_runtime). NVIDIA's by the same lines.
NO_ROLLBACK = "runtime command failed: property has no rollback snapshot: playcropper0.scoreboard-reselect\n"
SAVE_REFUSED = "The game scoreboard changed. Reopen the selector to review the current layout and corners."
# The selector's sentence for a Save at a page that opened on another stitched output than the game has now.
OUTPUT_CHANGED = "Stitched output changed while the scoreboard selector was open; reopen it on the current canvas"
CANCELLED = "Scoreboard selection cancelled; keeping previous selection"
NOT_SAVED = "Scoreboard selection not saved: "
# The selector's word for a draft it proposes itself, on a game that has no saved corners, where its model is
# on the host.
SUGGESTED = "Suggested scoreboard corners. Review or adjust them, then save."
# A run that reads the scoreboard through a layout. The stitcher tones the panorama and leaves the corners it
# was given untoned; the cropper keeps a frame from its reader unless those are the reader's corners, and says
# when it begins to and when it reads again. The run's two lines when it hands the stitcher corners chosen at
# a page: as corners, and with its output epoch again where that epoch carries corners of its own.
LOADED = "Loaded scoreboard perspective polygon from config reload"
CORNERS_DROPPED = "Scoreboard overlay disabled by configured sentinel"
PUBLISHED = "HSTREAM_SCOREBOARD_READING "
READER_WAITS = "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n"
READER_RESUMES = re.compile(r"Scoreboard readings resume after (\d+) frames? the stitcher toned at their corners\n")
HANDED = dict(untoned="hmstitcher: scoreboard corners to leave untoned: ",
              epoch="hmstitcher: scoreboard corners given as its output epoch's own: ")
# The largest exposure, a gain of 2 ** 0.65: the stitcher then tones every frame, and a reading at a pair says
# that it left the reader's corners untoned on that pair's frame.
TONED = "--options=video_out.tone.exposure=1.3"
# The application's line where an epoch's command has waited the run's deadline for an operation for a frame
# to read its rink mask, and is handed on without it (amd_sides/EpochGate.h); the stitcher's for a mask whose
# publication another authorization owns; and the record of the model's run, which a mask that is made has
# and one that is refused before its inference has not.
KEPT_TO_THE_DEADLINE = re.compile(
    r"^The AMD application gives its stitcher an epoch that waited (\d+) ms for a frame to read its rink mask, "
    r"at the operation's deadline \(runtime\.amd\.operation_timeout_ms\)$", re.M)
PUBLICATION_SUPERSEDED = "Field-mask publication superseded"
MODEL_RAN = "HSTREAM_TIMING scope=calibration step=rink-infer "
# The application's record of a run's first batch, said when that batch leaves the sources for the stitcher.
FIRST_BATCH = "HSTREAM_TIMING scope=startup step=first-batch "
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
#   start_gate     whether an epoch that waits for the run's first frame to have its mask is held in the
#                  command's own handler, with a record of the wait and the wait's two refusals by name: the
#                  launcher's gate (three launches of `at_start`). The application keeps the command's end
#                  at its input until that frame has its mask and says nothing of a wait that ends in time
#                  (`epoch_waits` holds both)
#   epoch_deadline an epoch whose frame does not read its mask within the run's deadline for an operation: the
#                  launcher refuses it by name (`at_start`; None here); the application hands the command on
#                  with one line that says so, and the output is turned (`handed`)
#   epoch_taken_back
#                  an epoch whose authorization the desk took back while its command waited for the run's
#                  first frame: the launcher checks an epoch against the game before it waits (`refused`
#                  holds what it refuses; None here); the application sets the epoch its command names, its
#                  stitcher refuses the mask before the model runs and nothing is turned. From there the
#                  stitcher passes every batch over, so no pair comes out, and a Stop ends the run without
#                  its last record: no output says that those batches will not come, the source's count of
#                  its pairs does not close, and the application stops when it has given the stream's end
#                  its time (`set`)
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
#                  reaches it: that part of `refused` is not played by it (`epoch_waits` plays an epoch whose
#                  authorization was taken back, which its stitcher answers the same way)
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
#   epoch_while_choosing
#                  an epoch while the scoreboard's corners are being chosen (a page open, a request whose page
#                  is not open yet, a first picture's page owed): the launcher refuses it by name and the
#                  page, the run and the game are as they were (`refused`, with its words). The application's
#                  handler sets the epoch its command names and asks nobody first (`taken`): the epoch is
#                  acknowledged under the open page. A page that has stood holds the stitcher's worker, and
#                  the turned output's mask is then made behind the page's answer, never while the page
#                  stands (`selector_open`, `selection_and_epoch`). At a first picture's page the worker can
#                  still come to a pair with the epoch, and the mask is then made ahead of the page's
#                  announcement or under the page (`unselected_at_start`, which takes the three orders).
#                  With the answer: the sentence the selector refuses a Save at such a page with, behind
#                  which the run plays on as behind a Cancel
#   request_with_epoch
#                  ONE command that holds the request for the selector and an epoch. The launcher refuses the
#                  epoch by name, and the command applies nothing (None: `epoch_while_choosing` has its
#                  words). The application's handler refuses the command for the request, which it cannot
#                  read back for a rollback, in its own sentence, word for word, and applies nothing
#   request_in_turn
#                  a request for the selector while the output is being turned: the launcher refuses it by
#                  name; the application takes it
#   corners_next_launch
#                  corners chosen on a turned output in the run that turned it, at the next launch: the
#                  launcher keeps them; the application's configurator drops them with the saved output
#   corners_handed the order of the run's two lines for corners it hands its stitcher
ANSWERS = {
    "launcher": dict(
        restart=[("calibration", "complete"), ("playback-restart", "started"), ("playback-restart", "complete")],
        shared_graph="HSTREAM_HIGH_BIT_DEPTH mode=forced-on", admitted=True,
        ready="HSTREAM_AMD_PREPARATION state=ready", start_gate=True, epoch_deadline=None, epoch_taken_back=None,
        seek_pending=(SEEK % ("failed", "rotation-pending"), None),
        paused_epoch=("refused", "the stitched output is not turned while the run is paused"), pause_settles=True,
        stale_epoch="superseded", epoch_in_batch=("refused", "the last of its command"),
        failed_batch="runtime command failed: hmstitcher0 exposure",
        stop_in_mask="finishes", seek_after="passed", replay_turn="refuses", stale_record="plays",
        another="sentence",
        panorama="leaves", stitched_restart=True,
        epoch_while_choosing=("refused", CHOOSING), request_with_epoch=None,
        request_in_turn=("refused", "playcropper0 scoreboard-reselect: the stitched output is being turned"),
        corners_next_launch="kept", corners_handed=("untoned", "epoch"),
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
        shared_graph=None, admitted=False, ready=None, start_gate=False, epoch_deadline="handed",
        epoch_taken_back="set",
        seek_pending=(SEEK % ("rejected", "nonlocal-output-active"),
                      "A seek is not taken while the stitched output is being turned"),
        paused_epoch=("taken", None), pause_settles=False, stale_epoch=None, epoch_in_batch=("taken", None),
        failed_batch="runtime command failed: ",
        stop_in_mask="ends", seek_after="taken", replay_turn="ends", stale_record="masks", another="configurator",
        panorama="drops", stitched_restart=False,
        epoch_while_choosing=("taken", SAVE_REFUSED),
        request_with_epoch=NO_ROLLBACK,
        request_in_turn=("taken",), corners_next_launch="dropped", corners_handed=("epoch", "untoned"),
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
Reads = namedtuple("Reads", "archive recording boards rectangle levels", defaults=(None, None, None))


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


def read_boards(archive, reference):
    """How far each picture of an archive is from the picture of the same number in a reference archive, where
    a board is drawn: the upper left of Program's picture, a tenth of its width and, for corners twice as wide
    as high, half of that in height, less its rim; as the mean absolute level. Two encodings of one board are
    within a few levels; the place without the board, or with another output's, is far."""
    board = int(video_stream(reference)["width"]) // 10
    place = [(board - 16, board // 2 - 16, 8, 8)]
    ours, theirs = board_pictures(archive, place), board_pictures(reference, place)
    assert len(ours) == len(theirs), ("the pictures of an archive and of its reference", len(ours), len(theirs))
    return [sum(abs(a - b) for a, b in zip(mine[0], other[0])) / len(mine[0]) for mine, other in zip(ours, theirs)]


def read_kept_board(directory):
    """The grey levels of the board a paused run's reader samples: the picture the run keeps at a pause, of the
    stitched picture inside the cropper's corners (`scoreboard/PausedLayoutFrame`)."""
    directory = Path(directory)
    described = json.loads((directory / "frame.json").read_text())
    assert "error" not in described and described.get("source") == "stitched", described
    levels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-i", str(directory / "frame.png"), "-vf", "format=gray",
         "-frames:v", "1", "-f", "rawvideo", "-"], stdout=subprocess.PIPE, check=True, timeout=60).stdout
    assert len(levels) == int(described["width"]) * int(described["height"]), (len(levels), described)
    return levels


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
                 quiet=None, launcher=None, marks=False, stand=12.0):
        self.cli, self.application, self.desk_tool = cli, application, desk_tool
        # How long a page is left standing where a case holds that a run makes nothing under it: longer than
        # a rink mask takes on either Radeon. A stand-in's test gives its own.
        self.stand = stand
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
        self.reads = reads or Reads(read_archive, read_recording, read_boards, busiest_rectangle, read_kept_board)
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

    def line(self, *extra, start=None, scoreboard="0"):
        """The launcher's own test line on this game: Program into the sink that discards, a quarter of a
        second, a rink mask of a selected time. Its scoreboard's overlay is off, or on with `scoreboard`: the
        line names that setting once."""
        return calibration_line(self.cli, self.game.directory, self.start if start is None else start,
                                *self.named(), *extra, scoreboard=scoreboard)

    def live(self, *extra, sinks="FAKE", seconds=90, scoreboard="0"):
        """That line at the rotation the saved mask is of, long enough to be talked to."""
        line = self.line("--stitch-rotate-degrees=%g" % self.game.rotation(), *extra, scoreboard=scoreboard)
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
    def write_corners(self, corners=CORNERS):
        """The game's saved corners, or none (`~`), with every other byte of its settings kept. The value
        that is there may be a block collection, as a writer that emits the whole file leaves one: it is
        replaced from its key's colon to its end."""
        text, path = self.game.config.read_text(), ["rink", "scoreboard", "perspective_polygon"]
        node = yaml.compose(text)
        for name in path[:-1]:
            node = next(child for key, child in node.value if key.value == name)
        held = next(((key, child) for key, child in node.value if key.value == path[-1]), None)
        if held and not isinstance(held[1], yaml.ScalarNode) and not held[1].flow_style:
            key, child = held
            colon = text.index(":", key.end_mark.index)
            text = (text[:colon + 1] + " " + corners + "\n" + " " * child.end_mark.column +
                    text[child.end_mark.index:])
        else:
            text = set_saved_scalar(text, path, corners)
        assert (yaml.safe_load(text)["rink"]["scoreboard"]["perspective_polygon"] == yaml.safe_load(corners)), corners
        self.game.config.write_text(text)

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
    the mask's reader. Neither program gives its stitcher an epoch while the run's first frame has its mask
    still to read (`epoch_waits` makes that certain). The launcher holds the epoch back in its command's
    handler: with that frame's load made slow the epoch waits for it, and is refused by name where the wait
    runs out or the run is aborted meanwhile. The application keeps the command's end at its input, so a
    run it turns as it starts plays its first frame on the output it was launched on and turns behind it."""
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


# `epoch_waits`: how long each read of the saved mask is made to take in its launches, and how long behind
# its send an epoch's answer has to come at the least. The case's docstring has what the two leave a desk or
# a case that is late.
READS_MS = 3500
ANSWER_WAITS_S = 2.0


def epoch_waits(run):
    """An epoch that comes while the run's first frame has its rink mask still to read waits for that frame.

    Given an epoch of another output, the stitcher's worker makes that output's mask at its next pair, holds
    the game's artifacts for as long as the mask takes and publishes it as the saved one. A frame of the
    output the run was launched on that reads its mask after that waits out the mask, finds another
    output's, and ends the run. So neither program gives its stitcher an epoch while such a frame is on its
    way. The launcher holds the epoch in its command's handler and says how long it waited; the application
    keeps the command's end at its input and says nothing of a wait that ends in time. It is made certain
    here: the stitching library's own delay holds the run's first frame three and a half seconds inside the
    stitcher's look at the saved mask and as long at the mask's reader, the epoch is sent 0.3 s behind the
    moment the run's first pair is under way (the launcher's `ready`; the application's record of its first
    batch, its authorization written before), and both archives are on, so that the stitched archive's
    queue stands between the stitcher and the reader. The epoch's answer waits for that frame's reads,
    which is the rule itself: a program without it answers within a tick. The run plays its first frame on
    the output it was launched on and turns behind it, once. What a program without the rule does behind
    its answer is a race this case does not rest on: its worker's next pair has the epoch and takes the
    game's artifacts for the mask, and the first frame finds the turned output's mask there, which ends the
    run, unless it came to the artifacts first.

    The times, and what they leave a desk or a case that is late (READS_MS, ANSWER_WAITS_S). The frame's two
    reads end seven seconds behind the moment its pair is under way, and the epoch is written 0.3 s behind
    that moment, so with the rule its answer comes some 6.7 s behind the send. The case asks for two
    seconds: the epoch may be written up to 4.7 s late, by a desk that answers late or by this case's own
    reading, and a program that has the rule is still accepted. (The launcher's desk writes at `ready`: a
    write that is late there waits for the stitcher's look at the saved mask, which holds the game's
    settings, and the command then comes while the frame is at the reader, some three seconds ahead of
    its answer.) Of the launcher's own record the case asks a wait of a second, not of a read's length:
    its wait begins where its check of the game ends, which goes by when the command came. With the run's
    deadline for an operation at two seconds, a command that comes up to 4.7 s late still meets the deadline
    ahead of the frame's reads. And the desk's rollback, asked half a second behind the send, is done some
    three seconds ahead of the answer where nothing is late, and ahead of it for a case up to 6.2 s late.

    The application's own (ANSWERS, epoch_deadline and epoch_taken_back). Where the frame does not read
    within the run's deadline for an operation, the command is handed on with one line that says so, and the
    run is turned behind its first frame all the same where the stitcher's worker carries that frame to the
    reader itself, as it does into the sink that discards. And an epoch whose authorization the desk took
    back while its command waited is set as its command names it: the stitcher refuses the mask before the
    model runs, nothing is turned and the game is as it was. No pair comes out from there, and a Stop ends
    the run well, into the sink that discards, without its last record."""
    game, answers = run.game, run.answers
    found = {}

    def under_way(state, desk, degrees, name, sent=None):
        """The steps that send a launch's epoch 0.3 s behind the moment its first pair is under way. The
        launcher's `ready` is that moment, and the desk writes its authorization there. The application says
        no such record: its authorization is written behind its first line, before the pipeline is there,
        and the epoch is sent behind the record of its first batch, when that pair is inside the stitcher. (An
        authorization written then would wait for the stitcher's look at the saved mask, which holds the
        game's settings, and the epoch would come behind it.) `sent` is called as the epoch is written."""
        def authorize(_):
            state["epoch"], authorized = desk.authorize(degrees, name)
            assert authorized, state
            return None

        def send(_):
            time.sleep(0.3)
            state["sent"] = time.monotonic()
            if sent:
                sent()
            return "@set-properties " + EPOCH + state["epoch"]

        def both(line):
            authorize(line)
            return send(line)

        if answers["ready"]:
            return [(answers["ready"], both)]
        return [(lambda line: True, authorize), (FIRST_BATCH, send)]

    def started(degrees, name, what, slow_ms, *extra, sinks="FAKE"):
        """One launch whose first frame's read of the saved mask takes `slow_ms`, inside the stitcher and at
        the reader, and whose epoch is sent 0.3 s behind the moment its first pair is under way: the run
        turns to `degrees`, once, behind its first frame. Returns its log, the frames ahead of the turn and
        how long the epoch's answer took, in seconds."""
        run.settle()
        desk, state = run.desk(), {}

        def committed(_):
            state["answered"] = time.monotonic() - state["sent"]
            desk.ask("commit " + name)
            return None

        steps = under_way(state, desk, degrees, name) + [
            (run.acknowledged(state, "epoch"), committed),
            (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == degrees, None),
            (after_frames(10), "q"),
        ]
        slowed = dict(HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms))
        try:
            log = run.played(run.talk(run.live(*extra, sinks=sinks), steps, env=slowed), steps, what)
        finally:
            desk.close()
        assert game.rotation() == degrees and not game.pending(), (name, game.saved()["rink"])
        assert masks_made(log) == 1 and not DROPPED.search("".join(log)), (
            name, said(log, MASK_MADE), said(log, "HSTREAM_AMD_ROTATION "))
        # The run's first frame is played on the output the run was launched on, ahead of the turned output's
        # mask: the epoch was not given ahead of it.
        masked = next(index for index, line in enumerate(log) if line.startswith(MASK_MADE))
        ahead = frames(log[:masked])
        assert ahead >= 1, ("The run was turned ahead of its first frame", name, ahead)
        return log, ahead, round(state["answered"], 3)

    # Both archives: the frame leaves the stitcher into a queue, and the worker goes on.
    slow_ms = READS_MS
    program, panorama = run.root / "waits-program.mp4", run.root / "waits-stitched.mp4"
    archives = ("--options=video_out.output_video_path=" + str(program),
                "--options=pipeline.sink5.output-file=" + str(panorama),
                "--options=pipeline.sink5.interpolation-method=default")
    to = another_angle(game)
    log, ahead, answered = started(to, "w1", "an epoch that waits for the run's first frame", slow_ms, *archives,
                                   sinks="ENCODE_FILE,ENCODE_STITCHED_FILE")
    checked, waited = run.admission(log, to, "w1")
    if answers["admitted"]:
        # The launcher's wait begins where its check of the game ends: a second of it is asked, and the
        # record of a launcher that did not wait says none.
        assert waited >= 1000, ("The epoch did not wait for the run's first frame to read its mask", waited)
    # The frame's two reads end seven seconds behind the moment its pair is under way, and the epoch was
    # written 0.3 s behind that moment, or up to 4.7 s later than that: its answer comes no sooner than two
    # seconds behind it. A program that gives its stitcher the epoch where its command names it answers
    # within a tick.
    assert answered >= ANSWER_WAITS_S, (
        "The epoch's answer did not wait for the run's first frame to read its mask", answered)
    assert not KEPT_TO_THE_DEADLINE.search("".join(log)), "A wait that ended in time was said to have met its deadline"
    pictures = counted(log, "an epoch that waits for the run's first frame")
    for archive in (program, panorama):
        read = run.reads.archive(archive)
        assert read["frames"] == pictures, ("the archive's pictures", archive.name, read["frames"], pictures)
    found["kept"] = dict(frames_ahead=ahead, answer_s=answered, checked_ms=checked, waited_ms=waited,
                         pictures=pictures)

    if answers["epoch_deadline"]:
        # The frame's two reads take seven seconds and the run's deadline for an operation is two: the
        # application hands the command on at the deadline, with its one line, while the frame is inside the
        # stitcher or at the reader. Into the sink that discards, where the stitcher's worker carries the
        # frame to the reader itself: it reads its mask before the worker comes to its next pair, and the
        # run turns behind it.
        limit_ms = 2000
        to = another_angle(game, to)
        log, ahead, answered = started(to, "w2", "an epoch handed on at the run's deadline", slow_ms,
                                       "--options=runtime.amd.operation_timeout_ms=%d" % limit_ms)
        text = "".join(log)
        said_once = KEPT_TO_THE_DEADLINE.findall(text)
        assert len(said_once) == 1, ("the deadline's line", said_once, text[-3000:])
        assert limit_ms <= int(said_once[0]) < limit_ms + 1500, ("the deadline's line says how long it waited", said_once)
        acknowledged = next(index for index, line in enumerate(log) if line.startswith("runtime property " + EPOCH))
        at_deadline = next(index for index, line in enumerate(log) if KEPT_TO_THE_DEADLINE.match(line.rstrip("\n")))
        assert at_deadline < acknowledged, ("The deadline's line came behind the epoch's answer", at_deadline, acknowledged)
        found["deadline"] = dict(frames_ahead=ahead, answer_s=answered, waited_ms=int(said_once[0]))

    if answers["epoch_taken_back"]:
        # The desk takes its authorization back half a second after the command is written, while the command
        # waits for the run's first frame, whose reads take seven seconds. (The rollback itself waits for the
        # stitcher's look at the saved mask, which holds the game's settings, and is done behind it, ahead of
        # the frame's read at the reader.) Handed on then, the epoch is set as its command names it and its
        # stitcher refuses the mask.
        run.settle()
        before, rotation = game.picture(), game.rotation()
        to = another_angle(game, to)
        desk, state = run.desk(), {}

        def roll_back():
            state["rolled"] = desk.ask("rollback w3")
            state["rolled_at"] = time.monotonic()

        def take_back():
            state["back"] = threading.Timer(0.5, roll_back)
            state["back"].start()

        def taken(_):
            # When the epoch's answer came: the desk's rollback has to have been answered before it (below).
            state["answered_at"] = time.monotonic()
            return None

        steps = under_way(state, desk, to, "w3", sent=take_back) + [
            (run.acknowledged(state, "epoch"), taken),
            (line_starting(PUBLICATION_SUPERSEDED), "q"),
        ]
        try:
            code, log, taken_steps = run.talk(
                run.live(), steps, env=dict(HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms)))
        finally:
            if "back" in state:
                state["back"].join()
            desk.close()
        text = "".join(log)
        what = "an epoch handed on after its authorization was taken back"
        assert taken_steps == len(steps), (what, "stopped at step", taken_steps, text[-5000:])
        assert state.get("rolled") == "rolled-back w3 restored=none", (what, "the desk's rollback", state.get("rolled"))
        # The command was kept past the desk's rollback: the desk had answered before the epoch's answer came.
        # That is this launch's premise, taken from the two moments themselves; a rollback that came behind
        # the answer would have taken back an epoch the stitcher already had.
        assert state["rolled_at"] < state["answered_at"], (
            what, "The desk's rollback came behind the epoch's answer",
            round(state["rolled_at"] - state["answered_at"], 3))
        assert code == 0, (what, "the status", code, text[-5000:])
        run.on_shared_graph(text, what)
        # The mask is refused before the model runs, nothing is turned and the game is as it was.
        assert not masks_made(log), (what, "a mask was made", said(log, MASK_MADE))
        assert MODEL_RAN not in text, (what, "the mask's inference ran", said(log, MODEL_RAN))
        assert len(said(log, PUBLICATION_SUPERSEDED)) == 1, (what, said(log, PUBLICATION_SUPERSEDED))
        assert game.rotation() == rotation and game.picture() == before and not game.pending(), (
            what, game.saved()["rink"])
        # The run's first frame was played on the output the run was launched on, ahead of the refusal. The
        # stitcher passes every batch over from there: no pair comes out behind the refusal, and nothing says
        # that those batches will not come, so the run that is stopped has no last record.
        refused = next(index for index, line in enumerate(log) if line.startswith(PUBLICATION_SUPERSEDED))
        assert frames(log[:refused]) >= 1 and not frames(log[refused:]), (
            what, "the pairs around the refusal", frames(log[:refused]), frames(log[refused:]))
        assert not COMPLETE.search(text) and not DROPPED.search(text), (
            what, "the run's end", said(log, "HSTREAM_AMD_COMPLETE "), said(log, "HSTREAM_AMD_ROTATION "))
        found["taken_back"] = dict(frames=frames(log))
    return found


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


def draft_of_no_corners(draft, retired=None):
    """A page's draft where the game has no saved corners: a suggestion of the selector's, under its own word,
    or none; never the corners of the output the run left (`retired`), which are the game's no more. Returns
    the points the page proposed. The launcher's own test holds no draft there."""
    points, message = draft.get("points") or [], draft.get("message")
    assert not retired or points != retired, ("the draft holds the corners of the output the run left", draft)
    assert bool(points) == (message == SUGGESTED), ("the draft and the page's word for it", draft)
    return points


def last_record(log, what):
    """A run that ended in order: its one last record counts its pairs."""
    text = "".join(log)
    complete = COMPLETE.findall(text)
    assert len(complete) == 1 and int(complete[0]) == frames(log) > 0, (what, "the last record's pairs", complete)
    return int(complete[0])


def not_saved(log, sentence, what, told):
    """A run behind a Save its selector refused because the game changed under the page: a selection that was
    not made. The run says so once, with the selector's sentence, and then what it says behind a Cancel; its
    cropper fails with nothing. Returns where the cropper's line stands."""
    text = "".join(log)
    unsaved = [index for index, line in enumerate(log) if NOT_SAVED in line]
    assert len(unsaved) == 1 and sentence in log[unsaved[0]], (
        what, "the run did not say once that the selection was not saved, with the selector's sentence", told,
        text[-5000:])
    kept = [index for index, line in enumerate(log) if CANCELLED in line]
    assert len(kept) == 1 and kept[0] > unsaved[0], (
        what, "the cropper did not go on behind the refused Save as behind a Cancel", told, text[-5000:])
    failed = [line for line in said(log, "ERROR") if sentence in line or "playcropper0" in line]
    assert not failed, (what, "the cropper failed behind the refused Save", failed[:2], told)
    return kept[0]


def selector_open(run):
    """A rotation asked for while the scoreboard selector's page is open, with the overlay on.

    The launcher refuses the epoch by name: the page shows one stitched output and saves corners for that
    output alone, so the output is not turned under it. The page, the run and the game are as they were, and
    the run plays on.

    The application's handler sets the epoch its command names and asks nobody first: the output is turned
    under the page (ANSWERS, epoch_while_choosing): the epoch is acknowledged while the page stands, and the
    turned output's mask is made behind the page's answer, never while it stands. Two runs hold what an
    operator then meets. A CANCEL at the page: the run plays on, on the turned output, with no corners, to a
    Stop in order and its last record; the page is left standing longer than a mask takes first, and
    nothing comes meanwhile. A SAVE at the page, which still stands open behind the epoch's acknowledgment
    and the desk's commit: the commit has retired the game's corners, and the selector refuses the Save in
    its sentence for a game whose scoreboard changed. That is a selection that was not made: the run says
    so, with the sentence, and goes on as behind the Cancel: the turned output's mask is made behind the
    page's answer, and the run plays on, on the turned output, with no corners, to a Stop in order and its
    last record. The game is left turned, without corners, nothing of the authorization pending, and the
    desk's claim as it was. The same line launched again plays: its first picture asks for the corners the
    turn retired, on the output the game is turned to.
    """
    game, answer = run.game, run.answers["epoch_while_choosing"]
    corners = yaml.safe_load(CORNERS)
    run.write_corners()
    before, rotation = game.picture(), game.rotation()
    desk, state = run.desk(), {}

    def under_page(to, name):
        def opened(found):
            state["page"] = found
            code, body = selector(found, "/initial")
            assert code == 200 and json.loads(body)["points"] == corners, (code, body[:200])
            state["epoch"], authorized = desk.authorize(to, name)
            assert authorized, state
            return "@set-properties " + EPOCH + state["epoch"]
        return opened

    if answer[0] == "refused":
        def refused(line):
            assert answer[1] in line, line
            assert desk.ask("rollback w1") == "rolled-back w1 restored=none"
            # The page is still there with the corners it started from, and takes its answer: the operator
            # keeps them.
            code, body = selector(state["page"], "/initial")
            assert code == 200 and json.loads(body)["points"] == corners, (code, body[:200])
            code, body = selector(state["page"], "/cancel", post=True)
            assert code == 200, (code, body[:200])
            return None

        steps = [("HSTREAM_AMD_FRAME sequence=10 ", RESELECT), (SCOREBOARD_SELECTOR.search, under_page(24, "w1")),
                 (line_starting(EPOCH_REFUSED), refused), (after_frames(10), "q")]
        try:
            log = run.played(run.talk(run.live(scoreboard="1"), steps), steps, "a rotation under an open selector")
        finally:
            desk.close()
        text = "".join(log)
        assert game.rotation() == rotation and game.picture() == before and not game.pending(), game.saved()["rink"]
        assert game.corners() == corners, ("The corners changed", game.corners())
        assert not masks_made(log) and not said(log, "HSTREAM_AMD_ROTATION "), said(log, "HSTREAM_AMD_ROTATION ")
        assert "runtime property " + EPOCH not in text, "A refused epoch was acknowledged"
        assert CANCELLED in text, text[-3000:]
        return dict(frames=last_record(log, "a rotation refused under an open selector"), answer="refused")

    _, sentence = answer
    cancel_to = another_angle(game)
    # The desktop's claim on the game, which every run of the invocation is launched under.
    claim = (game.state / "game-operation.yaml").read_bytes()

    def committed(name, then):
        def taken(line):
            assert line == "runtime property " + EPOCH + state["epoch"] + "\n", (
                "An epoch under an open page was not taken", line)
            desk.ask("commit " + name)
            return then()
        return taken

    def cancel():
        # The page is left standing longer than a mask takes: no mask is made under it, and no pair comes.
        time.sleep(run.stand)
        code, body = selector(state["page"], "/cancel", post=True)
        assert code == 200, (code, body[:200])
        return None

    try:
        # A Cancel under the turned output: the run plays on.
        steps = [("HSTREAM_AMD_FRAME sequence=10 ", RESELECT), (SCOREBOARD_SELECTOR.search, under_page(cancel_to, "w1")),
                 (line_starting("runtime "), committed("w1", cancel)),
                 (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == cancel_to, None),
                 (after_frames(10), "q")]
        log = run.played(run.talk(run.live(scoreboard="1"), steps), steps, "a Cancel under a turned output")
        text = "".join(log)
        assert CANCELLED in text, ("The Cancel was not taken", text[-3000:])
        assert game.rotation() == cancel_to and game.picture() != before and not game.pending(), game.saved()["rink"]
        assert masks_made(log) == 1 and game.corners() is None, (said(log, MASK_MADE), game.corners())
        # While the page stood the run made nothing: the turned output's mask and every pair behind the
        # epoch's acknowledgment come behind the page's answer.
        answered = next(index for index, line in enumerate(log) if CANCELLED in line)
        taken = next(index for index, line in enumerate(log) if line == "runtime property " + EPOCH + state["epoch"] + "\n")
        under = [line.rstrip("\n") for line in log[taken:answered]
                 if line.startswith(("HSTREAM_AMD_FRAME ", MASK_MADE, "HSTREAM_TIMING scope=calibration step=mask-"))]
        assert taken < answered and not under, ("The run made a mask or a pair while the page stood open", under[:6])
        played = last_record(log, "a Cancel under a turned output")
        # A Save at the page that still stands open behind the epoch's acknowledgment and the desk's commit.
        # The commit retired the game's corners with the output they were chosen on, so the game's
        # scoreboard is no more the one the page opened on: the selector refuses the Save in its sentence.
        # That is a selection that was not made, and the run goes on as behind the Cancel above: it says
        # that the selection was not saved, with the sentence, makes the turned output's mask behind the
        # page's answer, and plays on, on the turned output, with no corners, to its Stop.
        run.settle()
        run.write_corners()
        held, at, save_to = game.picture(), game.rotation(), another_angle(game)
        saved = {}

        def save():
            saved["before"] = dict(rotation=game.rotation(), pending=game.pending(), corners=game.corners())
            code, body = selector(state["page"], "/save", points=[[20, 20], [220, 20], [220, 120], [20, 120]])
            saved["answer"] = (code, (body.decode(errors="replace") if isinstance(body, bytes) else body)[:300])
            return None

        steps = [("HSTREAM_AMD_FRAME sequence=10 ", RESELECT), (SCOREBOARD_SELECTOR.search, under_page(save_to, "w2")),
                 (line_starting("runtime "), committed("w2", save)),
                 (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == save_to, None),
                 (after_frames(10), "q")]
        result = run.talk(run.live(scoreboard="1"), steps)
        code, log, taken = result
        text = "".join(log)
        # What the launch did, whole, with every expectation of it.
        told = dict(save=saved.get("answer"), game_at_the_save=saved.get("before"), status=code, steps=taken,
                    errors=said(log, "ERROR")[:4], failed=said(log, "runtime command failed")[:4],
                    masks=masks_made(log), loaded=len(said(log, LOADED)), dropped=len(said(log, CORNERS_DROPPED)),
                    cancelled=CANCELLED in text, pairs=len(said(log, "HSTREAM_AMD_FRAME ")),
                    last=COMPLETE.findall(text), rotation=game.rotation(), was=at, to=save_to,
                    pending=game.pending(), corners=game.corners(), mask_changed=game.picture() != held,
                    claimed=game.claimed())
        assert saved.get("answer") and saved["answer"][0] != 200 and sentence in saved["answer"][1], (
            "The selector's answer to a Save under a turned output", told, text[-5000:])
        assert code == 0 and taken == len(steps), (
            "a Save under a turned output", "the run's end", told, text[-5000:])
        log = run.played(result, steps, "a Save under a turned output")
        answered = not_saved(log, sentence, "a Save under a turned output", told)
        # While the page stood the run made nothing, and behind its answer it makes the mask of the output it
        # was turned to, once: the game is turned, with that output's mask, without corners, and nothing of
        # the rotation's authorization is pending.
        made = [index for index, line in enumerate(log) if line.startswith(MASK_MADE)]
        assert masks_made(log) == 1 and made and made[0] > answered, (
            "The mask of a run behind a refused Save", told, made, answered)
        assert game.rotation() == save_to and game.picture() != held and not game.pending(), (
            "the output behind a refused Save", told)
        assert game.corners() is None, ("A refused Save left corners", told)
        refused_played = last_record(log, "a Save under a turned output")
    finally:
        desk.close()
    assert (game.state / "game-operation.yaml").read_bytes() == claim, (
        "The run behind a refused Save changed the desktop's claim on the game")

    # The same line launched again: at the rotation the game is turned to, it makes that output's rink mask
    # again before it plays, because a rotation during Play writes no record of the rotation its mask was
    # made for and the application's configurator goes by that record first; and its first picture then asks
    # for the corners the turn retired. Declined, and the run is stopped in order. A launch that asked nobody
    # is stopped ten pairs in, so that the case says what it met.
    tenth, asked = after_frames(10), []

    def played_or_asked(line):
        found = SCOREBOARD_SELECTOR.search(line)
        if found:
            asked.append(found)
        return bool(asked) or tenth(line)

    def first_picture(_):
        if not asked:
            return "q"
        code, body = selector(asked[0], "/initial")
        assert code == 200, (code, body[:200])
        draft_of_no_corners(json.loads(body), corners)
        code, body = selector(asked[0], "/cancel", post=True)
        assert code == 200, (code, body[:200])
        return None

    steps = [(played_or_asked, first_picture), (after_frames(10), "q")]
    asking = {name: "" for name in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH")}
    result = run.talk(run.live(scoreboard="1"), steps, env=asking)
    assert asked, ("The launch behind a refused Save asked nobody at its first picture", game.corners(),
                   game.rotation(), "".join(result[1])[-3000:])
    again = run.played(result, steps, "the same line behind a refused Save")
    pages = [index for index, line in enumerate(again) if SCOREBOARD_SELECTOR.search(line)]
    assert len(pages) == 1 and not frames(again[:pages[0]]), ("The first picture's page behind a refused Save", pages)
    # The mask's stage is said once, ahead of the page, and no stage of the alignment.
    masked = [index for index, line in enumerate(again)
              if line.startswith("HSTREAM_CALIBRATION stage=rink-mask status=complete")]
    assert len(masked) == 1 and masked[0] < pages[0], (
        "The mask of the launch behind a refused Save", masked, pages, "".join(again)[-3000:])
    assert not re.search(r"^HSTREAM_CALIBRATION stage=(?!rink-mask|calibration|playback-restart)", "".join(again),
                         re.M), ("The launch behind a refused Save ran a stage of the alignment",
                                 "".join(again)[-3000:])
    assert game.rotation() == save_to and game.corners() is None and not game.pending(), (
        "The next launch", game.rotation(), game.corners(), game.pending())
    return dict(frames=played, again=last_record(again, "the same line behind a refused Save"), answer="taken",
                refused=refused_played, save=saved["answer"], masks_behind_the_answer=len(made))


def epoch_answered(line):
    """A step's first part: the run's answer to an epoch, a refusal or its acknowledgement."""
    return line if line.startswith((EPOCH_REFUSED, "runtime property " + EPOCH)) else None


def selection_and_epoch(run):
    """A rotation asked for beside a request for the scoreboard selector whose page is not open yet.

    The launcher: in one command with the request the epoch is refused by name, and the command applies
    nothing: no page opens for it. As the command behind the request, written with it, the epoch is read while
    that request is pending: the request is acknowledged, the epoch is refused in the same words, and the page
    opens behind both, on the output the run is on. Once that page is answered the output is turned as at any
    other time.

    The application's handler refuses the command that holds both, for the request: a command of more than
    one assignment takes each property's value first, for its rollback, and nothing reads the request back
    (ANSWERS, request_with_epoch; the sentence is the shared application's, held word for word). The command
    applies nothing: no page opens for it, and the desk takes its authorization back. As the command behind
    the request, written with it, the epoch is taken (ANSWERS, epoch_while_choosing): the request and the
    epoch are each acknowledged, the output is turned, and one page opens. The case answers that page with a
    Cancel, and the run plays on, on the turned output, with no corners, to a Stop in order. It does not hold
    on which output the page opens: what the page showed is in what the case returns.
    """
    game, answer = run.game, run.answers["epoch_while_choosing"]
    corners = yaml.safe_load(CORNERS)
    run.write_corners()
    before, to = game.picture(), another_angle(game)
    desk, state = run.desk(), {}
    asked = "runtime property playcropper0 scoreboard-reselect=1"

    def together(_):
        state["one"], authorized = desk.authorize(to, "z1")
        assert authorized, state
        return "@set-properties playcropper0 scoreboard-reselect=1;" + EPOCH + state["one"]

    if answer[0] == "refused":
        def refused_together(line):
            assert line.startswith(EPOCH_REFUSED) and answer[1] in line, (
                "An epoch in one command with a request for the selector was not refused by name", line)
            assert desk.ask("rollback z1") == "rolled-back z1 restored=none"
            state["two"], authorized = desk.authorize(to, "z2")
            assert authorized, state
            # Two commands in one write: the run reads the epoch straight behind the request.
            return RESELECT + "\n@set-properties " + EPOCH + state["two"]

        def behind_request(line):
            if line.startswith(asked):
                state["acknowledged"] = True
            if SCOREBOARD_SELECTOR.search(line):
                state["early"] = line
            return epoch_answered(line)

        def refused_behind(line):
            assert "early" not in state, ("The page opened before the epoch behind its request was read", state)
            assert state.get("acknowledged"), "The request ahead of the epoch was not acknowledged"
            assert line.startswith(EPOCH_REFUSED) and answer[1] in line, (
                "An epoch behind a request whose page is not open yet was not refused by name", line)
            assert desk.ask("rollback z2") == "rolled-back z2 restored=none"
            return None

        def opened(found):
            code, body = selector(found, "/initial")
            assert code == 200 and json.loads(body)["points"] == corners, (code, body[:200])
            code, body = selector(found, "/cancel", post=True)
            assert code == 200, (code, body[:200])
            return None

        def turn(_):
            state["three"], authorized = desk.authorize(to, "z3")
            assert authorized, state
            return "@set-properties " + EPOCH + state["three"]

        def committed(line):
            assert line == "runtime property " + EPOCH + state["three"] + "\n", (
                "An epoch behind an answered page was refused", line)
            desk.ask("commit z3")
            return None

        steps = [
            ("HSTREAM_AMD_FRAME sequence=10 ", together),
            (lambda line: line if line.startswith(("runtime command failed: ", "runtime property ")) else None,
             refused_together),
            (behind_request, refused_behind),
            (SCOREBOARD_SELECTOR.search, opened),
            (lambda line: CANCELLED in line, None),
            (after_frames(3), turn),
            (epoch_answered, committed),
            (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
            (after_frames(10), "q"),
        ]
        try:
            log = run.played(run.talk(run.live(scoreboard="1"), steps, limit=240), steps,
                             "a rotation beside a request for the selector")
        finally:
            desk.close()
        text = "".join(log)
        assert len(said(log, EPOCH_REFUSED)) == 2 and text.count(answer[1]) == 2, said(log, "runtime command failed: ")
        # The command that held both applied neither: one request was taken and one page opened.
        assert len(said(log, asked)) == 1, said(log, "runtime property playcropper0 ")
        assert sum(bool(SCOREBOARD_SELECTOR.search(line)) for line in log) == 1, "A second page opened"
        assert game.rotation() == to and game.picture() != before and not game.pending(), game.saved()["rink"]
        assert masks_made(log) == 1 and game.corners() is None, (said(log, MASK_MADE), game.corners())
        checked, waited = run.admission(log, to, "z3")
        assert checked + waited < 2000, ("The epoch behind an answered page took", checked, waited)
        return dict(frames=last_record(log, "a rotation beside a request"), answer="refused", checked_ms=checked,
                    waited_ms=waited)

    seen = {}

    def refused_whole(line):
        assert line == run.answers["request_with_epoch"], (
            "The command that held the request and an epoch was not refused in the handler's words", line)
        assert desk.ask("rollback z1") == "rolled-back z1 restored=none"
        state["two"], authorized = desk.authorize(to, "z2")
        assert authorized, state
        # Two commands in one write: the run reads the epoch straight behind the request.
        return RESELECT + "\n@set-properties " + EPOCH + state["two"]

    def both(line):
        """The request's acknowledgment and the epoch's, in whichever order; the page may open before the
        second of them, on the cropper's own thread."""
        assert not line.startswith("runtime command failed: "), ("A command behind the refused one was refused", line)
        found = SCOREBOARD_SELECTOR.search(line)
        if found:
            seen["page"] = found
        if line.startswith(asked):
            seen["request"] = True
        if line == "runtime property " + EPOCH + state["two"] + "\n":
            seen["epoch"] = True
        return seen.get("request") and seen.get("epoch")

    def committed(_):
        seen["page_first"] = "page" in seen
        desk.ask("commit z2")
        return None

    def page(line):
        # The page, where it opened before both acknowledgments were read: taken at the next line.
        return seen.get("page") or SCOREBOARD_SELECTOR.search(line)

    def opened(found):
        code, body = selector(found, "/initial")
        assert code == 200, (code, body[:200])
        state["draft"], state["turned"] = json.loads(body)["points"], game.rotation() == to
        code, body = selector(found, "/cancel", post=True)
        assert code == 200, (code, body[:200])
        return None

    steps = [("HSTREAM_AMD_FRAME sequence=10 ", together),
             (lambda line: line if line.startswith(("runtime command failed: ", "runtime property ")) else None,
              refused_whole),
             (both, committed), (page, opened),
             (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
             (after_frames(10), "q")]
    try:
        log = run.played(run.talk(run.live(scoreboard="1"), steps, limit=240), steps,
                         "a request for the selector and an epoch in one command")
    finally:
        desk.close()
    text = "".join(log)
    # The command that held both applied neither: one request was taken, one epoch, and one page opened.
    assert len(said(log, "runtime command failed: ")) == 1, said(log, "runtime command failed: ")
    assert len(said(log, asked)) == 1 and len(said(log, "runtime property " + EPOCH)) == 1, (
        said(log, "runtime property "))
    assert sum(bool(SCOREBOARD_SELECTOR.search(line)) for line in log) == 1, "A second page opened"
    assert CANCELLED in text, ("The Cancel was not taken", text[-3000:])
    assert game.rotation() == to and game.picture() != before and not game.pending(), game.saved()["rink"]
    assert masks_made(log) == 1 and game.corners() is None, (said(log, MASK_MADE), game.corners())
    return dict(frames=last_record(log, "a request and an epoch in one command"), answer="taken",
                one_command="refused", draft=state["draft"], turned_at_page=state["turned"],
                page_before_epoch=seen["page_first"])


def unselected_at_start(run):
    """A rotation asked for as a run starts on a game whose scoreboard has no corners, with the overlay on.

    The cropper asks for the corners at its first picture. The launcher does not turn the output until that
    picture has left the cropper: the epoch at the start is refused by name while no page is open yet, the
    page then opens with no pair completed before it, an epoch behind it is refused in the same words, and
    once the page is answered the output is turned.

    The application keeps the epoch's command at its input until the run's first frame has its rink mask
    (`epoch_waits`), and the cropper stands behind the mask's reader: the first picture reaches the cropper on
    the output the run was launched on, and ITS PAGE OPENS, with no pair completed before it. (An epoch whose
    wait ran to its deadline ahead of that picture would be set as before: not played.) The command is
    handed on once that picture has left the reader, so the epoch is set while that page's selection begins or
    under the open page (ANSWERS, epoch_while_choosing): its answer and the page come in either order. So
    does the turned output's one mask. The stitcher's worker has a thread of its own: where the page's hold
    reaches it before it comes to a pair with the epoch, nothing is made while the page stands and the mask
    is made behind the page's answer; where it comes to such a pair first, the mask is made while the
    selection begins, and the selector, which waits for the game's artifacts, announces its page behind the
    mask's publication; and where it comes to such a pair once the page is announced and before the page's
    hold reaches it, the mask is made under the open page. The case takes the three orders and says which it
    found. It cancels the page, as the launcher's branch does (what a Save at a page under
    a rotation meets is `selector_open`'s and `selected_after_turn`'s), and the cropper says that the turned
    output has no board ("Scoreboard overlay disabled by configured sentinel"). The operator's next act is
    the footer's request: its page is on the turned output, its draft the selector's own suggestion or none,
    and the corners saved there are the game's at the run's end.

    Before the application kept an epoch for the run's first frame, this came out by which was first, the
    run's first pair or its first command: with the command first the turned output's mask was made ahead of
    the first picture and nobody was asked there.
    """
    game, answer = run.game, run.answers["epoch_while_choosing"]
    run.write_corners("~")
    assert game.corners() is None, game.corners()
    before, to = game.picture(), another_angle(game)
    # Somebody to ask; and a stand-in is told that the case writes into its input at the start, so that its
    # first picture's page waits for that line.
    asking = dict({"HM_NO_SCOREBOARD": "", "HSTREAM_PROGRAM_BATCH": ""},
                  **({"ROTATION_INPUT_AT_READY": "1"} if run.marks else {}))
    ready = run.answers["ready"] or (lambda line: True)
    desk, state = run.desk(), {}

    def at_start_(_):
        state["first"], authorized = desk.authorize(to, "v1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["first"]

    def answer_then_page(line):
        found = SCOREBOARD_SELECTOR.search(line)
        if found:
            assert "answer" in state, "The first picture's page opened before the epoch at the start was answered"
            return found
        if "answer" not in state and epoch_answered(line):
            state["answer"] = line
            if answer[0] == "refused":
                assert line.startswith(EPOCH_REFUSED) and answer[1] in line, (
                    "An epoch ahead of the first picture of a game without corners was not refused by name", line)
                assert desk.ask("rollback v1") == "rolled-back v1 restored=none"
            else:
                assert line == "runtime property " + EPOCH + state["first"] + "\n", (
                    "An epoch ahead of the first picture of a game without corners was not taken", line)
                desk.ask("commit v1")
        return None

    def cancel(found):
        code, body = selector(found, "/cancel", post=True)
        assert code == 200, (code, body[:200])
        return None

    if answer[0] == "refused":
        def page_open(found):
            state["page"] = found
            code, body = selector(found, "/initial")
            assert code == 200, (code, body[:200])
            state["second"], authorized = desk.authorize(to, "v2")
            assert authorized, state
            return "@set-properties " + EPOCH + state["second"]

        def refused_open(line):
            assert line.startswith(EPOCH_REFUSED) and answer[1] in line, (
                "An epoch behind the first picture's open page was not refused by name", line)
            assert desk.ask("rollback v2") == "rolled-back v2 restored=none"
            return cancel(state["page"])

        def turn(_):
            state["third"], authorized = desk.authorize(to, "v3")
            assert authorized, state
            return "@set-properties " + EPOCH + state["third"]

        def committed(line):
            assert line == "runtime property " + EPOCH + state["third"] + "\n", (
                "An epoch behind an answered first picture's page was refused", line)
            desk.ask("commit v3")
            return None

        steps = [
            (ready, at_start_),
            (answer_then_page, page_open),
            (epoch_answered, refused_open),
            (lambda line: CANCELLED in line, None),
            (after_frames(3), turn),
            (epoch_answered, committed),
            (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
            (after_frames(10), "q"),
        ]
    else:
        chosen, snapshot = [[60, 40], [260, 40], [260, 140], [60, 140]], game.state / "s.png"

        def taken_and_page(line):
            """The epoch's answer and the first picture's page, in either order: the page, once both are there."""
            page = SCOREBOARD_SELECTOR.search(line)
            if page:
                assert "page" not in state, "A second page opened before the first picture's was answered"
                state["page"] = page
            elif "answer" not in state and epoch_answered(line):
                assert line == "runtime property " + EPOCH + state["first"] + "\n", (
                    "An epoch ahead of the first picture of a game without corners was not taken", line)
                state["answer"] = line
                desk.ask("commit v1")
            return state["page"] if "answer" in state and "page" in state else None

        def cancel_first(page):
            # The first picture's page: it opened on the output the run was launched on, and the rotation was
            # committed under it.
            code, body = selector(page, "/initial")
            assert code == 200, (code, body[:200])
            return cancel(page)

        def choose(found):
            # The footer's request on the turned output: the page shows that output's snapshot, its draft is
            # the selector's own suggestion or none, and the operator's corners are saved.
            state["turned"] = game.rotation() == to
            code, body = selector(found, "/initial")
            assert code == 200, (code, body[:200])
            state["proposed"] = draft_of_no_corners(json.loads(body))
            code, picture = selector(found, "/image")
            assert code == 200 and picture == snapshot.read_bytes(), "The page does not show the game's snapshot"
            code, body = selector(found, "/save", points=chosen)
            assert code == 200, ("The Save at the footer's page on the turned output", code, body[:200])
            return None

        steps = [(ready, at_start_), (taken_and_page, cancel_first),
                 (lambda line: CANCELLED in line, None),
                 (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                 (after_frames(10), RESELECT), (SCOREBOARD_SELECTOR.search, choose),
                 (lambda line: LOADED in line, None), (after_frames(10), "q")]
    try:
        log = run.played(run.talk(run.live(scoreboard="1"), steps, env=asking, limit=300), steps,
                         "a rotation at the start of a game without corners")
    finally:
        desk.close()
    text = "".join(log)
    pages = [index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line)]
    assert game.rotation() == to and game.picture() != before and not game.pending(), game.saved()["rink"]
    assert masks_made(log) == 1, said(log, MASK_MADE)
    found = dict(frames=last_record(log, "a rotation at the start of a game without corners"), answer=answer[0])
    if answer[0] == "refused":
        assert len(pages) == 1 and not frames(log[:pages[0]]), ("The first picture's page", pages)
        assert CANCELLED in text, ("The Cancel was not taken", text[-3000:])
        assert game.corners() is None, game.corners()
        assert len(said(log, EPOCH_REFUSED)) == 2 and text.count(answer[1]) == 2, said(log, "runtime command failed: ")
        checked, waited = run.admission(log, to, "v3")
        assert checked + waited < 2000, ("The epoch behind an answered page took", checked, waited)
        found.update(checked_ms=checked, waited_ms=waited)
    else:
        # Two pages: the first picture's, with no pair completed before it, and the request's. The turned
        # output's mask is made ahead of the request: behind the first page's answer, or, where the stitcher's
        # worker came to a pair with the epoch before the page's hold reached it, ahead of that page's
        # announcement or under that page. The cropper says that the turned output has no board.
        masked = next(index for index, line in enumerate(log) if line.startswith(MASK_MADE))
        cancelled = next(index for index, line in enumerate(log) if CANCELLED in line)
        requested = next(index for index, line in enumerate(log)
                         if line.startswith("runtime property playcropper0 scoreboard-reselect=1"))
        assert len(pages) == 2 and not frames(log[:pages[0]]), (
            "The first picture's page of a game without corners that is turned as it starts", pages,
            frames(log[:pages[0]]) if pages else None)
        assert pages[0] < cancelled < requested < pages[1] and masked < requested, (
            "The pages of a game without corners that is turned as it starts", pages, cancelled, masked, requested)
        assert said(log, CORNERS_DROPPED), ("The cropper did not say that the turned output has no board", text[-3000:])
        assert game.corners() == chosen, ("The corners saved at the footer's page on the turned output", game.corners())
        found.update(turned_at_page=state["turned"], proposed=bool(state["proposed"]), corners=chosen,
                     masked="behind the first page's answer" if cancelled < masked else (
                         "ahead of the first page" if masked < pages[0] else "under the first page"),
                     pairs_before_the_first_page=frames(log[:pages[0]]),
                     pairs_before_the_request=frames(log[:pages[1]]))
    return found


def selected_after_turn(run):
    """The scoreboard's corners are chosen again on a turned output, in the run that turned it.

    The rotation retires the corners of the output the run leaves. A request for a selection made while the
    output is being turned is each program's own (ANSWERS, request_in_turn): the launcher refuses it by name.
    The application takes it: its selector begins at once, on a picture of the output the run is leaving,
    and the page it opens shows that output's snapshot, whether the turned output's mask is published by
    then or not. The case declines that page. Either program is then asked again once the turned output
    plays, and that page shows the turned output's snapshot, its draft is the selector's own suggestion,
    where its model is on the host, or none, and never the corners of the output the run left, the corners
    the operator saves there are reported for the turned output, and the board is drawn from the picture
    the cropper held: the archive's pictures show it from there on, as an archive of the same pairs
    launched at the turned rotation with those corners shows it.

    What the next launch makes of the corners chosen there is each program's own too (ANSWERS,
    corners_next_launch). A rotation during Play publishes a mask and writes no record of the rotation it was
    made for. The launcher plays that mask whatever the record says, and keeps the corners. A program whose
    configurator goes by the record first drops the saved output's mask at its next launch and makes it
    again, and drops the corners with it: the corners chosen on the turned output are gone then, and the case
    writes them again for its reference.

    The application's case ends with what a Save does at the page that was asked for in the turn, once the
    turned output's mask is published under it (save_in_the_turn): the selector refuses it, and the run plays
    on with its archive whole.
    """
    game, request = run.game, run.answers["request_in_turn"]
    run.write_corners()
    to = another_angle(game)
    snapshot = game.state / "s.png"
    before = hashlib.sha256(snapshot.read_bytes()).hexdigest()
    archive, reference = run.root / "selected-after-turn.mp4", run.root / "selected-after-turn-reference.mp4"
    recorded = "--options=video_out.output_video_path="
    desk, state = run.desk(), {}
    loaded = "Loaded scoreboard perspective polygon from config reload"
    asked = "runtime property playcropper0 scoreboard-reselect=1"

    def turn(_):
        state["epoch"], authorized = desk.authorize(to, "x1")
        assert authorized, state
        # The request has to land in the mask.
        return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit x1")
        # The stitcher's worker is making the turned output's mask.
        return RESELECT

    def in_the_turn(line):
        if request[0] == "refused":
            assert request[1] in line, line
            return run.mask_may_end()
        assert line.startswith(asked), ("A request while the output is being turned was not taken", line)
        return None

    def left(found):
        # The page of the request that was made in the turn shows the output the run is leaving. Declined.
        code, picture = selector(found, "/image")
        assert code == 200 and hashlib.sha256(picture).hexdigest() == before, (
            "The page asked for in the turn does not show the output the run is leaving", code)
        state["turned_under_the_page"] = game.rotation() == to
        code, body = selector(found, "/cancel", post=True)
        assert code == 200, (code, body[:200])
        return run.mask_may_end()

    def opened(found):
        assert game.rotation() == to, ("The page opened before the output was turned", game.rotation())
        assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
        code, body = selector(found, "/initial")
        assert code == 200, (code, body[:200])
        state["draft"] = json.loads(body)
        code, picture = selector(found, "/image")
        assert code == 200 and picture == snapshot.read_bytes(), "The page does not show the game's snapshot"
        state["picture"] = hashlib.sha256(picture).hexdigest()
        state["output"] = game.saved()["rink"]["stitched_output_generation"]
        # A piece of the turned picture, twice as wide as high: a board drawn from it is unlike the corner of
        # Program's picture it covers.
        state["points"] = run.reads.rectangle(snapshot)
        # The draft is the selector's own suggestion or none, and never the corners of the output the run
        # left; what the operator saves is not the suggestion.
        state["proposed"] = draft_of_no_corners(state["draft"], yaml.safe_load(CORNERS))
        assert state["proposed"] != state["points"], ("the operator's corners are the page's suggestion", state)
        code, body = selector(found, "/save", points=state["points"])
        assert code == 200, (code, body[:200])
        return None

    steps = [("HSTREAM_AMD_FRAME sequence=10 ", turn), (run.acknowledged(state, "epoch"), committed)]
    if request[0] == "refused":
        steps += [(line_starting("runtime command failed: "), in_the_turn)]
    else:
        steps += [(line_starting("runtime "), in_the_turn), (SCOREBOARD_SELECTOR.search, left),
                  (lambda line: CANCELLED in line, None)]
    steps += [(lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
              (after_frames(10), RESELECT), (SCOREBOARD_SELECTOR.search, opened), (lambda line: loaded in line, None)]
    try:
        # Four seconds of the recording, played to their end: the archive holds every pair of them.
        log = run.played(run.talk(run.live(recorded + str(archive), sinks="ENCODE_FILE", seconds=4, scoreboard="1"),
                                  steps, limit=400), steps, "a selection after a rotation")
    finally:
        desk.close()
    assert game.rotation() == to and not game.pending(), game.saved()["rink"]
    # The mask's pass saved the turned output's snapshot, and that is what the page showed.
    assert state["picture"] != before, "The page showed the snapshot of the output the run had left"
    assert "\npost-stitch-rotate-degrees:%g\n" % to in state["output"], state["output"]
    assert game.corners() == state["points"], ("The corners saved are not the ones chosen", game.corners())
    # The record names the run's output with every line of it. Another thread's line can stand between two.
    record = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
    first = [index for index, line in enumerate(log) if line.startswith(record)]
    assert len(first) == 1, ("Not one committed record", len(first))
    wanted, at = (record + state["output"]).split("\n"), 0
    for line in log[first[0]:first[0] + len(wanted) + 10]:
        if at < len(wanted) and line.rstrip("\n") == wanted[at]:
            at += 1
    assert at == len(wanted), ("The corners were not reported for the turned output", wanted[at:])
    # The launcher takes the one request and opens the one page; the application takes the request in the
    # turn too, whose page was declined.
    taken = 1 if request[0] == "refused" else 2
    assert len(said(log, asked)) == taken, ("The requests taken", said(log, "runtime property playcropper0 "))
    assert sum(bool(SCOREBOARD_SELECTOR.search(line)) for line in log) == taken, "The pages"
    assert not said(log, "HSTREAM_AMD_ROTATION status=dropped"), said(log, "HSTREAM_AMD_ROTATION ")
    played = last_record(log, "a selection after a rotation")
    # The same pairs launched at the turned rotation, which is the game's now, with the corners the selection
    # saved: every picture shows the board, and the selector is not asked.
    run.settle()
    if run.answers["corners_next_launch"] == "kept":
        assert game.corners() == state["points"], ("The next launch changed the corners", game.corners())
    else:
        assert game.corners() is None, ("The next launch kept the corners chosen on the turned output", game.corners())
        run.write_corners(json.dumps(state["points"]))
    shown = run.launch(run.live(recorded + str(reference), sinks="ENCODE_FILE", seconds=4, scoreboard="1"))
    run.on_shared_graph(shown, "the reference of a selection after a rotation")
    assert "/?token=" not in shown, ("The reference asked for its corners", shown[-3000:])
    apart = run.reads.boards(archive, reference)
    assert len(apart) == played, ("the archive's pictures and the run's pairs", len(apart), played)
    near, far = 3.0, 8.0
    drawn = next((index for index, value in enumerate(apart) if value < near), len(apart))
    page_at = [index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line)][-1]
    loaded_at = next(index for index, line in enumerate(log) if loaded in line)
    held = (frames(log[:page_at]), frames(log[:loaded_at]))
    result = dict(frames=played, drawn_from=drawn, held=held, corners=state["points"],
                  nearest=round(max(apart[drawn:], default=0), 2), other=round(min(apart[:drawn], default=0), 2),
                  request=request[0], next_launch=run.answers["corners_next_launch"],
                  proposed=bool(state["proposed"]))
    # The cropper held one picture for the page: the pairs completed before the page are ahead of it, and the
    # board is on it or on the next.
    assert held[0] <= drawn <= held[1] + 1 and drawn < len(apart), ("where the board is drawn from", result)
    assert max(apart[drawn:]) < near and min(apart[:drawn]) > far, ("the board behind the selection", result)
    if request[0] != "refused":
        result.update(turned_under_the_page=state["turned_under_the_page"], save_in_the_turn=save_in_the_turn(run))
    return result


def save_in_the_turn(run):
    """A Save at the page that was asked for while the output is being turned, by a program that takes such
    a request: the selector began on the output the run is leaving, the turned output's mask is published
    under its page, and the operator then saves corners there. The selector refuses the Save, because the
    stitched output is no more the one its page opened on. That is a selection that was not made: the run,
    which is writing an archive, says so with the selector's sentence and plays on, on the turned output,
    without corners, to a Stop in order and its last record; ITS ARCHIVE IS WHOLE, a picture for each pair
    the run says. The run leaves the game on the turned output, without corners, and the desk's claim as it
    was. A later launch of the game plays.

    The launcher's operator cannot come to it: the launcher refuses the request while the output is being
    turned, by name (the case's first launch holds that of the launcher).
    Returns what the launch did, with what its archive holds and what it left where a run works.
    """
    game = run.game
    run.settle()
    run.write_corners()
    to = another_angle(game)
    archive = run.root / "saved-in-the-turn.mp4"
    claim = (game.state / "game-operation.yaml").read_bytes()
    desk, state, saved = run.desk(), {}, {}
    work = Path(run.env["HM_OUTPUT_WORK_DIR"])

    def listed(directory):
        return {str(path.relative_to(directory)) for path in directory.rglob("*")} if directory.exists() else set()

    worked, held_state = listed(work), listed(game.state)

    def turn(_):
        state["epoch"], authorized = desk.authorize(to, "y1")
        assert authorized, state
        return run.mask_stands() + "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit y1")
        return RESELECT

    def page(line):
        # The mask may be published ahead of the page's announcement, at a program's own pace.
        if mask_published(line):
            state["masked"] = True
        return SCOREBOARD_SELECTOR.search(line)

    def opened(found):
        state["page"] = found
        return run.mask_may_end()

    def masked(line):
        return state.get("masked") or mask_published(line)

    def save(_):
        saved["before"] = dict(rotation=game.rotation(), pending=game.pending(), corners=game.corners())
        code, body = selector(state["page"], "/save", points=[[20, 20], [220, 20], [220, 120], [20, 120]])
        saved["answer"] = (code, (body.decode(errors="replace") if isinstance(body, bytes) else body)[:300])
        return None

    steps = [("HSTREAM_AMD_FRAME sequence=10 ", turn), (run.acknowledged(state, "epoch"), committed),
             (line_starting("runtime "), None), (page, opened), (masked, save),
             (lambda line: CANCELLED in line, None), (after_frames(10), "q")]
    try:
        result = run.talk(run.live("--options=video_out.output_video_path=" + str(archive),
                                   sinks="ENCODE_FILE", seconds=4, scoreboard="1"), steps, limit=400)
    finally:
        desk.close()
    code, log, taken = result
    text = "".join(log)
    left = dict(exists=archive.exists(), bytes=archive.stat().st_size if archive.exists() else None)
    if archive.exists():
        try:
            left["pictures"] = run.reads.archive(archive)["frames"]
        except Exception as unread:  # An archive that does not read is said, and fails below.
            left["unread"] = str(unread)[:200]
    # What the run left where a run works, and in the game's state, that was not there before it.
    left["work"] = sorted(listed(work) - worked)[:40]
    left["state"] = sorted(listed(game.state) - held_state)[:40]
    told = dict(save=saved.get("answer"), game_at_the_save=saved.get("before"), status=code, steps=taken,
                errors=said(log, "ERROR")[:4], masks=masks_made(log), pairs=len(said(log, "HSTREAM_AMD_FRAME ")),
                last=COMPLETE.findall(text), rotation=game.rotation(), to=to, pending=game.pending(),
                corners=game.corners(), claimed=game.claimed(), archive=left)
    assert saved.get("answer") and saved["answer"][0] != 200 and OUTPUT_CHANGED in saved["answer"][1], (
        "The selector's answer to a Save at the page asked for in the turn", told, text[-5000:])
    assert code == 0 and taken == len(steps), (
        "a Save at the page asked for in the turn", "the run's end", told, text[-5000:])
    log = run.played(result, steps, "a Save at the page asked for in the turn")
    not_saved(log, OUTPUT_CHANGED, "a Save at the page asked for in the turn", told)
    played = last_record(log, "a Save at the page asked for in the turn")
    assert game.rotation() == to and game.corners() is None and not game.pending(), (
        "the game behind a Save at the page asked for in the turn", told)
    assert (game.state / "game-operation.yaml").read_bytes() == claim, (
        "The run behind a refused Save changed the desktop's claim on the game")
    # The archive the run was writing: whole, under the name the line gave it, a picture for each pair.
    assert left["exists"] and "unread" not in left, ("The archive of a run behind a refused Save does not read", told)
    assert left["pictures"] == played, (
        "The archive of a run behind a refused Save does not hold a picture for each pair", played, told)
    # A later launch of the game, its board hidden, a second: it plays. Nothing the run left refuses it.
    later = run.launch(run.live(seconds=1))
    assert COMPLETE.search(later), ("A launch behind the run of a refused Save", later[-3000:])
    return dict(save=saved["answer"], frames=played, archive=left, masks=masks_made(log), later="plays")


def reading_option(run):
    """The launch option of a run that reads the scoreboard: a layout of one digit cell, and a thousand
    readings a second, which publish at every pair. What it reads is nobody's board: only whether a reading is
    published is held."""
    layout = run.root / "reading-layout.json"
    layout.write_text(json.dumps({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],
                                  "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}}))
    return ("--options=rink.scoreboard.readings.layout=%s,rink.scoreboard.readings.per_second=1000,"
            "rink.scoreboard.readings.log=true" % layout)


def reader_waits(log, begin=0, end=None):
    """The lines of `log` from `begin` to `end` at which the cropper's reader began to wait, and the lines at
    which it read again, each with the number of frames it had passed over."""
    end = len(log) if end is None else end
    return ([index for index in range(begin, end) if log[index] == READER_WAITS],
            [(index, int(READER_RESUMES.fullmatch(log[index])[1])) for index in range(begin, end)
             if READER_RESUMES.fullmatch(log[index])])


def read_through_turn(run):
    """A run that reads the scoreboard through a layout is turned, with the overlay hidden and the stitcher's
    tone on.

    The reader reads the launch's corners at every pair until the turn, which says that the stitcher left them
    untoned at the launch's rotation. The turned output's epoch retires them: the cropper drops them at that
    output's first picture, and no reading is published from the turned output until corners are chosen on it.
    The picture the selector held was stitched before they were chosen and is toned whole: the cropper keeps
    it and the pairs stitched before the hand-over from its reader, once, and says for how many frames. The
    stitcher is handed the chosen corners once and its epoch with them once, each program saying its two
    lines in its own order (ANSWERS, corners_handed), and the readings from then on are of frames it left
    untoned there. The turned output's own angle is then sent again, as the desktop sends it: an epoch without
    corners, under which the corners the stitcher was handed are the only thing that leaves the board untoned.
    The reader reads on at every pair.
    """
    game = run.game
    run.write_corners()
    to = another_angle(game)
    chosen = [[120, 110], [320, 110], [320, 190], [120, 190]]
    desk, state = run.desk(), {}

    def turn(_):
        state["epoch"], authorized = desk.authorize(to, "q1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit q1")
        return None

    def opened(found):
        assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
        code, body = selector(found, "/save", points=chosen)
        assert code == 200, (code, body[:200])
        return None

    def same(_):
        # The desktop's own call for the angle the completed output has. Its authorization comes back empty,
        # and the desktop then sends the epoch without one, and without corners.
        state["same"], authorized = desk.authorize(to, "q2")
        assert not authorized, state
        return "@set-properties " + EPOCH + state["same"]

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
        (after_frames(10), RESELECT),
        (SCOREBOARD_SELECTOR.search, opened),
        (lambda line: LOADED in line, None),
        (after_frames(20), same),
        (run.acknowledged(state, "same"), None),
        (after_frames(30), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(reading_option(run), TONED, seconds=20), steps, limit=400), steps,
                         "a rotation of a run that reads the scoreboard")
    finally:
        desk.close()
    assert game.rotation() == to and not game.pending() and game.corners() == chosen, game.saved()["rink"]

    def first(text, begin=0):
        return next((index for index in range(begin, len(log)) if log[index].startswith(text)), None)

    # The stitcher puts out no frame of the turned output before it has made that output's mask, and says so
    # when it has: every pair of the output the run leaves is completed ahead of that line, and every pair of
    # the turned output behind it. The cropper's own line for the corners it drops comes with the first of
    # those, before anything can be read from it.
    turned = first("runtime property " + EPOCH + state["epoch"])
    masked = first(MASK_MADE, turned or 0)
    dropped_at = first(CORNERS_DROPPED, masked or 0)
    loaded_at = first(LOADED, dropped_at or 0)
    again = first("runtime property " + EPOCH + state["same"], loaded_at or 0)
    assert None not in (turned, masked, dropped_at, loaded_at, again), (turned, masked, dropped_at, loaded_at, again)

    def between(text, begin, end):
        return sum(line.startswith(text) for line in log[begin:end])

    waiting, reading_again = reader_waits(log)
    pairs_before, before = between("HSTREAM_AMD_FRAME ", 0, masked), between(PUBLISHED, 0, masked)
    turned_pairs = between("HSTREAM_AMD_FRAME ", masked, loaded_at)
    quiet = between(PUBLISHED, masked, loaded_at)
    result = dict(frames=last_record(log, "a rotation of a run that reads the scoreboard"),
                  pairs_before=pairs_before, read_before=before, turned_pairs=turned_pairs, read_turned=quiet,
                  waited=[frames_over for _, frames_over in reading_again],
                  read_selected=between(PUBLISHED, loaded_at, again),
                  pairs_again=between("HSTREAM_AMD_FRAME ", again, len(log)),
                  read_again=between(PUBLISHED, again, len(log)))
    assert before == pairs_before >= 10, (
        "The launch's corners were not read at every pair of the output the run left", result)
    assert turned_pairs >= 10 and quiet == 0, (
        "A reading was published from the turned output before corners were chosen on it", result)
    # The reader waits once, from the picture the selector held to the first frame the stitcher left untoned
    # at the chosen corners, and publishes nothing meanwhile.
    selected = [index for index in waiting if loaded_at < index < again]
    read_from = [index for index, _ in reading_again if loaded_at < index < again]
    assert len(selected) == 1 and len(read_from) == 1 and selected[0] < read_from[0], (
        "The reader did not wait once, from the selection to the first frame left untoned at its corners",
        waiting, reading_again, result)
    assert between(PUBLISHED, loaded_at, read_from[0]) == 0, (
        "A reading was published from a frame stitched before the stitcher had the chosen corners", result)
    assert result["read_selected"] >= 10, ("The corners chosen on the turned output were not read", result)
    # Under the turned output's own angle the epoch names no corners. A stitcher that was not handed the
    # chosen ones tones the board there, and the reader waits again.
    assert waiting == selected and result["pairs_again"] >= 30 and result["read_again"] >= 15, (
        "The corners chosen on the turned output were not read under that output's own angle: the stitcher "
        "tones the board there", waiting, result)
    # The stitcher is given the launch's corners in its settings, without a line. The run's lines are the
    # selection's, with the corners as the cropper wrote them, behind the selection's record: the corners,
    # once, and the turned output's epoch again with them, once, because that epoch carries corners of its
    # own, none. Which of the two lines stands first is each program's own.
    corners = ",".join("%f" % value for point in chosen for value in point) + "\n"
    handed = [(index, name) for index, line in enumerate(log) for name, words in HANDED.items()
              if line.startswith(words)]
    assert sorted(name for _, name in handed) == ["epoch", "untoned"] and all(
        log[index] == HANDED[name] + corners and index > loaded_at for index, name in handed), (
            "The stitcher was not handed the corners chosen on the turned output, and its epoch with them, once each",
            [log[index] for index, _ in handed])
    assert tuple(name for _, name in handed) == run.answers["corners_handed"], (
        "the order of the run's two lines for the corners it hands its stitcher", [name for _, name in handed])
    result.update(handed=[name for _, name in handed])
    return result


def untoned_after_turn(run):
    """The board a reader samples on a turned output is as the cameras gave it. The stitcher tones the
    panorama and leaves the scoreboard's corners untoned where a reader reads them. A rotation's epoch carries
    corners of its own, none, and the stitcher puts those before corners it is handed: corners chosen on the
    turned output are handed to it as that epoch's own. The launch's tone is the largest exposure, a gain of
    2 ** 0.65. A pause keeps the board the reader samples, the stitched picture inside the cropper's corners.
    One is kept once the pairs stitched before the selection have passed. The turned output's own angle is
    then sent again, an epoch without corners, under which the corners the stitcher was handed are the only
    thing that leaves the board untoned, and a second board is kept. A third is kept after the exposure has
    been taken off the running stitcher: the three boards have the same levels, where a toned board would have
    them raised by the gain. Which of the run's two lines for the corners stands first is each program's own
    (ANSWERS, corners_handed); the cropper takes the corners once more behind both.
    """
    game = run.game
    run.write_corners()
    to = another_angle(game)
    output = game.saved()["rink"]["stitched_output_generation"]
    width, height = (int(value) for value in re.search(r"\noutput-size:(\d+)x(\d+)\n", output).groups())
    # The middle of the stitched picture: the rink, at whatever angle the output is turned to.
    left, top = (width - 300) // 2, (height - 150) // 2
    chosen = [[left, top], [left + 300, top], [left + 300, top + 150], [left, top + 150]]
    kept = run.root / "untoned-after-turn"
    # The run publishes its paused board only into a directory that is its user's alone.
    kept.mkdir(mode=0o700, exist_ok=True)
    gain = 2 ** 0.65
    desk, state = run.desk(), {}
    applied = "Loaded scoreboard perspective polygon\n"
    plain = "runtime property hmstitcher0 exposure=0\n"

    def turn(_):
        state["epoch"], authorized = desk.authorize(to, "u1")
        assert authorized, state
        return "@set-properties " + EPOCH + state["epoch"]

    def committed(_):
        desk.ask("commit u1")
        return None

    def opened(found):
        assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
        code, body = selector(found, "/save", points=chosen)
        assert code == 200, (code, body[:200])
        return None

    def keep(name, generation):
        def resume(_):
            state[name] = run.reads.levels(kept)
            return "@process-resume %d" % generation
        return resume

    def same(_):
        # The desktop's own call for the angle the completed output has: the epoch it then sends has no
        # authorization and no corners.
        state["same"], authorized = desk.authorize(to, "u2")
        assert not authorized, state
        return "@set-properties " + EPOCH + state["same"]

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", turn),
        (run.acknowledged(state, "epoch"), committed),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
        (after_frames(10), RESELECT),
        (SCOREBOARD_SELECTOR.search, opened),
        (lambda line: LOADED in line, None),
        # The pairs stitched before the stitcher was handed the chosen corners keep their tone. Sixty pairs
        # later the newest board is of a pair stitched after that.
        (after_frames(60), "@process-pause 1"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=1", keep("exposed", 1)),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=1", same),
        (run.acknowledged(state, "same"), None),
        # Sixty pairs later the newest board is of a pair stitched under the epoch without corners.
        (after_frames(60), "@process-pause 2"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=2", keep("given", 2)),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=2", "@set-properties hmstitcher0 exposure=0"),
        (plain, None),
        (after_frames(60), "@process-pause 3"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=3", keep("plain", 3)),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=3", None),
        (after_frames(5), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(reading_option(run), TONED, seconds=30), steps,
                                  env={"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}, limit=400), steps,
                         "a rotation of a run that reads a toned panorama")
    finally:
        desk.close()
    assert game.rotation() == to and not game.pending() and game.corners() == chosen, game.saved()["rink"]

    def level(levels):
        return sum(levels) / len(levels)

    exposed, own_angle, untouched = level(state["exposed"]), level(state["given"]), level(state["plain"])
    # What the same board would measure with the gain: each level raised by it, up to white.
    raised = level([min(255.0, value * gain) for value in state["plain"]])
    loaded_at = next(index for index, line in enumerate(log) if LOADED in line)
    handed = {name: [index for index, line in enumerate(log) if line.startswith(words)]
              for name, words in HANDED.items()}
    taken = [index for index in range(loaded_at, len(log)) if log[index] == applied]
    waiting, reading_again = reader_waits(log)
    result = dict(frames=last_record(log, "a rotation of a run that reads a toned panorama"),
                  exposed=round(exposed, 2), given=round(own_angle, 2), plain=round(untouched, 2),
                  with_gain=round(raised, 2), toned_pairs=frames(log[loaded_at:taken[0]]) if taken else None,
                  waited=[frames_over for _, frames_over in reading_again])
    assert raised - untouched > 12, ("The exposure does not show in the levels of this board", result)
    assert abs(exposed - untouched) < (raised - untouched) / 4, (
        "The board the reader samples after a selection on a turned output is toned", result)
    assert abs(own_angle - untouched) < (raised - untouched) / 4, (
        "The board the reader samples under the turned output's own angle is toned: the stitcher does not have "
        "the corners chosen on that output", result)
    # The reader waited once, for the pairs stitched before the hand-over, and not again.
    assert len(waiting) == 1 and len(reading_again) == 1 and waiting[0] < reading_again[0][0], (
        "The reader did not wait once, from the selection to the first frame left untoned at its corners",
        waiting, reading_again, result)
    # The stitcher was handed the corners and its epoch with them, in the program's own order, and the cropper
    # took the corners once more from the first frame that names them.
    corners = ",".join("%f" % value for point in chosen for value in point) + "\n"
    first, second = run.answers["corners_handed"]
    assert len(handed[first]) == 1 and len(handed[second]) == 1 and loaded_at < handed[first][0] < handed[second][0], (
        "The stitcher was not handed the chosen corners and its epoch with them, in this program's order", handed)
    assert all(log[handed[name][0]] == HANDED[name] + corners for name in handed), (
        [log[handed[name][0]] for name in handed])
    assert len(taken) == 1 and taken[0] > handed[second][0], (
        "The cropper did not take the chosen corners once more from the epoch's first frame", taken)
    return result


def selected_then_turned(run):
    """Corners chosen during a run are the stitcher's from then on, and corners saved just ahead of a rotation
    are the stitcher's before the epoch is. The stitcher's tone is on, and a run that reads the scoreboard is
    asked for a selection on the launch's output, whose epoch names no corners: the corners the stitcher is
    handed are the only thing that leaves the board untoned there. The cropper keeps the picture the selector
    held from its reader, and the reader then reads at every pair, which says that the stitcher left the
    chosen corners untoned. The run is asked for a second selection. With the page open the desk authorizes a
    rotation, the page is answered, and the epoch is sent. The launcher refuses it by name for as long as the
    selection is ending, and the case sends it again for every refusal; the application takes the first
    (ANSWERS, epoch_while_choosing). The stitcher takes corners as belonging to the rotation it has when it is
    handed them, so the run hands it the saved corners ahead of that epoch: the run's line for them stands
    before the epoch's acknowledgment. The turn then retires them.
    """
    game, answer = run.game, run.answers["epoch_while_choosing"]
    run.write_corners()
    to = another_angle(game)
    earlier = [[110, 105], [310, 105], [310, 185], [110, 185]]
    chosen = [[140, 120], [340, 120], [340, 200], [140, 200]]
    desk, state, process = run.desk(), {"refused": 0}, []
    refused = EPOCH_REFUSED + CHOOSING

    def chose_earlier(found):
        code, body = selector(found, "/save", points=earlier)
        assert code == 200, (code, body[:200])
        return None

    def opened(found):
        state["epoch"], authorized = desk.authorize(to, "n1")
        assert authorized, state
        code, body = selector(found, "/save", points=chosen)
        assert code == 200, (code, body[:200])
        return "@set-properties " + EPOCH + state["epoch"]

    def taken(line):
        if line.startswith(refused):
            assert answer[0] == "refused", ("An epoch behind an answered page was refused", line)
            state["refused"] += 1
            process[0].stdin.write("@set-properties " + EPOCH + state["epoch"] + "\n")
            process[0].stdin.flush()
            return False
        return line == "runtime property " + EPOCH + state["epoch"] + "\n"

    def committed(_):
        desk.ask("commit n1")
        return None

    steps = [
        ("HSTREAM_AMD_FRAME sequence=10 ", RESELECT),
        (SCOREBOARD_SELECTOR.search, chose_earlier),
        (lambda line: LOADED in line, None),
        (after_frames(30), RESELECT),
        (SCOREBOARD_SELECTOR.search, opened),
        (taken, committed),
        (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
        (after_frames(5), "q"),
    ]
    try:
        log = run.played(run.talk(run.live(reading_option(run), TONED, seconds=20), steps, limit=400,
                                  started=process.append), steps, "a selection saved just ahead of a rotation")
    finally:
        desk.close()
    assert game.rotation() == to and not game.pending() and game.corners() is None, game.saved()["rink"]
    turned = [index for index, line in enumerate(log) if line == "runtime property " + EPOCH + state["epoch"] + "\n"]
    handed = [index for index, line in enumerate(log) if line.startswith(HANDED["untoned"])]
    pages = [index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line)]
    reloads = [index for index, line in enumerate(log) if LOADED in line]
    assert len(pages) == 2 and len(reloads) == 2 and reloads[0] < pages[1], (pages, reloads)
    # From the first selection's save to the second page: the launch's output, at the corners chosen first.
    waiting, reading_again = reader_waits(log, reloads[0], pages[1])
    read_earlier = sum(line.startswith(PUBLISHED) for line in log[reloads[0]:pages[1]])
    result = dict(frames=last_record(log, "a selection saved just ahead of a rotation"), refused=state["refused"],
                  waited=[frames_over for _, frames_over in reading_again], read_selected=read_earlier,
                  lines_between=turned[0] - handed[-1] if turned and handed else None)

    def words(points):
        return HANDED["untoned"] + ",".join("%f" % value for point in points for value in point) + "\n"

    # The launch's output names no corners of its own. A stitcher that was not handed the chosen ones leaves
    # the launch's untoned and tones these: the reader waits until the second selection.
    assert len(waiting) == 1, (
        "The reader did not wait once for a frame left untoned at the corners chosen on the launch's output",
        waiting, reading_again, result)
    assert len(reading_again) == 1 and waiting[0] < reading_again[0][0] and read_earlier >= 15, (
        "The corners chosen on the launch's output were not read: the stitcher did not leave them untoned",
        waiting, reading_again, result)
    assert sum(line.startswith(PUBLISHED) for line in log[reloads[0]:reading_again[0][0]]) == 0, (
        "A reading was published from a frame stitched before the stitcher had the chosen corners", result)
    assert len(turned) == 1, ("the epoch's one acknowledgment", turned)
    assert answer[0] == "refused" or state["refused"] == 0, ("An epoch behind an answered page was refused", result)
    assert len(handed) == 2 and log[handed[0]] == words(earlier) and reloads[0] < handed[0] < pages[1], (
        "The stitcher was not handed the corners chosen on the launch's output", [log[index] for index in handed])
    assert log[handed[1]] == words(chosen) and handed[1] < turned[0], (
        "The stitcher was not handed the saved corners ahead of the epoch", [log[index] for index in handed], result)
    # The launch's output has an epoch without corners of its own: the stitcher keeps it.
    assert not said(log, HANDED["epoch"]), (
        "The launch's epoch was given again with the saved corners", said(log, HANDED["epoch"]))
    return result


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
