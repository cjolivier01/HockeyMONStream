#!/usr/bin/env python3
"""The scoreboard's cases, for the AMD launcher and for the one application.

    AmdScoreboardCases.py CLI [--one] [--launcher=LAUNCHER] [--finalizer=FINALIZER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER, or, with `--one`, the one application (`hstream-cli-one`), which plays that graph
and is asked nothing. LAUNCHER is the launcher's program beside the one application: where a case holds what
a launch reads or draws, the same line is then played by the launcher too, and the two are compared.
FINALIZER is the program a managed run is made by (`hstream-finalize`): the one case that is a managed run,
`turn_page_managed`, starts its line through it and asks for it by name where it is not given.

The cases are the lifecycle harness's (AmdProgramLifecycleTest.py: `scoreboard_saved`, `scoreboard_select`,
`scoreboard_reselect`, `scoreboard_faults`) and the page behind a calibration of the launcher's calibration
test (AmdOnePassCalibrationTest.py), as functions of a program and its role, each on a game of its own so
that a case can be played alone; and what no case of the launcher's holds: both forms of a scoreboard in
use into the sink that discards and beside a preview, the generated graphic at saved corners, the
panorama's line with a layout in use, a first picture's page under a preview, corners that a forced
calibration retires, the page where the graph the line asks for calibrates (made again, and kept), the
page behind a calibration under a preview and beside an archive, a new alignment over four real corners
of the game's file, and the picture a paused run keeps for the layout's editor
(HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on each set of sinks.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case
names what each program says (ANSWERS): those are the differences between the two, and nothing else is.

Not written here, because they are the launcher's own and the lifecycle harness keeps them: the default
runner's refusal of the footer's two commands; every refusal "while the selector is open" but the one this
file reads against the application (`reselect_setting`); the batch that asks for a selection and sets the
cropper; the aborts; and what the standard CLI admits of a game without corners. A request before a
one-pair run's only picture is here the first picture's own page (`stop_at_first`): the application reads
its input once its pipeline plays, so no request can be put before that picture.

The page is the selector's local page, which the desktop's dialog and a browser open. The run prints its
address and the case answers it by HTTP as they do: no display and no browser.

CAMERA_CASES are the board's own camera's (`scoreboard_camera`, `scoreboard_readings`, and a Stop), by role: the
one application plays that camera from unit 31i on, and either role is asked for them. `camera_read` holds the
readings of the four displays, and not the archive's pictures, which the lifecycle harness's case holds too.
`camera_stop` stops a run twenty pairs in, into each of three sets of sinks; how many pairs come out behind the
Stop is each program's own (ANSWERS, camera_stop). `camera_pause` stops the process for twice the camera's own
deadline and holds the archive whole. `camera_seek` moves a run that reads the camera forward and back: each
run of pairs a seek starts reads the camera at the new place, at the game's time of the program's own clock
(ANSWERS, camera_clock). `camera_refused` launches six cameras a run cannot play: each program says why in
its own place and with its own status (ANSWERS, camera_refused). `camera_second` is ten seconds with a camera
of 1920 by 1080, a third decoder beside the two cameras': it holds that the run plays and reads, and says
the run's rate and the card's memory. `camera_layout` plays the camera under the variable of the layout's
editor, which the desktop sets for every launch: a pause of the process keeps the camera's picture of the
board, and a run whose board is neither drawn nor read plays to its limit.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR that has its rink mask and its stitched snapshot, with two seconds and more of recording
behind the start; ffprobe and ffmpeg; PyYAML; for `after_calibration` Hugin's tools and the rink model. The
model cache is HSTREAM_AMD_TEST_MODEL_CACHE where that is set. A first selection waits for the proposal's
model: HM_SCOREBOARD_ONNX_MODEL names it, so that no launch fetches it; without it the draft is empty,
which the cases take. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there.

amd_scoreboard_case_test plays every case but the camera's against a stand-in program
(AmdScoreboardStandIn.py): no GPU.
"""

from collections import namedtuple
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import queue
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.error
import urllib.request
import uuid

import yaml

from AmdOnePassCalibrationTest import launch as calibration_line
from AmdOnePassCalibrationTest import set_saved_scalar
import AmdProgramLifecycleTest as harness

CASES = [
    # A scoreboard in use on a line.
    "saved_archive", "forms_discard", "forms_preview", "graphic_archive", "panorama_layout", "hidden_scale",
    # The selector, at the first picture and on request.
    "select_unattended", "select_request", "select_declined", "select_first", "reselect_capture", "reselect_open",
    "reselect_setting", "reselect_replace", "second_request", "stop_at_first", "stop_first_archive",
    "stop_page_archive", "wait_at_end", "save_refused", "save_refused_archive", "detached", "request_at_launch",
    "refused_first_picture", "select_first_preview",
    # The page behind a calibration.
    "after_calibration", "own_graph", "kept_graph", "calibration_preview", "calibration_preview_archive",
    "calibration_preview_paced", "calibration_archive", "page_held_archive", "alignment_over_corners",
    # The page behind a turn of the saved output.
    "turn_page", "turn_page_preview", "turn_page_preview_archive", "turn_page_archive", "turn_unattended",
    "turn_page_managed",
    # The picture a paused run keeps for the layout's editor.
    "layout_discard", "layout_preview", "layout_preview_discard", "layout_archive", "layout_preview_archive",
    "layout_panorama", "layout_panorama_preview", "layout_pause_page", "layout_calibration", "layout_turned"]
# The board's own camera, which either program plays (unit 31i). No stand-in makes a recording's colours:
# the cases are a device's, and the cases' own test plays none of them.
CAMERA_CASES = ["camera_drawn", "camera_read", "camera_stop", "camera_pause", "camera_seek", "camera_refused",
                "camera_second", "camera_layout"]
# The stitched archive's file, and its scaling filter, which the launcher asks a launch to name.
STITCHED_OUTPUT = "--options=pipeline.sink5.output-file="
STITCHED_FILTER = "--options=pipeline.sink5.interpolation-method=default"

# The desktop's channels of a Program launch and of a stitched playback, and a launch that plays no sound.
WINDOWS = ["--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program"]
PANORAMA_WINDOWS = ["--ui-preview-windows=stitched:1002", "--ui-preview-active=stitched"]
SILENT = "--options=pipeline.hmaudio.enable=0"
# A launch that calibrates names only the settings the calibration's table opens: not the sound's switch,
# but the device its sound is played to, which here plays nothing.
UNHEARD = "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"
SHOWN = "--options=pipeline.hmplaycropper.show-scoreboard=1"
HIDDEN = "--options=pipeline.hmplaycropper.show-scoreboard=0"
# A rotation that is not the saved output's: a launch at it turns the saved output. And a second one, which
# turns the output the first left.
TURN = "--stitch-rotate-degrees=1.5"
TURN_AGAIN = "--stitch-rotate-degrees=2.5"
# The selector's word for a draft it proposes itself, on a game that has no saved corners, where its model is
# there: a host without the model gets no draft.
SUGGESTED = "Suggested scoreboard corners. Review or adjust them, then save."


def draft_of_no_corners(draft, retired):
    """A page's draft where the game has no saved corners: a suggestion of the selector's, under its own word,
    or none; never the corners of the output the run left (`retired`), which are the game's no more. Returns
    the points the page proposed."""
    points, message = draft.get("points") or [], draft.get("message")
    assert not retired or points != retired, ("the draft holds the corners of the output the run left", draft)
    assert bool(points) == (message == SUGGESTED), ("the draft and the page's word for it", draft)
    return points


# What the shared cropper says, without corners, in the description a paused run keeps for the layout's
# editor. A launch that turns plays on the shared graph in both programs.
NO_CORNERS = "Select the four scoreboard corners first."
# What the shared library says in that description on the panorama's line, where the stitched output a frame
# names is not the one the corners it was given are of, or it was given none (scoreboard/PausedLayoutFrame.cpp,
# ObserveStitched).
OTHER_OUTPUT = "Select the scoreboard corners for the current stitched output."

PAGE = harness.SCOREBOARD_SELECTOR.search
ASKED = "@set-property playcropper0 scoreboard-reselect=1"
TAKEN = "runtime property playcropper0 scoreboard-reselect=1\n"
LAYERS = "playcropper0 player-drawing-layers"
BUSY = "runtime command failed: " + LAYERS + ": the scoreboard selector is open\n"
COMMITTED = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
READING = "HSTREAM_SCOREBOARD_READING "
LAYOUT_READY = "HSTREAM_SCOREBOARD_LAYOUT_READY source="
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete"
# The application's record of the time its restart took, which says where it kept the graph that calibrated.
KEPT = "HSTREAM_TIMING scope=calibration step=restart "
UNSELECTED = ("Scoreboard readings require saved scoreboard corners. Select the board before running with prompts "
              "disabled.")
BIND_HOST = "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0"
SNAPSHOT_CHANGED = "Stitched snapshot changed while the scoreboard selector was open"
# What the application's configurator says of a scoreboard's scale that is not positive.
SCALE = "Scoreboard scale must be finite and positive"
# What a timed run says when its position has stood for a minute and it ends itself.
STOOD = "Timed run saw no video-time progress for"
PNG = b"\x89PNG\r\n\x1a\n"

# Where the cases' game has a scoreboard of its own, dark on a white wall, and a piece of its ice, twice as
# wide as high as a board is: as shares of the stitched canvas.
WALL, ICE = (0.857, 0.076, 0.926, 0.14), (0.389, 0.43, 0.437, 0.522)
ZEROS = [[0, 0]] * 4
# The corners the cases choose on the canvas of a game they calibrate themselves, which is 2048 wide.
SMALL, SMALLER = [[100, 20], [300, 20], [300, 120], [100, 120]], [[10, 10], [200, 10], [200, 100], [10, 100]]

# The stages of a solve and of a rink mask, by the names the stitcher's records give them.
SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
MASK = "rink-mask"

# A layout of one digit: what a reader needs to read a board, whatever the board shows.
LAYOUT = {"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],
          "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}}

# What each program says where the answer is the launcher's own.
#   first          the request the launch's own channel is announced under (the preview's cases have the
#                  account): the launcher's 1, the application's 2
#   seek           a seek while a selection is pending. The launcher refuses it by its own word. The
#                  application's sinks answer that no seek is admitted then, and its one word for every run a
#                  seek does not move follows
#   setting        a setting of the cropper while the page is open, which the cropper takes under the lock
#                  its selector holds. The launcher refuses it by name at once (`refused`). The application
#                  sets it without a question: its main context waits inside the cropper until the operator
#                  has answered, reads no command meanwhile, and the setting is taken then (`waits`)
#   stale_overlay  an overlay that names another stitched output beside the corners it gives: the launcher
#                  refuses the launch, with a status and words, and writes nothing (`refuses`). The
#                  application's rule goes by the output the game has saved: it plays the launch and draws
#                  the overlay's board (`plays`)
#   zeros_overlay  the four zeros by an overlay over a game whose own file holds corners. The launcher's
#                  resolver reads the launch's corners as the zeros and draws nothing (`off`). The
#                  application's configurator hands its cropper no corners for the zeros, and a cropper
#                  without corners reads the game's own file: the game's board is drawn (`game`)
#   hidden_scale   a setting the application's configurator refuses of every scoreboard, here a scale that is
#                  not positive, on a launch whose board is neither drawn nor read. The launcher asks nothing
#                  of a scoreboard's settings there and plays (`plays`). The application's start-up opens the
#                  line, and its configurator ends the launch once the game is claimed, with its status and
#                  its sentence (`ends`, with the status)
#   save_refused   the status of a run whose Save the selector refused, and how the run names the cropper
#                  with the selector's sentence: the launcher's own line, the application's error of the
#                  element
#   unattended     a launch that would end at its first picture behind the claim: a layout in use on a game
#                  without corners with nobody to ask, and a bind host the selector turns down. The launcher
#                  plays to that picture and ends there (`first-picture`, with its status); the application
#                  refuses the launch before it claims the game (`claim`, with its status), in the same
#                  sentence
#   at_launch      whether a request that is in the input when the run is launched is taken before the first
#                  picture, so that the request's page and that picture's own follow each other with no pair
#                  between: the launcher reads its input first; the application once its pipeline plays
#   stop_counted   whether the pairs a program shows behind a Stop with a page open are a number its order
#                  makes: the launcher finishes the pair that waited; the application ends its sources some
#                  time behind the Stop it reads
#   timeline       whether a run that reads a board keeps its readings' timeline: the launcher keeps none
#   restart        the records of a calibration's end and of the playback that follows, in their order
#   remade         the lines a program says where the graph the line asks for calibrates and is made again:
#                  the launcher calibrates in passes and has none; the application retires that graph and
#                  makes it again, behind the calibration's completion and ahead of the restart's record
#   completion     the stages a completion asked of a calibrated game says: none by the launcher; the
#                  application says the rink mask complete
#   kept           whether a program says that it kept the graph that calibrated, where the launch plays from
#                  the recording's beginning and is not paced: the application's record of its restart's
#                  time says so, and it makes no graph again; the launcher calibrates in passes from any
#                  start and says no such record
#   pause_solve    a pause of the process sent while a launch's solve runs, and what it keeps with the
#                  layout's variable. The launcher reads no command while it calibrates: the pause is
#                  prepared behind the calibration's completion, ahead of the restart's record (`behind`),
#                  and its cropper, which has no corners, says so in the description it keeps. The
#                  application reads its commands while a pass runs: the pause is prepared at once, ahead
#                  of the solve's end (`at once`), and the pass, which has no cropper, has no frame yet
#   commands       the line a program says where it begins to read its commands. The application says it
#                  once its pipeline plays, which no sink of its waits a picture for: the line stands
#                  before a first picture's page on every set of sinks. The launcher reads its input from
#                  the launch on and says none
#   stitched_alone Program's line into the stitched archive alone on a game that is calibrated first. The
#                  cases ask the launcher for its shared graph on a line that plays and for no graph on one
#                  that calibrates first; the launcher's own choice there has no stitched archive, and it
#                  refuses the line as written before it calibrates anything (`refuses`, with its status and
#                  its words). The application has the one graph: it calibrates, opens the page and writes
#                  the panorama's file (`plays`)
#   restart_pair   where a launch's first pair stands against the record of its restart, behind a
#                  calibration with no page: the launcher acknowledges the restart at its first pair, whose
#                  record may stand ahead of the restart's (`ahead`); the application says the restart's
#                  record first (`behind`)
#   managed_new    a managed run's line of a new game, which has no state directory: the application's
#                  start-up refuses it before the claim, by that name, ahead of every question of a
#                  scoreboard (`refuses`, with its status and its words). The launcher is given none (None)
#   panorama_turn  the panorama's line at another rotation than the saved output's: the application's
#                  configurator retires the game's corners with the output they were chosen on (`retires`);
#                  the launcher's stitched playback leaves the game its corners (`keeps`)
#   managed_page   the page behind a calibration in a managed run (`HSTREAM_JOB_MANIFEST`), on a launch that
#                  writes an archive and is asked a completion, which it makes in the graph its line asks for.
#                  Under a manifest the one application plays that page under a preview behind a calibration
#                  made in passes, and on no other managed run (the window's cases play it, unit 30n):
#                  its start-up refuses the launch before it claims the game (`refuses`, with its status and
#                  its words). The launcher is given no such launch here: a managed run of the launcher's is
#                  its finalizer's, which these cases do not start (None)
#   managed_turn_page
#                  the same page behind a turn of the saved output, on a launch with no preview: the same
#                  refusal, in the turn's words
#   managed_turn_preview
#                  the page behind a turn of the saved output in a managed run under a preview beside the
#                  Program archive, which is the desktop's Play with an export on behind a Rotation control
#                  that was moved: each program plays it under the finalizer (`plays`)
#   handed         a new alignment made in the graph the launch asks for (a rink mask of the first frame)
#                  over four real corners of the game's file, of a game under a saved owner with none of its
#                  six mapping files left. The application's configurator takes nothing out of its document
#                  ahead of that alignment and would hand its cropper the corners of the output the launch
#                  replaces, which then asks nobody: the start-up refuses the launch before it claims the
#                  game (`refuses`, with its status, its words and its reason for the solve). The launcher
#                  removes what depends on the alignment first, solves, and asks (`asks`)
#   camera_clock   the game's time a camera's picture is asked for, which is the time of a reading under the
#                  camera. The launcher gives its cropper the first pair's own time, and a picture's time is
#                  that and the time since (`pair`). The application's cropper counts frames on the game's
#                  grid from the place the launch asked for: the first picture's time is the first frame of
#                  that grid at or after the place (`grid`), by the shared configurator's lines. The two lie
#                  under one frame of the game apart
#   camera_stop    a Stop in a run whose scoreboard is the board's own camera, beside a stitched archive,
#                  whose pictures are taken before the cropper. The launcher drains the pairs under way:
#                  every pair it stitched comes out of Program too, and the two archives hold as many
#                  pictures (`drains`), which the case holds. The application's stop cancels the camera
#                  first, and its cropper hands on none of the pairs it has not handed on by then: the
#                  stitched archive holds those pairs and Program's does not. How many they are is the run's,
#                  none among them, and the case holds no number: it says the one it found (`unheld`)
#   camera_refused a camera the run cannot play: the status, and the words for a live camera and for a
#                  recording that has ended before the launch's start. The launcher ends with status 1, a
#                  live camera in its own sentence and an ended recording at its first picture, in the
#                  camera's; the application refuses each before it claims the game, with status 78, a live
#                  camera by name and an ended recording as a launch that would end at its first picture.
#                  What the camera's reader and the launcher's resolver refuse is said in their words by both
ANSWERS = {
    "launcher": dict(
        first=1, seek="HSTREAM_SEEK status=failed generation=%d reason=scoreboard-selection\n", setting="refused",
        stale_overlay=("refuses", 1, "belongs to another stitched output"), zeros_overlay="off",
        hidden_scale=("plays",),
        save_refused=(1, "hstream-cli:"), unattended=("first-picture", 1), at_launch=True, stop_counted=True,
        timeline=False,
        restart=[("calibration", "complete"), ("playback-restart", "started"), ("playback-restart", "complete")],
        remade=[], completion=[], kept=False,
        pause_solve=("behind", "Select the scoreboard corners for this recording."),
        commands=None, stitched_alone=("refuses", 1, "AMD Program has no stitched archive sink"),
        managed_page=None, managed_turn_page=None, managed_turn_preview=("plays",), managed_new=None,
        panorama_turn="keeps", restart_pair="ahead",
        handed=("asks",), camera_clock="pair", camera_stop="drains",
        camera_refused=dict(status=1, live="Recorded game sources require a recorded scoreboard camera",
                            ended="No scoreboard frame covers the requested output time")),
    "one": dict(
        first=2, seek="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active\n",
        setting="waits", stale_overlay=("plays",), zeros_overlay="game", hidden_scale=("ends", 3),
        save_refused=(13, "ERROR from playcropper0:"),
        unattended=("claim", 78), at_launch=False, stop_counted=False, timeline=True,
        restart=[("calibration", "complete"), ("playback-restart", "complete")],
        remade=["Destroy pipeline", "Recreate pipeline"], completion=["rink-mask"], kept=True,
        pause_solve=("at once", "Waiting for a current scoreboard frame."),
        commands="Runtime commands:", stitched_alone=("plays",),
        managed_page=("refuses", 78, "selecting the scoreboard's corners behind a calibration in a managed run"),
        managed_turn_page=("refuses", 78,
                           "selecting the scoreboard's corners behind a turn of the saved output in a managed run"),
        managed_turn_preview=("plays",),
        managed_new=("refuses", 78, "a managed run of a game that has no state directory"),
        panorama_turn="retires", restart_pair="behind",
        handed=("refuses", 78,
                "selecting the scoreboard's corners behind a new alignment made in the launch's own graph",
                "(a file of the alignment is missing)"),
        camera_clock="grid", camera_stop="unheld",
        camera_refused=dict(status=78, live="a live scoreboard camera (rink.scoreboard.camera.uri)",
                            ended="a launch that would end at its first picture: the scoreboard camera's "
                                  "recording is ")),
}

# How long the operator takes, in seconds: a long look, which is longer than the 30 s a run gives each wait
# of its own; a look at a capture; the time every picture ahead of the page has been drawn in; and how long a
# setting is watched to stay unanswered. The most a launch may take, and the most a run takes to end once
# its cropper has refused the operator's answer. And how long a page behind a calibration stands open where an
# operator answers at a person's pace: past the sixty seconds the application's watch gives a timed run that
# says no progress. A stand-in's test gives its own.
Pace = namedtuple("Pace", "hold look settle wait patience ends stands", defaults=(90.0,))
PACE = Pace(hold=32.0, look=2.0, settle=1.0, wait=5.0, patience=900, ends=30.0)

# How a run's files are read, where a stand-in's test gives readers of its own: an archive's pictures, their
# size, and that it is whole; which board each picture of an archive shows, among archives of the same pairs
# launched with one board each; how far a board's squares and the others differ between two archives; how
# far two archives differ at their most; the generated graphic's panel and lettering in an archive; and the
# picture a paused run kept, as its description and its grey levels.
Reads = namedtuple("Reads", "frames size whole shown squares same panel frame")

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def ask(found, path, points=None, post=False):
    """One request of the selector's page, as the desktop's dialog and a browser make them, with no proxy.

    `found` is the match of the line that announced the page. Corners are posted, as the page's Save posts
    them; `post` posts without any, as its Cancel does. Returns the answer's status and body; a page that has
    closed refuses the connection, which is status 0.
    """
    origin, token = found.group(1), found.group(2)
    post = post or points is not None
    body = json.dumps({"points": points}).encode() if points is not None else b"" if post else None
    request = urllib.request.Request(origin + path + "?token=" + token, data=body, method="POST" if post else "GET")
    if post:
        request.add_header("Origin", origin)
        request.add_header("Content-Type", "application/json")
    try:
        with OPENER.open(request, timeout=30) as answer:
            return answer.status, answer.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except (urllib.error.URLError, OSError):
        return 0, b""


class After:
    """A step's time: this many seconds after the step before it was taken, or after the launch."""

    def __init__(self, seconds):
        self.seconds = seconds


class More:
    """A step's time: this many frame records after the step before it was taken."""

    def __init__(self, frames):
        self.frames = frames


Run = namedtuple("Run", "code log taken left")


def text_of(run):
    return "".join(line for _, line in run.log)


# A word for a stand-in's launch alone: its case writes into its input at the launch. The AMD launcher reads its
# input before its first picture, so on a device the request is there when the cropper first asks; a stand-in
# in the launcher's role that finds this word waits for its input at the launch, where it would otherwise
# take what its reader had put there by then, and a case's row of the launcher's order was decided by a pace.
INPUT_AT_LAUNCH = "STAND_IN_INPUT_AT_LAUNCH"


def play(args, env, steps=(), patience=900, first=None):
    """One launch, read to its end.

    `steps` are (when, act) pairs, each taken once, in the order given. `when` is a number of frame records
    the run has printed in all; More(n), that many since the step before; After(s), that many seconds after
    the step before; a text a line begins with, where one that ends in a newline is the whole line; or a
    function of a line that returns something true for it. A line answers one step. `act` is nothing, a text
    that is sent as a line, or a function of the process and of what `when` found, which may return such a
    text. `first` is written to the run's input before anything is read.

    Returns the exit code; every line with the time it was read at; for each step taken the time, the lines
    read by then and the frame records among them; and the processes the launch left behind: it is started
    in a session of its own, and whatever is still in that session when it has ended is one. A run that
    outlives `patience` seconds is killed, and that fails. A launch ends with the test that made it
    (AmdProgramLifecycleTest.py, launched_apart).
    """
    process = harness.launched_apart(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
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
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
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


def device_reads():
    """The readers of a run on a device: the lifecycle harness's own measures of an archive."""
    def frames(path):
        return int(harness.video_stream(path)["nb_frames"])

    def size(path):
        video = harness.video_stream(path)
        return int(video["width"]), int(video["height"])

    def shown(path, references):
        # The two places the cases' boards are drawn in: a tenth of the width at the upper left, and at the
        # upper right.
        width, _ = size(path)
        board = (width // 10, width // 20)
        regions = [(board[0], board[1], 0, 0), (board[0], board[1], width - board[0], 0)]
        return harness.board_states(path, references, regions)[0]

    def squares(marked, plain):
        # Square by square, as the harness's `scoreboard_saved`: the least difference over the frames of the
        # board's squares, and the greatest of every other square.
        width, _ = size(plain)
        board, tile = (width // 10, width // 20), 48
        assert board[0] % tile == 0 and board[1] % tile == 0, ("the board does not fill whole squares", board)
        columns, rows, least, greatest = harness.tile_differences(marked, plain, tile)
        across, down = board[0] // tile, board[1] // tile
        inside = min(least[row * columns + column] for row in range(down) for column in range(across))
        outside = max(greatest[row * columns + column]
                      for row in range(rows) for column in range(columns) if not (column < across and row < down))
        return inside, outside

    def same(one, other):
        return max(harness.tile_differences(one, other, 48)[3])

    def panel(path):
        # The generated graphic beside a real board of a tenth of the width at the upper left, as the
        # harness's `scoreboard_readings` finds it: the panel's navy, and the home team's lettering.
        width, height = size(path)
        zoom = max(.74, min(width / 1920, height / 1080))
        navy, _ = harness.colour_share(path, (8, 4, int(120 * zoom) + width // 10, int(20 * zoom)), (12, 23, 41), 25)
        margin = min(14 * zoom, .02 * min(width, height))
        region = (2 * int(28 * zoom), 2 * int(10.5 * zoom), int(margin + 12 * zoom) + width // 10, int(8 * zoom))
        ink, _ = harness.colour_share(path, region, (255, 32, 224), 65)
        return navy, ink

    def frame(directory):
        described = json.loads((directory / "frame.json").read_text())
        levels = subprocess.run(
            ["ffmpeg", "-nostdin", "-v", "error", "-i", str(directory / "frame.png"), "-vf", "format=gray",
             "-frames:v", "1", "-f", "rawvideo", "-"], stdout=subprocess.PIPE, check=True, timeout=60).stdout
        return described, levels

    return Reads(frames, size, lambda path, count: harness.verify_clip(path, count), shown, squares, same, panel,
                 frame)


class Context:
    """What the cases are played with: the program and its role, the launcher beside it, the game, where to
    write, and how a run's files are read. A stand-in's test gives its own readers, rate and pace."""

    def __init__(self, cli, application, game, start, directory, rate=None, pace=PACE, reads=None, launcher=None,
                 stand_in=False, finalizer=None):
        self.cli, self.application, self.launcher = cli, application, launcher
        # The program a managed run is made by, where a case is one.
        self.finalizer = finalizer
        # The program is a stand-in: a launch whose case writes into its input at the launch is told so
        # (INPUT_AT_LAUNCH). A device's launch is told nothing.
        self.stand_in = stand_in
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.period = Fraction(10**9) / self.rate
        self.pace = pace
        self.reads = reads or device_reads()
        self.cache = harness.program_fake_cache(self.directory)
        self.source = Path(os.environ["HM_GAME_DIR"]) / game


def readings_of(run):
    """The reading records a run printed, each as its text and as what it says."""
    found = []
    for _, line in run.log:
        if line.startswith(READING):
            text = line[len(READING):].strip()
            found.append((text, json.loads(text)))
    return found


def pairs_of(lines):
    return [int(re.search(r" time-ns=(\d+)", line).group(1)) for _, line in lines
            if line.startswith("HSTREAM_AMD_FRAME ")]


def prepared(generation):
    return "HSTREAM_PROCESS_PAUSE status=prepared generation=%d\n" % generation


def resumed(generation):
    return "HSTREAM_PROCESS_PAUSE status=resumed generation=%d\n" % generation


def ready(channel, request):
    return "HSTREAM_PREVIEW channel=%s status=ready generation=%d " % (channel, request)


def cancelled(line):
    return "Scoreboard selection cancelled; keeping previous selection" in line


def loaded(line):
    # The cropper reads back what a selection saved. A launch with saved corners says the first four words
    # alone.
    return "Loaded scoreboard perspective polygon from config reload" in line


def output(path):
    return "--options=video_out.output_video_path=" + str(path)


def archives_under(directory):
    """The video files a launch wrote below the directory its output goes to."""
    return sorted(path for path in Path(directory).rglob("*")
                  if path.suffix.lower() in (".mp4", ".mkv") and path.is_file() and not path.is_symlink())


def canvas_of(state):
    """The stitched canvas of a game's saved calibration, as its provenance names it."""
    named = dict(line.split("=", 1) for line in (state / "stitching_canvas_provenance").read_text().splitlines()
                 if "=" in line)
    return int(named["canvas-width"]), int(named["canvas-height"])


def box(canvas, left, top, right, bottom):
    width, height = canvas
    return [[int(width * left), int(height * top)], [int(width * right), int(height * top)],
            [int(width * right), int(height * bottom)], [int(width * left), int(height * bottom)]]


class Operator:
    """What the operator does at a page: looks at it, waits, and saves corners or cancels.

    As a step's act it looks at the page: its draft, which starts from `starts_from` where that is given, and
    its picture, the game's stitched snapshot byte for byte. Then it waits `hold` seconds and answers, and
    `then` is sent to the run. With `leave_open` the page is left unanswered and `then` goes out at once; a
    later step's `answer` waits `hold` seconds and answers the page.
    """

    def __init__(self, case, points=None, cancel=False, hold=0, starts_from=None, then=None, leave_open=False):
        self.case, self.points, self.cancel, self.hold = case, points, cancel, hold
        self.starts_from, self.then, self.leave_open = starts_from, then, leave_open
        self.page = self.draft = None
        # How long the look took, from the step that found the page to the moment `then` goes out.
        self.took = 0.0

    def __call__(self, process, found):
        case, began = self.case, time.monotonic()
        assert found.group(0) not in case.pages, (case.name, "the page of an earlier selection was announced again")
        case.pages.append(found.group(0))
        self.page = found
        code, body = ask(found, "/initial")
        assert code == 200, (case.name, "the page's draft", code, body[:200])
        self.draft = json.loads(body)
        if self.starts_from is not None:
            # A selection of a game with corners starts from them, and one of a game switched off from none.
            assert self.draft["points"] == self.starts_from, (case.name, "the draft", self.draft, self.starts_from)
        code, picture = ask(found, "/image")
        # The page shows the game's stitched snapshot: a PNG of the saved canvas, byte for byte.
        assert code == 200 and picture[:8] == PNG, (case.name, "the page's picture", code)
        assert struct.unpack(">II", picture[16:24]) == canvas_of(case.state), (
            case.name, "the picture's size", picture[16:24], canvas_of(case.state))
        assert picture == (case.state / "s.png").read_bytes(), (case.name, "the page does not show the game's snapshot")
        if not self.leave_open:
            self.answer()
        self.took = time.monotonic() - began
        return self.then

    def answer(self, process=None, found=None):
        if self.hold:
            time.sleep(self.hold)
        if self.cancel:
            code, body = ask(self.page, "/cancel", post=True)
        else:
            code, body = ask(self.page, "/save", points=self.points)
        assert code == 200, (self.case.name, "the page's answer", code, body[:200])
        return None

    def closed(self):
        # A page that has been answered, or whose run has gone, takes no further request.
        return ask(self.page, "/initial")[0] == 0


class Case:
    """One case's game, and the launches made on it: a private copy of the cases' game, or, `bare`, a game
    that holds the two cameras' recordings and nothing else, as links, which the case's launches calibrate."""

    def __init__(self, context, name, bare=False):
        self.context, self.name, self.bare = context, name, bare
        self.directory = context.directory / (name + "-" + context.role)
        if bare:
            self.root = self.directory / "games"
            game = self.root / context.game
            cameras = yaml.safe_load((context.source / "_hockeymon" / "config.yaml").read_text())["game"]["videos"]
            for side in ("left", "right"):
                for chapter in cameras[side]:
                    path = context.source / chapter
                    link = game / (path.relative_to(context.source) if path.is_relative_to(context.source)
                                   else path.name)
                    link.parent.mkdir(parents=True, exist_ok=True)
                    link.symlink_to(path.resolve(strict=True))
        else:
            self.root = harness.private_game(context.game, self.directory)
        self.game = self.root / context.game
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"
        self.before = harness.saved_state(self.root, context.game)
        self.pages, self.kept, self.archives = [], 0, {}

    # The game.

    def canvas(self):
        return canvas_of(self.state)

    def wall(self):
        return box(self.canvas(), *WALL)

    def ice(self):
        return box(self.canvas(), *ICE)

    def corners(self):
        return harness.scoreboard_corners(self.config)

    def set_corners(self, corners):
        harness.write_scoreboard_corners(self.config, corners)

    def saved(self):
        return yaml.safe_load(self.config.read_text())

    def generation(self):
        return self.saved()["rink"]["stitched_output_generation"]

    # The launches.

    def line(self, sinks, limit, *more):
        context = self.context
        return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                "--start-time=" + context.start, *(["-t=" + limit] if limit else []), harness.PROGRAM_FAKE_DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more]

    def panorama(self, sinks, limit, *more):
        """A stitched playback: no detector, so nothing to make ready."""
        context = self.context
        return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                "--stitching-calibration-only", "--start-time=" + context.start, "-t=" + limit, *more]

    def calibrating(self, *more, scoreboard="1", sinks="FAKE", start=None, limit="0.25"):
        """The launcher's own calibration test's line with the board shown: Program into the sink that
        discards, a quarter of a second, a rink mask of a selected time, a solve from one frame pair by both
        keys, a canvas 2048 wide. Or into other sinks, from another start, for another length."""
        context = self.context
        line = calibration_line(context.cli, self.game, start or context.start,
                                "--options=runtime.amd.model_cache.directory=" + str(context.cache),
                                "--options=stitching.calibration_frame_count=1", *more, scoreboard=scoreboard)
        assert line.count("--enable-sinks=FAKE") == 1 and line.count("-t=0.25") == 1, line
        return ["--enable-sinks=" + sinks if word == "--enable-sinks=FAKE" else
                "-t=" + limit if word == "-t=0.25" else word for word in line]

    def environment(self, more=None, runner=True):
        env = harness.clean_environment()
        for name in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",
                     "HM_SCOREBOARD_BIND_HOST", "HM_SCOREBOARD_ALLOW_REMOTE", "HM_SCOREBOARD_PUBLIC_HOST",
                     "HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_INVALIDATION_ID",
                     "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_AMD_PROGRAM_RUNNER"):
            env.pop(name, None)
        env["HM_GAME_DIR"] = str(self.root)
        # What a run writes beside its game (the readings' timeline) goes under the case's own directory.
        env["HM_OUTPUT_WORK_DIR"] = str(self.directory / "output")
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing. A stitched playback and a launch that
        # calibrates first are asked nothing: the launcher chooses their graphs itself.
        if runner and not self.context.application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env.update(more or {})
        return env

    def preview_environment(self, more=None):
        """What a launch with a preview is given beside the case's own: no window to draw into, and a sound
        device that plays nothing."""
        devices = self.directory / "asound.conf"
        devices.write_text("</usr/share/alsa/alsa.conf>\n"
                           "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
        env = {"HSTREAM_AMD_PREVIEW_OFFSCREEN": "1", "ALSA_CONFIG_PATH": str(devices)}
        env.update(more or {})
        return env

    def launch(self, args, steps=(), first=None, env=None, runner=True):
        environment = self.environment(env, runner)
        if first and self.context.stand_in:
            environment = dict(environment, **{INPUT_AT_LAUNCH: "1"})
        run = play(args, environment, steps, self.context.pace.patience, first)
        # The launch's own words ahead of what it printed: a kept log says which line it is of.
        self.keep("the line: %s\n%s" % (" ".join(args[1:]), text_of(run)))
        return run

    def keep(self, text):
        """What a launch printed, kept where HSTREAM_AMD_TEST_LOGS names a directory."""
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%s-%s-%d.log" % (self.name, self.context.role, self.kept)).write_text(text)

    def overlay(self, tag, settings):
        path = self.directory / (tag + ".yaml")
        path.write_text(json.dumps(settings))
        return path

    def reading(self, **more):
        """The settings of a launch that reads its board with a layout and says each reading: ten a second."""
        layout = self.directory / "reader.json"
        layout.write_text(json.dumps(LAYOUT))
        board = {"readings": {"layout": str(layout), "per_second": 10, "log": True}}
        board.update(more)
        return {"rink": {"scoreboard": board}}

    # What a launch is held to.

    def ended(self, run, status=0, steps=None):
        """What every launch is held to, whatever it played: its status, a kernel cache MIOpen could keep,
        every step of the case taken, no claim on the game and no process left."""
        name, tail = self.name, text_of(run)[-3000:]
        assert run.code == status, (name, "the status", run.code, status, tail)
        assert "MIOpen Error" not in text_of(run), (name, "MIOpen could not keep its kernels", tail)
        assert steps is None or len(run.taken) == steps, (
            name, "the run stopped answering at step", len(run.taken), tail)
        assert not (self.state / "game-operation.yaml").exists(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)

    def held(self, run, steps=None, pairs=None):
        """A launch that played to its end. Returns its pairs' times. The frame records count from nought
        with no gap, one last record has their number, the first pair lies at or after the start and less
        than one period after it, and each pair one period after the one before it: a page keeps pairs back
        and drops none. `pairs` is how many there are, where the case knows."""
        context, name = self.context, self.name
        self.ended(run, 0, steps)
        text = text_of(run)
        tail = text[-3000:]
        assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                   if line.startswith("HSTREAM_AMD_FRAME ")]
        frames = [(int(record["sequence"]), int(record["time-ns"])) for record in records]
        assert frames and [sequence for sequence, _ in frames] == list(range(len(frames))), (
            name, "the pairs do not count from nought", frames[:5], tail)
        complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(complete) == 1 and re.fullmatch(
            r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % len(frames), complete[0]), (
                name, "the last record", complete, len(frames), tail)
        times = [moment for _, moment in frames]
        assert 0 <= times[0] - Fraction(context.start) * 10**9 < context.period, (name, "the first pair", times[0])
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * context.period)) <= 1000, (
                name, "a pair is not one period after the one before it", index, moment, times[0])
        assert pairs is None or len(times) == pairs, (name, "the run's pairs", len(times), pairs)
        return times

    def refused(self, run, status, words, what):
        """A launch that plays nothing and says why: the words, the status, no frame record and no last
        record."""
        self.ended(run, status)
        text = text_of(run)
        assert words in text, (self.name, what, "the words", words, text[-3000:])
        played = [line.strip() for _, line in run.log
                  if line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
        assert not played, (self.name, what, "a refused launch played", played[:3])

    def no_page(self, run, what):
        assert not any(PAGE(line) for _, line in run.log), (self.name, what, "the selector was opened")

    def archive(self, tag, limit, *more, sinks="ENCODE_FILE", steps=(), env=None):
        """An archive of a launch that plays to its end, and the run that wrote it."""
        path = self.directory / (tag + ".mp4")
        run = self.launch(self.line(sinks, limit, output(path), *more), steps, env=env)
        self.held(run, len(steps) if steps else None)
        assert path.exists(), (self.name, tag, "no archive", text_of(run)[-2000:])
        self.archives[tag] = path
        return path, run

    def reference(self, tag, limit, corners=None, position="upper-left"):
        """An archive of the run's pairs with one scoreboard state, which the launch is given: no board, or
        a board at these corners and at this place."""
        if tag not in self.archives:
            if corners is None:
                self.archive(tag, limit, HIDDEN)
            else:
                settings = self.overlay(tag, {"rink": {"scoreboard": {
                    "perspective_polygon": corners, "position": position}}})
                self.archive(tag, limit, SHOWN, "--settings-overlay", str(settings))
        return self.archives[tag]

    def beside(self, args, env=None, steps=(), runner=True):
        """The same line played by the launcher beside the one application, on a copy of the game of its
        own, or nothing where the cases were given none. Returns the launcher's run and that copy's case."""
        context = self.context
        if not (context.application and context.launcher):
            return None, None
        control = Context(context.launcher, False, context.game, context.start,
                          context.directory / (self.name + "-control"), rate=context.rate, pace=context.pace,
                          reads=context.reads)
        control.cache = context.cache
        twin = Case(control, self.name)
        for path in self.directory.glob("*.json"):
            shutil.copy2(path, twin.directory / path.name)
        if self.corners() != twin.corners():
            twin.set_corners(self.corners())
        moved = [str(word).replace(str(self.directory), str(twin.directory)) for word in args]
        for path in self.directory.glob("*.yaml"):
            # A settings overlay names the layout by its path: the copy's own.
            (twin.directory / path.name).write_text(path.read_text().replace(str(self.directory), str(twin.directory)))
        run = twin.launch([context.launcher] + moved[1:], steps, env=env, runner=runner)
        return run, twin

    def timeline(self, run, readings, what):
        """The readings' timeline of a run that ended well: a header and one line for each reading record,
        saying what the record says, where the program keeps one; none where it keeps none."""
        said = [line for _, line in run.log if line.startswith("Scoreboard timeline: ")]
        if not self.context.answers["timeline"]:
            assert not said, (self.name, what, "a timeline", said)
            return None
        assert len(said) == 1, (self.name, what, "the timeline's line", said)
        path = Path(said[0].strip().split(" readings in ", 1)[1])
        lines = path.read_text().splitlines()
        header = json.loads(lines[0])
        assert header["schema"] == "hstream-scoreboard-timeline-v1", (self.name, what, header)
        kept = [json.loads(line) for line in lines[1:]]
        assert kept == [told for _, told in readings], (self.name, what, "the timeline is not the run's readings",
                                                          len(kept), len(readings))
        assert self.directory in path.parents, (self.name, what, "the timeline was written outside the case", path)
        return path

    def close(self, artifacts=()):
        """What the case's launches left in the game: what a playback writes, the settings a selection
        saves, and of the calibration's artifacts the ones the case names (the snapshot a first picture
        becomes). Then the copy goes."""
        context = self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        if not self.bare:
            moved = [path for path in changed if path not in artifacts and (
                path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance")]
            assert not moved, (self.name, "an artifact of the calibration changed", moved)
            strangers = harness.program_fake_strangers([path for path in changed if path not in artifacts],
                                                       context.application)
            assert not strangers, (self.name, "changed in the game", strangers)
        shutil.rmtree(self.directory, ignore_errors=True)
        return changed


def committed_for(case, run, generation):
    """The run's one committed record names the stitched output: every line of that generation, in its
    order. A generation is several lines, and a line another thread printed can stand between two of them."""
    log = [line for _, line in run.log]
    first = [index for index, line in enumerate(log) if line.startswith(COMMITTED)]
    assert len(first) == 1, (case.name, "expected one committed record", len(first))
    wanted = (COMMITTED + generation).split("\n")
    at = 0
    for line in log[first[0]:first[0] + len(wanted) + 10]:
        if at < len(wanted) and line.rstrip("\n") == wanted[at]:
            at += 1
    assert at == len(wanted), (case.name, "the committed record does not name the run's stitched output",
                               wanted[at:], log[first[0]:first[0] + len(wanted) + 10])


def saved_archive_case(context, name):
    """The board is drawn at the corners its settings give, on every frame, and nowhere else.

    Program into an archive, a tenth of a second, with corners the launch's overlay gives: every square of
    the board differs from the same run with the board switched off, and no other square does. An overlay
    that names another stitched output beside its corners is each program's own answer. So is an overlay's
    four zeros over a game whose own file holds those corners: the launcher draws no board, and the
    application the game's.
    """
    case, reads = Case(context, name), context.reads
    plain = case.reference("off", "0.1")
    corners = case.ice()
    marked = case.reference("on", "0.1", corners)
    frames = reads.frames(marked)
    assert frames == reads.frames(plain) > 0, (name, "the two runs' pictures", frames, reads.frames(plain))
    inside, outside = reads.squares(marked, plain)
    assert inside > 16 and outside < 16, (name, "the board's squares and the others", inside, outside)
    stale = case.overlay("stale", {"rink": {"stitched_output_generation": "another output",
                                            "scoreboard": {"perspective_polygon": corners}}})
    path = case.directory / "stale.mp4"
    run = case.launch(case.line("ENCODE_FILE", "0.1", output(path), SHOWN, "--settings-overlay", str(stale)))
    answer = context.answers["stale_overlay"]
    found = dict(status=run.code, archive=path.exists())
    if answer[0] == "refuses":
        case.refused(run, answer[1], answer[2], "an overlay that names another stitched output")
        assert not path.exists(), (name, "a refused launch wrote its archive")
    else:
        case.held(run)
        assert reads.squares(path, plain)[0] > 16, (name, "the overlay's board is not drawn")
    # The four zeros by an overlay, over a game whose own file holds the corners.
    case.set_corners(corners)
    zeros = case.overlay("zeros", {"rink": {"scoreboard": {"perspective_polygon": ZEROS}}})
    under, _ = case.archive("zeros", "0.1", SHOWN, "--settings-overlay", str(zeros))
    if context.answers["zeros_overlay"] == "off":
        assert reads.same(under, plain) < 16, (name, "an overlay's zeros draw a board", reads.same(under, plain))
    else:
        drawn, beside = reads.squares(under, plain)
        assert drawn > 16 and beside < 16, (name, "an overlay's zeros over the game's corners", drawn, beside)
    assert case.corners() == corners, (name, case.corners())
    case.close()
    return dict(frames=frames, inside=inside, outside=outside, stale=found, zeros=context.answers["zeros_overlay"])


def forms_discard_case(context, name):
    """Both forms of a scoreboard in use, into the sink that discards: the board drawn at saved corners and
    read with a layout.

    Half a second, ten readings a second: the run plays its pairs, says two readings and more, each of its
    own pairs, opens no page and leaves the corners as saved. A program that keeps the readings' timeline
    writes the run's readings, line for line; the launcher keeps none. Beside the one application the
    launcher plays the same line, and the two say the same readings.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    settings = case.overlay("read", case.reading())
    line = case.line("FAKE", "0.5", SHOWN, "--settings-overlay", str(settings))
    run = case.launch(line)
    times = case.held(run)
    readings = readings_of(run)
    assert len(readings) >= 2, (name, "the readings of half a second at ten a second", len(readings))
    period = int(context.period)
    assert all(times[0] - period <= told["time_ns"] <= times[-1] + period and "fields" in told
               for _, told in readings), (name, "a reading that is not of the run's pairs", readings[:3], times[:3])
    case.no_page(run, "a game with saved corners")
    case.timeline(run, readings, "a run that reads into the sink that discards")
    control, twin = case.beside(line)
    if control:
        twin.held(control)
        assert [text for text, _ in readings_of(control)] == [text for text, _ in readings], (
            name, "the two programs' readings", readings_of(control)[:2], readings[:2])
        twin.close()
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=len(times), readings=len(readings), control=bool(control))


def forms_preview_case(context, name):
    """Both forms of a scoreboard in use beside a preview: the render sink alone, with the sink that
    discards, and with an archive.

    Under the desktop's channels, drawn into no window, with no sound: the launch's channel is ready, the
    run says its readings and is stopped. With the Program archive beside the preview the board is in the
    picture: every frame of the archive shows the saved corners' board.
    """
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(wall)
    settings = case.overlay("read", case.reading())
    shown = ready("program", context.answers["first"])
    counted = {}
    for sinks in ("RENDER", "RENDER,FAKE"):
        run = case.launch(case.line(sinks, "20", *WINDOWS, SILENT, SHOWN, "--settings-overlay", str(settings)),
                          [(shown, None), (More(12), "q")], env=case.preview_environment())
        case.held(run, steps=2)
        counted[sinks] = len(readings_of(run))
        assert counted[sinks] >= 1, (name, sinks, "no reading beside a preview")
        case.no_page(run, "a game with saved corners")
    path, run = case.archive("beside", "0.5", *WINDOWS, SILENT, SHOWN, "--settings-overlay", str(settings),
                             sinks="RENDER,ENCODE_FILE", env=case.preview_environment())
    assert any(line.startswith(shown) for _, line in run.log), (name, "the preview beside an archive was not ready")
    states = reads.shown(path, {"none": case.reference("off", "0.5"), "wall": case.reference("wall", "0.5", wall)})
    assert states == ["wall"] * reads.frames(path), (name, "the board beside a preview", states)
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(readings=counted, frames=len(states))


def hidden_scale_case(context, name):
    """A setting the application's configurator refuses of every scoreboard, on a launch whose board is
    neither drawn nor read: a scale that is not positive, with the board hidden and no layout in use.

    The launcher asks nothing of a scoreboard's settings there and plays the run's pairs. The application's
    start-up opens the line, and its configurator ends the launch once the game is claimed, in order: its own
    sentence and status, no pair, no claim left, the game's settings the same bytes, and nothing else of the
    game changed that a playback does not touch. A launch of the built program that goes on needs its models,
    so it is made here, on a device's host, and not by the launch test.
    """
    case = Case(context, name)
    case.set_corners(case.wall())
    before = harness.saved_state(case.root, context.game)
    run = case.launch(case.line("FAKE", "0.5", HIDDEN, "--options=rink.scoreboard.scoreboard_scale=-1"))
    answer = context.answers["hidden_scale"]
    after = harness.saved_state(case.root, context.game)
    changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
    if answer[0] == "plays":
        played = len(case.held(run))
        assert SCALE not in text_of(run), (name, "the scale of a hidden, unread board was asked", text_of(run)[-2000:])
    else:
        case.refused(run, answer[1], SCALE, "a hidden, unread board's scale")
        assert "does not yet support" not in text_of(run), (
            name, "the start-up turned the line down", text_of(run)[-2000:])
        assert before["config.yaml"][3] == after["config.yaml"][3], (name, "the settings were written")
        strangers = harness.program_fake_strangers(changed, context.application)
        assert not strangers, (name, "changed in the game by a launch its configurator ended", strangers)
        played = 0
    case.no_page(run, "a hidden, unread board")
    case.close()
    return dict(frames=played, changed=changed)


def graphic_archive_case(context, name):
    """The generated graphic at saved corners: `rink.scoreboard.display: both` with a layout, into an archive.

    The real board fills a tenth of the width at the upper left, as in the archive of the board alone, and
    the graphic's panel stands beside it with the home team's lettering. Beside the one application the
    launcher writes the same line's archive, and no square of the two differs as two pictures do.
    """
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(wall)
    board = case.reading(display="both", position="upper-left", projected_width="%10", projected_height="%20",
                         scoreboard_scale=1, flip_horizontal=False, flip_vertical=False,
                         teams={"home": {"name": "JETS", "color": "#FF20E0"},
                                "away": {"name": "Owls", "color": "#08DDFF"}})
    settings = case.overlay("both", board)
    more = (SHOWN, "--settings-overlay", str(settings))
    path, run = case.archive("both", "0.1", *more)
    navy, ink = reads.panel(path)
    assert navy > 0.75 and ink > 0.015, (name, "the graphic's panel and its lettering", navy, ink)
    states = reads.shown(path, {"none": case.reference("off", "0.1"), "wall": case.reference("wall", "0.1", wall)})
    assert states == ["wall"] * reads.frames(path), (name, "the real board beside the graphic", states)
    control, twin = case.beside(case.line("ENCODE_FILE", "0.1", output(path), *more))
    apart = None
    if control:
        twin.held(control)
        apart = reads.same(path, twin.directory / path.name)
        assert apart < 16, (name, "the two programs' pictures", apart)
        twin.close()
    case.close()
    return dict(navy=navy, ink=ink, frames=len(states), apart=apart)


def kept_boards(case, name, sinks, *more, untoned):
    """A stitched playback under the largest exposure, paused twice with the layout's variable: the board it
    keeps for the layout's editor under the exposure and with the exposure taken off, by their mean levels,
    and what the exposure's gain would make of the plain board.

    A high-bit stitcher tones its panorama, and leaves the pixels inside the corners it is given untoned. So
    where the launch gives its stitcher the board's corners (`untoned`), the kept board has under the
    exposure the levels it has without one; where it gives none, the board has the exposure's gain.
    """
    reads = case.context.reads
    kept = case.directory / "frame"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700)
    env = {"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}
    renders = "RENDER" in sinks
    if renders:
        env = case.preview_environment(env)
    found = {}

    def keep(tag, generation):
        def act(process, _):
            assert (kept / "frame.json").exists() and (kept / "frame.png").exists(), (
                name, tag, "no picture was kept", sorted(path.name for path in kept.iterdir()))
            described, levels = reads.frame(kept)
            assert "error" not in described and described.get("source") == "stitched", (name, tag, described)
            assert len(levels) == int(described["width"]) * int(described["height"]) > 0, (
                name, tag, "the picture's pixels", len(levels), described)
            found[tag] = sum(levels) / len(levels), levels
            return "@process-resume %d" % generation
        return act

    # The largest exposure, a gain of 2 ** 0.65: a high-bit stitcher then tones every frame.
    line = case.panorama(sinks, "20", *(PANORAMA_WINDOWS + [SILENT] if renders else []),
                         "--options=video_out.tone.exposure=1.3", *more)
    steps = [(20, "@process-pause 1"), (prepared(1), keep("exposed", 1)),
             (resumed(1), "@set-properties hmstitcher0 exposure=0"),
             ("runtime property hmstitcher0 exposure=0\n", None), (More(20), "@process-pause 2"),
             (prepared(2), keep("plain", 2)), (resumed(2), None), (More(5), "q")]
    run = case.launch(line, steps, env=env, runner=False)
    times = case.held(run, steps=len(steps))
    assert any(line.startswith(LAYOUT_READY + "stitched") for _, line in run.log), (
        name, "the run did not say that its picture is ready")
    (exposed, _), (plain, levels) = found["exposed"], found["plain"]
    # What the board would measure under the exposure's gain, each level raised by it up to white.
    raised = sum(min(255.0, value * 2 ** 0.65) for value in levels) / len(levels)
    assert abs(exposed - (plain if untoned else raised)) < 4 and raised - plain > 8, (
        name, "the board under an exposure, without it, and what the gain would make of it", exposed, plain, raised)
    return run, dict(exposed=round(exposed, 2), plain=round(plain, 2), with_gain=round(raised, 2), frames=len(times))


def panorama_layout_case(context, name):
    """The panorama's line with a layout in use: a stitched playback of a game whose board is read.

    A line that only stitches reads no board and draws none: it plays its pairs as without a layout, says no
    reading, opens no page and leaves the game as a playback leaves it. With a layout in use its stitcher is
    given the saved corners all the same, and leaves them untoned: the board the run keeps for the layout's
    editor has under the largest exposure the levels it has without one.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    settings = case.overlay("read", case.reading())
    run = case.launch(case.panorama("FAKE", "0.5", "--settings-overlay", str(settings)), runner=False)
    times = case.held(run)
    assert not readings_of(run), (name, "a stitched playback said a reading", readings_of(run)[:2])
    case.no_page(run, "a stitched playback")
    plain = case.launch(case.panorama("FAKE", "0.5"), runner=False)
    assert case.held(plain) == times, (name, "the pairs with a layout in use and without")
    exposed, found = kept_boards(case, name, "FAKE", "--settings-overlay", str(settings), untoned=True)
    assert not readings_of(exposed), (name, "a paused stitched playback said a reading", readings_of(exposed)[:2])
    assert case.corners() == wall, (name, case.corners())
    case.close()
    found.update(frames=len(times))
    return found


def select_unattended_case(context, name):
    """A game nobody chose corners for, launched with nobody to ask (HM_NO_SCOREBOARD=1): no page, the four
    zeros that switch the scoreboard off are saved, and nothing is drawn."""
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(None)
    path, run = case.archive("unattended", "0.5", env={"HM_NO_SCOREBOARD": "1"})
    case.no_page(run, "an unattended run")
    assert case.corners() == ZEROS, (name, "the zeros were not saved", case.corners())
    states = reads.shown(path, {"none": case.reference("off", "0.5"), "wall": case.reference("wall", "0.5", wall)})
    assert states == ["none"] * reads.frames(path), (name, states)
    case.close()
    return dict(frames=len(states))


def select_request_case(context, name):
    """The switched-off game takes the footer's request while it plays: a cancelled selection keeps the
    zeros and the picture, and a saved one is drawn from the next picture on, and is reported for the run's
    stitched output."""
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(ZEROS)
    generation = case.generation()
    first = Operator(case, cancel=True, starts_from=[])
    second = Operator(case, points=wall, starts_from=[])

    def again(process, _):
        assert case.corners() == ZEROS, (name, "a cancelled selection saved", case.corners())
        return ASKED

    steps = [(4, ASKED), (TAKEN, None), (PAGE, first), (cancelled, None), (More(3), again), (TAKEN, None),
             (PAGE, second), (loaded, None), (COMMITTED, None)]
    path, run = case.archive("chosen", "1", steps=steps)
    committed_for(case, run, generation)
    states = reads.shown(path, {"none": case.reference("off", "1"), "wall": case.reference("wall", "1", wall)})
    turn = states.index("wall") if "wall" in states else -1
    assert turn > 4 and states == ["none"] * turn + ["wall"] * (len(states) - turn), (
        name, "the boards the archive shows", states)
    assert case.corners() == wall and case.generation() == generation, (name, case.corners())
    case.close()
    return dict(frames=len(states), turn=turn)


def select_declined_case(context, name):
    """Nobody has chosen, and the operator who is asked at the first picture declines: the run plays on
    without a scoreboard, saves nothing, and does not ask again."""
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(None)
    path, run = case.archive("declined", "0.5", steps=[(PAGE, Operator(case, cancel=True)), (cancelled, None)])
    assert sum(1 for _, line in run.log if PAGE(line)) == 1, (name, "a declined selection was asked for again")
    states = reads.shown(path, {"none": case.reference("off", "0.5"), "wall": case.reference("wall", "0.5", wall)})
    assert states == ["none"] * reads.frames(path), (name, states)
    assert case.corners() is None, (name, case.corners())
    case.close()
    return dict(frames=len(states))


def select_first_case(context, name):
    """The operator is asked at the first picture of a game without corners and without a snapshot, and
    chooses after a long look.

    The first picture becomes the game's stitched snapshot, the page serves it and says what it proposes,
    no pair is completed before the page, the run stands still for longer than it gives any wait of its own,
    and the saved corners are on every frame.
    """
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(None)
    generation = case.generation()
    (case.state / "s.png").unlink()
    operator = Operator(case, points=wall, hold=context.pace.hold)
    path, run = case.archive("asked", "0.5", steps=[(PAGE, operator), (loaded, None)])
    before = pairs_of(run.log[:run.taken[0][1]])
    assert not before, (name, "pairs were completed before the operator was asked", before[:3])
    # What the page proposes is the selector's to decide, and depends on its model being at hand: the draft
    # says which, and offers four corners inside the canvas or none.
    proposed, (width, height) = operator.draft["points"], case.canvas()
    assert operator.draft["message"] and len(proposed) in (0, 4) and all(
        0 <= x < width and 0 <= y < height for x, y in proposed), (name, "the page's proposal", operator.draft)
    states = reads.shown(path, {"none": case.reference("off", "0.5"), "wall": case.reference("wall", "0.5", wall)})
    assert states == ["wall"] * reads.frames(path), (name, states)
    assert case.corners() == wall and case.generation() == generation, (name, case.corners())
    reads.whole(path, len(states))
    waited = run.taken[1][0] - run.taken[0][0]
    case.close(artifacts=("s.png",))
    return dict(frames=len(states), proposal=operator.draft, page_after=round(run.taken[0][0], 1),
                waited=round(waited, 1))


def reselect_capture_case(context, name):
    """A capture of the preview asked for while the page is open is answered with the picture the window
    shows, and the run plays on when the page is answered.

    Under the desktop's channels, drawn into no window. The capture is asked for once every picture that
    left the cropper ahead of the one it holds has been drawn: it is answered while the page still stands,
    under the request the launch's channel was shown under, and no pair is completed from its answer until
    the page is answered. Its time is the last completed pair's.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    first = context.answers["first"]
    picture = case.directory / "capture.png"
    looker = Operator(case, cancel=True, hold=context.pace.look, starts_from=wall, leave_open=True)

    def look(process, found):
        looker(process, found)
        time.sleep(context.pace.settle)
        return "@capture-preview-frame program %s" % picture

    pictured = "runtime preview frame channel=program path=%s width=" % picture
    steps = [(ready("program", first), ASKED), (TAKEN, None), (PAGE, look),
             (lambda line: pictured in line, looker.answer), (More(5), "q")]
    run = case.launch(case.line("RENDER", "20", *WINDOWS, SILENT), steps, env=case.preview_environment())
    case.held(run, steps=len(steps))
    assert picture.read_bytes()[:8] == PNG, (name, "the capture wrote no picture")
    log = [line for _, line in run.log]
    named = "runtime preview frame identity channel=program path=%s generation=%d pipeline-pts-ns=" % (picture, first)
    identity = [line.split(named)[1] for line in log if named in line]
    at = next(index for index, line in enumerate(log) if pictured in line)
    answered = [index for index, line in enumerate(log) if cancelled(line)]
    assert len(answered) == 1 and at < answered[0], (name, "the capture came behind the page's answer", at, answered)
    before = pairs_of(run.log[:at])
    assert len(identity) == 1 and before, (name, "the capture did not name its picture", identity, len(before))
    assert int(identity[0]) == before[-1] - before[0], (
        name, "the capture is not of the last pair the run completed", identity, before[-3:])
    between = pairs_of(run.log[at:answered[0]])
    assert not between, (name, "a pair was completed while the page stood open", between)
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(pts=int(identity[0]), last_pair=before[-1] - before[0], pairs_before=len(before))


def reselect_open_case(context, name):
    """While the page is open the run answers: a seek is refused in the program's own word, the board's
    place is taken, a pause is prepared and resumed, and a Stop ends the run with the corners as saved."""
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    watcher = Operator(case, starts_from=wall, then="@seek 0 1", leave_open=True)
    centre = "playcropper0 scoreboard-position=upper-center"
    steps = [(3, ASKED), (TAKEN, None), (PAGE, watcher), (context.answers["seek"] % 1, "@set-property " + centre),
             ("runtime property " + centre + "\n", "@process-pause 7"), (prepared(7), "@process-resume 7"),
             (resumed(7), "q")]
    run = case.launch(case.line("FAKE", "20"), steps)
    times = case.held(run, steps=len(steps))
    assert not any(loaded(line) for _, line in run.log), (name, "a stopped selection saved")
    assert not pairs_of(run.log[run.taken[2][1]:run.taken[6][1]]), (name, "a pair was completed while the page stood")
    assert watcher.closed(), (name, "the page outlived its run")
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=len(times))


def reselect_setting_case(context, name):
    """A setting of the cropper while the page is open, which the cropper takes under the lock its selector
    holds: each program's own answer.

    The launcher refuses it by name at once. The application sets it without a question: the setting is not
    answered while the page stands, and once the operator has answered it is taken and the run plays on. No
    command is sent behind the setting while the page stands.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    setting = "@set-property " + LAYERS + "=1"
    operator = Operator(case, cancel=True, starts_from=wall, then=setting, leave_open=True)

    def answered(line):
        return line.startswith(("runtime command failed: " + LAYERS, "runtime property " + LAYERS))

    waits = context.answers["setting"] == "waits"
    if waits:
        steps = [(3, ASKED), (TAKEN, None), (PAGE, operator), (After(context.pace.wait), operator.answer),
                 (answered, None), (More(3), "q")]
    else:
        steps = [(3, ASKED), (TAKEN, None), (PAGE, operator), (BUSY, operator.answer), (cancelled, None),
                 (More(3), "q")]
    run = case.launch(case.line("FAKE", "20"), steps)
    said = [line for _, line in run.log if answered(line)]
    if waits and len(run.taken) > 3:
        early = [line for _, line in run.log[run.taken[2][1]:run.taken[3][1]] if answered(line)]
        assert not early, (name, "the setting was answered while the page stood open", early)
    times = case.held(run, steps=len(steps))
    if waits:
        assert said == ["runtime property " + LAYERS + "=1\n"], (name, "the setting's answer", said)
    else:
        assert said == [BUSY], (name, "the setting's answer", said)
    assert sum(1 for _, line in run.log if cancelled(line)) == 1, (name, "the page's answer")
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=len(times), answer=said[0].strip(), waited=round(run.taken[3][0] - run.taken[2][0], 1))


def reselect_replace_case(context, name):
    """A selection replaces the saved corners in the run that asked for it, after a long look with an
    archive that has begun, and the placement then moves the board: three archives of the same pairs say
    which board a frame shows."""
    case, reads = Case(context, name), context.reads
    wall, ice = case.wall(), case.ice()
    case.set_corners(wall)
    generation = case.generation()
    place = "playcropper0 scoreboard-position=upper-right"
    operator = Operator(case, points=ice, hold=context.pace.hold, starts_from=wall)
    steps = [(5, ASKED), (TAKEN, None), (PAGE, operator), (loaded, None), (COMMITTED, None),
             (More(5), "@set-property " + place), ("runtime property " + place + "\n", None)]
    path, run = case.archive("moved", "1", steps=steps)
    committed_for(case, run, generation)
    states = reads.shown(path, {"wall": case.reference("wall", "1", wall), "ice": case.reference("ice", "1", ice),
                                "ice-right": case.reference("ice-right", "1", ice, "upper-right")})
    chosen = states.index("ice") if "ice" in states else -1
    placed = states.index("ice-right") if "ice-right" in states else -1
    assert 5 <= chosen < placed and states == (
        ["wall"] * chosen + ["ice"] * (placed - chosen) + ["ice-right"] * (len(states) - placed)), (
            name, "the boards the archive shows", states)
    assert case.corners() == ice and case.generation() == generation, (name, case.corners())
    reads.whole(path, len(states))
    case.close()
    return dict(frames=len(states), chosen=chosen, placed=placed)


def second_request_case(context, name):
    """A second request while the page is open is the selection that is open: it is answered, and no second
    page opens."""
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    operator = Operator(case, cancel=True, starts_from=wall, then=ASKED, leave_open=True)
    steps = [(3, ASKED), (TAKEN, None), (PAGE, operator), (TAKEN, operator.answer), (cancelled, None), (More(3), "q")]
    run = case.launch(case.line("FAKE", "20"), steps)
    times = case.held(run, steps=len(steps))
    assert sum(1 for _, line in run.log if PAGE(line)) == 1, (name, "the selector opened more than once")
    assert [line for _, line in run.log].count(TAKEN) == 2, (name, "the two requests' answers")
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=len(times))


def stop_at_first_case(context, name):
    """A Stop is read by a run that waits at its only picture for the operator: one pair, a game without
    corners, the first picture's page open. The run ends in order, the page goes with it, and nothing is
    saved."""
    case = Case(context, name)
    case.set_corners(None)
    watcher = Operator(case, then="q", leave_open=True)
    run = case.launch(case.line("FAKE", "0.001"), [(PAGE, watcher)])
    case.ended(run, 0, 1)
    finished = len(pairs_of(run.log))
    if context.answers["stop_counted"]:
        assert finished == 1, (name, "the pair that waited for the operator was not finished", finished)
    else:
        assert finished <= 1, (name, "the pairs of a run of one pair", finished)
    assert watcher.closed(), (name, "the page outlived its run")
    assert not any(loaded(line) for _, line in run.log) and case.corners() is None, (name, case.corners())
    case.close()
    return dict(frames=finished)


def stop_first_archive_case(context, name):
    """A Stop at a first picture's page in a run that writes an archive and nothing else: one pair, a game
    without corners, the page open, no picture out of the cropper yet. Each program reads the Stop there:
    the run ends in order, the page goes with it and nothing is saved. The archive holds the pair the run
    says, whole, and a run that says none leaves no archive. The application says that it reads its
    commands before the page stands: its pipeline plays with no picture at its archive's sink, as it does
    into the sink that discards."""
    case, reads = Case(context, name), context.reads
    case.set_corners(None)
    watcher = Operator(case, then="q", leave_open=True)
    path = case.directory / "stopped.mp4"
    run = case.launch(case.line("ENCODE_FILE", "0.001", output(path)), [(PAGE, watcher)])
    case.ended(run, 0, 1)
    finished = len(pairs_of(run.log))
    if context.answers["stop_counted"]:
        assert finished == 1, (name, "the pair that waited for the operator was not finished", finished)
    else:
        assert finished <= 1, (name, "the pairs of a run of one pair", finished)
    if finished:
        assert path.exists(), (name, "no archive of the pair the run says", text_of(run)[-2000:])
        frames = reads.frames(path)
        assert frames == finished, (name, "the archive's pictures and the run's pairs", frames, finished)
        reads.whole(path, frames)
    else:
        assert not path.exists(), (name, "an archive of a run that says no pair")
    log = [line for _, line in run.log]
    page = next(index for index, line in enumerate(log) if PAGE(line))
    said = context.answers["commands"]
    if said:
        reads_from = [index for index, line in enumerate(log) if line.startswith(said)]
        assert reads_from and reads_from[0] < page, (
            name, "the program did not say that it reads its commands before the page", reads_from[:1], page)
    assert watcher.closed(), (name, "the page outlived its run")
    assert not any(loaded(line) for line in log) and case.corners() is None, (name, case.corners())
    case.close()
    return dict(frames=finished, behind_the_stop=round(run.log[-1][0] - run.taken[0][0] - watcher.took, 2))


def stop_page_archive_case(context, name):
    """A Stop with a page on request open, in a run that writes an archive. The selection ends with the
    Stop and saves nothing; the pair that waited at the cropper for the operator comes out, and the pairs
    behind it; the run ends in order, and its archive holds every pair it says, whole. The one application
    gives the pairs behind its cropper and the archive's closing five seconds from the Stop: the case says
    how long the run took from the Stop, which is sent when the page has been looked at, to its last line."""
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(wall)
    watcher = Operator(case, starts_from=wall, then="q", leave_open=True)
    steps = [(10, ASKED), (TAKEN, None), (PAGE, watcher)]
    path, run = case.archive("stopped", "20", steps=steps)
    looked, _, before = run.taken[2]
    played = len(pairs_of(run.log))
    assert played > before, (name, "the pair that waited for the operator was not finished", played, before)
    assert not any(loaded(line) for _, line in run.log), (name, "a stopped selection saved")
    frames = reads.frames(path)
    assert frames == played, (name, "the archive's pictures and the run's pairs", frames, played)
    reads.whole(path, frames)
    assert watcher.closed(), (name, "the page outlived its run")
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=frames, before=before, behind_the_stop=round(run.log[-1][0] - looked - watcher.took, 2))


def wait_at_end_case(context, name):
    """A game nobody chose corners for, in a run of one pair: the run has given the graph everything it has
    when the operator is asked, and waits at its end for longer than the 30 s it gives its last pairs."""
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(None)
    generation = case.generation()
    run = case.launch(case.line("FAKE", "0.001"), [(PAGE, Operator(case, points=wall, hold=context.pace.hold))])
    times = case.held(run, steps=1, pairs=1)
    assert case.corners() == wall and case.generation() == generation, (name, case.corners())
    case.close()
    return dict(frames=len(times))


def save_refused_case(context, name):
    """A Save the selector refuses, because the snapshot changed under the page, ends the run with the
    selector's sentence, said of the cropper as each program says it, and saves nothing."""
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(None)
    refusal = {}

    def stale(process, found):
        code, body = ask(found, "/initial")
        assert code == 200, (name, "the page's draft", code, body[:200])
        now = time.time_ns()
        os.utime(case.state / "s.png", ns=(now, now))
        refusal["save"] = ask(found, "/save", points=wall)

    run = case.launch(case.line("FAKE", "20"), [(PAGE, stale)])
    status, names = context.answers["save_refused"]
    case.ended(run, status, 1)
    assert refusal["save"][0] == 500, (name, "the page took corners for a snapshot that changed", refusal)
    failed = [line.strip() for _, line in run.log if SNAPSHOT_CHANGED in line and line.startswith(names)]
    assert failed and all("playcropper0" in line for line in failed), (
        name, "the run did not end with the cropper's refusal", text_of(run)[-2000:])
    assert case.corners() is None, (name, case.corners())
    case.close(artifacts=("s.png",))
    return dict(failed=failed[0][:200])


def save_refused_archive_case(context, name):
    """A Save the selector refuses at a first picture's page, in a run that writes an archive and nothing
    else. No picture has left the cropper, and its refusal ends its work there. The run ends with the
    selector's sentence, said of the cropper as each program says it, within the time a run takes to end
    behind such a refusal; it saves nothing, says no pair and leaves no archive."""
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(None)
    refusal = {}

    def stale(process, found):
        began = time.monotonic()
        code, body = ask(found, "/initial")
        assert code == 200, (name, "the page's draft", code, body[:200])
        now = time.time_ns()
        os.utime(case.state / "s.png", ns=(now, now))
        refusal["save"] = ask(found, "/save", points=wall)
        refusal["took"] = time.monotonic() - began

    path = case.directory / "refused.mp4"
    run = case.launch(case.line("ENCODE_FILE", "20", output(path)), [(PAGE, stale)])
    status, names = context.answers["save_refused"]
    case.ended(run, status, 1)
    assert refusal["save"][0] == 500, (name, "the page took corners for a snapshot that changed", refusal)
    failed = [line.strip() for _, line in run.log if SNAPSHOT_CHANGED in line and line.startswith(names)]
    assert failed and all("playcropper0" in line for line in failed), (
        name, "the run did not end with the cropper's refusal", text_of(run)[-2000:])
    behind = run.log[-1][0] - run.taken[0][0] - refusal["took"]
    assert behind < context.pace.ends, (
        name, "the run did not end behind its cropper's refusal in time", round(behind, 1), context.pace.ends)
    assert not pairs_of(run.log), (name, "a pair behind a refused selection", pairs_of(run.log)[:3])
    assert not path.exists(), (name, "an archive of a run that says no pair")
    assert case.corners() is None, (name, case.corners())
    case.close(artifacts=("s.png",))
    return dict(failed=failed[0][:200], behind_the_refusal=round(behind, 2))


def detached_case(context, name):
    """A detached run (HSTREAM_PROGRAM_BATCH=1) of a game without corners asks nobody and saves nothing; its
    first picture leaves the cropper without a selection, and the cropper's settings are taken from then on."""
    case = Case(context, name)
    case.set_corners(None)
    steps = [(3, "@set-property " + LAYERS + "=0"), ("runtime property " + LAYERS + "=0\n", "q")]
    run = case.launch(case.line("FAKE", "20"), steps, env={"HSTREAM_PROGRAM_BATCH": "1"})
    times = case.held(run, steps=2)
    case.no_page(run, "a detached run")
    assert case.corners() is None, (name, case.corners())
    case.close()
    return dict(frames=len(times))


def request_at_launch_case(context, name):
    """A selection asked for in the input at the launch of a game without corners, with every page declined.

    The launcher reads its input first: the cropper answers the request at the first picture and, when the
    operator declines, asks as it does at a first picture, in the same call: two pages, and no pair between
    them. The application reads its input once its pipeline plays, where the first picture's own page may
    stand already, and a request then is the selection that is open: one page or two. Either way each page
    is declined once, the request is answered once, and the run plays on without a scoreboard.
    """
    case = Case(context, name)
    case.set_corners(None)
    opened, state = [], dict(pairs=0, stopped=False)

    def page_or_pairs(line):
        found = PAGE(line)
        if found and found.group(0) not in [seen.group(0) for seen in opened]:
            return found
        # Behind the last page that opened: three pairs, and then the Stop.
        if opened and not state["stopped"] and line.startswith("HSTREAM_AMD_FRAME "):
            state["pairs"] += 1
            if state["pairs"] >= 3:
                return "pairs"
        return None

    def act(process, found):
        if found == "pairs":
            state["stopped"] = True
            return "q"
        opened.append(found)
        state["pairs"] = 0
        code, body = ask(found, "/cancel", post=True)
        assert code == 200, (name, "the page's answer", code, body[:200])
        return None

    run = case.launch(case.line("FAKE", "20"), [(PAGE, act), (page_or_pairs, act), (page_or_pairs, act)],
                      first=ASKED + "\n")
    times = case.held(run)
    assert state["stopped"], (name, "the run did not play on behind its pages")
    log = [line for _, line in run.log]
    assert log.count(TAKEN) == 1, (name, "the request's answer", log.count(TAKEN))
    pages = [index for index, line in enumerate(log) if PAGE(line)]
    if context.answers["at_launch"]:
        assert len(pages) == 2, (name, "a request before the first picture, and that picture's own page", len(pages))
        assert not any(line.startswith("HSTREAM_AMD_FRAME ") for line in log[:pages[1]]), (
            name, "a pair was completed before the second page")
    else:
        assert len(pages) in (1, 2), (name, "the pages of a request at the launch", len(pages))
    assert case.corners() is None, (name, case.corners())
    case.close()
    return dict(frames=len(times), pages=len(pages))


def refused_first_picture_case(context, name):
    """A launch that would end at its first picture behind the claim: a layout in use on a game without
    corners with nobody to ask, by either variable, and a bind host the selector turns down.

    The launcher plays to that picture and ends there, with the cropper's or the selector's sentence. The
    application refuses each before it claims the game, in the same sentence, and the game is as it was by
    every file.
    """
    case = Case(context, name)
    case.set_corners(None)
    settings = case.overlay("read", case.reading())
    kind, status = context.answers["unattended"]
    found = {}
    for tag, env, more, sentence in (
            ("no-prompts", {"HM_NO_SCOREBOARD": "1"}, ("--settings-overlay", str(settings)), UNSELECTED),
            ("detached", {"HSTREAM_PROGRAM_BATCH": "1"}, ("--settings-overlay", str(settings)), UNSELECTED),
            ("bind-host", {"HM_SCOREBOARD_BIND_HOST": "192.0.2.1"}, (), BIND_HOST)):
        listed = harness.saved_state(case.root, context.game)
        run = case.launch(case.line("FAKE", "20", SHOWN, *more), env=env)
        case.ended(run, status)
        assert sentence in text_of(run), (name, tag, "the sentence", sentence, text_of(run)[-2000:])
        case.no_page(run, tag)
        assert not pairs_of(run.log), (name, tag, "a pair was completed", pairs_of(run.log)[:3])
        assert case.corners() is None, (name, tag, case.corners())
        if kind == "claim":
            assert harness.saved_state(case.root, context.game) == listed, (
                name, tag, "a launch refused before the claim changed its game")
        found[tag] = run.code
    case.close()
    return found


def stages_of(run):
    """The stages a launch's records name, in the order they first appear, with each one's last status."""
    last = {}
    for stage, status in re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text_of(run), re.M):
        if stage not in ("calibration", "playback-restart"):
            last[stage] = status
    return last


def after_calibration_case(context, name):
    """The page behind a calibration, into the sink that discards, on a game of the two cameras alone.

    A new game that draws its board: the launch calibrates, restarts, and asks at the first picture of the
    Program that follows; the operator answers only once the restart is acknowledged, and the corners are
    saved for the new output. With the corners taken away, a launch that changes only the frame of the rink
    mask makes the mask alone and asks again. And a forced calibration of the game with its corners saved
    retires them with the output they were chosen on: the Program that follows asks once more.
    """
    case = Case(context, name, bare=True)
    restart = context.answers["restart"]

    def calibrate(what, chosen, stages, *more):
        acknowledged = []

        def page(line):
            if line.startswith(RESTARTED):
                acknowledged.append(line)
            return PAGE(line)

        def operator(process, found):
            assert acknowledged, (name, what, "the restart was not acknowledged before the operator was asked")
            case.pages.append(found.group(0))
            code, body = ask(found, "/initial")
            assert code == 200, (name, what, "the page's draft", code, body[:200])
            code, body = ask(found, "/save", points=chosen)
            assert code == 200, (name, what, "the page's answer", code, body[:200])

        run = case.launch(case.calibrating(*more), [(page, operator)], runner=False)
        case.ended(run, 0, 1)
        text = text_of(run)
        assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (name, what, text[-3000:])
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == restart, (name, what, "the restart's records", records)
        last = stages_of(run)
        assert list(last) == stages and set(last.values()) == {"complete"}, (name, what, "the stages", last)
        at = next(index for index, (_, line) in enumerate(run.log) if PAGE(line))
        assert not pairs_of(run.log[:at]), (name, what, "a pair was completed before the page")
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=\d+$", text, re.M)
        assert summary and int(summary[1]) == len(pairs_of(run.log)) > 0, (name, what, "the pairs", text[-2000:])
        assert case.corners() == chosen, (name, what, case.corners())
        return len(pairs_of(run.log))

    played = [calibrate("a new game", SMALL, SOLVE + [MASK])]
    first = case.generation()
    case.set_corners(None)
    played.append(calibrate("a mask of another time", SMALLER, [MASK], "--options=stitching.rink_mask_frame_time=-2"))
    assert case.saved()["rink"]["mask_frame"]["selection"] == "-00:00:02", (name, case.saved()["rink"]["mask_frame"])
    assert case.generation() == first, (name, "a mask of another time changed the stitched output")
    played.append(calibrate("a forced calibration", SMALL, SOLVE + [MASK], "--force-reconfigure"))
    assert len(case.pages) == 3, (name, "the pages", len(case.pages))
    case.close()
    return dict(pages=3, frames=played)


def asked_behind(case, what, chosen, line, stages, remade=(), env=None, channel=None, archive=None, look=None,
                 stands=0):
    """One launch that calibrates and then asks at its first picture, which the operator answers with
    `chosen` once the restart is acknowledged, `stands` seconds after the page opened. Returns the run and
    how many pairs it played. With `look`, the operator looks at the page first: `look(found, draft)` is
    called with the page open, before its answer.

    The launch ends well with its one step taken, says no failed record, announces one page, says the
    restart's records as the program's role says them and the stages named, each complete. `remade` are
    the lines of a graph that is made again, which stand behind the calibration's completion and ahead of
    the restart's record. No pair is completed before the page, the last record counts the pairs, and the
    corners saved are the ones chosen. The run's one committed record names the stitched output the game then
    has. Under a preview the launch's `channel` says its first picture once, behind that record, which is the
    page's answer, and no channel fails: a graph that is retired for its calibration shows none.
    With `archive`, the directory the launch writes its output under, one video file is written there, which
    holds a picture for each pair and is whole: a retired graph writes none. A line that calibrates names
    no file for its archive: the application opens such a line the settings of the calibration's table
    alone, and the archive's path is none of them.
    """
    context, name = case.context, case.name
    acknowledged = []

    def page(text):
        if text.startswith(RESTARTED):
            acknowledged.append(text)
        return PAGE(text)

    def operator(process, found):
        assert acknowledged, (name, what, "the restart was not acknowledged before the operator was asked")
        case.pages.append(found.group(0))
        code, body = ask(found, "/initial")
        assert code == 200, (name, what, "the page's draft", code, body[:200])
        if look:
            look(found, json.loads(body))
        if stands:
            # The operator answers at a person's pace, and the page is still there then.
            time.sleep(stands)
            code, body = ask(found, "/initial")
            assert code == 200, (name, what, "the page did not stand", code, body[:200])
        code, body = ask(found, "/save", points=chosen)
        assert code == 200, (name, what, "the page's answer", code, body[:200])

    run = case.launch(line, [(page, operator)], env=env, runner=False)
    case.ended(run, 0, 1)
    text = text_of(run)
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (name, what, text[-3000:])
    lines = [text for _, text in run.log]
    announced = [index for index, text in enumerate(lines) if PAGE(text)]
    assert len(announced) == 1, (name, what, "the pages announced", len(announced))
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    assert records == context.answers["restart"], (name, what, "the restart's records", records)
    last = stages_of(run)
    assert list(last) == stages and set(last.values()) <= {"complete"}, (name, what, "the stages", last)
    made = [index for index, text in enumerate(lines) if text.strip() in ("Destroy pipeline", "Recreate pipeline")]
    assert [lines[index].strip() for index in made] == list(remade), (
        name, what, "the lines of a graph that is made again", [lines[index].strip() for index in made])
    if made:
        completed = next(index for index, text in enumerate(lines)
                         if text.startswith("HSTREAM_CALIBRATION stage=calibration status=complete"))
        restarted = next(index for index, text in enumerate(lines) if text.startswith(RESTARTED))
        assert completed < made[0] < made[1] < restarted < announced[0], (
            name, what, "where the graph is made again", completed, made, restarted, announced)
    assert not pairs_of(run.log[:announced[0]]), (name, what, "a pair was completed before the page")
    pairs = len(pairs_of(run.log))
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=\d+$", text, re.M)
    assert summary and int(summary[1]) == pairs > 0, (name, what, "the pairs", text[-2000:])
    assert case.corners() == chosen, (name, what, "the corners saved", case.corners())
    # The page's answer is the run's committed record, which names the output the corners were saved on.
    committed_for(case, run, case.generation())
    committed = next(index for index, text in enumerate(lines) if text.startswith(COMMITTED))
    assert committed > announced[0], (name, what, "the corners were committed before the page", committed, announced)
    # While the page stood no pair was completed, however long the operator took.
    assert not pairs_of(run.log[announced[0]:committed]), (name, what, "a pair was completed while the page stood")
    assert run.log[committed][0] - run.log[announced[0]][0] >= stands, (
        name, what, "the page did not stand as long as the operator took",
        run.log[committed][0] - run.log[announced[0]][0], stands)
    if channel:
        shown = [(index, found[1]) for index, found in
                 ((index, re.match(r"HSTREAM_PREVIEW channel=(\S+) status=ready ", text))
                  for index, text in enumerate(lines)) if found]
        assert [named for _, named in shown] == [channel], (
            name, what, "the channels that said a first picture", [named for _, named in shown])
        assert shown[0][0] > announced[0], (name, what, "a first picture was shown before the page")
        assert shown[0][0] > committed, (
            name, what, "a first picture was shown before the page was answered", shown[0][0], committed)
        assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (
            name, what, "a channel failed", text[-3000:])
    if archive:
        reads = context.reads
        written = archives_under(archive)
        assert len(written) == 1, (name, what, "the archives written", [str(path) for path in written], text[-2000:])
        frames = reads.frames(written[0])
        assert frames == pairs, (name, what, "the archive's pictures and the run's pairs", frames, pairs)
        reads.whole(written[0], frames)
    return run, pairs


FIRST_FRAME = "--options=stitching.rink_mask_frame_time=auto"
COMPLETION = {"HSTREAM_CALIBRATION_PENDING": "1"}


def page_held_archive_case(context, name):
    """The page behind a calibration into archives alone, answered at a person's pace.

    A new game, calibrated by passes, Program into its archive: the page opens behind the restart's record,
    and the operator answers it a minute and a half later (PACE, stands): past the sixty seconds the
    application's watch gives a timed run that says no progress, and past the thirty seconds a launch gives
    an operation of its own. The launch waits for its operator: the page still answers then, no pair is
    completed while it stands, and no deadline of the run ends it. Then the corners are saved, the run plays
    its pairs, the archive holds a picture for each and is whole, and the last record counts them.
    """
    case = Case(context, name, bare=True)
    work = case.directory / "output" / "held"
    stands = context.pace.stands
    run, played = asked_behind(case, "a new game, by passes, its page held open", SMALL,
                               case.calibrating(sinks="ENCODE_FILE"), SOLVE + [MASK], [],
                               env={"HM_OUTPUT_WORK_DIR": str(work)}, archive=work, stands=stands)
    assert len(case.pages) == 1, (name, "the pages", len(case.pages))
    announced = next(moment for moment, text in run.log if PAGE(text))
    committed = next(moment for moment, text in run.log if text.startswith(COMMITTED))
    case.close()
    return dict(pages=1, frames=played, stood=round(committed - announced, 1))


# The six mapping files of a game's alignment.
MAPPING_FILES = ("mapping_0000.tif", "mapping_0000_x.tif", "mapping_0000_y.tif",
                 "mapping_0001.tif", "mapping_0001_x.tif", "mapping_0001_y.tif")


def alignment_over_corners_case(context, name):
    """A new alignment over four real corners of the game's own file, into the sink that discards.

    The application's configurator hands the cropper of the graph a line asks for the corners of the document
    it has loaded, and a new alignment retires the game's corners only when it publishes. So what the cropper
    is handed goes by what the configurator has taken out of its document before: the saved output, and the
    corners with it, for a forced line that is typed with no owner, whose clean removes the calibration; for a
    calibration that is pending under its owner with its files not yet removed, which it cleans; and for a
    game that lacks a file of its
    alignment while a mapping file is left, for which its canvas check asks for a new generation. Each of
    those is launched here with a rink mask of the first frame, so that the line's own graph makes the
    alignment, and asks. A game without its six mapping files whose alignment is made in passes (a rink mask
    of a selected time) asks too: the graph that plays is configured behind the solve. With none of the six
    left and a rink mask of the first frame nothing is taken out: the cropper would be handed the corners of
    the output the launch replaces and ask nobody, and the application's start-up refuses the launch by name
    before it claims the game, which is then as it was (ANSWERS, handed). The launcher removes what depends
    on the alignment first, solves and asks, in all five.

    Each launch has a game of its own that holds a calibration of the launcher's, saved under an owner, its
    settings holding the corners chosen at its page. The launcher calibrates two games: one with the rink
    mask of the selected time, for the launch in passes, and one with a rink mask of the first frame, whose
    saved state, every file with its time, is copied into a game for each of the other four launches. Each
    launch that asks opens one page behind its restart's record; the operator's corners are saved, the
    stitched output has another name, and the six mapping files are there again. The one application's
    games are the launcher's too: its role needs the launcher beside it.
    """
    launcher = context.launcher if context.application else context.cli
    assert launcher, (name, "the games of this case are the launcher's calibrations: the one application's role "
                      "needs the launcher beside it")
    remade = context.answers["remade"]
    found = dict(pages=0, frames={})

    def calibrated(tag, *mask):
        """A game of its own that the launcher calibrated with this mask, its page answered: saved under an
        owner, with the corners chosen and every mapping file."""
        case = Case(context, "%s_%s" % (name, tag), bare=True)
        line = case.calibrating(*mask)
        asked = []

        def operator(process, page):
            asked.append(page.group(0))
            code, body = ask(page, "/save", points=SMALL)
            assert code == 200, (name, tag, "the page of the launcher's calibration", code, body[:200])

        run = case.launch([launcher] + line[1:], [(PAGE, operator)], runner=False)
        case.ended(run, 0, 1)
        state = (case.saved().get("hstream_ui") or {}).get("stitching_calibration") or {}
        assert len(asked) == 1 and case.corners() == SMALL and state.get("invalidation_id"), (
            name, tag, "the launcher's calibration of the game", len(asked), case.corners(), state)
        assert state.get("status") == "complete", (name, tag, "the launcher's calibration is not complete", state)
        missing = [path for path in MAPPING_FILES if not (case.state / path).is_file()]
        assert not missing, (name, tag, "the launcher's calibration left no", missing)
        return case

    def copied(base, tag):
        """A game of its own with the two cameras and the saved state of `base`, every file with its time: the
        launcher's calibration as that game holds it."""
        case = Case(context, "%s_%s" % (name, tag), bare=True)
        shutil.copytree(base.state, case.state, symlinks=True)
        held, copy = harness.saved_state(base.root, context.game), harness.saved_state(case.root, context.game)
        differs = sorted(path for path in set(held) | set(copy) if held.get(path) != copy.get(path))
        assert not differs and case.corners() == SMALL, (name, tag, "the copy of the launcher's calibration", differs)
        return case

    def asks(case, tag, what, line, lines, env=None):
        """The launch makes the alignment again and asks once; the corners saved are the operator's, on a
        stitched output of another name, with every mapping file there."""
        before = case.generation()
        _, pairs = asked_behind(case, what, SMALLER, line, SOLVE + [MASK], lines, env=env)
        assert case.generation() != before, (name, what, "the new alignment left the stitched output its name")
        missing = [path for path in MAPPING_FILES if not (case.state / path).is_file()]
        assert not missing, (name, what, "the new alignment left no", missing)
        assert len(case.pages) == 1, (name, what, "the pages", len(case.pages))
        found["pages"] += 1
        found["frames"][tag] = pairs
        case.close()

    # In passes: a rink mask of the selected time, the six mapping files gone.
    case = calibrated("passes")
    for path in MAPPING_FILES:
        (case.state / path).unlink()
    asks(case, "passes", "no mapping file left, the alignment made in passes", case.calibrating(), [])
    # The launcher's calibration with a rink mask of the first frame, which the four launches below start
    # from, each on a copy.
    first_frame = calibrated("first_frame", FIRST_FRAME)
    # One mapping file gone of six: the canvas check asks for a new generation.
    case = copied(first_frame, "one_map")
    (case.state / MAPPING_FILES[0]).unlink()
    asks(case, "one_map", "one mapping file gone of six, a mask of the first frame", case.calibrating(FIRST_FRAME),
         remade)
    # A forced line, typed with no owner: the configurator's clean removes the calibration. (The desktop's
    # Restart Stage is another line: it names the owner the window has just published the game pending under,
    # behind the window's own cleanup, which the configurator cleans nothing for, and it resolves no corners:
    # the window's calibrating cases play it, kept_restart_corners.)
    case = copied(first_frame, "forced")
    asks(case, "forced", "a forced line, a mask of the first frame",
         case.calibrating(FIRST_FRAME, "--force-reconfigure"), remade)
    # A calibration pending under its owner with its files not yet removed, launched with the words and the
    # variables a desktop gives a pending calibration: the owner on the line and in the environment, and a
    # completion asked. A desktop cleans before it launches; this is the state of a supervisor that leaves the
    # clean to the launch.
    case = copied(first_frame, "pending")
    owner = case.saved()["hstream_ui"]["stitching_calibration"]["invalidation_id"]
    text = case.config.read_text()
    for key, value in (("status", "pending"), ("rink_mask_status", "pending"), ("stale_from", "input"),
                       ("artifacts_invalidated", "false")):
        text = set_saved_scalar(text, ["hstream_ui", "stitching_calibration", key], value)
    case.config.write_text(text)
    assert case.corners() == SMALL, (name, "the pending game's corners", case.corners())
    asks(case, "pending", "a calibration pending under its owner, a mask of the first frame",
         case.calibrating(FIRST_FRAME, "--clean-expected-invalidation-id=" + owner), remade,
         env={"HSTREAM_CALIBRATION_PENDING": "1", "HSTREAM_CALIBRATION_INVALIDATION_ID": owner})
    # None of the six mapping files left, a mask of the first frame: each program's own answer.
    case = copied(first_frame, "none_left")
    for path in MAPPING_FILES:
        (case.state / path).unlink()
    line = case.calibrating(FIRST_FRAME)
    handed = context.answers["handed"]
    if handed[0] == "refuses":
        held = harness.saved_state(case.root, context.game)
        run = case.launch(line, runner=False)
        case.refused(run, handed[1], handed[2], "a new alignment in the launch's own graph over the game's corners")
        assert handed[3] in text_of(run), (name, "the refusal's reason for the solve", handed[3], text_of(run)[-2000:])
        case.no_page(run, "a launch that is refused")
        assert not stages_of(run), (name, "a refused launch calibrated", stages_of(run))
        after = harness.saved_state(case.root, context.game)
        changed = sorted(path for path in set(held) | set(after) if held.get(path) != after.get(path))
        assert not changed, (name, "a refused launch changed the game", changed)
        case.close()
        found["none_left"] = "refused"
    else:
        asks(case, "none_left", "no mapping file left, a mask of the first frame", line, remade)
        found["none_left"] = "asks"
    first_frame.close()
    return found


def own_graph_case(context, name):
    """The page where the line's own graph calibrates, into the sink that discards.

    A calibration whose rink mask is of a selected time is made in passes of their own, which have no
    cropper (after_calibration). Every other calibration is made in the graph the line asks for, and that
    graph has the cropper. Two launches of a game of the two cameras alone whose board is drawn and has no
    corners: a rink mask of the first frame, which the line's own graph makes behind its solve; and a
    completion asked for (HSTREAM_CALIBRATION_PENDING=1) of the calibrated game that launch left, with its
    corners taken away again, which calibrates nothing new.

    Either program asks once: one page, announced once the restart is acknowledged, and the Save's corners
    are the game's. The launcher calibrates and then plays. The application makes the graph that calibrated
    again, says so in two lines behind the calibration's completion and ahead of the restart's record, and
    the page is the cropper's of the graph that replaces it; of the completion it says the rink mask
    complete, which the launcher does not.
    """
    case = Case(context, name, bare=True)
    remade = context.answers["remade"]
    _, first_pairs = asked_behind(case, "a mask of the first frame on a new game", SMALL,
                                  case.calibrating(FIRST_FRAME), SOLVE + [MASK], remade)
    assert case.saved()["rink"]["mask_frame"]["selection"] == "auto", (name, case.saved()["rink"]["mask_frame"])
    first = case.generation()
    case.set_corners(None)
    _, second_pairs = asked_behind(case, "a completion asked of the calibrated game", SMALLER,
                                   case.calibrating(FIRST_FRAME), context.answers["completion"], remade,
                                   env=COMPLETION)
    assert case.generation() == first, (name, "a completion asked changed the stitched output")
    assert len(case.pages) == 2, (name, "the pages", len(case.pages))
    case.close()
    return dict(pages=2, frames=[first_pairs, second_pairs])


def kept_graph_case(context, name):
    """The page in a graph the application keeps, into the sink that discards.

    A game of the two cameras alone whose board is drawn and has no corners, a rink mask of the first frame,
    from the recording's beginning and not paced. The launcher calibrates in passes from any start and then
    plays. The application calibrates in the graph the line asks for and, from the beginning, goes on playing
    in it: it makes no graph again, says so in its record of the restart's time, and the cropper that asks
    is the calibrating graph's own. Either program asks once, behind the restart's record.
    """
    case = Case(context, name, bare=True)
    run, pairs = asked_behind(case, "a mask of the first frame, from the recording's beginning", SMALL,
                              case.calibrating(FIRST_FRAME, start="0"), SOLVE + [MASK])
    kept = [text.strip() for _, text in run.log if text.startswith(KEPT)]
    if context.answers["kept"]:
        assert len(kept) == 1 and kept[0].endswith(" detail=kept"), (name, "the record of a graph that is kept", kept)
    else:
        assert not kept, (name, "a record of a graph that is kept", kept)
    assert case.saved()["rink"]["mask_frame"]["selection"] == "auto", (name, case.saved()["rink"]["mask_frame"])
    case.close()
    return dict(pages=1, frames=pairs, kept=bool(kept))


def select_first_preview_case(context, name):
    """A first picture's page under a preview, on a line that plays.

    A calibrated game with its corners taken away, under the desktop's channels, drawn into no window, with
    no sound. The cropper asks at its first picture: no pair is completed before the page, the launch's
    channel says its first picture once, behind the page's answer, the corners saved are the ones chosen and
    are reported for the run's stitched output, and the run is stopped a dozen pairs on.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(None)
    generation = case.generation()
    shown = ready("program", context.answers["first"])
    steps = [(PAGE, Operator(case, points=wall)), (loaded, None), (shown, None), (More(12), "q")]
    run = case.launch(case.line("RENDER", "20", *WINDOWS, SILENT), steps, env=case.preview_environment())
    before = pairs_of(run.log[:run.taken[0][1]]) if run.taken else []
    assert not before, (name, "pairs were completed before the operator was asked", before[:3])
    times = case.held(run, steps=len(steps))
    said = [index for index, (_, text) in enumerate(run.log)
            if re.match(r"HSTREAM_PREVIEW channel=\S+ status=ready ", text)]
    assert len(said) == 1 and said[0] >= run.taken[1][1], (
        name, "the preview's first picture is said once, behind the page's answer", said, run.taken[1][1])
    assert sum(1 for _, text in run.log if PAGE(text)) == 1, (name, "a second page")
    committed_for(case, run, generation)
    assert case.corners() == wall and case.generation() == generation, (name, case.corners())
    case.close()
    return dict(frames=len(times), page_after=round(run.taken[0][0], 1))


# The sinks of each case of the page behind a calibration under outputs.
UNDER = {"calibration_preview": "RENDER", "calibration_preview_archive": "RENDER,ENCODE_FILE",
         "calibration_preview_paced": "RENDER", "calibration_archive": "ENCODE_FILE"}


def under_outputs_case(context, name):
    """The page behind a calibration under a preview, alone or beside an archive, and into an archive alone.

    Under the desktop's channels, drawn into no window, its sound played to a device that plays nothing, on
    games of the two cameras alone whose board is drawn. A new game with a rink mask of a selected time:
    passes of their own, and the line's own graph then plays a calibrated game and asks at its first
    picture. With the corners taken away again, a completion asked of that game: the line's own graph
    calibrates nothing new. And a second new game with a rink mask of the first frame: the line's own graph
    solves. Where the line's own graph calibrates the application makes it again, and the outputs are the
    second graph's alone.

    Each launch asks once, behind the restart's record, and its channel says its first picture once, behind
    the page's answer. Beside an archive each launch writes one file, below a directory of its own, which
    holds a picture for each pair the run said; and the completion's archive shows the chosen board on every
    picture: it is compared, in the places a board can be drawn in, with two archives of the same pairs, one
    with the board at the corners the game then has and one with no board. Each of the two is launched as
    the completion was, with a completion asked, and asks nobody. The launcher has two graphs: it plays a
    launch without corners on its shared graph, whose cropper asks, and one with corners or without a board
    on its default runner, which tracks otherwise (its last record says other track observations) and draws
    a board of another size. So the launcher is asked for its shared graph by name for the two, as it is
    for every launch of the cases that plays; the application has the one graph and is asked nothing.

    Into an archive alone (`calibration_archive`) the same three launches have no channel: the line names no
    window and no sound device, the page opens behind the restart's record all the same, and the archive is
    the one output. A fourth launch, of a third new game, names the stitched archive alone, and what comes of
    it is each program's own (ANSWERS, stitched_alone): the application calibrates, opens the page and writes
    the panorama's file; the launcher refuses the line as written, calibrates nothing and opens no page.

    Where the launch writes an archive, two more launches are a managed run's, under a manifest's variable,
    by the application alone (the launcher is given no such launch). The completion's line once more, on the
    calibrated game with its corners taken away again: no launch of the one application has played the page
    under a manifest, and its start-up refuses that launch before it claims the game (ANSWERS,
    managed_page): nothing is calibrated, no page is opened, nothing is written. And the line of a new game,
    which the start-up refuses earlier, for the game's missing state directory (ANSWERS, managed_new).
    """
    sinks, reads = UNDER[name], context.reads
    archived, shown = "ENCODE_FILE" in sinks, "RENDER" in sinks
    remade = context.answers["remade"]
    found = {}
    # Under a preview: the desktop's channels, and the sound played to a device that plays nothing.
    windows = [*WINDOWS, UNHEARD] if shown else []

    def beneath(case, tag, env=None):
        # A launch's output goes below a directory of its own, where its archive is the one video file.
        work = case.directory / "output" / tag
        environment = dict(env or {}, HM_OUTPUT_WORK_DIR=str(work))
        return work, case.preview_environment(environment) if shown else environment

    def launch(case, tag, what, chosen, stages, made, *more, env=None):
        work, environment = beneath(case, tag, env)
        line = case.calibrating(*windows, *more, sinks=sinks)
        _, found[tag] = asked_behind(case, what, chosen, line, stages, made, env=environment,
                                     channel="program" if shown else None, archive=work if archived else None)
        return archives_under(work)[0] if archived else None

    first = Case(context, name, bare=True)
    if name == "calibration_preview_paced":
        # The desktop's Play at normal speed (`--render-realtime`) of a new game: the passes are not paced, and
        # the graph that then plays keeps the source's pace. One launch: the page once, behind the restart's
        # record, and the channel's first picture once, behind the page's answer.
        launch(first, "paced", "a new game, by passes, at the source's pace", SMALL, SOLVE + [MASK], [],
               "--render-realtime")
        assert len(first.pages) == 1, (name, "the pages", len(first.pages))
        first.close()
        return dict(pages=1, frames=found)
    more = {}
    launch(first, "passes", "a new game, by passes", SMALL, SOLVE + [MASK], [])
    generation = first.generation()
    first.set_corners(None)
    chosen = first.ice()
    marked = launch(first, "completion", "a completion asked of the calibrated game", chosen,
                    context.answers["completion"], remade, env=COMPLETION)
    assert first.generation() == generation, (name, "a completion asked changed the stitched output")
    if archived:
        def reference(tag, scoreboard):
            work, environment = beneath(first, tag, COMPLETION)
            line = first.calibrating(*windows, sinks=sinks, scoreboard=scoreboard)
            run = first.launch(line, env=environment)
            first.ended(run, 0)
            first.no_page(run, "a completion asked of a game with corners")
            written = archives_under(work)
            assert len(written) == 1, (name, tag, "the archives written", text_of(run)[-2000:])
            return written[0]

        states = reads.shown(marked, {"none": reference("off", "0"), "chosen": reference("chosen", "1")})
        assert states == ["chosen"] * found["completion"], (name, "the board behind a calibration", states)
        assert first.corners() == chosen and first.generation() == generation, (name, first.corners())
    assert len(first.pages) == 2, (name, "the pages", len(first.pages))
    managed = context.answers["managed_page"] if archived else None
    if managed:
        # The page behind a calibration in a managed run: the calibrated game with its corners taken away
        # again and a completion asked, as the launch before, under a manifest. Refused before the claim, by
        # the page's name: nothing is calibrated, no page is opened, nothing is written.
        held = first.corners()
        first.set_corners(None)
        manifest = first.directory / "run.yaml"
        manifest.write_text("state: running\ntelemetry_only: false\n")
        work, environment = beneath(first, "managed", dict(COMPLETION, HSTREAM_JOB_MANIFEST=str(manifest)))
        run = first.launch(first.calibrating(*windows, sinks=sinks), env=environment, runner=False)
        first.refused(run, managed[1], managed[2], "the page behind a calibration in a managed run")
        first.no_page(run, "a managed run's line that is refused")
        assert not stages_of(run) and not archives_under(work) and len(first.pages) == 2, (
            name, "a refused managed run calibrated, wrote or asked", stages_of(run), archives_under(work))
        assert first.corners() is None and first.generation() == generation, (
            name, "a refused managed run changed the game", first.corners())
        first.set_corners(held)
        more["managed"] = "refused"
    first.close()
    second = Case(context, name + "_own", bare=True)
    launch(second, "own", "a mask of the first frame on a new game", SMALL, SOLVE + [MASK], remade, FIRST_FRAME)
    assert len(second.pages) == 1, (name, "the pages", len(second.pages))
    second.close()
    new = context.answers["managed_new"] if archived else None
    if new:
        # A managed run's line of a new game: refused before the claim for the game's missing state.
        under = Case(context, name + "_managed", bare=True)
        manifest = under.directory / "run.yaml"
        manifest.write_text("state: running\ntelemetry_only: false\n")
        work, environment = beneath(under, "managed", {"HSTREAM_JOB_MANIFEST": str(manifest)})
        run = under.launch(under.calibrating(*windows, sinks=sinks), env=environment, runner=False)
        under.refused(run, new[1], new[2], "a managed run of a new game")
        under.no_page(run, "a managed run's line that is refused")
        assert not stages_of(run) and not archives_under(work) and not under.pages, (
            name, "a refused managed run calibrated, wrote or asked", stages_of(run), archives_under(work))
        assert not under.state.exists(), (name, "a refused managed run left the new game a state")
        under.close()
        more["managed_new"] = "refused"
    if name == "calibration_archive":
        # Program's line with the stitched archive alone: the cropper's pictures go to a sink that drops
        # them, the page opens at the first of them all the same, and the one file is the panorama's.
        third = Case(context, name + "_stitched", bare=True)
        work, environment = beneath(third, "stitched")
        line = third.calibrating(sinks="ENCODE_STITCHED_FILE")
        answer = context.answers["stitched_alone"]
        if answer[0] == "refuses":
            # The line as written, refused before anything is calibrated: no stage is said, no page is
            # opened, no file is written and the new game has no alignment.
            run = third.launch(line, env=environment, runner=False)
            third.refused(run, answer[1], answer[2], "the stitched archive alone behind a calibration")
            third.no_page(run, "a line that is refused")
            assert not stages_of(run), (name, "a refused line calibrated", stages_of(run))
            assert not archives_under(work), (name, "a refused line wrote an archive", archives_under(work))
            assert not third.pages and not list(third.state.glob("*.pto")), (
                name, "a refused line calibrated the new game", len(third.pages), sorted(third.state.glob("*.pto")))
            third.close()
            return dict(pages=3, frames=found, stitched="refused", **more)
        _, found["stitched"] = asked_behind(
            third, "a new game, by passes, into the stitched archive alone", SMALL, line, SOLVE + [MASK], [],
            env=environment, archive=work)
        assert len(third.pages) == 1, (name, "the pages", len(third.pages))
        third.close()
        return dict(pages=4, frames=found, **more)
    return dict(pages=3, frames=found, **more)


def layout_calibration_case(context, name):
    """A pause of the process on a line that calibrates, with the layout's variable and without, into the
    sink that discards.

    With the variable (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR), which the desktop sets for every native launch,
    a pause keeps a picture for the layout's editor. Three launches of a game of the two cameras alone. A
    new game whose board is switched off, paused when its solve says its features, with the variable. With
    corners saved, a completion asked of that game with its board drawn, paused eight pairs into the
    playback that follows. And a forced calibration, paused where the first was, without the variable.

    A pause sent during a solve is each program's own answer. The launcher reads no command while it
    calibrates: the pause is prepared behind the calibration's completion, ahead of the restart's record
    and of the first pair. The application reads its commands while a pass runs and prepares the pause at
    once, ahead of the solve's end; resumed, the solve goes on. With the variable either keeps a
    description alone, which says why there is no picture, in each program's own words: the launcher's
    cropper has no corners, and the application's pass has no frame yet. Without the variable nothing is
    kept. Either way the run then calibrates, restarts and plays its quarter of a second.

    Behind the completion's restart the pause keeps the stitched picture inside the corners, with as many
    pixels as its description says, once: where the application makes the graph again the picture is the
    second graph's.
    """
    case, reads = Case(context, name, bare=True), context.reads
    kept = case.directory / "frame"
    kept.mkdir(mode=0o700)
    variable = {"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}
    place, words = context.answers["pause_solve"]
    whole = math.ceil(Fraction("0.25") * context.rate)
    solve = "HSTREAM_CALIBRATION stage=features status=started"
    complete = "HSTREAM_CALIBRATION stage=calibration status=complete"

    def files():
        return sorted(path.name for path in kept.iterdir())

    def during_a_solve(generation, what, *more, env=None):
        """A launch that makes its alignment, paused when the solve says its features."""
        seen = {}

        def answered(process, _):
            seen["files"] = files()
            seen["described"] = (json.loads((kept / "frame.json").read_text())
                                 if (kept / "frame.json").exists() else None)
            return "@process-resume %d" % generation

        steps = [(solve, "@process-pause %d" % generation), (prepared(generation), answered),
                 (resumed(generation), None)]
        run = case.launch(case.calibrating(*more, scoreboard="0"), steps, env=env, runner=False)
        case.ended(run, 0, len(steps))
        text = text_of(run)
        assert "runtime process pause failed" not in text, (name, what, "the pause failed", text[-2000:])
        lines = [line for _, line in run.log]
        at = lines.index(prepared(generation))
        completed = next(index for index, line in enumerate(lines) if line.startswith(complete))
        restarted = next(index for index, line in enumerate(lines) if line.startswith(RESTARTED))
        if place == "behind":
            assert completed < at < restarted, (
                name, what, "a pause sent during a solve is prepared behind the calibration", completed, at, restarted)
        else:
            assert at < completed, (name, what, "a pause sent during a solve is prepared at once", at, completed)
        assert not pairs_of(run.log[:max(at, restarted)]), (name, what, "a pair ahead of the restart")
        last = stages_of(run)
        assert list(last) == SOLVE + [MASK] and set(last.values()) == {"complete"}, (name, what, "the stages", last)
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == context.answers["restart"], (name, what, "the restart's records", records)
        case.no_page(run, what)
        played = len(pairs_of(run.log))
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=\d+$", text, re.M)
        assert summary and int(summary[1]) == played == whole, (name, what, "the pairs", played, whole)
        for path in kept.iterdir():
            path.unlink()
        return seen, played

    seen, first = during_a_solve(1, "a new game, with the variable", env=variable)
    assert seen["files"] == ["frame.json"] and seen["described"].get("error") == words and (
        "source" not in seen["described"]), (name, "what a pause during a solve keeps", seen)
    corners = case.ice()
    case.set_corners(corners)
    generation = case.generation()

    found = {}

    def keep(process, _):
        assert files() == ["frame.json", "frame.png"], (name, "no picture was kept", files())
        described, levels = reads.frame(kept)
        assert "error" not in described and described.get("source") == "stitched", (name, described)
        assert len(levels) == int(described["width"]) * int(described["height"]) > 0, (
            name, "the picture's pixels", len(levels), described)
        found["pixels"] = len(levels)
        return "@process-resume 2"

    steps = [(8, "@process-pause 2"), (prepared(2), keep), (resumed(2), None), (More(5), "q")]
    run = case.launch(case.calibrating(limit="20"), steps, env=dict(variable, **COMPLETION), runner=False)
    case.ended(run, 0, len(steps))
    text = text_of(run)
    lines = [line for _, line in run.log]
    made = [line.strip() for line in lines if line.strip() in ("Destroy pipeline", "Recreate pipeline")]
    assert made == context.answers["remade"], (name, "the lines of a graph that is made again", made)
    assert list(stages_of(run)) == context.answers["completion"], (name, "the stages of a completion", stages_of(run))
    assert lines.index(prepared(2)) > next(index for index, line in enumerate(lines) if line.startswith(RESTARTED)), (
        name, "the pause eight pairs into the playback came ahead of the restart's record")
    case.no_page(run, "a completion of a game with corners")
    behind = len(pairs_of(run.log))
    assert case.corners() == corners and case.generation() == generation, (name, case.corners())
    for path in kept.iterdir():
        path.unlink()

    seen, third = during_a_solve(3, "a forced calibration, without the variable", "--force-reconfigure")
    assert seen["files"] == [] and not files(), (name, "a pause without the variable kept a file", seen, files())
    case.close()
    return dict(place=place, frames=[first, behind, third], pixels=found["pixels"])


def layout_turned_case(context, name):
    """The layout's variable on a launch that turns the saved output.

    The desktop sets the variable (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) for every native launch, and its Play
    with the Rotation control moved is a launch at another rotation than the saved output's. A game with
    saved corners, its board hidden so that no page is owed, under the variable at a directory of the case's
    own.

    Program's line at that rotation, on three sets of sinks, each on a game of its own: into the sink that
    discards, under a preview with the desktop's channels, as the desktop's Play is, and into the Program
    archive. It makes the turned output's rink mask in passes of its own and then plays: it says the mask's
    stage and no stage of a solve, the restart's records as the program's role says them, and no page; the
    launcher's first pair may stand ahead of its restart's record, and none of the application's does
    (ANSWERS, restart_pair). The turn retires the game's corners with the output they were chosen on, so a
    pause of the process eight pairs into the playback keeps what the shared cropper keeps without corners:
    a description that says the corners are to be selected, and no picture. The run is resumed and stopped
    in order. The game then names another stitched output and holds no corners, and its maps are as they
    were; under a preview the channel says its first picture once, and the archive holds a picture for each
    pair the run said.

    The panorama's line at that rotation, on the game as it was, makes no mask and plays the turned panorama:
    into the sink that discards to its limit, where nothing is kept for the editor, and under the stitched
    monitor with one pause. What it leaves of the game's corners is each program's own (ANSWERS,
    panorama_turn): the application's configurator retires them with the output they were chosen on, and
    the launcher's stitched playback leaves the game as it was. Either way the pause under the monitor
    keeps no picture: the corners a game holds are of the stitched output the game names, and the shared
    library keeps a picture only inside corners of the output the frame names, which is the turned one. It
    keeps a description that says so (OTHER_OUTPUT), by either program.
    """
    reads = context.reads
    kept = context.directory / (name + "-frame-" + context.role)
    kept.mkdir(mode=0o700, parents=True)
    variable = {"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}

    def files():
        return sorted(path.name for path in kept.iterdir())

    def emptied():
        for path in kept.iterdir():
            path.unlink()

    def turned(case, what):
        """What every launch at that rotation leaves: the maps as they were. Returns what to close the case
        with: every path of the game that changed."""
        after = harness.saved_state(case.root, context.game)
        changed = sorted(path for path in set(case.before) | set(after) if case.before.get(path) != after.get(path))
        maps = [path for path in changed if path.endswith(".pto") or path.startswith("mapping_")]
        assert not maps, (name, what, "the launch replaced the alignment's files", maps)
        return changed

    def program(tag, sinks):
        """Program's line at the rotation on one set of sinks. Returns the pairs it played."""
        what = "Program's line " + tag
        case = Case(context, name + ("" if sinks == "FAKE" else "_" + tag))
        case.set_corners(case.wall())
        output = case.generation()
        shown, archived = "RENDER" in sinks, "ENCODE_FILE" in sinks
        work = case.directory / "output" / tag
        environment = dict(variable, HM_OUTPUT_WORK_DIR=str(work))
        if shown:
            environment = case.preview_environment(environment)
        seen = {}

        def answered(process, _):
            seen["files"] = files()
            seen["described"] = json.loads((kept / "frame.json").read_text()) if (kept / "frame.json").exists() else None
            return "@process-resume 1"

        steps = [(8, "@process-pause 1"), (prepared(1), answered), (resumed(1), None), (More(5), "q")]
        line = case.line(sinks, "20", *([*WINDOWS, UNHEARD] if shown else []), HIDDEN, TURN)
        run = case.launch(line, steps, env=environment, runner=False)
        case.ended(run, 0, len(steps))
        text = text_of(run)
        assert "runtime process pause failed" not in text, (name, what, "the pause failed", text[-2000:])
        last = stages_of(run)
        assert list(last) == [MASK] and set(last.values()) == {"complete"}, (name, what, "the stages of a turn", last)
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == context.answers["restart"], (name, what, "the restart's records", records)
        lines = [line for _, line in run.log]
        restarted = next(index for index, line in enumerate(lines) if line.startswith(RESTARTED))
        assert lines.index(prepared(1)) > restarted, (name, what, "the pause came ahead of the restart's record")
        # Where the first pair stands against the restart's record is each program's own.
        ahead = len(pairs_of(run.log[:restarted]))
        assert ahead <= (1 if context.answers["restart_pair"] == "ahead" else 0), (
            name, what, "the pairs ahead of the restart's record", ahead)
        case.no_page(run, "a turn whose board is hidden")
        assert seen["files"] == ["frame.json"] and seen["described"].get("error") == NO_CORNERS and (
            "source" not in seen["described"]), (name, what, "what a pause behind a turn keeps", seen)
        played = len(pairs_of(run.log))
        assert case.generation() != output, (name, what, "the line did not turn the saved output")
        assert case.corners() is None, (name, what, "the corners the turn left in the game", case.corners())
        if shown:
            ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
            assert ready == ["program"], (name, what, "the channels that said a first picture", ready)
            assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (
                name, what, "a channel failed", text[-3000:])
        if archived:
            written = archives_under(work)
            assert len(written) == 1, (name, what, "the archives written", [str(path) for path in written])
            frames = reads.frames(written[0])
            assert frames == played, (name, what, "the archive's pictures and the run's pairs", frames, played)
            reads.whole(written[0], frames)
        changed = turned(case, what)
        emptied()
        case.close(artifacts=changed)
        return played, seen["described"].get("error")

    played, words = program("discarded", "FAKE")
    under_preview, _ = program("preview", "RENDER")
    into_archive, _ = program("archive", "ENCODE_FILE")

    second = Case(context, name + "_panorama")
    wall = second.wall()
    second.set_corners(wall)
    run = second.launch(second.panorama("FAKE", "0.5", TURN), env=variable, runner=False)
    times = second.held(run)
    assert not stages_of(run), (name, "the panorama's line at a rotation made a mask", stages_of(run))
    second.no_page(run, "a stitched playback at a rotation")
    assert not files(), (name, "a run that was never paused kept a file for the editor", files())
    # What the panorama's line at a rotation leaves of the game's corners is each program's own.
    retires = context.answers["panorama_turn"] == "retires"
    left = None if retires else wall
    assert second.corners() == left, (name, "the corners the panorama's line at a rotation left", second.corners())
    changed = turned(second, "the panorama's line")
    second.close(artifacts=changed)

    # Under the stitched monitor, with one pause: a description alone, whatever corners the game holds.
    third = Case(context, name + "_monitor")
    third.set_corners(wall)
    monitored = {}

    def kept_under_monitor(process, _):
        monitored["files"] = files()
        monitored["described"] = json.loads((kept / "frame.json").read_text()) if (kept / "frame.json").exists() else None
        return "@process-resume 1"

    steps = [(8, "@process-pause 1"), (prepared(1), kept_under_monitor), (resumed(1), None), (More(5), "q")]
    run = third.launch(third.panorama("RENDER", "20", *PANORAMA_WINDOWS, SILENT, TURN), steps,
                       env=third.preview_environment(variable), runner=False)
    third.ended(run, 0, len(steps))
    text = text_of(run)
    assert "runtime process pause failed" not in text, (name, "the pause under the monitor failed", text[-2000:])
    assert not stages_of(run), (name, "the panorama's line under the monitor made a mask", stages_of(run))
    third.no_page(run, "a stitched playback at a rotation under its monitor")
    described = monitored["described"] or {}
    assert monitored["files"] == ["frame.json"] and "source" not in described, (
        name, "what a pause of a turned panorama keeps", monitored)
    assert described.get("error") == OTHER_OUTPUT, (name, "the description of a turned panorama's pause", monitored)
    assert third.corners() == left, (name, "the corners the panorama's line under the monitor left", third.corners())
    monitor_pairs = len(pairs_of(run.log))
    changed = turned(third, "the panorama's line under the monitor")
    emptied()
    third.close(artifacts=changed)
    return dict(frames=[played, len(times)], kept=words, preview=under_preview, archive=into_archive,
                monitor=dict(pairs=monitor_pairs, kept=sorted(monitored["files"]), error=described.get("error")))


# The sinks of each case of the page behind a turn.
TURNS = {"turn_page": "FAKE", "turn_page_preview": "RENDER", "turn_page_preview_archive": "RENDER,ENCODE_FILE",
         "turn_page_archive": "ENCODE_FILE"}


def turn_page_case(context, name):
    """The selector's page behind a turn of the saved output, on one set of sinks.

    A game with saved corners. Program's line at another rotation than the saved output's, its board drawn:
    the corners are retired with the output they were chosen on, the turned output's rink mask is made in
    passes of its own, and the graph that then plays asks for the corners at its first picture. One page,
    behind the restart's record. The turn has retired the corners by then, so the page's draft is a
    suggestion of the selector's, where its model is on the host, or none, and never the corners of the
    output the run left; the game names another stitched output than it did; and the page's picture is the
    game's snapshot, which is the turned output's and not the one the game had. The operator saves corners
    of its own, not the suggestion, the run plays its pairs, and the game then holds the chosen corners for
    the turned output, its maps as they were.

    A second launch turns that game again, with a rink mask of the first frame: the mask is made in the graph
    the line asks for, which the application retires and makes again and the launcher makes in passes
    (ANSWERS, remade). The page is the cropper's of the graph that plays: once, its draft a suggestion or
    none again, its picture the second turned output's.

    Under a preview the desktop's channel says its first picture once, behind the page's answer. Beside an
    archive each launch writes one file, below a directory of its own, which holds a picture for each pair
    the run said; and the first launch's archive shows the chosen board on every picture: it is compared, in
    the places a board can be drawn in, with two archives of the same line on the game as that launch left
    it, which is turned already: one with the board at the saved corners and one with the board hidden. Each
    of the two makes no mask and asks nobody.

    Every launch is under the layout's variable (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR), at a directory of the
    case's own, as the desktop sets it for every launch: none is paused, and each leaves the directory empty.

    Where the launch writes an archive and has no preview, the first line is launched once more ahead of all
    that as a managed run's, under a manifest's variable, by the application alone (the launcher is given no
    such launch): a turn makes its mask, so the page would come behind it in a managed run with no preview,
    and the start-up refuses the launch before it claims the game, in the turn's words (ANSWERS,
    managed_turn_page): no mask is made, no page is opened, nothing is written, and the game keeps its output
    and its corners. Under a preview beside the archive that managed run is played: `turn_page_managed`.
    """
    sinks, reads = TURNS[name], context.reads
    archived, shown = "ENCODE_FILE" in sinks, "RENDER" in sinks
    windows = [*WINDOWS, UNHEARD] if shown else []
    case = Case(context, name)
    wall, ice = case.wall(), case.ice()
    case.set_corners(wall)
    outputs, pictures = [case.generation()], [hashlib.sha256((case.state / "s.png").read_bytes()).hexdigest()]
    found, more, proposed = {}, {}, []
    # The corners the next turn retires, and the ones the operator then saves.
    turn = dict(retired=wall, chosen=None)

    kept = case.directory / "frame"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700)

    def beneath(tag, env=None):
        work = case.directory / "output" / tag
        environment = dict(env or {}, HM_OUTPUT_WORK_DIR=str(work), HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=str(kept))
        return work, case.preview_environment(environment) if shown else environment

    def unpaused(what):
        left = sorted(path.name for path in kept.iterdir())
        assert not left, (name, what, "a run that was never paused kept a file for the editor", left)

    def look(page, draft):
        # The turn has retired the corners and named its output by the time the page opens, and the page
        # shows that output's snapshot. Its draft is the selector's own suggestion or none.
        suggestion = draft_of_no_corners(draft, turn["retired"])
        assert suggestion != turn["chosen"], (name, "the operator's corners are the page's suggestion", suggestion)
        proposed.append(bool(suggestion))
        assert case.corners() is None, (name, "the turn kept the corners of the output it left", case.corners())
        assert case.generation() not in outputs, (name, "the page opened on an output the game had before")
        code, picture = ask(page, "/image")
        assert code == 200 and picture[:8] == PNG, (name, "the page's picture", code)
        assert picture == (case.state / "s.png").read_bytes(), (name, "the page does not show the game's snapshot")
        digest = hashlib.sha256(picture).hexdigest()
        assert digest not in pictures, (name, "the page shows a picture of an output the game had before")
        outputs.append(case.generation())
        pictures.append(digest)

    def turned(tag, what, chosen, stages, made, *rotation):
        work, environment = beneath(tag)
        turn["chosen"] = chosen
        line = case.line(sinks, "0.25", *windows, *rotation)
        _, found[tag] = asked_behind(case, what, chosen, line, stages, made, env=environment,
                                     channel="program" if shown else None, archive=work if archived else None,
                                     look=look)
        assert case.generation() == outputs[-1], (name, what, "the output the game names behind the page's answer")
        unpaused(what)
        return archives_under(work)[0] if archived else None

    # Under a preview the page behind a turn is played in a managed run (`turn_page_managed`): the line that
    # is refused under a manifest is the one with no preview.
    plays_shown = context.answers["managed_turn_preview"][0] == "plays"
    managed = context.answers["managed_turn_page"] if archived and not (shown and plays_shown) else None
    if managed:
        manifest = case.directory / "run.yaml"
        manifest.write_text("state: running\ntelemetry_only: false\n")
        work, environment = beneath("managed", {"HSTREAM_JOB_MANIFEST": str(manifest)})
        run = case.launch(case.line(sinks, "0.25", *windows, TURN), env=environment, runner=False)
        case.refused(run, managed[1], managed[2], "the page behind a turn in a managed run")
        case.no_page(run, "a managed run's line that is refused")
        assert not stages_of(run) and not archives_under(work), (
            name, "a refused managed run made a mask or wrote", stages_of(run), archives_under(work))
        assert case.corners() == wall and case.generation() == outputs[0], (
            name, "a refused managed run changed the game", case.corners())
        more["managed"] = "refused"
    marked = turned("turned", "a turn of the saved output", ice, [MASK], [], TURN)
    assert case.corners() == ice and len(case.pages) == 1, (name, "the first turn", case.corners(), len(case.pages))
    if archived:
        def reference(tag, *board):
            work, environment = beneath(tag)
            run = case.launch(case.line(sinks, "0.25", *windows, TURN, *board), env=environment)
            case.ended(run, 0)
            unpaused(tag)
            case.no_page(run, "a launch at the rotation the game is turned to")
            assert not stages_of(run), (name, tag, "a launch at the saved rotation made a mask", stages_of(run))
            written = archives_under(work)
            assert len(written) == 1, (name, tag, "the archives written", text_of(run)[-2000:])
            return written[0]

        states = reads.shown(marked, {"none": reference("off", HIDDEN), "chosen": reference("chosen")})
        assert states == ["chosen"] * found["turned"], (name, "the board behind a turn", states)
        assert case.corners() == ice and case.generation() == outputs[-1], (name, case.corners())
    turn["retired"] = ice
    turned("again", "a second turn, its mask of the first frame", wall, [MASK], context.answers["remade"],
           TURN_AGAIN, FIRST_FRAME)
    assert case.corners() == wall and len(case.pages) == 2, (name, "the second turn", case.corners(), len(case.pages))
    assert len(set(outputs)) == 3 and len(set(pictures)) == 3, (name, "the outputs and their pictures", outputs)
    after = harness.saved_state(case.root, context.game)
    changed = sorted(path for path in set(case.before) | set(after) if case.before.get(path) != after.get(path))
    maps = [path for path in changed if path.endswith(".pto") or path.startswith("mapping_")]
    assert not maps, (name, "a turn replaced the alignment's files", maps)
    case.close(artifacts=changed)
    return dict(pages=2, frames=found, proposed=proposed, **more)


def managed_command(case, line, root):
    """`line` as a managed run's command, which is what a desktop's Play with an export on is: the finalizer
    makes a run below `root`, which the launch is given as its output's root too, runs the line under the
    run's manifest, keeps what the line prints in the run's log and publishes what it wrote into the game. The
    command is one process to its launcher, which says the finalizer's lines and its program's (the prompts'
    cases' wrapper). Returns the command and the run's name."""
    from AmdPromptCases import MANAGED
    finalizer = case.context.finalizer
    assert finalizer, (case.name, "this case is a managed run: name the finalizer with --finalizer=PATH")
    run = "case-" + uuid.uuid4().hex
    wrapper = case.directory / "managed-run.py"
    wrapper.write_text(MANAGED)
    return [sys.executable, "-B", str(wrapper), str(case.directory / ("managed-" + run + ".log")),
            str(root / case.game.name / "runs" / run / "pipeline.log"),
            finalizer, "--game-dir", str(case.game), "--work-root", str(root), "--run-id", run, "--", *line], run


def turn_page_managed_case(context, name):
    """The selector's page behind a turn of the saved output IN A MANAGED RUN, under a preview beside the
    Program archive: the desktop's Play with an export on, of a game whose board is in use, once its Rotation
    control was moved and saved.

    A game with saved corners, its board drawn. `turn_page_preview_archive`'s first line, under the desktop's
    channels and the layout's variable, as a managed run: the finalizer makes the run and its manifest, runs
    the line under it and publishes what it wrote. The turn retires the corners, and the turned output's rink
    mask is made in passes; one page opens behind the restart's record, its picture the turned output's
    snapshot and its draft the selector's own suggestion or none; the operator saves corners over HTTP; the
    channel says its first picture once, behind the page's answer; the run plays its pairs to its limit and
    ends well. Then the finalizer publishes: the run's receipt says complete, its working directory is gone,
    and the game's directory gained what the receipt names and nothing else, among it the Program archive
    under its published name, with a picture for each pair the run said. What else the run published is
    said and not held: the play tracker's database, which a managed run records where the settings have the
    telemetry on, as the baseline does. The game names another stitched output and holds the corners the
    operator chose, its maps as they were, and the directory the layout's variable names is empty.

    Each program's answer is its own (ANSWERS, managed_turn_preview): a program that refused the line before
    it claimed the game would be held to its refusal, with nothing made, nothing published and the game as it
    was.
    """
    answer = context.answers["managed_turn_preview"]
    case = Case(context, name)
    wall, ice = case.wall(), case.ice()
    case.set_corners(wall)
    output, picture = case.generation(), hashlib.sha256((case.state / "s.png").read_bytes()).hexdigest()
    kept = case.directory / "frame"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700)
    root = case.directory / "output"
    environment = case.preview_environment({"HM_OUTPUT_WORK_DIR": str(root),
                                            "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)})
    what = "a turn of the saved output in a managed run, under a preview beside an archive"
    line = case.line("RENDER,ENCODE_FILE", "0.25", *WINDOWS, UNHEARD, TURN)
    command, run_name = managed_command(case, line, root)
    held = set(case.game.iterdir())
    receipt_of = case.state / ("hstream-job-" + run_name + ".yaml")
    work = root / case.game.name / "runs" / run_name
    if answer[0] == "refuses":
        run = case.launch(command, env=environment, runner=False)
        text = text_of(run)
        assert run.code != 0 and answer[2] in text, (name, what, "the refusal", run.code, text[-3000:])
        case.no_page(run, "a managed run's line that is refused")
        played = [entry.strip() for _, entry in run.log
                  if entry.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
        assert not played and not stages_of(run), (name, what, "a refused managed run played", played[:3])
        receipt = yaml.safe_load(receipt_of.read_text()) if receipt_of.is_file() else {}
        assert (receipt or {}).get("state") != "complete" and set(case.game.iterdir()) == held, (
            name, what, "a refused managed run published", receipt, sorted(path.name for path in case.game.iterdir()))
        assert case.corners() == wall and case.generation() == output, (
            name, what, "a refused managed run changed the game", case.corners())
        case.close()
        return dict(managed="refused")
    drafts = []

    def look(page, draft):
        # The turn has retired the corners and named its output by the time the page opens, and the page
        # shows that output's snapshot. Its draft is the selector's own suggestion or none.
        drafts.append(bool(draft_of_no_corners(draft, wall)))
        assert case.corners() is None, (name, "the turn kept the corners of the output it left", case.corners())
        assert case.generation() != output, (name, "the page opened on the output the game had before")
        code, shown = ask(page, "/image")
        assert code == 200 and shown[:8] == PNG, (name, "the page's picture", code)
        assert shown == (case.state / "s.png").read_bytes(), (name, "the page does not show the game's snapshot")
        assert hashlib.sha256(shown).hexdigest() != picture, (
            name, "the page shows the picture of the output the game had before")

    run, pairs = asked_behind(case, what, ice, command, [MASK], [], env=environment, channel="program", look=look)
    assert len(case.pages) == 1 and case.corners() == ice and case.generation() != output, (
        name, what, "the game behind the run", len(case.pages), case.corners())
    left = sorted(path.name for path in kept.iterdir())
    assert not left, (name, what, "a run that was never paused kept a file for the editor", left)
    # What the finalizer published.
    receipt = yaml.safe_load(receipt_of.read_text()) if receipt_of.is_file() else None
    assert receipt and receipt.get("state") == "complete", (
        name, what, "the run's receipt", receipt.get("state") if receipt else "none", text_of(run)[-3000:])
    assert not work.exists(), (name, what, "the run's working directory is left", str(work))
    named = [Path(item["destination"]) for item in receipt.get("artifacts") or []]
    gained = set(case.game.iterdir()) - held
    assert {path.resolve() for path in gained} == {path.resolve() for path in named}, (
        name, what, "what the game's directory gained", sorted(path.name for path in gained),
        sorted(path.name for path in named))
    videos = [path for path in named if path.suffix.lower() in (".mp4", ".mkv")]
    assert len(videos) == 1 and re.fullmatch(
        re.escape(case.game.name) + r"-program_8k_output-with-audio-\d+\.mp4", videos[0].name), (
            name, what, "the archives published", [path.name for path in videos])
    # The published file is the finalizer's remux of what the run wrote, and its sound ends a quarter of a
    # frame ahead of its pictures (fifteen pictures of 0.25025 s, sound of 0.25 s): it is held by its
    # pictures, one for each pair, and not to picture and sound ending together, as a run's own file is.
    frames = context.reads.frames(videos[0])
    assert frames == pairs, (name, what, "the published archive's pictures and the run's pairs", frames, pairs)
    after = harness.saved_state(case.root, context.game)
    changed = sorted(path for path in set(case.before) | set(after) if case.before.get(path) != after.get(path))
    maps = [path for path in changed if path.endswith(".pto") or path.startswith("mapping_")]
    assert not maps, (name, what, "a turn replaced the alignment's files", maps)
    case.close(artifacts=changed)
    return dict(managed="played", pages=1, frames=pairs, proposed=drafts, published=sorted(path.name for path in named))


def turn_unattended_case(context, name):
    """A turn of the saved output with a board in use and nobody to ask, into the sink that discards.

    A game with saved corners, its board drawn. Program's line at another rotation with prompts disabled
    (HM_NO_SCOREBOARD=1): the turn retires the corners, the turned output's rink mask is made in passes, and
    at the first picture the selector opens no page and saves the four zeros that switch the scoreboard off;
    the run plays its pairs. Then, with corners in the game again, a second turn by a detached run
    (HSTREAM_PROGRAM_BATCH=1): no page, and nothing is saved, so the game holds no corners behind it. Each
    launch says the mask's stage and no stage of a solve and the restart's records as the program's role says
    them, and the game names another stitched output behind each, its maps as they were.
    """
    case = Case(context, name)
    wall = case.wall()
    case.set_corners(wall)
    outputs = [case.generation()]

    def turn(what, rotation, variable, left):
        run = case.launch(case.line("FAKE", "0.25", rotation), env={variable: "1"}, runner=False)
        case.ended(run, 0)
        text = text_of(run)
        last = stages_of(run)
        assert list(last) == [MASK] and set(last.values()) == {"complete"}, (name, what, "the stages of a turn", last)
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == context.answers["restart"], (name, what, "the restart's records", records)
        case.no_page(run, what)
        pairs = len(pairs_of(run.log))
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=\d+$", text, re.M)
        assert summary and int(summary[1]) == pairs > 0, (name, what, "the pairs", text[-2000:])
        assert case.generation() not in outputs, (name, what, "the launch did not turn the saved output")
        outputs.append(case.generation())
        assert case.corners() == left, (name, what, "the corners the launch left", case.corners())
        return pairs

    disabled = turn("a turn with prompts disabled", TURN, "HM_NO_SCOREBOARD", ZEROS)
    case.set_corners(wall)
    detached = turn("a turn by a detached run", TURN_AGAIN, "HSTREAM_PROGRAM_BATCH", None)
    after = harness.saved_state(case.root, context.game)
    changed = sorted(path for path in set(case.before) | set(after) if case.before.get(path) != after.get(path))
    maps = [path for path in changed if path.endswith(".pto") or path.startswith("mapping_")]
    assert not maps, (name, "a turn replaced the alignment's files", maps)
    case.close(artifacts=changed)
    return dict(frames=[disabled, detached])


# The sinks of each case of the layout's picture, and whether its line is the panorama's.
LAYOUTS = {"layout_discard": ("FAKE", False), "layout_preview": ("RENDER", False),
           "layout_preview_discard": ("RENDER,FAKE", False), "layout_archive": ("ENCODE_FILE", False),
           "layout_preview_archive": ("RENDER,ENCODE_FILE", False), "layout_panorama": ("FAKE", True),
           "layout_panorama_preview": ("RENDER", True)}


def layout_case(context, name):
    """The picture a paused run keeps for the layout's editor (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR), on one
    set of sinks.

    A game with saved corners and no layout in use. A pause of the process leaves `frame.json` and
    `frame.png` in the directory: the stitched picture inside the corners, with as many pixels as its
    description says. Program's line then takes a first layout the editor saves while the run is paused
    (`selected-layout.json`, under the pause's number): it says readings from the resume on. A stitched
    playback reads no board and keeps the picture all the same. With no layout in use its stitcher is given
    no corners to leave untoned, so under the largest exposure the kept board has the exposure's gain
    (`panorama_layout` has the board of a launch whose layout is in use).
    """
    sinks, panorama = LAYOUTS[name]
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(wall)
    if panorama:
        _, found = kept_boards(case, name, sinks, untoned=False)
        assert case.corners() == wall, (name, case.corners())
        case.close()
        return found
    kept = case.directory / "frame"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700)
    env = {"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}
    renders = "RENDER" in sinks
    if renders:
        env = case.preview_environment(env)
    found = {}

    def keep(process, _):
        assert (kept / "frame.json").exists() and (kept / "frame.png").exists(), (
            name, "no picture was kept", sorted(path.name for path in kept.iterdir()))
        described, levels = reads.frame(kept)
        assert "error" not in described and described.get("source") == "stitched", (name, described)
        assert len(levels) == int(described["width"]) * int(described["height"]) > 0, (
            name, "the picture's pixels", len(levels), described)
        found["pixels"] = len(levels)
        # As the editor writes it: the layout, its key, the pause it was saved under, and an alignment,
        # which is empty for a layout nobody has fitted.
        (kept / "selected-layout.json").write_text(json.dumps(
            {"generation": "1", "key": "managed:fixture", "alignment": {}, "profile": LAYOUT}))
        return "@process-resume 1"

    line = case.line(sinks, "20", *(WINDOWS + [SILENT] if renders else []), SHOWN,
                     "--options=rink.scoreboard.readings.log=true",
                     "--options=rink.scoreboard.readings.per_second=10",
                     *([output(case.directory / "paused.mp4")] if "ENCODE_FILE" in sinks else []))
    steps = [(20, "@process-pause 1"), (prepared(1), keep), (resumed(1), None), (READING, None), (More(5), "q")]
    run = case.launch(line, steps, env=env)
    times = case.held(run, steps=len(steps))
    assert any(line.startswith(LAYOUT_READY + "stitched") for _, line in run.log), (
        name, "the run did not say that its picture is ready")
    before = [line for _, line in run.log[:run.taken[1][1]] if line.startswith(READING)]
    assert not before, (name, "a reading before the editor's layout", before[:2])
    found.update(readings=len(readings_of(run)), frames=len(times))
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return found


def layout_pause_page_case(context, name):
    """A pause of the process with the layout's variable, into an archive alone, while a page on request is
    open, in a run of one second.

    The variable makes the application pause its pipeline first, where the launcher pauses none. The cropper
    holds its picture while its page stands, and no sink of the archive waits for a picture at a change of
    state: the pipeline's pause arrives with the page open. Either program says the pause prepared, is
    resumed, and behind the declined page plays the second's pairs into an archive that holds them all. A
    run that stood paused behind its page would be ended short of the second by its limit's watch of the
    position, a minute later, with status 0.
    """
    case, reads = Case(context, name), context.reads
    wall = case.wall()
    case.set_corners(wall)
    kept = case.directory / "frame"
    kept.mkdir(mode=0o700)
    operator = Operator(case, cancel=True, starts_from=wall, then="@process-pause 7", leave_open=True)
    steps = [(5, ASKED), (TAKEN, None), (PAGE, operator), (prepared(7), "@process-resume 7"),
             (resumed(7), operator.answer), (cancelled, None)]
    limit = "1"
    path, run = case.archive("paused", limit, steps=steps, env={"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)})
    played = len(pairs_of(run.log))
    whole = math.ceil(Fraction(limit) * context.rate)
    said = [line.strip() for _, line in run.log if STOOD in line]
    assert played == whole and not said, (name, "a run that plays on behind its pause", played, whole, said)
    frames = reads.frames(path)
    assert frames == played, (name, "the archive's pictures and the run's pairs", frames, played)
    reads.whole(path, frames)
    assert case.corners() == wall, (name, case.corners())
    case.close()
    return dict(frames=frames, of=whole)


def camera_drawn_case(context, name):
    """The board's own camera: a recorded camera of one colour is drawn where the settings place the board,
    on every frame and nowhere else (the harness's `scoreboard_camera`)."""
    case, reads = Case(context, name), context.reads
    plain = case.reference("off", "0.1")
    settings = harness.scoreboard_camera_settings(case.directory, context.start)
    marked, _ = case.archive("camera", "0.1", "--settings-overlay", str(settings))
    inside, outside = reads.squares(marked, plain)
    assert inside > 16 and outside < 16, (name, "the board's squares and the others", inside, outside)
    width, _ = reads.size(marked)
    board, tint = (width // 10, width // 20), (0x20, 0x10, 0xA0)
    share = harness.colour_share(marked, (board[0] - 16, board[1] - 16, 8, 8), tint, 24)[0]
    beside = harness.colour_share(marked, (16, board[1], board[0] + 8, 0), tint, 24)[1]
    below = harness.colour_share(marked, (board[0], 16, 0, board[1] + 8), tint, 24)[1]
    assert share >= 0.99 and beside <= 0.01 and below <= 0.01, (name, "the camera's colour", share, beside, below)
    case.close()
    return dict(inside=inside, outside=outside, share=share)


def camera_read_case(context, name):
    """The board's own camera read with a layout of one digit, in each display: one reading of the digit
    within a tenth of a second of the start where the run says its readings (the harness's
    `scoreboard_readings`). Under the camera a reading's time is each program's clock's."""
    case = Case(context, name)
    settings = harness.scoreboard_camera_settings(case.directory, context.start, digit=True)
    options = json.loads(settings.read_text())
    board = options["rink"]["scoreboard"]
    layout = case.directory / "reader.json"
    layout.write_text(json.dumps(LAYOUT))
    board.update({"readings": {"layout": str(layout), "per_second": 1}, "position": "upper-left",
                  "teams": {"home": {"name": "JETS", "color": "#FF20E0"}, "away": {"name": "Owls", "color": "#08DDFF"}},
                  "projected_width": "%10", "projected_height": "%20", "scoreboard_scale": 1,
                  "flip_horizontal": False, "flip_vertical": False})
    found = {}
    for mode in ("real", "generated", "both", "hidden"):
        logging = mode in ("real", "both")
        if logging:
            board["readings"]["log"] = True
        else:
            board["readings"].pop("log", None)
        board["display"] = "both" if mode == "hidden" else mode
        settings.write_text(json.dumps(options))
        _, run = case.archive(mode, "0.1", "--settings-overlay", str(settings), HIDDEN if mode == "hidden" else SHOWN)
        readings = [told for _, told in readings_of(run)]
        if logging:
            assert len(readings) == 1 and readings[0]["fields"] == {"home_score": 1}, (name, mode, readings)
            found[mode] = readings[0]["time_ns"]
            # The reading's time is the game's time its picture was asked for, by the program's own clock.
            first = pairs_of(run.log)[0]
            grid = math.ceil(Fraction(context.start) * context.rate) * context.period
            clock = first if context.answers["camera_clock"] == "pair" else grid
            assert abs(found[mode] - clock) <= 1, (
                name, mode, "the reading's time by the program's clock", found[mode], float(clock), first, float(grid))
            assert abs(first - grid) < context.period, (name, mode, "the two clocks", first, float(grid))
        else:
            assert not readings, (name, mode, readings)
    case.close()
    return found


def camera_stop_case(context, name):
    """A Stop in a run whose scoreboard is the board's own camera, twenty pairs into two and a half seconds:
    into the sink that discards, into an archive, and into Program's archive beside the stitched archive,
    whose sink does not stand behind the cropper and has its end from the cameras' source alone. Each run
    ends in order: status 0 and its last record, short of its limit's pairs, within the five seconds a
    program gives a Stop. Program's archive holds a picture for every pair the run says, whole, and the
    stitched archive is whole and holds no fewer. How many pairs the stitched archive holds that Program's
    does not is each program's own (ANSWERS, camera_stop): none by the launcher, which drains the pairs
    under way, and the case holds that; by the application the pairs its cropper had not handed on when the
    Stop cancelled the camera, which can be none: the case holds no number of them and says the one it
    found."""
    case, reads = Case(context, name), context.reads
    settings = harness.scoreboard_camera_settings(case.directory, context.start)
    whole = -(-Fraction("2.5") * 10**9 // context.period)
    found = {}
    for tag, sinks in (("discard", "FAKE"), ("archive", "ENCODE_FILE"),
                       ("beside", "ENCODE_FILE,ENCODE_STITCHED_FILE")):
        program = case.directory / ("stopped-%s.mp4" % tag)
        stitched = case.directory / ("stopped-%s-stitched.mp4" % tag)
        words = ["--settings-overlay", str(settings)]
        if "ENCODE_FILE" in sinks:
            words.append(output(program))
        if "ENCODE_STITCHED_FILE" in sinks:
            words += [STITCHED_OUTPUT + str(stitched), STITCHED_FILTER]
        run = case.launch(case.line(sinks, "2.5", *words), [(20, "q")])
        played = len(case.held(run, 1))
        sent, _, before = run.taken[0]
        behind = round(run.log[-1][0] - sent, 2)
        assert before <= played < whole, (name, tag, "a run that was stopped short of its limit", before, played, whole)
        assert behind < 5.0, (name, tag, "the run's end behind its Stop", behind)
        told = dict(frames=played, before=before, behind_the_stop=behind)
        if "ENCODE_FILE" in sinks:
            frames = reads.frames(program)
            assert frames == played, (name, tag, "the archive's pictures and the run's pairs", frames, played)
            reads.whole(program, frames)
        if "ENCODE_STITCHED_FILE" in sinks:
            assert stitched.exists(), (name, tag, "no stitched archive", text_of(run)[-2000:])
            panoramas = reads.frames(stitched)
            reads.whole(stitched, panoramas)
            dropped = panoramas - played
            if context.answers["camera_stop"] == "drains":
                assert dropped == 0, (name, tag, "a program that drains left pairs out of Program", panoramas, played)
            else:
                # Not held: how many. Held: the stitched archive holds no fewer pictures than Program's.
                assert dropped >= 0, (name, tag, "the stitched archive holds fewer pictures", panoramas, played)
            told.update(stitched=panoramas, dropped=dropped)
        found[tag] = told
    case.close()
    return found


def stand_still(seconds, then):
    """A step's act: the process is stopped, as its desktop stops it, stands for that long, goes on, and is
    told `then`."""
    def act(process, _):
        os.kill(process.pid, signal.SIGSTOP)
        os.waitpid(process.pid, os.WUNTRACED)
        time.sleep(seconds)
        os.kill(process.pid, signal.SIGCONT)
        return then
    return act


def camera_pause_case(context, name):
    """A pause of the process in a run whose scoreboard is the board's own camera, into an archive. The
    camera's own deadline is lowered to two seconds and the process stands for four: the camera's clock
    leaves an acknowledged pause out of its deadlines, so the run goes on at the resume, plays its limit's
    pairs and ends in order. Its archive holds a picture for each pair, whole, with the camera's colour on
    the board in every one, the pictures behind the pause among them."""
    case, reads = Case(context, name), context.reads
    settings = harness.scoreboard_camera_settings(case.directory, context.start)
    options = json.loads(settings.read_text())
    options["rink"]["scoreboard"]["camera"]["operation_timeout_ms"] = 2000
    settings.write_text(json.dumps(options))
    whole = math.ceil(Fraction("1.5") * context.rate)
    steps = [(20, "@process-pause 1"), (prepared(1), stand_still(4.0, "@process-resume 1")), (resumed(1), None)]
    path, run = case.archive("paused", "1.5", "--settings-overlay", str(settings), steps=steps)
    played = len(pairs_of(run.log))
    before = run.taken[1][2]
    assert played == whole > before, (name, "a run that plays on behind its pause", played, whole, before)
    stood = round(run.taken[2][0] - run.taken[1][0], 2)
    assert stood >= 4.0, (name, "the process stood for less than it was stopped for", stood)
    frames = reads.frames(path)
    assert frames == played, (name, "the archive's pictures and the run's pairs", frames, played)
    reads.whole(path, frames)
    width, _ = reads.size(path)
    board, tint = (width // 10, width // 20), (0x20, 0x10, 0xA0)
    share = harness.colour_share(path, (board[0] - 16, board[1] - 16, 8, 8), tint, 24)[0]
    assert share >= 0.99, (name, "the camera's colour on the board of every picture", share)
    case.close()
    return dict(frames=frames, before=before, stood=stood, share=share)


def camera_seek_case(context, name):
    """A seek in a run whose scoreboard is the board's own camera, read with a layout of one digit, ten
    readings a second, each said. Two and a half seconds into the sink that discards; at its twelfth pair
    the run is moved a second forward, and twelve pairs behind that seek's answer back to its start. The
    cropper finds the camera again at each new place: the run of pairs a seek starts has a reading of the
    digit whose time is the game's time of that run's first picture by the program's own clock (ANSWERS,
    camera_clock): by the launcher the first pair's own time, by the application the first frame of the
    game's grid at or after the place the seek's answer names. One last record counts the pairs of the
    three runs, and the run ends in order."""
    case = Case(context, name)
    settings = harness.scoreboard_camera_settings(case.directory, context.start, digit=True)
    options = json.loads(settings.read_text())
    layout = case.directory / "reader.json"
    layout.write_text(json.dumps(LAYOUT))
    options["rink"]["scoreboard"].update({
        "readings": {"layout": str(layout), "per_second": 10, "log": True}, "position": "upper-left",
        "display": "real", "projected_width": "%10", "projected_height": "%20", "scoreboard_scale": 1,
        "flip_horizontal": False, "flip_vertical": False})
    settings.write_text(json.dumps(options))
    moved = "HSTREAM_SEEK status=ok generation=%d position_ns="
    steps = [(12, "@seek 1000000000 1"), (moved % 1, None), (More(12), "@seek 0 2"), (moved % 2, None),
             (More(12), "q")]
    run = case.launch(case.line("FAKE", "2.5", "--settings-overlay", str(settings), SHOWN), steps)
    case.ended(run, 0, len(steps))
    text = text_of(run)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", text[-3000:])
    # The runs of pairs: each begins again at nought.
    runs = []
    for _, line in run.log:
        if line.startswith("HSTREAM_AMD_FRAME "):
            sequence = int(re.search(r" sequence=(\d+)", line).group(1))
            moment = int(re.search(r" time-ns=(\d+)", line).group(1))
            if sequence == 0:
                runs.append([])
            assert runs and sequence == len(runs[-1]), (name, "a run of pairs does not count from nought", line)
            runs[-1].append(moment)
    assert len(runs) == 3, (name, "the runs of pairs", [len(pairs) for pairs in runs])
    complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    frames = sum(len(pairs) for pairs in runs)
    assert len(complete) == 1 and complete[0].startswith("HSTREAM_AMD_COMPLETE frames=%d " % frames), (
        name, "the last record", complete, frames)
    places = []
    for generation in (1, 2):
        said = [line.strip() for _, line in run.log if line.startswith(moved % generation)]
        assert len(said) == 1 and said[0][len(moved % generation):].isdigit(), (name, "the seek's answer", said)
        places.append(int(said[0][len(moved % generation):]))
    readings = [told for _, told in readings_of(run)]
    assert readings and all(told["fields"] == {"home_score": 1} for told in readings), (name, readings[:3])
    times = [told["time_ns"] for told in readings]
    start = Fraction(context.start) * 10**9
    found = dict(frames=frames, runs=[len(pairs) for pairs in runs], places=places, readings=len(readings))
    for index, place in enumerate(places, start=1):
        first = runs[index][0]
        grid = math.ceil((start + place) / context.period) * context.period
        clock = first if context.answers["camera_clock"] == "pair" else grid
        near = min(times, key=lambda moment: abs(moment - clock))
        assert abs(near - clock) <= 1, (
            name, "no reading at the new place's time by the program's clock", index, place, float(clock), first,
            float(grid), times)
        found["seek%d" % index] = near
    case.close()
    return found


def card_memory():
    """The bytes of an AMD card's memory in use as the kernel says them, its own and the system's it shares:
    the most of either over the AMD cards of the host, or nothing where the kernel says none."""
    used = []
    for device in Path("/sys/class/drm").glob("card[0-9]*/device"):
        try:
            if (device / "vendor").read_text().strip() != "0x1002":
                continue
            used.append(tuple(int((device / name).read_text()) for name in ("mem_info_vram_used", "mem_info_gtt_used")))
        except (OSError, ValueError):
            continue
    return max(used) if used else None


def camera_layout_case(context, name):
    """A run whose scoreboard is the board's own camera under the layout's variable
    (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR), which the desktop sets for every native launch: the cropper then
    observes the camera's picture for the layout's editor on every frame. Two launches into the sink that
    discards, each with the variable at a directory of the case's own.

    The first draws the camera's board. A pause of the process twenty pairs in leaves `frame.json` and
    `frame.png` in that directory: the camera's picture of the board, said as the camera's, with as many
    pixels as its description says, dark all over as the recording is, where the wall under the board is far
    brighter. The run says that the camera's picture is ready, is resumed, plays on, and a Stop ends it in
    order.

    The second has a board that is neither drawn nor read: the cropper selects the camera's frame for the
    layout all the same, and the run plays to its limit.
    """
    case, reads = Case(context, name), context.reads
    settings = harness.scoreboard_camera_settings(case.directory, context.start)
    kept = case.directory / "frame"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700)
    env = {"HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": str(kept)}
    found = {}

    def keep(process, _):
        assert (kept / "frame.json").exists() and (kept / "frame.png").exists(), (
            name, "no picture was kept", sorted(path.name for path in kept.iterdir()))
        described, levels = reads.frame(kept)
        assert "error" not in described and described.get("source") == "camera", (name, described)
        assert len(levels) == int(described["width"]) * int(described["height"]) > 0, (
            name, "the picture's pixels", len(levels), described)
        dark = sum(level < 96 for level in levels) / len(levels)
        assert dark >= 0.99, (name, "the kept picture is not the camera's", dark)
        found.update(pixels=len(levels), dark=round(dark, 3))
        return "@process-resume 1"

    steps = [(20, "@process-pause 1"), (prepared(1), keep), (resumed(1), None), (More(5), "q")]
    run = case.launch(case.line("FAKE", "20", "--settings-overlay", str(settings), SHOWN), steps, env=env)
    times = case.held(run, steps=len(steps))
    assert any(text.startswith(LAYOUT_READY + "camera") for _, text in run.log), (
        name, "the run did not say that the camera's picture is ready")
    found["frames"] = len(times)
    # A board that is neither drawn nor read, under the variable: to the run's limit.
    whole = math.ceil(Fraction("0.5") * context.rate)
    run = case.launch(case.line("FAKE", "0.5", "--settings-overlay", str(settings), HIDDEN), env=env)
    times = case.held(run)
    assert len(times) == whole, (name, "a board neither drawn nor read, under the variable", len(times), whole)
    found["hidden"] = len(times)
    case.close()
    return found


def camera_second_case(context, name):
    """A third decoder beside the two cameras': a recorded scoreboard camera of 1920 by 1080, thirty pictures a
    second, read with a layout of one digit, one reading a second, each said. Ten seconds of Program into the
    sink that discards. Held: the run plays its limit's pairs, ends in order, and says a reading of the
    digit for nine of its ten seconds or more. Said and not held: the run's rate, from the times its frame
    records were read at, and the card's memory in use before the run and at its most, from the kernel."""
    case = Case(context, name)
    recording = case.directory / "scoreboard-camera-1080.mp4"
    # The digit's two upright right segments, in the cell the layout reads, at three times the small camera's.
    subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "color=c=0x2010A0:s=1920x1080:r=30:d=13",
         "-vf", "drawbox=x=171:y=108:w=15:h=48:c=white:t=fill,drawbox=x=171:y=177:w=15:h=48:c=white:t=fill",
         "-c:v", "libx264", "-pix_fmt", "yuv420p", str(recording)], check=True, timeout=300)
    offset = Fraction(context.start) - 1
    assert offset >= 0, (name, "the camera needs a start of a second or more")
    whole, fraction = divmod(offset, 1)
    stamp = "-%02d:%02d:%02d.%04d" % (whole // 3600, whole % 3600 // 60, whole % 60, int(fraction * 10000))
    layout = case.directory / "reader.json"
    layout.write_text(json.dumps(LAYOUT))
    settings = case.overlay("camera-1080", {"rink": {"scoreboard": {
        "camera": {"enabled": True, "files": [str(recording)], "source_dimensions": [1920, 1080],
                   "polygon": [[0, 0], [1914, 0], [1914, 957], [0, 957]], "start_offset": stamp},
        "readings": {"layout": str(layout), "per_second": 1, "log": True}, "position": "upper-left",
        "display": "real", "projected_width": "%10", "projected_height": "%20", "scoreboard_scale": 1,
        "flip_horizontal": False, "flip_vertical": False}}})
    before = card_memory()
    most = [before]
    watching = threading.Event()

    def watch():
        while not watching.wait(0.2):
            now = card_memory()
            if now:
                most[0] = now if most[0] is None else tuple(max(pair) for pair in zip(most[0], now))

    watcher = threading.Thread(target=watch, daemon=True)
    watcher.start()
    try:
        run = case.launch(case.line("FAKE", "10", "--settings-overlay", str(settings), SHOWN))
    finally:
        watching.set()
        watcher.join(timeout=2)
    whole_run = math.ceil(Fraction("10") * context.rate)
    times = case.held(run, pairs=whole_run)
    readings = [told for _, told in readings_of(run)]
    assert len(readings) >= 9 and all(told["fields"] == {"home_score": 1} for told in readings), (
        name, "the readings of ten seconds", len(readings), readings[:3])
    said = [moment for moment, line in run.log if line.startswith("HSTREAM_AMD_FRAME ")]
    rate = round((len(said) - 1) / (said[-1] - said[0]), 2) if len(said) > 1 and said[-1] > said[0] else None
    case.close()
    return dict(frames=len(times), readings=len(readings), pairs_a_second=rate,
                memory_before=before, memory_most=most[0])


def camera_refused_case(context, name):
    """A scoreboard camera a run cannot play, six of them: a recording that is not there, a file that is no
    recording, a live camera, a sharpening, an offset that does not read, and a recording that has ended
    before the launch's start. Each launch plays nothing, says why and leaves no claim on its game. The
    camera's reader and the launcher's resolver say the same words under both programs; the status, a live
    camera's words and an ended recording's are each program's own (ANSWERS, camera_refused): the launcher
    ends behind its claim, and the application refuses before it claims the game."""
    case, answers = Case(context, name), context.answers["camera_refused"]
    good = json.loads(harness.scoreboard_camera_settings(case.directory, context.start).read_text())
    notes = case.directory / "notes.mp4"
    notes.write_text("no recording\n")

    def camera(**changes):
        settings = json.loads(json.dumps(good))
        settings["rink"]["scoreboard"]["camera"].update(changes)
        return settings

    sharpened = camera()
    sharpened["rink"]["scoreboard"]["sharpen_amount"] = 0.5
    launches = [
        ("missing", camera(files=[str(case.directory / "nowhere.mp4")]), ("Cannot resolve a scoreboard recording",)),
        ("no-recording", camera(files=[str(notes)]), ("Cannot read MP4 metadata", "MP4 ")),
        ("live", camera(files=[], uri="rtsp://127.0.0.1/scoreboard", codec="h264"), (answers["live"],)),
        ("sharpened", sharpened, ("requires bilinear sampling without sharpening",)),
        ("offset", camera(start_offset="5"), ("Scoreboard start offset requires signed HH:MM:SS.ssss",)),
        # The recording's four seconds at the game's beginning: a launch a minute in is far behind them.
        ("ended", camera(start_offset="00:00:00.0000"), (answers["ended"],)),
    ]
    found = {}
    for tag, settings, words in launches:
        overlay = case.overlay("refused-" + tag, settings)
        run = case.launch(case.line("FAKE", "0.1", "--settings-overlay", str(overlay)))
        text = text_of(run)
        said = next((word for word in words if word in text), None)
        assert said, (name, tag, "the words", words, text[-3000:])
        case.refused(run, answers["status"], said, tag)
        found[tag] = run.code
    case.close()
    return found


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES + CAMERA_CASES, ("no such case", name)
    began = time.monotonic()
    function = (layout_case if name in LAYOUTS else under_outputs_case if name in UNDER
                else turn_page_case if name in TURNS else globals()[name + "_case"])
    found = function(context, name)
    found.update(case=name, role=context.role, seconds=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def cases_of(application):
    """The cases a role plays where none is named: every case and the camera's eight, by either program."""
    return CASES + CAMERA_CASES


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    finalizer = next((a.split("=", 1)[1] for a in arguments if a.startswith("--finalizer=")), None)
    arguments = [a for a in arguments if a != "--one" and not a.startswith(("--launcher=", "--finalizer="))]
    cli = str(Path(arguments[0]).resolve())
    names = arguments[1:] or cases_of(application)
    game, start = os.environ["HSTREAM_AMD_TEST_GAME_ID"], os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-scoreboard-cases-") as scratch:
        context = Context(cli, application, game, start, scratch,
                          launcher=str(Path(launcher).resolve()) if launcher else None,
                          finalizer=str(Path(finalizer).resolve()) if finalizer else None)
        for name in names:
            try:
                play_case(context, name)
            except Exception as error:  # A case that fails does not stop the others; an interrupt does.
                failures.append(name)
                print("=== %s FAILED: %s" % (name, str(error)[:6000]), file=sys.stderr, flush=True)
                traceback.print_exc()
    print("%d cases played, %d failed: %s" % (len(names), len(failures), " ".join(failures) or "none"), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
