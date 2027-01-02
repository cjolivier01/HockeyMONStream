#!/usr/bin/env python3
"""The exported job's cases: the script `hstream-job` writes for a game, run under `hstream-finalize`, for the AMD
launcher and for the one application.

    AmdJobCases.py CLI [--one] --exporter=PATH --finalizer=PATH [--launcher=PATH] [--probe=PATH] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the other case sets ask it, or, with `--one`, the one application
(`hstream-cli-one`), which is asked nothing. `--exporter=PATH` is `hstream-job`: every case but `direct`
exports its script with it, naming CLI as the script's runner and `--finalizer=PATH`, `hstream-finalize`, as its
finalizer, and runs the script as it was written. `direct` writes the line the exporter writes for its recipe
itself, and starts it with no finalizer.

A job's line holds the job's flag, `--encode-job`. The AMD launcher has no word for it and refuses it, with its
status through the finalizer and nothing published; the one application plays the job. So each case that
publishes is played two ways:

  the job      the script as the exporter wrote it. The launcher's answer is its refusal of the flag (ANSWERS);
               the one application's is the publication.
  the control  the same script without the flag's one line: a managed run of the same line, which both
               programs play. In the launcher's role it is what the case holds a publication to. In the one
               application's role, with `--launcher=PATH`, the launcher plays it first on the same game, and the
               archives the application's job publishes have to be the launcher's control's, kind by kind, by
               the archive comparer (amd_sides/ArchivePairs.py, with `--probe=PATH`, `clip_probe`), under one
               compiled detector: the application finds the entry the launcher's run left in the cases' model
               cache.

What a job that publishes is held to, whichever way it was played: the finalizer's status 0, no claim and no
process left, one new receipt that says `complete`, the working directory gone, and in the game's directory
exactly what the receipt lists: each archive of the line with its sidecar, and the run's recording where the
job records, each under the game's name, its kind's, the job's label where it has one, and one number, the
game's next; each archive holding one picture for each pair with the camera's sound, and the recording one
sample for each. What a job that is refused or stopped is held to is said with its case.

The cases:

  bare          a game that saves no job: the exporter's own line, the 4K copy from the game's saved start to
                the recording's end, which the case puts a second and a half before that end. In the one
                application's role the application also plays the control itself, and its job's archive is
                its own control's as well: the flag changes nothing of what is published
  archives      the four archives: the Program archive, the 4K copy, the mobile copy and the stitched archive
  capture_off   a game that saves its choice not to record: the archive and no recording
  label         a job whose recipe names an output label, exported beside nothing (`--output`) and run with
                the games' root named (HM_GAME_DIR), as a script that was copied alone is
  second_run    the script run twice: two publications, the second under the next number
  moved         the script written beside its game, and the game moved to another root before it runs
  interrupted   an interrupt sent to the finalizer while the job plays: the finalizer hands it on and counts
                the run failed whatever its program did; nothing is published and the working directory stays
  terminated    a termination sent to the finalizer: the same, and what is left of the game's claim and of the
                working archive is each program's own answer (ANSWERS)
  stitched_only the stitched archive alone, which the exporter writes on the panorama's line. The launcher's
                parser takes no archive on that line, so its control is a refusal too (ANSWERS); the one
                application publishes the archive and no recording, and the archive has to be the stitched
                archive of Program's line: the launcher's managed run of the same recipe into the 4K copy and
                the stitched archive
  stitched_map  the stitched-only job with the game's rink map on its archive (`output.rink-map`). The job
                says of no map that it is unavailable, and its archive is held to the stitched archive of
                Program's line with the map on by every rule of the comparer but one: the two panels end in
                other words (MAP_FLOOR says why), so the pictures are held to a floor, not to being the same
  board_drawn   a game whose scoreboard is drawn at saved corners (BOARD_CORNERS): the 4K copy, with the board
                in its picture
  board_read    the same game with a reading layout in use (BOARD_LAYOUT): the board drawn and read. The one
                application keeps the readings' timeline and its run publishes it, one file more: a header and
                the run's reading records, line for line. The launcher keeps none and says so (ANSWERS), and
                the two programs' reading records are the same lines
  desktop_recipe  a recipe as the desktop's main window saves one: it names two settings of the calibration
                on every line it writes, the cameras' synchronization method and the stitcher's precision
                (DESKTOP_WORDS), here at the game's own values, where naming them changes nothing
  corners_detached  a game whose scoreboard's corners nobody has chosen, which the settings draw, run detached
                (HSTREAM_PROGRAM_BATCH=1, which the cluster's stage sets for the script it runs): nobody is
                asked, nothing is saved, and the job plays without a scoreboard
  corners_unasked   the same game with prompts disabled (HM_NO_SCOREBOARD=1): the selector saves the four zeros
                that switch the scoreboard off into the game, and the job plays without one
  corners_page  the same game with neither variable, as the exported script runs by itself: the selector's
                page opens at the job's first picture, and its address is a line of the run's log. The case
                stands beside the job as its operator: it reads the address there and saves corners
                (BOARD_CORNERS) over HTTP. The job goes on and saves them, its cropper says that it loaded
                them, and its archive is the control's; that the board is in the pictures is asked by no case
  mask_passes   a game that is short of its rink mask alone, as a desktop that marked it leaves it: the saved
                calibration pending from the mask's stage and the mask's file gone. The mask is of a selected
                time, which both programs make in passes of their own before the graph the line asks for: the
                job says the mask's stage and no other, once, the game has its mask and a complete calibration
                under the owner it had, its maps are as they were, and the job's 4K copy is the launcher's
                control's. Between the two runs the case takes the mask out again
  turned_program  a job at a rotation that is not the saved output's (TURN), its board hidden by the recipe:
                the launch turns the saved output, as its line does. Both programs make the turned output's
                rink mask in passes of their own and play: each run says the mask's stage, once, the game's
                settings name another stitched output than before, the same by both programs, and no
                corners, its maps are as they were, and the job's 4K copy is the launcher's control's.
                Between the two runs the case puts the game's saved output back as it was
  turned_stitched  the stitched-only job at that rotation: the panorama's line makes no mask, so the job plays
                the turned panorama into its archive and leaves the game without its rink mask, its stitched
                still and its corners. Its archive is the stitched archive of the launcher's managed run of
                Program's line at the same rotation, on the game as it was
  direct        the job's line started without the finalizer, which names no manifest
  watch         a job exported with a browser's watch (`--watch-program`)
  prompts       a job exported with its calibration's prompts kept (`--calibration-prompts`), under the
                variable that asks for the review of a saved ice mask that is not marked reviewed: a job of a
                game the application would calibrate first, with no operator to answer its prompt
  corners_behind  a job of a game that is short of its rink mask and whose scoreboard's corners nobody has
                chosen, run detached: behind the mask's passes it would come to its first picture without
                corners with nobody to ask, which no launch with the job's flag has played
  board_turned  a job at a rotation that is not the saved output's (TURN), its board drawn: the turn retires
                the corners, and the page behind the turned output's mask would open in a managed run, which
                a job's is
  desktop_mask_passes  `mask_passes` with THE DESKTOP'S OWN RECIPE: the one the main window saves for its job
                into the 4K copy, word for word and in the window's order (`desktop_recipe`, from the list of the
                window's words), with the DriveGPT database on. The job's line then names the window's
                settings, the synchronization method, the stitch's precision, the renderer and the tone among
                them, on a launch that makes its rink mask. One word of the recipe is the case's: its limit
  desktop_turned  THE DESKTOP'S OWN JOB AT A TURN: the recipe the window saves in Stitching Calibration mode
                with the stitched archive on, which is the panorama's line with the desktop's group, the count
                and the window's settings, and which names no rotation; the game is as the window's Save Preset
                leaves it once the Rotation control is moved: the rotation in its settings, a whole number of
                degrees, what depends on the rotation taken out of them (the stitched output's name, the mask's
                frame, the ice's contours, the board's corners), the rink mask owed and its files and the
                stitched still gone. That Save leaves the configurator's record of the rotation a saved
                output was last dropped for as it was; the case stages a game with no such record, so the
                launch is one that turns (with the record of the saved rotation, which a Play at that
                rotation leaves before the Save, the start-up sees no turn, and the job is one of a game
                short of its rink mask). The job makes nothing: it plays the turned panorama into its archive,
                the game then holds the record of that rotation, and it has no rink mask, no stitched still
                and no corners. The launcher takes no archive on the panorama's line, and refuses its control
                as it refuses the flag

`direct`, `watch`, `prompts`, `corners_behind` and `board_turned` the one application refuses at its start-up,
before the game is claimed, each with status 78 and one line that names what it is; the launcher refuses the
flag in each.

The exported script neither sets nor unsets the two variables the shared cropper reads at a first picture
without corners: a job runs with its caller's. In each of the three `corners_` cases both programs are run
with the same of them, the control and the job on a game whose corners nobody has chosen: the case takes
out, between the two, what the control's run saved.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR whose settings switch its scoreboard off (the four zeros at its saved corners, which every
case holds its copy to before it makes the copy the game it plays: one with its board off, one with corners
saved, or one whose corners nobody has chosen), ffprobe and ffmpeg, and
PyYAML. Every case plays a private copy of the game: the recordings as links, the saved state copied, and the
copy's own job written into its settings; a job publishes into that copy. Every script is run with an output
root, a user configuration and a model cache of the case's own (HSTREAM_AMD_TEST_MODEL_CACHE where that is set,
so that a second run compiles nothing), and with a proxy that is not there. With HSTREAM_AMD_TEST_LOGS, a
directory, what each run printed is kept there.

amd_job_case_test plays every case against a stand-in program and finalizer (AmdJobStandIn.py), with the real
exporter: no GPU.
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
    """The lifecycle harness beside this file (AmdProgramLifecycleTest.py), loaded once: a private copy of a
    game, its saved state, the readers of an archive and of a recording."""
    if lifecycle.module is None:
        spec = importlib.util.spec_from_file_location(
            "AmdProgramLifecycleTest", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
        lifecycle.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(lifecycle.module)
    return lifecycle.module


lifecycle.module = None


def window():
    """The list of the desktop's main window's words beside this file (amd_sides/WindowLine.py), loaded once:
    its builder makes the recipe the window saves for a job."""
    if window.module is None:
        spec = importlib.util.spec_from_file_location(
            "WindowLine", Path(__file__).parent / "amd_sides" / "WindowLine.py")
        window.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(window.module)
    return window.module


window.module = None

CASES = ["bare", "archives", "capture_off", "label", "second_run", "moved", "interrupted", "terminated",
         "stitched_only", "stitched_map", "board_drawn", "board_read", "desktop_recipe", "corners_detached",
         "corners_unasked", "corners_page", "mask_passes", "turned_program", "turned_stitched", "direct", "watch",
         "prompts", "corners_behind", "board_turned", "desktop_mask_passes", "desktop_turned"]

# The job's flag, and the one line the exporter writes it on: the control is the script without that line.
FLAG = "--encode-job"
FLAGS_LINE = " \\\n  '--encode-job'"
# What the finalizer says once it has admitted a run: where its program's output is kept.
LOG_LINE = "Encoding job; log: "

# What each program says where the answer is its own.
#   job           a script with the job's flag: the launcher's parser has no such word, and the launch ends with
#                 status 1 and these words before a game is opened; the one application plays the job (None)
#   interrupted   an interrupt the finalizer hands on while the run plays: both programs end the run behind the
#                 pair they have and let the game go; the finalizer counts the run failed all the same
#   terminated    a termination the finalizer hands on: the launcher cancels, with nothing under its archive's
#                 name and the game unclaimed; the application has no handler for the signal in a playing
#                 stage: the process dies by it, the archive's file stands as far as it was written, and the
#                 game's claim is left
#   stitched_only the control of the stitched-only job, the panorama's line into the stitched archive with no
#                 flag: the launcher's parser takes no archive on that line; the application is not asked (None):
#                 its own parser reads the line, and no case plays it
#   timeline      a run that reads a scoreboard and writes an archive: the application keeps the readings'
#                 timeline, which its run publishes; the launcher keeps none, and says so in these words
ANSWERS = {
    "launcher": dict(
        job=dict(code=1, words="Unknown option --encode-job"),
        interrupted=dict(claimed=False),
        terminated=dict(claimed=False, archive=False),
        stitched_only=dict(code=1, words="Stitched calibration playback supports the RENDER and FAKE sinks"),
        timeline=dict(kept=False, words="the AMD launcher keeps no scoreboard timeline: the run publishes none")),
    "one": dict(
        job=None,
        interrupted=dict(claimed=False),
        terminated=dict(claimed=True, archive=True),
        stitched_only=None,
        timeline=dict(kept=True, words=None)),
}
# The one application's refusals of a job's line, each the whole of what it says: its start-up's sentence
# around these words (amd_sides/JobLaunch.h). `{}` is the game.
START_UP_REFUSES = "The AMD application does not yet support %s (hm::application::StartUp)\n"
REFUSED = dict(
    direct="an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script "
           "hstream-job exports",
    watch="watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job "
          "without --watch-program",
    prompts="an encode job of a game that would be calibrated first: {} (the saved rink mask is not marked reviewed "
            "and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review (rink.mask_frame.manually_reviewed)): a job has "
            "no operator to answer a calibration's prompt (HSTREAM_RINK_MASK_PAINT_FLOW)",
    # The scoreboard's question of a job whose board would have no corners behind a calibration
    # (amd_sides/ScoreboardLaunch.h): with nobody to ask the job's own refusal, and with an operator the
    # refusal of the page in a managed run, which says a turn's words of a launch that turns and ends with
    # what the launch lacks: a job has no preview.
    corners_behind="an encode job whose scoreboard has no corners behind a calibration, with nobody to ask "
                   "(--encode-job with HSTREAM_PROGRAM_BATCH=1): the launch draws or reads a scoreboard, and "
                   "Program of {} would come to its first picture without corners once the game is calibrated; no "
                   "launch has played a job there",
    board_turned="selecting the scoreboard's corners behind a turn of the saved output in a managed run: the "
                 "launch draws or reads a scoreboard, and Program of {} would ask for its corners at its first "
                 "picture once the turned output's rink mask is made; the launch has no preview, and no launch of "
                 "the one application has played that page under a manifest without one")
REFUSED_STATUS = 78

# The archives a job writes, by the kind a receipt names each: the sink, the name its published file has and
# the comparer knows it by (amd_sides/ArchivePairs.py), and the kind its sidecar states.
ARCHIVES = {
    "program": ("ENCODE_FILE", "program_8k_output", "program"),
    "program-4k": ("ENCODE_PROGRAM_4K_FILE", "program_4k_output", "program_4k"),
    "program-mobile": ("ENCODE_PROGRAM_MOBILE_FILE", "program_mobile_output", "program_mobile"),
    "stitched": ("ENCODE_STITCHED_FILE", "stitched_output", "stitched"),
}
# What a publication leaves in a game's state beside its receipt: its lock's file, of no bytes.
PUBLICATION_LOCK = ".hm-output-publication.lock"
# The bitrates both programs are given where their archives are compared: each reads the cameras' bits a pixel
# its own way, so the Program archive and the 4K copy are written at the launcher's own key, which both honour
# and the case's user configuration names, and the stitched archive at its sink's own, which the recipe names.
PROGRAM_KBPS, STITCHED_BPS = 30000, 60000000
# The game's rink map on a job's archives: the words a recipe turns it on with, and the record a program says
# where the map cannot be loaded (amd_sides/ArchiveRinkMap.h), up to its reason.
MAP_WORDS = ["--options=output.rink-map.enable=true", "--options=output.rink-map.size=compact",
             "--options=output.rink-map.position=upper-right"]
MAP_UNAVAILABLE = "HSTREAM_OUTPUT_RINK_MAP status=unavailable"
# A scoreboard in use, as the comparison of an archive's line with the launcher's gave a copy of the reference
# game one (docs/gpu-backend-one-application-plan.md, unit 26): four saved corners, which are no board's there,
# so every field of a reading is nothing; and, for a board that is read, the bundled layout of this name, with
# the readings printed, so that a run's records can be held to its timeline, and the timeline kept.
BOARD_CORNERS = [[4800, 1400], [5400, 1400], [5400, 1700], [4800, 1700]]
BOARD_LAYOUT = ["--options=rink.scoreboard.readings.layout=vallco", "--options=rink.scoreboard.readings.log=true",
                "--options=rink.scoreboard.readings.record=true"]
# The two settings of the calibration that the desktop's main window names on every line it writes
# (amd_sides/WindowLine.py), at the values the cases' game resolves without them: its own synchronization
# method and the baseline's precision.
DESKTOP_WORDS = ["--options=stitching.sync_method=audio",
                 "--options=pipeline.hmstitcher.properties.high-bit-depth=auto"]
# A game short of its rink mask alone, as a desktop that marked it leaves it (the calibration's own case
# `mask_only` marks a game so): what the saved calibration's state says then, and the mask's file, which is
# gone. Both programs make the mask alone for such a game, under the calibration's own owner.
MASK_OWED = dict(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated="true")
MASK_FILE = "rink_mask_0.png"
# The stitcher's record of a calibration's stage, and the stage of a rink mask.
STAGE = re.compile(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", re.M)
MASK_STAGE = "rink-mask"
# What a launch that makes a rink mask of a selected time leaves in the game beside the mask's file: the frame
# the mask was made from, kept for the mask a rotation makes again, under this directory.
MASK_INPUTS = "rink-mask-input/"

# A rotation of the stitched output that is not the reference game's, which is saved unturned: an angle a
# float holds exactly, as six digits name it. And the word that hides the board: a turn retires the game's
# saved corners with the output they were chosen on, the four zeros among them, and the board the settings
# draw would then be asked for at the launch's first picture.
TURN = "--stitch-rotate-degrees=1.5"
# The Rotation control of the desktop's main window holds whole degrees, and this is the angle its Save Preset
# writes into a game's settings once the control is moved there. What that Save takes out of the game's `rink`
# settings with it (hm::stitching::invalidate_rotation_dependent_artifacts), as far as a game nobody plays holds
# them: the stitched output's name and its persisted rotation, the mask's frame and the ice's contours.
SAVED_TURN = 2
ROTATION_DEPENDENT = ("stitched_output_generation", "stitched_output_persisted_rotation_degrees", "mask_frame",
                      "ice_contours_mask_count", "ice_contours_mask_centroid", "ice_contours_combined_bbox")
BOARD_HIDDEN = "--options=pipeline.hmplaycropper.show-scoreboard=0"
# What of a game's saved state a launch that makes a rink mask writes again, and one that turns the saved
# output replaces or removes, which a case puts back between two runs: the settings, the rink mask's two
# files, the stitched still, and the frames kept for a mask.
TURNED = ("config.yaml", MASK_FILE, "rink_mask_1.png", "s.png")
STILL = "s.png"

# Corners nobody has chosen. The shared cropper answers a first picture without corners by its environment:
# a detached run asks nobody and saves nothing; with prompts disabled the selector saves the four zeros that
# switch the scoreboard off; with neither the selector's page opens and the run waits for its operator.
DETACHED = {"HSTREAM_PROGRAM_BATCH": "1"}
UNASKED = {"HM_NO_SCOREBOARD": "1"}
SWITCHED_OFF = [[0, 0]] * 4
# Before its page the selector proposes corners from a model. A launch with a proxy that is not there fetches
# none, and the cases name one that is not there so that none is read either: the page's draft is empty.
PROPOSAL_MODEL = "HM_SCOREBOARD_ONNX_MODEL"
# What the shared cropper says when it reads back what a selection saved: corners that draw a board, and the
# four zeros that switch it off. A detached run reads nothing back.
CORNERS_LOADED = "Loaded scoreboard perspective polygon from config reload"
OVERLAY_DISABLED = "Scoreboard overlay disabled by config reload"
# A reading as a program prints it, and what a timeline's first line says of itself.
READING = "HSTREAM_SCOREBOARD_READING "
TIMELINE = "hstream-scoreboard-timeline-v1"
# The floor the pictures of the stitched-only job's archive with the rink map are held to, against the stitched
# archive of Program's line with it: the PSNR every picture has to reach, in dB.
#
# The two archives are not the same picture, and the difference is the shared application's own. A map's panel
# ends in a line of words (draw_display/RinkMiniMap.cpp): a frame that carries no snapshot of its players says
# `WAITING FOR TRACKS`, and one whose snapshot holds no player says `NO TRACKS - TEAMS UNKNOWN`. The stitched
# archive of Program's line is taken before tracking, so its frames carry no snapshot. On the panorama's line
# the application's own install of the map's players (OutputRinkMap.cpp, InstallOutputRinkMap) finds neither a
# play tracker nor a tracker and gives every panorama a snapshot of no player at the stitcher, on either
# backend. The launcher plays no stitched-only job, so there is no archive of its own to hold this one to.
#
# The floor is a bound between two readings of that pair on a Radeon: 41.2 dB at the worst picture with both
# panels drawn, and 24.2 dB where the job's archive has no panel.
MAP_FLOOR = 35
# How long a case's job plays, in seconds: a recipe's limit; what a bare job plays before the recording's end;
# and the limit of a job that is stopped, with the pairs it has played when it is.
PLAYED, BARE, STOPPED, STOPPED_AFTER = Fraction(1), Decimal("1.5"), Fraction(20), 20


def text_of(ran):
    """Everything one run printed: what its script and finalizer said, then what its program did."""
    return "".join(line for _, line in ran.said) + ran.printed


def spelled(limit):
    """A length of time as a launch's option takes it: a decimal number of seconds, which a ratio is not."""
    thousandths, rest = divmod(Fraction(limit) * 1000, 1)
    assert not rest, ("a length of time finer than a thousandth of a second", limit)
    text = "%d.%03d" % divmod(int(thousandths), 1000)
    return text.rstrip("0").rstrip(".")


# ---------------------------------------------------------------------------------------------------------
# A game's saved settings, changed as text: only the lines of the key that is written change, and the rest of
# the file keeps its bytes. Values such as a mask's signed time would not survive being read and written back.

def settings_lines(config):
    lines = config.read_text().split("\n")
    ended = bool(lines) and lines[-1] == ""
    return (lines[:-1] if ended else lines), ended


def top_level(lines, key):
    found = [index for index, line in enumerate(lines) if line == key + ":" or line.startswith(key + ": ")]
    assert len(found) <= 1, ("a top-level key stands twice in the game's settings", key, found)
    return found[0] if found else None


def block_end(lines, first):
    """One past the last line of the block whose key stands on line `first`."""
    indent = len(lines[first]) - len(lines[first].lstrip())
    last = first + 1
    while last < len(lines) and (not lines[last].strip() or len(lines[last]) - len(lines[last].lstrip()) > indent):
        last += 1
    return last


def save_job(config, arguments=None, capture=None):
    """Makes the game one that saves this job, as a desktop saves one: `hstream_ui.job.arguments`, the recipe,
    and `hstream_ui.job.capture_telemetry`, the choice to record; and one that saves neither where both are
    nothing."""
    lines, ended = settings_lines(config)
    top = top_level(lines, "hstream_ui")
    if top is None:
        lines.append("hstream_ui:")
        top = len(lines) - 1
    jobs = [index for index in range(top + 1, block_end(lines, top))
            if lines[index] == "  job:" or lines[index].startswith("  job: ")]
    assert len(jobs) <= 1, (str(config), "hstream_ui.job stands twice", jobs)
    if jobs:
        del lines[jobs[0]:block_end(lines, jobs[0])]
    block = []
    if arguments is not None or capture is not None:
        block.append("  job:")
        if arguments is not None:
            block.append("    arguments:" + ("" if arguments else " []"))
            # A JSON text is a YAML text of the same characters.
            block += ["      - " + json.dumps(argument) for argument in arguments]
        if capture is not None:
            block.append("    capture_telemetry: " + ("true" if capture else "false"))
    lines[top + 1:top + 1] = block
    config.write_text("\n".join(lines) + ("\n" if ended else ""))


def with_scalar(settings, path, value):
    """A game's settings, as text, with one value written as text at `path`: every other byte stays, since
    values such as a mask's signed time would not survive being read and written back as YAML. A key the map
    at `path` has not yet is written as that map's first."""
    import yaml
    node = yaml.compose(settings)
    for name in path[:-1]:
        node = next(child for key, child in node.value if key.value == name)
    for key, child in node.value:
        if key.value == path[-1]:
            return settings[:child.start_mark.index] + value + settings[child.end_mark.index:]
    assert not node.flow_style and node.value, (path, "a map that is written in the flow style, or is empty")
    first = node.value[0][0].start_mark
    return settings[:first.index] + "%s: %s\n" % (path[-1], value) + " " * first.column + settings[first.index:]


def save_start(config, seconds):
    """Makes the game one whose playback begins `seconds` into its recording: `playback.start_seconds`."""
    lines, ended = settings_lines(config)
    value = "  start_seconds: " + str(seconds)
    top = top_level(lines, "playback")
    if top is None:
        lines += ["playback:", value]
    else:
        found = [index for index in range(top + 1, block_end(lines, top))
                 if lines[index].startswith("  start_seconds:")]
        assert len(found) <= 1, (str(config), "playback.start_seconds stands twice", found)
        if found:
            lines[found[0]] = value
        else:
            lines.insert(top + 1, value)
    config.write_text("\n".join(lines) + ("\n" if ended else ""))


def saved_job(config):
    """What the game's settings hold of a job and of the playback's start, and everything else they hold."""
    import yaml  # Only the hardware suite and the stand-in's test read a saved game.
    saved = yaml.safe_load(config.read_text()) or {}
    interface = dict(saved.get("hstream_ui") or {})
    job = interface.pop("job", None)
    playback = dict(saved.get("playback") or {})
    start = playback.pop("start_seconds", None)
    rest = dict(saved)
    rest["hstream_ui"], rest["playback"] = interface, playback
    return job, start, rest


# ---------------------------------------------------------------------------------------------------------

def recording_end(context, case):
    """The synchronized end of the game's recording, in seconds: from the AMD launcher's first playback record
    of an unbounded stitched playback into the sink that discards, on a copy of the game of its own; the run
    is asked to end at that record."""
    harness = lifecycle()
    program = context.launcher if context.application else context.cli
    assert program, (case.name, "the case needs the launcher, which says where the recording ends: --launcher=PATH")
    root = harness.private_game(context.game, context.directory / (case.name + "-" + context.role + "-end"))
    env = case.environment(False, root)
    env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
    code, log, reached = harness.run_until(
        [program, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
         "--stitching-calibration-only", "--start-time=" + context.start],
        lambda line: line.startswith("HSTREAM_PROGRESS processed_ns="), env=env)
    assert reached, (case.name, "the recording's end", code, "".join(log)[-2000:])
    record = next(line for line in log if line.startswith("HSTREAM_PROGRESS processed_ns="))
    total = int(next(word[9:] for word in record.split() if word.startswith("total_ns=")))
    shutil.rmtree(root.parent, ignore_errors=True)
    return Decimal(context.start) + Decimal(total) / 10**9


def recorded(database):
    """What a published recording says of its one run: the game's name, whether it is complete, how it ended
    and how many samples it holds, one for each of its frames' times."""
    (game, completed, outcome, samples), times, _, _, _ = lifecycle().telemetry_run(database)
    assert len(times) == samples, (str(database), "the recording's samples and its frames' times", samples, len(times))
    return game, completed, outcome, samples


def archives_differ(context, one, other, kinds, floor=None):
    """Why the archives two directories hold of these kinds are not the same, or nothing: the archive comparer's
    own account (amd_sides/ArchivePairs.py), which has no tolerance of its own. With `floor`, in dB, pictures
    that do not decode to the same picture are held to that PSNR, each of them (the comparer's
    `--pictures-at-least`); every other rule of the comparer stays what it is."""
    assert context.probe, "the archives' comparison needs the clip probe: --probe=PATH"
    comparer = Path(__file__).with_name("amd_sides") / "ArchivePairs.py"
    asked = ["--pictures-at-least", str(floor)] if floor is not None else []
    done = subprocess.run([sys.executable, "-B", str(comparer), "--probe", context.probe, "--kinds", kinds, *asked,
                           str(one), str(other)], capture_output=True, text=True, timeout=1800)
    logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
    if logs:
        # The comparer's own lines, kept with the runs' output.
        Path(logs, "archive-pairs-%s-%s.log" % (Path(one).name, Path(other).name)).write_text(
            done.stdout + done.stderr)
    if done.returncode == 0:
        return None
    return "ArchivePairs exits %d: %s%s" % (done.returncode, done.stdout[-1500:], done.stderr[-500:])


class Context:
    """What the cases are played with: the program and its role, the game, where to write, the exporter and
    the finalizer, the launcher the one application is held to, and how an archive and a recording are read.
    A stand-in's test gives its own readers, rate and patience, and says where its recording ends."""

    def __init__(self, cli, application, game, start, directory, exporter=None, finalizer=None, launcher=None,
                 probe=None, rate=None, patience=900, archive=None, compare=None, recording=None, end=None,
                 compiles=True):
        harness = lifecycle()
        self.cli, self.application = cli, application
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.exporter, self.finalizer, self.launcher, self.probe = exporter, finalizer, launcher, probe
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.patience = patience
        # An archive holds this many pictures, and is whole: the harness's own reading of a published clip.
        self.archive = archive or (lambda path, frames: harness.verify_clip(path, frames, remuxed=True))
        # Why two programs' archives of these kinds are not the same, or nothing; with a floor, in dB, for
        # pictures that are not the same picture.
        self.compare = compare or (
            lambda one, other, kinds, floor=None: archives_differ(self, one, other, kinds, floor))
        self.recording = recording or recorded
        self.end = end or recording_end
        # Whether the programs compile a detector, which two programs that are compared are given one of (a
        # stand-in compiles none).
        self.compiles = compiles
        self.cache = harness.program_fake_cache(self.directory)
        self.launches = 0


# One run of a script, or of a program's own line: its status; what it said, each line with the time it was
# read at; what its program printed under a finalizer, as the longest reading of the run's log; the run's
# working directory, where the finalizer named one; when a signal was sent and how many pairs the program had
# reported by then; the processes it left in its session; how long it lasted; and what the game's directory
# and its receipts were before it.
Ran = namedtuple("Ran", "code said printed work sent left lasted before receipts")


def ask(found, path, points=None):
    """One request of the selector's page, as a browser makes it, with no proxy. `found` is the match of the
    page's announcement (the harness's SCOREBOARD_SELECTOR); corners are posted as the page's Save posts them.
    The answer's status and body; a page that is gone refuses the connection, which is status 0."""
    import urllib.error
    import urllib.request
    origin, token = found.group(1), found.group(2)
    body = json.dumps({"points": points}).encode() if points is not None else None
    request = urllib.request.Request(origin + path + "?token=" + token, data=body,
                                     method="GET" if body is None else "POST")
    if body is not None:
        request.add_header("Origin", origin)
        request.add_header("Content-Type", "application/json")
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=30) as answer:
            return answer.status, answer.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except (urllib.error.URLError, OSError):
        return 0, b""


class Operator:
    """The operator a case stands beside a job. A job runs under a finalizer, which keeps what its program
    prints in the run's log: the operator follows that log, and when the selector announces its page there
    it looks at the page's draft and saves these corners, once."""

    def __init__(self, name, points):
        self.name, self.points, self.pages, self.draft = name, points, [], None

    def __call__(self, printed):
        found = lifecycle().SCOREBOARD_SELECTOR.search(printed)
        if not found:
            return False
        self.pages.append(found.group(1))
        code, body = ask(found, "/initial")
        assert code == 200, (self.name, "the page's draft", code, body[:200])
        self.draft = json.loads(body)
        code, body = ask(found, "/save", self.points)
        assert code == 200, (self.name, "the page's Save", code, body[:200])
        return True


def run(args, env, patience, send=None, after=None, operator=None, keep=None):
    """One run, read to its end, in a session of its own. With `send`, that signal is sent to the process
    that was started, once, when its program has reported `after` pairs in the log the finalizer keeps: the
    script has become the finalizer by then, which hands the signal on to its program. With `operator`, that
    is called with the log as it grows until it says it has acted. A run that outlives `patience` seconds is
    told to end, and that fails. A run ends with the test that made it (AmdProgramLifecycleTest.py,
    launched_apart): the script's group is ended, and the program, which has a group of its own, ends with its
    finalizer.

    The finalizer removes the run's working directory, with the log in it, when it has published. With `keep`,
    a directory of the caller's own on the log's file system, the log is given a second name there from the
    moment the finalizer names it, and is read by that name to the run's end: what the program printed behind
    the last reading while the run played is then read all the same. Without `keep`, or where the file system
    gives no second name, the log is read by its own name, and what it gained just before it went is lost. (A
    descriptor kept open would hold a removed log as well, on a local disk. On a network file system a file
    that is removed while it is open keeps a name in its directory, which the finalizer could then not
    remove.)"""
    began = time.monotonic()
    process = lifecycle().launched_apart(args, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    said, printed, log, second, sent, acted = [], "", None, None, None, False

    def follow():
        nonlocal printed, second
        if keep is not None and second is None:
            name = Path(keep) / ("log-of-run-" + log.parent.name)
            try:
                os.link(log, name)
                second = name
            except OSError:
                pass  # not written yet, or no second name here: by its own name
        try:
            text = (second or log).read_text(errors="replace")
        except OSError:
            text = ""
        if len(text) > len(printed):
            printed = text

    try:
        while True:
            assert time.monotonic() - began < patience, (
                "no end", "".join(line for _, line in said)[-2000:], printed[-3000:])
            try:
                line = lines.get(timeout=0.02)
            except queue.Empty:
                line = ""
            if line is None:
                break
            if line:
                said.append((time.monotonic() - began, line))
                if log is None and line.startswith(LOG_LINE):
                    log = Path(line[len(LOG_LINE):].strip())
            if log is not None:
                follow()
                if send is not None and sent is None:
                    whole = printed[:printed.rfind("\n") + 1].splitlines()
                    frames = sum(1 for reported in whole if reported.startswith("HSTREAM_AMD_FRAME "))
                    if frames >= after:
                        process.send_signal(send)
                        sent = (time.monotonic() - began, frames)
                if operator is not None and not acted:
                    acted = bool(operator(printed))
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
            # The finalizer hands a termination on to its program; a kill is the last resort.
            process.terminate()
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        reader.join(timeout=2)
        process.stdout.close()
    if log is not None:
        follow()
    if second is not None:
        second.unlink(missing_ok=True)
    left = subprocess.run(["pgrep", "-s", str(process.pid)], capture_output=True, text=True).stdout.split()
    return code, said, printed, (log.parent if log is not None else None), sent, left, time.monotonic() - began


class Case:
    """One case's private copy of the game, the job it saves, the scripts exported for it and their runs."""

    def __init__(self, context, name, recipe=None, capture=None):
        harness = lifecycle()
        self.context, self.name = context, name
        self.directory = context.directory / (name + "-" + context.role)
        self.root = harness.private_game(context.game, self.directory)
        self.game = self.root / context.game
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"
        # The copy's own job: nothing else of its settings changes.
        _, start, rest = saved_job(self.config)
        save_job(self.config, recipe, capture)
        job, same_start, same = saved_job(self.config)
        wanted = {key: value for key, value in (("arguments", recipe), ("capture_telemetry", capture))
                  if value is not None} or None
        assert job == wanted and same == rest and same_start == start, (
            name, "the copy's settings were not written as meant", job, wanted)
        # A user configuration of the case's own, in the account's place: the model cache, and the bitrate of
        # the Program archive and of the 4K copy by the launcher's own key.
        self.settings = self.directory / "user-config.yaml"
        self.settings.write_text(json.dumps(dict(schema=1, source_path="", values=dict(runtime=dict(amd=dict(
            model_cache=dict(directory=str(context.cache)), output=dict(bitrate_kbps=PROGRAM_KBPS)))))) + "\n")
        self.work = self.directory / "work"
        # The game plays with its scoreboard switched off: the four zeros at its saved corners.
        corners = harness.scoreboard_corners(self.config)
        assert corners == [[0, 0]] * 4, (name, "the cases' game switches its scoreboard off", corners)
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0
        # What the case's runs leave in the game's state beside what a playback writes.
        self.leaves = set()

    def starts_at(self, seconds):
        """Makes the copy one whose playback begins `seconds` into its recording, and nothing else of it."""
        job, _, rest = saved_job(self.config)
        save_start(self.config, seconds)
        same_job, start, same = saved_job(self.config)
        assert same_job == job and same == rest and Decimal(str(start)) == Decimal(str(seconds)), (
            self.name, "the copy's start was not written as meant", start, seconds)
        self.before = lifecycle().saved_state(self.root, self.context.game)

    def board(self, corners):
        """Makes the copy a game whose scoreboard is in use: these corners saved, and nothing else of it. The
        harness writes the key's own lines alone and reads the corners back."""
        harness = lifecycle()
        job, start, _ = saved_job(self.config)
        harness.write_scoreboard_corners(self.config, corners)
        same_job, same_start, _ = saved_job(self.config)
        assert (job, start) == (same_job, same_start), (self.name, "the copy's corners were not written as meant")
        self.before = harness.saved_state(self.root, self.context.game)

    def unselected(self, again=False):
        """Makes the copy a game whose scoreboard's corners nobody has chosen: the key null, and nothing else
        of it. The settings then draw a board the cropper has no corners for. `again`: between two runs of a
        case, where what the game was before the case's runs stays what it is held to."""
        harness = lifecycle()
        job, start, _ = saved_job(self.config)
        harness.clear_scoreboard_corners(self.config)
        same_job, same_start, _ = saved_job(self.config)
        assert (job, start) == (same_job, same_start), (self.name, "the copy's corners were not taken out as meant")
        if not again:
            self.before = harness.saved_state(self.root, self.context.game)

    def corners(self):
        """The corners the copy's settings hold now, or nothing where the key is null."""
        return lifecycle().scoreboard_corners(self.config)

    def keep(self):
        """Keeps what a launch that turns the saved output replaces or removes of the copy's state (TURNED and
        the frames kept for a mask), with every file's times. Returns where."""
        kept = self.directory / ("kept-%d" % len(list(self.directory.glob("kept-*"))))
        kept.mkdir()
        for name in TURNED:
            if (self.state / name).exists():
                shutil.copy2(self.state / name, kept / name)
        if (self.state / MASK_INPUTS).is_dir():
            shutil.copytree(self.state / MASK_INPUTS, kept / MASK_INPUTS, copy_function=shutil.copy2)
        return kept

    def put_back(self, kept):
        """Puts what `keep` kept back, each file with its bytes and times, and takes out what was not there:
        the copy's saved output is the one it had, and what its runs published stays."""
        for name in TURNED:
            if (kept / name).exists():
                shutil.copy2(kept / name, self.state / name)
            elif (self.state / name).exists():
                (self.state / name).unlink()
        if (self.state / MASK_INPUTS).is_dir():
            shutil.rmtree(self.state / MASK_INPUTS)
        if (kept / MASK_INPUTS).is_dir():
            shutil.copytree(kept / MASK_INPUTS, self.state / MASK_INPUTS, copy_function=shutil.copy2)

    def rotation_saved(self, degrees):
        """Makes the copy the game a desktop's Save Preset leaves once its Rotation control is moved, as far as a
        launch reads one (HStreamWindow::applySavedControlConfig and the Save that calls it): the rotation in the
        game's settings, a whole number of degrees as the control holds one
        (`stitching.post_stitch_rotate_degrees`); what depends on the rotation taken out of the settings
        (hm::stitching::invalidate_rotation_dependent_artifacts: ROTATION_DEPENDENT, and the board's corners left
        as nobody's); the rink mask marked as owed in the saved calibration's state; and the rink masks' files and
        the stitched still removed (hm::stitching::publish_game_config_without_rink_masks). The alignment, its
        owner and every other byte of the settings stay. Such a game names no stitched output. The Save does not
        touch the configurator's record of the rotation a saved output was last dropped for
        (`stitching.generated_field_mask_post_stitch_rotate_degrees`): it stays as it was. THIS STAGING IS OF A
        GAME THAT HOLDS NO SUCH RECORD, which it asserts: a launch at the rotation then finds the game stale by
        the configurator's rule of that record, and turns. A game that holds the record of the saved rotation,
        as one a launch at that rotation played before the Save does, is not staged here: the start-up sees no
        turn of it, and its job is one of a game short of its rink mask."""
        import yaml
        assert int(degrees) == degrees, (self.name, "the window's Rotation control holds whole degrees", degrees)
        job, start, _ = saved_job(self.config)
        lines, ended = settings_lines(self.config)
        value = "  post_stitch_rotate_degrees: %d" % degrees
        top = top_level(lines, "stitching")
        if top is None:
            lines += ["stitching:", value]
        else:
            found = [index for index in range(top + 1, block_end(lines, top))
                     if lines[index].startswith("  post_stitch_rotate_degrees:")]
            assert len(found) <= 1, (str(self.config), "stitching.post_stitch_rotate_degrees stands twice", found)
            if found:
                lines[found[0]] = value
            else:
                lines.insert(top + 1, value)
        top = top_level(lines, "rink")
        assert top is not None, (str(self.config), "the copy's settings hold no rink")
        for key in ROTATION_DEPENDENT:
            found = [index for index in range(top + 1, block_end(lines, top))
                     if lines[index] == "  %s:" % key or lines[index].startswith("  %s: " % key)]
            assert len(found) <= 1, (str(self.config), "a key of rink stands twice", key, found)
            if found:
                del lines[found[0]:block_end(lines, found[0])]
        self.config.write_text("\n".join(lines) + ("\n" if ended else ""))
        lifecycle().clear_scoreboard_corners(self.config)
        self.config.write_text(with_scalar(self.config.read_text(),
                                           ["hstream_ui", "stitching_calibration", "rink_mask_status"], "pending"))
        for path in sorted(self.state.glob("rink_mask_*.png")) + [self.state / STILL]:
            if path.exists():
                path.unlink()
        same_job, same_start, _ = saved_job(self.config)
        saved = yaml.safe_load(self.config.read_text())
        rink, state = saved.get("rink") or {}, self.calibration()
        assert (job, start) == (same_job, same_start) and (saved.get("stitching") or {}).get(
            "post_stitch_rotate_degrees") == degrees and not [key for key in ROTATION_DEPENDENT if key in rink] and (
                self.corners() is None and state.get("rink_mask_status") == "pending"
                and state.get("status") == "complete" and self.rotation_record() is None), (
                    self.name, "the copy was not left as a Save of a moved Rotation control leaves it",
                    sorted(rink), state)
        self.before = lifecycle().saved_state(self.root, self.context.game)

    def rotation_record(self):
        """The rotation the copy's saved output was last dropped for, as the configurator records it in the
        game's settings (`stitching.generated_field_mask_post_stitch_rotate_degrees`), or nothing."""
        import yaml
        return (yaml.safe_load(self.config.read_text()).get("stitching") or {}).get(
            "generated_field_mask_post_stitch_rotate_degrees")

    def output(self):
        """The stitched output the copy's settings name (`rink.stitched_output_generation`), as text."""
        import yaml
        return str((yaml.safe_load(self.config.read_text()).get("rink") or {}).get("stitched_output_generation"))

    def calibration(self):
        """The state the copy's settings save of its calibration (`hstream_ui.stitching_calibration`)."""
        import yaml
        return (yaml.safe_load(self.config.read_text()).get("hstream_ui") or {}).get("stitching_calibration") or {}

    def unmasked(self, again=False):
        """Makes the copy a game that is short of its rink mask alone, as a desktop that marked it leaves it:
        the saved calibration pending from the mask's stage with its files marked as removed, under the owner
        it has, and the mask's file gone. Every other byte of the settings stays. `again`: between two runs of
        a case, where what the game was before the case's runs stays what it is held to. Returns the owner."""
        owner = self.calibration().get("invalidation_id")
        assert owner, (self.name, "the copy's calibration has no owner", self.calibration())
        job, start, _ = saved_job(self.config)
        settings = self.config.read_text()
        for key, value in MASK_OWED.items():
            settings = with_scalar(settings, ["hstream_ui", "stitching_calibration", key], value)
        self.config.write_text(settings)
        (self.state / MASK_FILE).unlink()
        same_job, same_start, _ = saved_job(self.config)
        marked = self.calibration()
        assert (job, start) == (same_job, same_start) and marked.get("invalidation_id") == owner and all(
            str(marked.get(key)).lower() == value for key, value in MASK_OWED.items()), (
                self.name, "the copy's calibration was not marked as meant", marked)
        if not again:
            self.before = lifecycle().saved_state(self.root, self.context.game)
        return owner

    def environment(self, application, games=None, more=None):
        """The environment a script, or a program's own line, is run in. `games` is the games' root, where the
        run is to find its game by that and not by where its script lies."""
        env = lifecycle().clean_environment()
        for name in ("HM_GAME_DIR", "HSTREAM_AMD_PROGRAM_RUNNER", "HSTREAM_BATCH_PREVIEW_DIR",
                     "HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_PROJECTION_CROP_FLOW", "HSTREAM_RINK_MASK_PAINT_FLOW",
                     "HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE",
                     "HSTREAM_CALIBRATION_INVALIDATION_ID", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",
                     "HSTREAM_PROGRAM_WATCH", "HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH",
                     "HM_SCOREBOARD_BIND_HOST", "HM_SCOREBOARD_ALLOW_REMOTE", "HM_SCOREBOARD_PUBLIC_HOST",
                     PROPOSAL_MODEL):
            env.pop(name, None)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing.
        if not application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env["HM_OUTPUT_WORK_DIR"] = str(self.work)
        env["HSTREAM_USER_CONFIG_SNAPSHOT"] = str(self.settings)
        # A proxy that is not there: a launch that goes further than its case expects can fetch nothing.
        for name in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY"):
            env[name] = "http://127.0.0.1:9"
        env["no_proxy"] = "127.0.0.1,localhost"
        if games is not None:
            env["HM_GAME_DIR"] = str(games)
        env.update(more or {})
        return env

    def export(self, cli, application, *words, name="hstream-job.sh", directory=None, control=False):
        """The script the exporter writes for this game with `cli` as its runner, under `name`: beside the
        game, where `hstream-job` writes one that is given no place, or in `directory`. With `control` the
        script is written again without the job's flag, its one line taken out: a managed run of the same
        line."""
        context = self.context
        assert context.exporter and context.finalizer, (
            self.name, "the cases need the exporter and the finalizer: --exporter=PATH --finalizer=PATH")
        script = (Path(directory) if directory else self.game) / name
        done = subprocess.run(
            [context.exporter, "--game-dir", str(self.game), "--runner", cli, "--finalizer", context.finalizer,
             "--output", str(script), "--force", *words],
            env=self.environment(application), capture_output=True, text=True, timeout=120)
        assert done.returncode == 0 and done.stdout.strip() == str(script) and script.is_file(), (
            self.name, "the exporter", done.returncode, done.stdout[-500:], done.stderr[-1500:])
        text = script.read_text()
        assert text.count(FLAGS_LINE) == 1, (self.name, "the job's flag stands on one line of the script", text[-1500:])
        if control:
            script.write_text(text.replace(FLAGS_LINE, ""))
        return script

    def run(self, args, application, games=None, env=None, send=None, after=None, operator=None):
        """One run of a script, or of a program's own line, by the program whose role is `application`."""
        before = set(self.game.iterdir()) if self.game.is_dir() else set()
        receipts = set(self.state.glob("hstream-job-*.yaml")) if self.state.is_dir() else set()
        self.context.launches += 1
        ran = Ran(*run([str(word) for word in args], self.environment(application, games, env),
                       self.context.patience, send, after, operator, keep=self.directory), before, receipts)
        role = "one" if application else "launcher"
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            stem = "%s-%s-%d-%s" % (self.name, self.context.role, self.kept, role)
            Path(logs, stem + ".log").write_text("".join(line for _, line in ran.said))
            if ran.printed:
                Path(logs, stem + "-program.log").write_text(ran.printed)
        return ran

    def claimed(self):
        return (self.state / "game-operation.yaml").exists()

    def receipt(self, ran, what):
        """The one receipt a run under the finalizer left in the game: its name and what it holds."""
        import yaml
        new = sorted(set(self.state.glob("hstream-job-*.yaml")) - ran.receipts)
        assert len(new) == 1, (self.name + what, "the run's one receipt", [path.name for path in new])
        self.leaves |= {new[0].name, PUBLICATION_LOCK}
        return new[0].name, yaml.safe_load(new[0].read_text())

    def close(self, claimed=False, masked=False, turned=False):
        """What the case's runs left in the game: what a playback writes, the receipts of its runs and the
        publication's lock, and no artifact of the calibration among it. With `masked` the case's runs made
        the rink mask, and with `turned` they turned the saved output: the mask's two files, the stitched
        still, which a launch that makes a mask writes again, and the frames kept for a mask are theirs to
        replace or remove, and nothing else of the calibration. Then the copy goes."""
        harness, context = lifecycle(), self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        masks = [path for path in changed if (masked or turned) and (
            path in TURNED or (path + "/").startswith(MASK_INPUTS))]
        artifacts = [path for path in changed if path not in masks and (
            path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance")]
        assert not artifacts, (self.name, "an artifact of the calibration changed", artifacts)
        allowed = (["game-operation.yaml"] if claimed else []) + sorted(self.leaves) + masks
        strangers = [path for path in harness.program_fake_strangers(changed, True) if path not in allowed]
        assert not strangers, (self.name, "changed in the game", strangers)
        shutil.rmtree(self.directory, ignore_errors=True)
        return [path for path in changed if not path.startswith("hstream-job-")]


def program_lines(ran):
    """The whole lines a run's program printed under its finalizer."""
    return [line.strip() for line in ran.printed[:ran.printed.rfind("\n") + 1].splitlines()]


def readings(ran):
    """The scoreboard's readings a run's program printed, each as the text behind the record's name."""
    return [line[len(READING):] for line in program_lines(ran) if line.startswith(READING)]


def keeps_timeline(application, reads):
    """Whether a run that reads a scoreboard publishes the readings' timeline, by the program that plays it."""
    return reads and ANSWERS["one" if application else "launcher"]["timeline"]["kept"]


def model_keys(ran):
    """The keys a run's program asked its model cache for, with what the cache answered each."""
    found = [lifecycle().MODEL_CACHE_LINE.match(line) for line in program_lines(ran)]
    return [(match.group(1), match.group(2)) for match in found if match]


def published(case, ran, kinds, capture, what, label=None, frames=None, timeline=False):
    """What a run that publishes is held to. Returns what it published, by kind (a sidecar under its
    archive's kind and `sidecar`), its number and how many pictures each archive holds. With `timeline` the
    run keeps its scoreboard's readings and publishes their timeline, one file more: a first line that names
    the game, and the run's reading records, line for line."""
    context, name = case.context, case.name + what
    text = text_of(ran)
    try:
        assert ran.code == 0, (name, "the finalizer's status", ran.code, text[-3000:])
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
        assert not case.claimed(), (name, "claimed")
        assert not ran.left, (name, "a process is left", ran.left)
        receipt_name, receipt = case.receipt(ran, what)
        assert receipt["state"] == "complete", (name, "the receipt's state", receipt["state"])
        assert ran.work is not None and not ran.work.exists(), (name, "the working directory is left", str(ran.work))
        assert receipt["telemetry_required"] is capture and receipt["telemetry_only"] is False, (
            name, "the receipt's kind", receipt.get("telemetry_required"), receipt.get("telemetry_only"))
        # What the receipt lists: each archive with its sidecar, and the recording where the job records.
        listed = sorted((item["kind"], item.get("video_kind", "")) for item in receipt["artifacts"])
        wanted = sorted([(kind, "") for kind in kinds] + [("sidecar", kind) for kind in kinds] +
                        ([("telemetry", "")] if capture else []) + ([("scoreboard", "")] if timeline else []))
        assert listed == wanted, (name, "what was published", listed, wanted)
        artifacts = {(item["kind"], item.get("video_kind", "")): Path(item["destination"])
                     for item in receipt["artifacts"]}
        assert set(artifacts.values()) == set(case.game.iterdir()) - ran.before, (
            name, "what the game's directory gained", sorted(path.name for path in artifacts.values()),
            sorted(path.name for path in set(case.game.iterdir()) - ran.before))
        # The names: the game's, the kind's, the job's label, and one number for all of a run's outputs, the
        # game's next.
        numbers = [int(match.group(1)) for path in ran.before
                   for match in [re.search(r"-(\d+)\.(?:mp4|db|jsonl)$", path.name)] if match]
        number = max(numbers, default=0) + 1
        suffix = ("--" + label if label else "") + "-%d" % number
        names = {}
        for kind in kinds:
            video = "%s-%s-with-audio%s.mp4" % (context.game, ARCHIVES[kind][1], suffix)
            names[(kind, "")], names[("sidecar", kind)] = video, video + ".hstream-archive.json"
        if capture:
            names[("telemetry", "")] = "%s_telemetry%s.db" % (context.game, suffix)
        if timeline:
            names[("scoreboard", "")] = "%s_scoreboard%s.jsonl" % (context.game, suffix)
        assert {key: path.name for key, path in artifacts.items()} == names, (
            name, "the published names", sorted(path.name for path in artifacts.values()), sorted(names.values()))
        for kind in kinds:
            sidecar = json.loads(artifacts[("sidecar", kind)].read_text())
            assert sidecar["game_id"] == context.game and sidecar["kind"] == ARCHIVES[kind][2], (
                name, "the sidecar's game and kind", kind, sidecar)
        # The recording: complete, and one sample for each pair.
        if capture:
            game, completed, outcome, samples = context.recording(artifacts[("telemetry", "")])
            assert (game, completed, outcome) == (context.game, 1, "end-of-stream"), (
                name, "the published recording is not closed complete", game, completed, outcome)
            assert samples > 0 and (frames is None or samples == frames), (name, "the samples", samples, frames)
            frames = samples
        assert frames, (name, "a job that records nothing has to say how many pairs it plays")
        # Each archive holds a picture for each pair, with the camera's sound.
        for kind in kinds:
            context.archive(artifacts[(kind, "")], frames)
        # The timeline: what its first line says of it, and then the run's reading records, line for line.
        if timeline:
            lines = artifacts[("scoreboard", "")].read_text().splitlines()
            first = json.loads(lines[0]) if lines else {}
            assert first.get("schema") == TIMELINE and first.get("game_id") == context.game, (
                name, "the timeline's first line", lines[:1])
            records = readings(ran)
            assert records and lines[1:] == records, (
                name, "the timeline's lines are not the run's reading records", lines[1:3], records[:2])
        return artifacts, number, frames
    except BaseException:
        print(text, file=sys.stderr)
        raise


def failed(case, ran, code, what, words=None):
    """What a run under the finalizer that publishes nothing is held to: the finalizer's status; nothing new in
    the game's directory; one receipt that binds the run and says no more; the working directory left, with
    its program's log and the run marked failed with that status. `words` are in what the program printed.
    Returns the run's own record."""
    import yaml
    name = case.name + what
    text = text_of(ran)
    try:
        assert ran.code == code, (name, "the finalizer's status", ran.code, code, text[-3000:])
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
        assert not ran.left, (name, "a process is left", ran.left)
        assert set(case.game.iterdir()) == ran.before, (
            name, "a run that failed published", sorted(path.name for path in set(case.game.iterdir()) - ran.before))
        _, receipt = case.receipt(ran, what)
        assert receipt["state"] == "admitted", (name, "the receipt of a run that failed", receipt["state"])
        assert ran.work is not None and (ran.work / "pipeline.log").is_file() and (ran.work / "run.yaml").is_file(), (
            name, "the working directory of a run that failed", str(ran.work))
        record = yaml.safe_load((ran.work / "run.yaml").read_text())
        assert record["state"] == "failed" and record["runner_exit"] == code and record["runner_succeeded"] is False, (
            name, "the run's record", record.get("state"), record.get("runner_exit"), record.get("runner_succeeded"))
        if words is not None:
            assert words in ran.printed, (name, "the program's words", words, ran.printed[-2000:])
        return record
    except BaseException:
        print(text, file=sys.stderr)
        raise


def flag_refused(case, script, what="", env=None):
    """The launcher's answer to a script with the job's flag: its parser's words and its status through the
    finalizer, before a game is opened: no pair, no archive, no claim, and nothing published. `env` is what
    the run's environment holds beside the case's own."""
    context = case.context
    answer = context.answers["job"]
    ran = case.run([script], context.application, env=env)
    failed(case, ran, answer["code"], what + " (the job, by the launcher)", answer["words"])
    lines = program_lines(ran)
    assert not any(line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_ARCHIVE ", "MIGraphX cache "))
                   for line in lines), (case.name + what, "a refused job played", ran.printed[-2000:])
    assert not case.claimed(), (case.name + what, "claimed")
    return ran


def kept_apart(case, tag, artifacts, kinds):
    """A run's published archives in a directory of their own, where the archive comparer reads them: the
    game's holds the cameras' files beside them."""
    directory = case.context.directory / ("%s-%s-archives-%s" % (case.name, case.context.role, tag))
    directory.mkdir()
    for kind in kinds:
        shutil.copy2(artifacts[(kind, "")], directory / artifacts[(kind, "")].name)
    return directory


def one_detector(case, launchers, ours, what):
    """Holds a run of the one application to the compiled detector the launcher's run made or found in the
    cache both are given (the harness's one_compiled_detector says why): the launcher asked for one key, and
    the application's run has the cache's line once, a hit by that key. A stand-in compiles nothing."""
    if not case.context.compiles:
        return
    keys = [key for _, key in model_keys(launchers)]
    assert keys, (case.name + what, "the launcher said no key of its compiled detector")
    lines = program_lines(ours)
    lifecycle().one_compiled_detector(
        case.name + what, keys, {"log": [(None, line) for line in lines], "text": "\n".join(lines)})


def played(case, *words, kinds=("program-4k",), capture=True, label=None, frames=None, runs=1, output=None,
           games=None, moved=None, own_control=False, reads=False, env=None, beside=None, after=None, between=None):
    """A job that publishes, by the case's program in its role (the module's text has the two ways).

    `words` are the exporter's; `kinds`, `capture` and `label` what the job publishes; `frames` how many
    pairs it plays, where that is known before it has; `runs` how often the job's script is run; `output`
    where the scripts are written, where that is not beside the game, and `games` the games' root they are
    then run with; `moved` a function that moves the game once its scripts are written and returns its new
    place; `own_control` whether the one application also plays the control itself; `reads` whether the job
    reads a scoreboard, whose readings' timeline is then each program's own answer (ANSWERS). `env` is what
    every run's environment holds beside the case's own; `beside` gives a run its operator, by what the run is;
    `after` is asked of every run that published, with its operator; `between` is done between the launcher's
    control and the application's job.
    Returns what is told of the case."""
    context = case.context
    held_to_launcher = context.application and context.launcher
    job = case.export(context.cli, context.application, *words, directory=output)
    control = None
    if not context.application:
        control = case.export(context.cli, False, *words, name="hstream-job-control.sh", directory=output,
                              control=True)
    elif held_to_launcher:
        control = case.export(context.launcher, False, *words, name="hstream-job-control.sh", directory=output,
                              control=True)
    own = case.export(context.cli, True, *words, name="hstream-job-own-control.sh", directory=output,
                      control=True) if own_control and context.application else None
    if moved:
        place = moved()
        job, control, own = [script and place / script.name for script in (job, control, own)]
    told = dict(case=case.name, role=context.role)
    kinds_text = ",".join(kinds)
    theirs = None

    def go(script, application, what):
        """One run of a script that publishes, with the case's environment and the operator beside it."""
        operator = beside(what) if beside else None
        return case.run([script], application, games, env=env, operator=operator), operator

    def launchers_timeline(launched):
        """The launcher's answer to a run that reads a scoreboard: it keeps no timeline, and says so."""
        answer = ANSWERS["launcher"]["timeline"]
        assert not reads or answer["words"] in launched.printed, (
            case.name, "the launcher's words for the readings' timeline", answer["words"], launched.printed[-2000:])
        assert not reads or readings(launched), (case.name, "the launcher's run printed no reading")

    if not context.application:
        # The launcher: its refusal of the job's flag, then the control, which is what it publishes.
        flag_refused(case, job, env=env)
        told["job"] = context.answers["job"]["words"]
        launched, operator = go(control, False, " (the control, by the launcher)")
        artifacts, number, frames = published(case, launched, kinds, capture, " (the control, by the launcher)",
                                              label, frames, keeps_timeline(False, reads))
        launchers_timeline(launched)
        if after:
            after(launched, " (the control, by the launcher)", operator)
        told.update(control=sorted(path.name for path in artifacts.values()), number=number, frames=frames,
                    seconds=round(launched.lasted, 1))
        return told
    if held_to_launcher:
        launched, operator = go(control, False, " (the control, by the launcher)")
        theirs, their_number, frames = published(
            case, launched, kinds, capture, " (the control, by the launcher)", label, frames,
            keeps_timeline(False, reads))
        launchers_timeline(launched)
        if after:
            after(launched, " (the control, by the launcher)", operator)
        told.update(control=sorted(path.name for path in theirs.values()), control_number=their_number,
                    control_seconds=round(launched.lasted, 1))
        if between:
            between()
    for index in range(runs):
        tag = " (the job, by the one application%s)" % (", run %d" % (index + 1) if runs > 1 else "")
        ran, operator = go(job, True, tag)
        artifacts, number, frames = published(case, ran, kinds, capture, tag, label, frames,
                                              keeps_timeline(True, reads))
        if after:
            after(ran, tag, operator)
        if reads:
            told["readings"] = len(readings(ran))
        told.setdefault("numbers", []).append(number)
        told.setdefault("seconds", []).append(round(ran.lasted, 1))
        told["job"], told["frames"] = sorted(path.name for path in artifacts.values()), frames
        if held_to_launcher:
            assert number == their_number + 1 + index, (case.name, "the job's number", number, their_number, index)
            one_detector(case, launched, ran, tag)
            # The launcher's control and the application's job: the same archives, kind by kind.
            differ = context.compare(kept_apart(case, "job-%d" % index, artifacts, kinds),
                                     kept_apart(case, "control-%d" % index, theirs, kinds), kinds_text)
            assert differ is None, (case.name, "the job's archives are not the launcher's control's", differ)
            told["equal_to_the_launchers_control"] = True
            # A board that is read: the two programs' reading records are the same lines.
            assert not reads or readings(ran) == readings(launched), (
                case.name, "the job's reading records are not the launcher's control's", readings(ran)[:2],
                readings(launched)[:2])
    if own:
        # The one application's own control: the job's line without the flag publishes the same archives.
        ran_own, _ = go(own, True, " (the control, by the one application)")
        mine, _, _ = published(case, ran_own, kinds, capture, " (the control, by the one application)", label, frames,
                               keeps_timeline(True, reads))
        differ = context.compare(kept_apart(case, "job-own", artifacts, kinds),
                                 kept_apart(case, "control-own", mine, kinds), kinds_text)
        assert differ is None, (case.name, "the job's archives are not its own control's", differ)
        told.update(equal_to_its_own_control=True, own_control_seconds=round(ran_own.lasted, 1))
    return told


def recipe(context, *more, limit=PLAYED):
    """The recipe a case's game saves: where the job begins and how long it plays, the recorded sound, and
    what the case adds."""
    return ["--start-time=" + context.start, "-t=" + spelled(limit), *more, "--options=pipeline.hmaudio.enable=1"]


def baseline_file(context):
    """The baseline the desktop's window fills an untouched control from: of the configuration's directory,
    found as the programs find it (HM_CONFIG_ROOT, a test's own files, the program's tree)."""
    places = []
    if os.environ.get("HM_CONFIG_ROOT"):
        places.append(Path(os.environ["HM_CONFIG_ROOT"]))
    if os.environ.get("TEST_SRCDIR"):
        places.append(Path(os.environ["TEST_SRCDIR"]) / (os.environ.get("TEST_WORKSPACE") or "_main") / "configs")
    program = Path(os.path.realpath(context.cli))
    here = Path(__file__).resolve().parent
    places += [directory / "configs" for directory in [program.parent, *program.parent.parents, here, *here.parents]]
    for place in places:
        if (place / "baseline.yaml").is_file():
            return place / "baseline.yaml"
    raise AssertionError(("the desktop's recipe needs the baseline", [str(place) for place in places[:4]]))


def merged(under, over):
    """A document with another's values over it, map by map."""
    result = dict(under)
    for key, value in over.items():
        result[key] = merged(result[key], value) if isinstance(value, dict) and isinstance(result.get(key), dict) \
            else value
    return result


def desktop_recipe(context, name, archives, limit=PLAYED):
    """THE RECIPE THE DESKTOP'S MAIN WINDOW SAVES FOR A JOB of the cases' game with `archives` on, word for
    word and in the window's order (amd_sides/WindowLine.py, `recipe`, which a test holds to the window's
    source): every control at the value the game resolves, the DriveGPT database on, which names where the
    window would record and the game's name there, and, for the stitched archive alone, the panorama's line
    with the desktop's group and the count. One word is the case's own: the job's limit, behind its start, since
    a desktop's job plays its whole game."""
    import yaml
    builder = window()
    saved = yaml.safe_load((Path(os.environ["HM_GAME_DIR"]) / context.game / "_hockeymon" / "config.yaml").read_text())
    settings = merged(yaml.safe_load(baseline_file(context).read_text()), saved or {})
    # The one control the window still reads under its older name, where a game saves it so.
    older = (((saved or {}).get("hstream_ui") or {}).get("camera_controls") or {}).get("Zoom_In_Aggressiveness")
    if older is not None and "zoom_in_aggressiveness" not in (((saved or {}).get("rink") or {}).get("camera") or {}):
        settings["rink"]["camera"]["zoom_in_aggressiveness"] = older
    whole = round(float(context.start) * 1000)
    start = "%02d:%02d:%02d" % (whole // 3600000, whole // 60000 % 60, whole // 1000 % 60) + (
        ".%03d" % (whole % 1000) if whole % 1000 else "")
    stitched_alone = list(archives) == [ARCHIVES["stitched"][0]]
    play = builder.Play(context.game, "ds_hockey_app_config.yaml", job=True, embedded=False, render=False,
                        archives=list(archives), calibration_mode=stitched_alone, start=start,
                        frame_count=int(settings["stitching"]["calibration_frame_count"]),
                        telemetry_directory=context.directory / (name + "-" + context.role) / "work" / context.game)
    words = builder.recipe(play, settings)
    at = next(index for index, word in enumerate(words) if word.startswith("--start-time="))
    return words[:at + 1] + ["-t=" + spelled(limit)] + words[at + 1:]


def bare_case(context, name):
    """A game that saves no job: `hstream-job --game-dir GAME` writes the 4K copy with the recorded sound, from
    the game's saved start to the recording's end, and the job records by the shipped switch."""
    case = Case(context, name)
    end = context.end(context, case)
    start = (end - BARE).quantize(Decimal("0.001"))
    case.starts_at(start)
    told = played(case, own_control=True)
    # The job played to the recording's end: its pairs fill the time from the game's saved start. As many as
    # fit there, give or take the pair the start lies in and the one the end cuts.
    most = math.ceil((Fraction(end) - Fraction(start)) * context.rate) + 1
    assert most - 2 <= told["frames"] <= most, (name, "the pairs to the recording's end", told["frames"], most)
    told.update(start=str(start), end=str(end), changed=case.close())
    print(json.dumps(told), flush=True)


def archives_case(context, name):
    """The four archives of a job: the exporter is given the four sinks, and the recipe the stitched archive's
    filter, which the launcher's standard program has to be given, and its bitrate."""
    kinds = ["program", "program-4k", "program-mobile", "stitched"]
    case = Case(context, name, recipe(
        context, "--options=pipeline.sink5.interpolation-method=default",
        "--options=pipeline.sink5.bitrate=%d" % STITCHED_BPS))
    told = played(case, "--enable-sinks", ",".join(ARCHIVES[kind][0] for kind in kinds), kinds=kinds,
                  frames=math.ceil(PLAYED * context.rate))
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def capture_off_case(context, name):
    """A game that saves its choice not to record (`hstream_ui.job.capture_telemetry`): the exporter writes the
    choice on the job's line, and the job publishes its archive and no recording."""
    case = Case(context, name, recipe(context), capture=False)
    told = played(case, capture=False, frames=math.ceil(PLAYED * context.rate))
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def label_case(context, name):
    """A job whose recipe names an output label, written away from its game and run with the games' root
    named: its outputs are published under the label."""
    label = "evening"
    case = Case(context, name, recipe(context, "--output-label=" + label))
    scripts = case.directory / "scripts"
    scripts.mkdir()
    told = played(case, label=label, frames=math.ceil(PLAYED * context.rate), output=scripts, games=case.root)
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def second_run_case(context, name):
    """The script run twice: each run is a run of its own, and the second is published under the next number."""
    case = Case(context, name, recipe(context))
    told = played(case, frames=math.ceil(PLAYED * context.rate), runs=2)
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def moved_case(context, name):
    """The script written beside its game, and the game moved to another root before it runs: the script finds
    its game where it lies itself, and the job publishes there."""
    case = Case(context, name, recipe(context))
    elsewhere = case.directory / "moved"

    def moved():
        elsewhere.mkdir()
        case.game.rename(elsewhere / context.game)
        case.root = elsewhere
        case.game = elsewhere / context.game
        case.state = case.game / "_hockeymon"
        return case.game

    told = played(case, frames=math.ceil(PLAYED * context.rate), moved=moved)
    told.update(moved=True, changed=case.close())
    print(json.dumps(told), flush=True)


def stopped_case(context, name):
    """A job that is sent a signal while it plays: an interrupt, or a termination.

    The signal goes to the finalizer, which hands it on to its program's process group and counts the run
    failed whatever the program then does: nothing is published, the receipt binds the run and says no more,
    and the working directory stays with the run marked failed. What is left of the game's claim, and for a
    termination of the working archive, is each program's own answer.
    """
    sent = signal.SIGINT if name == "interrupted" else signal.SIGTERM
    answers = context.answers[name]
    case = Case(context, name, recipe(context, limit=STOPPED))
    told = dict(case=name, role=context.role)
    limit = math.ceil(STOPPED * context.rate)

    def stopped(script, application, what):
        ran = case.run([script], application, send=sent, after=STOPPED_AFTER)
        role_answers = ANSWERS["one" if application else "launcher"][name]
        record = failed(case, ran, 128 + sent, what)
        try:
            assert ran.sent is not None, (name + what, "the run ended before it was sent its signal")
            frames = sum(1 for line in program_lines(ran) if line.startswith("HSTREAM_AMD_FRAME "))
            assert STOPPED_AFTER <= frames < limit, (name + what, "the pairs of a run that was stopped", frames)
            assert case.claimed() == role_answers["claimed"], (name + what, "the game's claim", case.claimed())
            if "archive" in role_answers:
                # The working archive: nothing under its name, or what was written of it.
                standing = [output["path"] for output in record.get("outputs") or []
                            if output["kind"] in ARCHIVES and Path(output["path"]).is_file()
                            and Path(output["path"]).stat().st_size > 0]
                assert bool(standing) == role_answers["archive"], (
                    name + what, "the working archive", standing, record.get("outputs"))
        except BaseException:
            print(text_of(ran), file=sys.stderr)
            raise
        return dict(frames=frames, claimed=case.claimed(), seconds=round(ran.lasted, 1))

    job = case.export(context.cli, context.application)
    if not context.application:
        # The launcher: its refusal of the flag, and the control, stopped.
        control = case.export(context.cli, False, name="hstream-job-control.sh", control=True)
        flag_refused(case, job)
        told["job"] = context.answers["job"]["words"]
        told["control"] = stopped(control, False, " (the control, by the launcher)")
    else:
        told["job"] = stopped(job, True, " (the job, by the one application)")
    told["changed"] = case.close(claimed=answers["claimed"])
    print(json.dumps(told), flush=True)


def refused_case(context, name):
    """A job the one application refuses at its start-up, before the game is claimed: one line that names what
    it is, status 78, and the game's saved state as it was but for what the finalizer wrote of the run. The
    launcher refuses the job's flag in each."""
    exporters = dict(
        watch=["--run-id", "watched-" + name, "--watch-program"],
        prompts=["--calibration-prompts"],
        direct=[], corners_behind=[], board_turned=[])[name]
    env = dict(prompts={"HSTREAM_RINK_MASK_PAINT_FLOW": "1"}, corners_behind={"HSTREAM_PROGRAM_BATCH": "1"}).get(name)
    case = Case(context, name, recipe(context, *([TURN] if name == "board_turned" else [])))
    if name == "corners_behind":
        # Corners nobody has chosen, on a game whose rink mask is still to be made in passes.
        case.unselected()
        case.unmasked()
    words = REFUSED[name].format(context.game)
    before = lifecycle().saved_state(case.root, context.game)
    told = dict(case=name, role=context.role)
    if name == "direct":
        # The line the exporter writes for a game that saves this recipe, started as a person starts a
        # program: no finalizer and no manifest.
        line = [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", *recipe(context),
                "--enable-sinks=ENCODE_PROGRAM_4K_FILE", FLAG]
        ran = case.run(line, context.application, games=case.root)
    else:
        script = case.export(context.cli, context.application, *exporters)
        ran = case.run([script], context.application, env=env)
    said = "".join(line for _, line in ran.said) if name == "direct" else ran.printed
    try:
        if context.application:
            code = REFUSED_STATUS
            assert said == START_UP_REFUSES % words, (name, "the start-up's one line", said[-2000:])
        else:
            code = context.answers["job"]["code"]
            assert context.answers["job"]["words"] in said, (name, "the launcher's words", said[-2000:])
        if name == "direct":
            assert ran.code == code and not ran.left, (name, "the status of a refused job", ran.code, ran.left)
            assert set(case.game.iterdir()) == ran.before, (name, "a refused job wrote into the game")
        else:
            failed(case, ran, code, " (by the %s)" % context.role)
        assert not any(line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_ARCHIVE "))
                       for line in said.splitlines()), (name, "a refused job played")
        assert not case.claimed(), (name, "claimed")
        # Refused before the game is claimed: nothing of the game's saved state changed but what the
        # finalizer and the exporter wrote there.
        after = lifecycle().saved_state(case.root, context.game)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        strangers = [path for path in changed if path not in case.leaves and path != "manifest.json"]
        assert not strangers, (name, "a refused job changed the game", strangers)
    except BaseException:
        print(text_of(ran), file=sys.stderr)
        raise
    told.update(exit=ran.code, said=said.strip()[:200], changed=case.close())
    print(json.dumps(told), flush=True)


def stitched_only_case(context, name, mapped=False, turned=False, desktop=False):
    """The stitched archive alone: the exporter writes the panorama's line for it, and the job publishes that
    archive and no recording.

    The AMD launcher writes no archive on the panorama's line: its parser turns the control down. So the
    job's archive is held to the stitched archive of Program's line: the launcher's managed run of the same
    recipe into the 4K copy and the stitched archive, on the same game.

    With `mapped` the recipe turns the game's rink map on. The job then says of no map that it is unavailable,
    and its archive is held to that stitched archive in everything but its pictures being the same: those are
    held to a floor (MAP_FLOOR, which says what differs in them).

    With `turned` the recipe names a rotation that is not the saved output's, and hides the board, which
    Program's line would otherwise ask for once the turn has retired the game's corners. Program's line by the
    launcher turns the saved output and makes the turned output's mask; the case then puts the game's saved
    output back, and the job turns it again: the panorama's line makes no mask, so the job leaves the game
    without its rink mask, its stitched still and its corners, and names another stitched output than before.

    With `desktop` (and `turned`) the job is the desktop's own behind a moved Rotation control: the recipe is
    the one the main window saves for Stitching Calibration mode with the stitched archive on (`desktop_recipe`:
    the panorama's line with the desktop's group, the count and the window's settings), which names no rotation,
    since a desktop's job resolves its rotation from the saved settings; and the game is as the window's Save
    Preset leaves it once the control is moved (`rotation_saved`): the rotation in its settings, what depends on
    the rotation taken out, the rink mask owed and its files gone. The settings then name no stitched output,
    and the staged game holds no record of the rotation a saved output was dropped for (the Save leaves that
    record as it was, and the case stages a game without one), so the launch at the rotation is one the
    configurator finds stale by that record's rule, a launch that turns: the job plays the turned panorama and
    makes no mask, and the game then holds the record of the rotation and still names no output, since the
    panorama's line makes none. The job is held by itself: the launcher writes no archive on the panorama's
    line, and the window's recipe of that mode is no line of Program's.
    """
    stitched = ["--options=pipeline.sink5.interpolation-method=default",
                "--options=pipeline.sink5.bitrate=%d" % STITCHED_BPS]
    if desktop:
        assert turned and not mapped, (name, "the desktop's stitched-only job is played at a turn")
        saves = desktop_recipe(context, name, [ARCHIVES["stitched"][0]])
        assert not any(word.startswith(("--stitch-rotate-degrees", "--options=stitching.post_stitch_rotate_degrees"))
                       for word in saves), (name, "a desktop's recipe names no rotation", saves)
        case = Case(context, name, saves, False)
        case.rotation_saved(SAVED_TURN)
    else:
        case = Case(context, name, recipe(context, *stitched, *(MAP_WORDS if mapped else []),
                                          *([TURN, BOARD_HIDDEN] if turned else [])))
    kept, output = (case.keep(), case.output()) if turned else (None, None)
    frames = math.ceil(PLAYED * context.rate)
    told = dict(case=name, role=context.role)
    answer = context.answers["stitched_only"]
    if not context.application:
        # The launcher: its refusal of the flag, and of the control, an archive on the panorama's line.
        sinks = [] if desktop else ["--enable-sinks", ARCHIVES["stitched"][0]]
        job = case.export(context.cli, False, *sinks)
        control = case.export(context.cli, False, *sinks, name="hstream-job-control.sh", control=True)
        flag_refused(case, job)
        ran = case.run([control], False)
        failed(case, ran, answer["code"], " (the control, by the launcher)", answer["words"])
        assert not case.claimed(), (name, "claimed")
        told.update(job=context.answers["job"]["words"], control=answer["words"])
    else:
        theirs = None
        if context.launcher and not desktop:
            program = case.export(context.launcher, False, "--enable-sinks",
                                  ",".join(ARCHIVES[kind][0] for kind in ("program-4k", "stitched")),
                                  name="hstream-job-program.sh", control=True)
            launched = case.run([program], False)
            theirs, _, _ = published(case, launched, ["program-4k", "stitched"], True,
                                     " (Program's line, by the launcher)", frames=frames)
            told["program"] = sorted(path.name for path in theirs.values())
            if turned:
                assert case.output() != output, (name, "Program's line by the launcher did not turn the saved output")
                case.put_back(kept)
                assert case.output() == output, (name, "the game's saved output was not put back")
        # The desktop's recipe names its own sinks, and the exporter is given none.
        job = case.export(context.cli, True, *([] if desktop else ["--enable-sinks", ARCHIVES["stitched"][0]]))
        ran = case.run([job], True)
        mine, number, _ = published(case, ran, ["stitched"], False, " (the job, by the one application)",
                                    frames=frames)
        told.update(job=sorted(path.name for path in mine.values()), number=number, frames=frames,
                    seconds=round(ran.lasted, 1))
        if mapped:
            unavailable = [line for line in ran.printed.splitlines() if MAP_UNAVAILABLE in line]
            assert not unavailable, (name, "the job says that its rink map is unavailable", unavailable[:3])
        if turned:
            # The panorama's line that turns: nothing is calibrated, and the game is left without the three.
            stages = [stage for stage, _ in STAGE.findall(ran.printed) if stage not in ("calibration", "playback-restart")]
            assert not stages, (name, "the stitched-only job that turns says a stage of a calibration", stages)
            left = [path for path in (MASK_FILE, STILL) if (case.state / path).exists()]
            assert not left and case.corners() is None, (
                name, "what the stitched-only job that turns left of the saved output", left, case.corners())
            if desktop:
                # The game named no stitched output before the job, and the panorama's line names none. What
                # the turn leaves is the configurator's record of the rotation the saved output was dropped
                # for, by which the next launch at that rotation keeps what the game has.
                assert case.output() == output and case.rotation_record() == SAVED_TURN, (
                    name, "the job left no record of the rotation it turned to", case.rotation_record(),
                    case.output())
            else:
                assert case.output() != output, (name, "the job did not turn the saved output", case.output())
            told["turned"] = True
        if theirs and mapped:
            differ = context.compare(kept_apart(case, "job", mine, ["stitched"]),
                                     kept_apart(case, "program", theirs, ["stitched"]), "stitched", MAP_FLOOR)
            assert differ is None, (
                name, "the job's archive with the rink map is not within the floor of the stitched archive of "
                      "Program's line", MAP_FLOOR, differ)
            told["pictures_reach_db_of_the_stitched_archive_of_programs_line"] = MAP_FLOOR
        elif theirs:
            differ = context.compare(kept_apart(case, "job", mine, ["stitched"]),
                                     kept_apart(case, "program", theirs, ["stitched"]), "stitched")
            assert differ is None, (name, "the job's archive is not the stitched archive of Program's line", differ)
            told["equal_to_the_stitched_archive_of_programs_line"] = True
    told["changed"] = case.close(turned=turned)
    print(json.dumps(told), flush=True)


def turned_program_case(context, name):
    """Program's job at a rotation that is not the saved output's, its board hidden by the recipe: the launch
    turns the saved output, as its line without the flag does, and makes the turned output's rink mask, which
    is of a selected time, in passes of its own.

    Each run says the mask's stage, started and complete, once, and no stage of a solve; the game then has a
    rink mask, its settings name another stitched output than the game had and hold no corners, which the
    turn retires with the output they were chosen on, and its maps are as they were. The control and the job
    each turn the game as it was: between the two the case puts the saved output back, and the two programs
    then name the same turned output. The job's archive is the launcher's control's.
    """
    case = Case(context, name, recipe(context, TURN, BOARD_HIDDEN))
    kept, output = case.keep(), case.output()
    maps = {path: told for path, told in case.before.items() if path.startswith("mapping_") or path.endswith(".pto")}
    outputs = []

    def after(ran, what, operator):
        stages = STAGE.findall(ran.printed)
        said = [(stage, status) for stage, status in stages if stage not in ("calibration", "playback-restart")]
        assert said and {stage for stage, _ in said} == {MASK_STAGE}, (
            name + what, "the stages the run says of its calibration", stages)
        assert [status for _, status in said].count("complete") == 1 and said[-1][1] == "complete", (
            name + what, "the mask's stage is complete once, at its end", said)
        assert (case.state / MASK_FILE).is_file() and (case.state / MASK_FILE).stat().st_size > 0, (
            name + what, "the game has no rink mask")
        assert case.output() != output, (name + what, "the run did not turn the saved output", case.output())
        assert case.corners() is None, (name + what, "the corners the turn left in the game", case.corners())
        now = lifecycle().saved_state(case.root, context.game)
        moved = sorted(path for path in maps if now.get(path) != maps[path])
        assert not moved, (name + what, "the run replaced the alignment's files", moved)
        outputs.append(case.output())

    def between():
        case.put_back(kept)
        assert case.output() == output, (name, "the game's saved output was not put back")

    told = played(case, frames=math.ceil(PLAYED * context.rate), after=after, between=between)
    assert len(set(outputs)) == 1, (name, "the runs name other outputs at one rotation", outputs)
    told.update(same_output=len(set(outputs)) == 1, corners=case.corners())
    told["changed"] = case.close(turned=True)
    print(json.dumps(told), flush=True)


def board_case(context, name):
    """A game whose scoreboard is in use: drawn at saved corners, and in `board_read` read with a layout too.

    The job is Program's line into the 4K copy, a line into archives, which plays both. A board that is read
    makes the one application keep the readings' timeline, which the job's run publishes with its archive; the
    launcher's control keeps none.
    """
    reads = name == "board_read"
    case = Case(context, name, recipe(context, *(BOARD_LAYOUT if reads else [])))
    case.board(BOARD_CORNERS)
    told = played(case, frames=math.ceil(PLAYED * context.rate), reads=reads)
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def corners_case(context, name):
    """A game whose scoreboard's corners nobody has chosen, which the settings draw: what a job does at its
    first picture is what the environment it runs in says, as on the same line without the flag.

    `corners_detached`: nobody is asked and nothing is saved. `corners_unasked`: the four zeros that switch the
    scoreboard off are saved. `corners_page`: the selector's page opens; the case's operator reads its address
    in the run's log and saves BOARD_CORNERS there, and the job saves them. No run opens a page but there, and
    there each run opens one, once, with an empty draft. Each run's cropper says what it read back: once that
    it loaded the corners, behind a page; once that the overlay is disabled, with prompts disabled; nothing,
    detached.

    The control and the job each meet a game without corners: between the two the case takes out what the
    control's run saved. The job's archive is the launcher's control's in each. That an archive has no board
    in the first two and the board at the saved corners in the third is asked by no case: the two archives
    are held to each other, the corners to what the run left in the game, and the cropper's line to its words.
    """
    case = Case(context, name, recipe(context))
    case.unselected()
    asks = name == "corners_page"
    env = dict(DETACHED if name == "corners_detached" else UNASKED if name == "corners_unasked" else {})
    env[PROPOSAL_MODEL] = str(case.directory / "no-such-model.onnx")
    saves = {"corners_detached": None, "corners_unasked": SWITCHED_OFF, "corners_page": BOARD_CORNERS}[name]

    def beside(what):
        return Operator(name + what, BOARD_CORNERS) if asks else None

    def after(ran, what, operator):
        pages = lifecycle().SCOREBOARD_SELECTOR.findall(ran.printed)
        if asks:
            assert len(pages) == 1 and operator.pages == [pages[0][0]], (
                name + what, "the selector's page was not announced once and answered", pages, operator.pages)
            assert not operator.draft.get("points"), (name + what, "the page's draft", operator.draft)
        else:
            assert not pages, (name + what, "the selector's page was opened", pages)
        assert case.corners() == saves, (
            name + what, "the corners the run left in the game", case.corners(), saves)
        # The cropper's own word for what it read back: once that it loaded the corners its operator saved,
        # once that the overlay is disabled by the zeros, and nothing of a detached run.
        said = (ran.printed.count(CORNERS_LOADED), ran.printed.count(OVERLAY_DISABLED))
        assert said == {"corners_detached": (0, 0), "corners_unasked": (0, 1), "corners_page": (1, 0)}[name], (
            name + what, "what the cropper says of the corners it read back", said)

    told = played(case, frames=math.ceil(PLAYED * context.rate), env=env, beside=beside, after=after,
                  between=lambda: case.unselected(again=True))
    told.update(saved=saves, asked=asks)
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def mask_passes_case(context, name, desktop=False):
    """A game short of its rink mask alone, whose mask is of a selected time: both programs make the mask in
    passes of their own before the graph the line asks for, and the job is then the job of a game that plays.

    With `desktop` the game's recipe is the one the desktop's main window saves for its job into the 4K copy
    (`desktop_recipe`): the job's line names the window's settings, the cameras' synchronization method and the
    stitch's precision among them, on a launch that makes its mask.

    Each run says the mask's stage, started and complete, once, and no stage of a solve; the game then has
    its mask's file and a complete calibration under the owner it had, and its maps are as they were. The
    control and the job each meet a game without its mask: between the two the case takes the mask out again
    and marks the calibration as it was. The job's mask is the control's, to the byte, and the job's archive
    is the launcher's control's: a pass of a job has the sink that discards alone, so nothing of a pass is in
    what the job publishes.
    """
    saves = desktop_recipe(context, name, [ARCHIVES["program-4k"][0]]) if desktop else recipe(context)
    case = Case(context, name, saves, True if desktop else None)
    owner = case.unmasked()
    maps = {path: told for path, told in case.before.items() if path.startswith("mapping_") or path.endswith(".pto")}
    masks = []

    def after(ran, what, operator):
        stages = STAGE.findall(ran.printed)
        said = [(stage, status) for stage, status in stages if stage not in ("calibration", "playback-restart")]
        assert said and {stage for stage, _ in said} == {MASK_STAGE}, (
            name + what, "the stages the run says of its calibration", stages)
        assert [status for _, status in said].count("complete") == 1 and said[-1][1] == "complete", (
            name + what, "the mask's stage is complete once, at its end", said)
        saved = case.calibration()
        assert (case.state / MASK_FILE).is_file() and (case.state / MASK_FILE).stat().st_size > 0, (
            name + what, "the game has no rink mask")
        assert saved.get("status") == "complete" and saved.get("rink_mask_status") == "complete" and saved.get(
            "invalidation_id") == owner, (name + what, "the calibration the run left", saved, owner)
        now = lifecycle().saved_state(case.root, context.game)
        moved = sorted(path for path in maps if now.get(path) != maps[path])
        assert not moved, (name + what, "the run replaced the alignment's files", moved)
        masks.append(now[MASK_FILE][3] if MASK_FILE in now else None)

    told = played(case, frames=math.ceil(PLAYED * context.rate), after=after,
                  between=lambda: case.unmasked(again=True))
    # The two programs make the mask of one frame with one model: the same file, to the byte.
    assert len(set(masks)) == 1, (name, "the job's rink mask is not the launcher's control's", masks)
    told.update(owner=owner, masks=masks)
    if desktop:
        told["recipe"] = len(saves)
    told["changed"] = case.close(masked=True)
    print(json.dumps(told), flush=True)


def desktop_recipe_case(context, name):
    """A recipe with the two settings of the calibration the desktop's main window names on every line: the job
    is played as its managed run is, and its archives are the launcher's control's."""
    case = Case(context, name, recipe(context, *DESKTOP_WORDS))
    told = played(case, frames=math.ceil(PLAYED * context.rate))
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def play_case(context, name):
    if name == "bare":
        bare_case(context, name)
    elif name == "archives":
        archives_case(context, name)
    elif name == "capture_off":
        capture_off_case(context, name)
    elif name == "label":
        label_case(context, name)
    elif name == "second_run":
        second_run_case(context, name)
    elif name == "moved":
        moved_case(context, name)
    elif name in ("interrupted", "terminated"):
        stopped_case(context, name)
    elif name in ("stitched_only", "stitched_map", "turned_stitched"):
        stitched_only_case(context, name, mapped=name == "stitched_map", turned=name == "turned_stitched")
    elif name == "desktop_turned":
        stitched_only_case(context, name, turned=True, desktop=True)
    elif name == "desktop_mask_passes":
        mask_passes_case(context, name, desktop=True)
    elif name == "turned_program":
        turned_program_case(context, name)
    elif name in ("board_drawn", "board_read"):
        board_case(context, name)
    elif name == "desktop_recipe":
        desktop_recipe_case(context, name)
    elif name in ("corners_detached", "corners_unasked", "corners_page"):
        corners_case(context, name)
    elif name == "mask_passes":
        mask_passes_case(context, name)
    elif name in ("direct", "watch", "prompts", "corners_behind", "board_turned"):
        refused_case(context, name)
    else:
        raise AssertionError(("the exported job", "no such case", name))


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in rest
    named = {}
    for word in rest:
        for option in ("--exporter=", "--finalizer=", "--launcher=", "--probe="):
            if word.startswith(option):
                named[option[2:-1]] = os.path.abspath(word[len(option):])
    cases = [word for word in rest if word != "--one" and not word.startswith("--")] or CASES
    game, start = os.environ.get("HSTREAM_AMD_TEST_GAME_ID"), os.environ.get("HSTREAM_AMD_TEST_START_SECONDS")
    if not game or not start:
        # No game is no result: a start that plays nothing does not end as one that played.
        print("no game is named: HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS", file=sys.stderr)
        return 2
    began = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="amd-job-") as directory:
        context = Context(cli, application, game, start, directory, **named)
        for name in cases:
            play_case(context, name)
    print("%d cases played, %d launches, %.0f s" % (len(cases), context.launches, time.monotonic() - began), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
