#!/usr/bin/env python3
"""The desktop's main window's lines that calibrate, for the AMD launcher and for the one application.

    AmdWindowCalibrationCases.py CLI SNAPSHOT [--one --launcher=LAUNCHER] [--finalizer=FINALIZER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT, LAUNCHER and the environment are the calibration's cases' own
(AmdCalibrationCases.py), and so is each case's game: a private recording that holds the two cameras and
nothing else, made of links.

Each case launches one line as the desktop's main window writes it for a calibration it has still to make,
word for word and in the window's order, with the variables the window gives its runner: the lines are built
from the list of the window's words (amd_sides/WindowLine.py), which a test holds to the window's source in
the places it reads, with every control at the value the game resolves. The desktop is not started. Before it
launches, the window plans the calibration itself: it makes the calibration's owner, invalidates what the game
holds, writes the solve's inputs and the cameras' optics as it read them into the game's settings, publishes
the game pending under that owner from the plan's stage with the two numbers it holds the calibration to,
cleans for the owner in its own process, and marks the cleanup done. A case stages its game so (`staged`):
the settings a desktop left for such a launch, which are a kept record's (amd_cases/window_records, written
down by AmdWindowRecorder.py from a desktop whose operator had switched the scoreboard off;
amd_window_calibration_record_test holds the list's builder to each record's line), with the first recording
of each camera, and the calibration pending under an owner of the case's own. The records are of one pair of
cameras: the cases' recording is that pair's. A case of the baseline's board takes what that operator switched
out of the record's settings again: the game then resolves the baseline's board, which is drawn, with corners
nobody has chosen. A new game has nothing to clean. A game that holds a
calibration has, and a case is no desktop: it asks the program under test's own cleaner for the cleanup
(`cleaned`), which removes what the window's cleanup removes, by the same function of the stitching library.

    new_discard     Play of a game the window has still to calibrate, as a desktop that embeds no window
                    writes it with Render off and nothing on: Program into the sink that discards. The
                    window's line asks the leveling and the crop (the baseline's two switches); each is asked
                    once and answered, the calibration is made in passes of its own with the baseline's mask of
                    a selected time, and Program plays
    new_preview     the same Play under the embedded windows with Render on and the DriveGPT database off: the
                    passes discard whatever the line's sinks are, so the prompts are asked as into the sink
                    that discards, and the launch's own graph is then a calibrated game's playback under the
                    preview
    new_stitched    Stitching Calibration mode of such a game under the embedded windows, with the two dialogs
                    switched off: the panorama's line with the group and the count; the alignment is made
                    in the launch's own graph, which is made again behind it, and the stitched picture plays.
                    The case is of a start behind the recording's beginning, and refuses another: from the
                    beginning, not paced, the application keeps the graph it calibrates in, which is another
                    launch (`kept_stitched`)
    restart         Restart Stage, which the window forces for a run in Stitching Calibration mode alone. A
                    game calibrated in that mode by a desktop that embeds no window, with Render off (the
                    panorama's line into the sink that discards, the leveling and the crop asked and
                    answered), is published pending under a new owner as the window's plan of a Restart
                    publishes it, cleaned for that owner, and calibrated again by the window's forced line:
                    under the window's owner, which a forced line that names its owner keeps. The leveling is
                    asked and answered as before, and the crop is then not asked: the game holds that
                    geometry as reviewed
    eight_bits      `new_discard` with the precision's box at eight bits. Both programs calibrate and play,
                    each at its own precision: the application at the eight bits the key names, which it says
                    with every graph it configures and by which the frame its rink mask keeps is of eight
                    bits; the launcher at ten bits whatever the key says, its kept frame of ten
    sensors         `new_discard` with the cameras synchronized by their motion sensors alone. Two recordings
                    whose sensors give no offset, as the cases' recording's give none, end the launch in the
                    stitching library's words, with a failed status, before anything of a calibration is made:
                    no prompt is asked, no pair is played, and the game stays pending under the window's
                    owner. Recordings whose sensors give one are calibrated and played, synchronized by them
    board_moved     `new_discard` of a game with the baseline's board, every control of the scoreboard moved:
                    the line names the board's scale, its two flips, its position, the display, a reading
                    layout, the rate, the generated graphic's two sides, and Keep timeline's word. The
                    calibration is made under its prompts; Program then asks for the board's corners at its
                    first picture, at the selector's page, behind the record of its restart, and the case
                    answers the page: the corners it saves are the game's, on the stitched output the game
                    then names
    new_named       `new_discard` with three things a control names once its operator has moved it: the
                    players' boxes drawn, a changed detector selection (the inference file's name and the path
                    of another backend's compiled detector), and which sweater is Home's. The application
                    calibrates and plays. The launcher's own Program runner draws no players' boxes: it
                    refuses the line before it calibrates, with the game as it was
    turned_stitched Stitching Calibration mode of a calibrated game with the Rotation control moved, under the
                    embedded windows: the window's line of that mode with the rotation's word and the owner the
                    window reserves for a Play that needs no calibration (a new one in the game's settings,
                    named by its word and its variable). The launch turns the saved output and calibrates
                    nothing: no prompt, no stage, the alignment as it was, the turned panorama under the
                    stitched channel, with the layout's variable, whose directory it leaves empty. What it
                    leaves of the game's rink mask, stitched still and scoreboard corners is each program's
                    own: the launcher leaves the three, the application drops them
    whole_play      THE WINDOW'S FIRST PLAY OF A NEW GAME, WHOLE, as the baseline's window writes it with no
                    export, but for where it starts: the cases' own start, a minute in, where the baseline's
                    Playback start is the recording's beginning (`whole_begin` starts there). The embedded
                    windows, Render on, the DriveGPT database on, both dialogs on, the
                    baseline's board. One launch: a managed run for the telemetry alone, under the finalizer;
                    the leveling and the crop asked and answered; the calibration complete under the window's
                    owner; the page behind the restart, answered; the pairs under the Program channel; the
                    run's receipt complete with the play tracker's database and nothing else, one run in it
                    with a sample for each pair. The line names Keep timeline's word, `false`, and no
                    timeline is kept. The launch carries the layout's variable, which it leaves empty, and
                    the failure analysis' binding, under which the application says its records
    whole_archive   the same with the Program archive on, of a game whose settings hold a reading layout, as
                    an account's default gives one: the board is read at the corners the page saves, so the
                    run has readings. It publishes the archive, a picture for each pair, the database under
                    the archive's number, and the readings' timeline where the program keeps one: the
                    application does, the launcher keeps none. (The baseline's own layout is the rink's, and
                    a game without a catalog has none: such a run reads no board, and the application writes
                    a timeline only for a run that has readings, so the baseline's Play with an export
                    publishes none.)
    whole_off       `whole_play` with Render off. The window embeds its previews whatever the Render box
                    says (the platform decides that, HStreamWindow::pipelineArguments), so the line keeps its
                    render sink and the previews' windows and differs in one word: it names no channel to
                    show (`--ui-preview-active=none`). It is not paced: the window writes `--render-realtime`
                    with Render on alone. No channel says a first picture; the page behind the calibration is
                    announced and answered all the same; the run plays to the window's stop and publishes
                    the database alone
    whole_off_archive  `whole_archive` with Render off: the render sink beside the Program archive, no
                    channel shown. The run publishes the archive, the database and what each program keeps
                    of a timeline
    whole_stop      the operator's Stop at the open page of `whole_archive`'s run, as the window stops a run
                    that has shown no picture yet: by an interrupt. Nothing is published and no corners are
                    saved; the calibration, complete by then, stays the window's owner's. The program plays
                    the pairs that were under way and ends in order; the run ends with the interrupt's
                    status, its own manifest says failed, the game's record of it stays as the admission
                    wrote it, its working directory stands, and the game is not claimed (PAGE_STOP). Then the
                    window's same Play again, which is its Play of a calibrated game: an owner reserved anew,
                    nothing of a calibration asked, the page again, answered, and the run publishes
    view_board      the window's Play behind a saved view edit, of a game with the baseline's board: a request
                    to frame the saved alignment again, which the desktop's own Save staged (the view edit's
                    cases have the account: AmdViewEditCases.py; HSTREAM_AMD_TEST_STAGED names the staged
                    states), played by the window's line of that Play as the baseline's window writes it:
                    under the embedded windows with the DriveGPT database on, a managed run for the telemetry
                    alone, with no prompt's variable, the layout's variable and the binding, from the Playback
                    start the staged game saves (the recording's beginning, where the desktop's Save wrote the
                    baseline's). The view is framed again in a pass of its own, the mask made in the next, the
                    alignment kept; Program then asks for the board's corners at the page, behind the restart,
                    and the corners the case saves are the game's, on the output of the view framed again; the
                    run publishes the database alone
    view_corners    `view_board` on a game whose file holds four real corners of its board beside the request,
                    as the desktop's Save leaves them where the framing is Auto crop: the ones a page saved on
                    the output the launch replaces, which the case writes into the staged game. The pass that
                    frames the view retires them, so the graph that plays is handed none: the page comes, the
                    game's file holds no corners when it is announced, no pair stands ahead of it, and the
                    corners behind it are the ones chosen at the page, on the new output
    view_auto       the same on the state the desktop's own Save leaves under Auto crop: a request staged with
                    Auto crop switched on (the plan `auto_width`) on a base whose file holds four real corners,
                    which that Save keeps beside the request. Nothing is written into the staged game
    whole_begin     `whole_play` from the recording's beginning, which is where the baseline's window starts a
                    game, with the application's page left open for a minute and a half before it is answered:
                    the calibration is made in passes there too, no pair comes while the page stands, and the
                    run then plays and publishes the database alone

Four cases play the window's lines FROM THE RECORDING'S BEGINNING, whatever start the cases are given, as the
window writes them with its Playback start as shipped: there, not paced, the application makes the calibration
in the graph the line asks for and goes on playing in that graph, with the launch's preview on it, where the
launcher calibrates in passes and plays. Both dialogs are on, as shipped, and each is answered while the
preview's channel stands selected with no picture yet: its first picture comes behind the last prompt.

    kept_stitched   Stitching Calibration mode of a game the window has still to calibrate, under the embedded
                    windows: the window's own launch of a new game as shipped. The leveling and the crop are
                    asked and answered; the process is paused while the solve runs and again while the
                    panorama plays, each time as the desktop pauses it: the command, the acknowledgment, the
                    process stopped for a while, and the resume. With the scoreboard layout's variable, which
                    the window gives every launch, the application asks its pipeline to wait before it
                    acknowledges. Where a pause sent during a solve lands is each program's own (`place`):
                    the application prepares it at once, in the graph that still calibrates; the launcher
                    reads no command while it calibrates and prepares it behind the calibration. The
                    application's solve goes on behind that acknowledgment whenever the process is not
                    stopped, so a prompt of its is answered wherever it is asked, ahead of the pause's resume
                    or behind it. Each pause keeps a description alone for the layout's editor, which says in
                    the program's own words why there is no picture (`stitched`): no frame yet, or no corners,
                    which a game has none of behind a calibration that made its output. No pair is said while
                    the process is paused. The window's `q` then ends the launch
    kept_restart    the same mode without a pause, and Restart Stage there: the game is published pending under
                    a new owner as the window's plan of a Restart publishes it, cleaned for that owner, and
                    calibrated again by the window's forced line under the stitched monitor. The leveling is
                    asked again and the crop is not: the game holds that geometry as reviewed
    kept_program    Play of such a game whose rink mask is of the first frame, a choice the window saves in
                    the game's settings, under the embedded windows with Render on, the DriveGPT database off
                    and the ice mask's review on: the window's Program line. A mask of the first frame is made
                    in the graph the line asks for, so the application keeps that graph with Program's preview
                    on it. The leveling, the crop and the ice mask's review are asked and answered, and the
                    launch is paused as `kept_stitched` is; what each pause keeps is the program's own
                    (`program`)
    kept_restart_corners
                    Restart Stage in Stitching Calibration mode of a game whose scoreboard's corners were
                    chosen, its playback paused once: what a desktop's operator does there of a game that has
                    played. The game is the window's Play of a new game with the baseline's board, into the
                    sink that discards, whose corners are chosen at that launch's page. The
                    window takes them out again before its forced line is launched: its planner and the
                    window itself write them null where they publish the Restart's plan, and the cleanup
                    writes them null a third time, with the output's name. A case is no desktop and leaves the
                    first two to the third: it stages the plan with the corners in the file and holds that
                    the cleaner's line leaves none, under any of the six places a launch reads them from. The
                    forced line under the stitched monitor then resolves no corners and is not refused; the
                    leveling is asked and answered; the pause in its playback keeps a description alone, the
                    stitcher's own sentence for an output without corners, and no picture; and the game
                    holds no corners afterwards. A forced line that is typed with no owner over such a game
                    is another launch, which no desktop sends: the configurator cleans for it itself, and
                    the start-up refuses it under a preview on a kept graph (the start-up's rows hold that)

A launch has no limit of time, as the window's has none: a case stops it with the window's own `q` once its
pairs have come. The window's variable of its own process names the launch's parent, as either program
requires: the case's process, or a managed run's supervisor. What both programs are held to alike is written
once; where the answer is one program's own, the case names what each says (ANSWERS).

What a case's launch leaves out of the window's, and what it has that the window's has not: the desktop's
claim of the game, since no case is a desktop; the failure analysis' binding, which the window makes for every
launch and a case gives only where it plays the window's line whole (the `whole_` cases, the Play again of
`whole_stop` among them) or the window's Play behind a saved view edit; and an output root of the case's own
(HM_OUTPUT_WORK_DIR), which every launch of a case is given and the window gives a managed run alone. The
directory the scoreboard layout's variable names, which the window gives every launch and every launch of a
case has, is one of the case's own, and every launch that is not paused has to leave it empty: a paused run
alone keeps something there, and the cases that pause theirs (`kept_stitched`, `kept_program`) hold what.

A MANAGED RUN OF A CASE STANDS UNDER THE FINALIZER, AND A DESKTOP'S DOES NOT. The window makes the run itself:
it creates the run and its manifest below its output root (hm::publication::CreateRun and BeginRun, with
whether the run records and whether it is one for the telemetry alone), gives its runner the output root, the
run's number, the manifest and a runtime cache (HM_OUTPUT_WORK_DIR, HSTREAM_ARCHIVE_RUN_ID,
HSTREAM_JOB_MANIFEST, HSTREAM_RUNTIME_CACHE_DIR), supervises the runner under its process guard, and publishes
the run in its own process when the runner has ended well. A case's finalizer does each of those in the
window's place, with the same library (hm::publication::RunJob): it makes the run and the manifest
(`--telemetry-only` where the window's run is one), gives the program the manifest, the run's number and a
runtime cache, keeps what the program prints in the run's log, and publishes. So the program is given what the
window gives it, by another supervisor. What differs for the program: its parent is the finalizer and not the
window's guard (the window's variable names that parent either way); it is started in a process group of its
own with its output in the run's log, where the window reads its runner's output itself; the output root's
variable is not the finalizer's to give, and is the case's own, which every launch of a case is given (the
finalizer's `--work-root` names the same directory); and an interrupt reaches it through the finalizer, which
hands the signal to the program's group, where the window signals its guard. What differs behind the program:
a run whose program did not end well, or that the finalizer was interrupted in, is marked failed by the
finalizer, in the run's own manifest, the game's record of the run stays as the admission wrote it, and the
working directory stands. The window decides that itself: it publishes a run it stopped only where its
operator chose the partial outputs at the Stop, the runner ended with status 0 and the run's manifest says the
pipeline completed (HStreamWindow::stopPipeline, hm::publication::PipelineCompleted), and of any other run
that did not complete it publishes nothing and keeps the working files and the manifest
(HStreamWindow::finishPipelinePublication). A case holds what the finalizer leaves, and the window's own end
of a stopped run is no case's.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for the recording the cases' games are made of,
HSTREAM_AMD_TEST_START_SECONDS, and PyYAML. Every preview draws into no window, and the default sound device
of a launch is one that plays nothing. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is
kept there.

amd_window_calibration_case_test plays every case against a stand-in program
(AmdWindowCalibrationStandIn.py): no GPU.
"""

import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import traceback
import urllib.error
import urllib.request
import uuid

import yaml

import AmdCalibrationCases as calibration
import AmdProgramLifecycleTest as harness
import AmdPromptCases as prompts
from AmdPromptCases import CROP, CROPPED, LEVEL, LEVELED, Operator, STROKE


def module(name, directory=""):
    """A file beside this one, loaded once."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).parent / directory / (name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}

# The window's words (amd_sides/WindowLine.py), and the reader of a launch that can be told to stop
# (AmdPauseCommandCases.py).
window = module("WindowLine", "amd_sides")


def launches():
    return module("AmdPauseCommandCases")


CASES = ["new_discard", "new_preview", "new_stitched", "restart", "eight_bits", "sensors", "board_moved", "new_named",
         "turned_stitched", "whole_play", "whole_archive", "whole_stop", "view_board", "whole_off",
         "whole_off_archive", "view_corners", "view_auto", "whole_begin", "kept_stitched", "kept_restart",
         "kept_program", "kept_restart_corners"]
# How long the application's page stands before its operator answers it in `whole_begin`, in seconds: a minute
# and a half, as the scoreboard's cases hold a page behind a calibration (AmdScoreboardCases.py, PACE): past the
# sixty seconds the application's watch gives a timed run that says no progress, and past the thirty seconds a
# launch gives an operation of its own. A stand-in's test gives its own.
PAGE_STANDS = 90.0
# The variable that names the directory of the saved requests the desktop staged, each as PLAN/_hockeymon
# (AmdViewEditCases.py has the account), and the plan `view_board` plays: the width limit brought down.
STAGED, STAGED_PLAN = "HSTREAM_AMD_TEST_STAGED", "width"
# The plan `view_auto` plays: Auto crop switched on with the width brought down, staged by the desktop's Save on
# a base whose file holds four real corners of its board; that Save keeps them beside the request.
STAGED_AUTO = "auto_width"
# The stages of a view framed again, by the names the stitcher's records give them, and of the rink mask.
REFRAME, MASK_STAGE = {"projection", "canvas"}, "rink-mask"

# How many pairs a launch has reported, after its preview's first picture where it shows one, when it is told
# to stop.
STOPPED_AFTER = 30
# What the play tracker's database says of a complete run its operator stopped: that the stream ended, or that
# the run was stopped on purpose. A case says which it found.
STOPPED = ("end-of-stream", "intentional-stop")

# What each program says where the answer is one program's own.
#   precision, kept
#               the window's line of a game it has still to calibrate with the precision's box at eight bits:
#               the record of the stitch's precision the launch says (HSTREAM_HIGH_BIT_DEPTH), and the format
#               of the frame the game's rink mask then keeps. The application stitches at the eight bits the
#               key names: it says so with every graph it configures, and keeps an `rgba8` frame. The launcher
#               stitches at ten bits whatever the key says: it says no such record on this line (None), or
#               ten bits forced, and keeps a `half4-bits` frame
#   sensors_status, sensors_record
#               the status a launch ends with whose cameras' sensors give no offset, the method being the
#               sensors alone: the stitching library's refusal, as each program's own end; and whether the
#               program says the refusal as a calibration that failed, in a record of its own. The launcher
#               has reserved its calibration when it synchronizes the cameras, and says so; the application
#               synchronizes in its configurator, before a calibration begins, and says the sentence alone
PRECISION = "HSTREAM_HIGH_BIT_DEPTH "
FORCED_ON = r"mode=forced-on enabled=1 "
FORCED_OFF = r"mode=forced-off enabled=0 sources=0 unknown=0 minimum-source-bit-depth=0"
# The two formats a rink mask's frame is kept in.
TEN_BITS, EIGHT_BITS = "half4-bits", "rgba8"
#   named       the window's line of a game still to calibrate with the players' boxes drawn, a changed
#               detector selection and Home's sweater named: the application `plays`; the launcher's own
#               Program runner draws no players' boxes and `refuses` the launch before it calibrates, with a
#               status and words, the game as it was
#   turn_keeps  whether a launch that only turns the saved output leaves the game its rink mask, its stitched
#               still and the corners of its scoreboard: the launcher's stitched playback leaves the three;
#               the application's configurator drops them once the game is claimed, as on NVIDIA
#   timeline    whether a managed run that reads a board and writes an archive publishes the readings'
#               timeline: the application keeps one; the launcher keeps none
#   binding     whether a launch says the shared configurator's records under the failure analysis' binding:
#               the application does; the launcher reads no such variable
#   paused      a launch from the recording's beginning, paused while its solve runs and again while it plays,
#               with the scoreboard layout's variable. `place`: where the pause sent during the solve is
#               prepared. The application reads its commands while its graph calibrates and prepares the
#               pause at once, ahead of the calibration's end; the launcher reads none while it calibrates
#               and prepares it behind the calibration's completion, ahead of its restart's record and of the
#               first pair. `stitched` and `program`: the words of the description each pause keeps, the one
#               during the solve and the one in the playback, on the panorama's line and on Program's. On
#               the panorama's line the picture is the stitcher's by both programs, whose panorama is the
#               shared graph's: it has no frame before a first picture, and no corners for its output
#               behind one. On Program's line the application's picture is its cropper's, which has no frame
#               while the graph calibrates and no corners in the playback, in a sentence of its own; the
#               launcher's is its own runner's, which finds no corners for the recording wherever it is asked
NO_FRAME = "Waiting for a current scoreboard frame."
NO_CORNERS = "Select the scoreboard corners for this recording."
OF_THE_OUTPUT = "Select the scoreboard corners for the current stitched output."
ANSWERS = {
    "launcher": dict(precision=None, kept=TEN_BITS, sensors_status=1, sensors_record=True,
                     named=("refuses", 1, "AMD Program does not yet support diagnostic drawing: "
                                          "pipeline.hmplaycropper.plot-player-tracking"),
                     turn_keeps=True, timeline=False, binding=False,
                     paused=dict(place="behind", stitched=(NO_FRAME, OF_THE_OUTPUT), program=(NO_CORNERS, NO_CORNERS))),
    "one": dict(precision=FORCED_OFF, kept=EIGHT_BITS, sensors_status=9, sensors_record=False,
                named=("plays",), turn_keeps=False, timeline=True, binding=True,
                paused=dict(place="at once", stitched=(NO_FRAME, OF_THE_OUTPUT),
                            program=(NO_FRAME, "Select the four scoreboard corners first."))),
}
# What the operator's Stop at the open page of a managed run leaves, by an interrupt, as the window stops a run
# that has shown no picture; both programs answer alike. The status the run ends with, which is the
# finalizer's for a run it was interrupted in, whatever its program ended with; what the game's record of the
# run says (`receipt`: the finalizer writes it when it admits the run, and only a publication replaces it)
# and what the run's own manifest says, in its working directory (`run`); whether that directory stands;
# whether the game stays claimed; and whether the program plays pairs behind the stop (`plays`). Either
# program ends a run that is interrupted at its page as it ends one at its recording's end: the page closes
# with nothing saved, the pairs that were under way are played with no board, its channel shows its first
# picture, and its last record counts them.
PAGE_STOP = dict(code=128 + signal.SIGINT, receipt="admitted", run="failed", working=True, claimed=False, plays=True)
# The stitching library's sentence for two recordings whose sensors give no offset (ImuSynchronization.cpp).
NO_OFFSET = "IMU correlation is weak or constant; use audio or record shared rig movement"

# The kept records of the window's launches (amd_cases/window_records/NAME.yaml), and the record whose game a
# line of each kind is staged from: Program's, and the panorama's (Stitching Calibration mode).
RECORDS = Path(__file__).parent / "amd_cases" / "window_records"
PROGRAMS_RECORD, PANORAMAS_RECORD = "program_archive", "stitched_archive"
# What a cleanup for a calibration that is made again from its input removes, as far as a case looks: the
# project, the maps with their seam and their record, and the identity of the maps.
CLEANED = ["hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png", "stitching_canvas_provenance",
           "stitching_generation_id"]

# The settings of a game whose operator switched the scoreboard off in the window: no board is drawn or read,
# and no timeline is kept. A line of such a game names none of the scoreboard's settings, and a launch of it
# asks for no corners.
NO_BOARD = dict(rink=dict(scoreboard=dict(display="none", readings=dict(layout=None, record=False))))
# The two dialogs of a calibration, switched off in the window.
NO_DIALOGS = dict(hstream_ui=dict(show_crop_dialog=False, show_leveling_dialog=False))
# The baseline's board, which is a new game's: drawn, read by the rink's own layout, which a game without a
# catalog has none of, a timeline kept, and corners nobody has chosen. What a case gives over it (`staged`).
BASELINES_BOARD = {}
# A reading layout saved in the game's settings, as an account's default gives one: a bundled layout, by its
# name. With it the board is read at the corners its operator chooses, whatever stands there.
READING_LAYOUT = "vallco"
READS_A_BOARD = dict(rink=dict(scoreboard=dict(readings=dict(layout=READING_LAYOUT))))
# The corners the page's operator chooses, on a canvas that is 2048 wide.
CORNERS = [[100, 20], [300, 20], [300, 120], [100, 120]]
# Corners a game's file holds of the stitched output a view edit replaces: other ones.
REPLACED_CORNERS = [[400, 40], [600, 40], [600, 140], [400, 140]]
# The line that announces the scoreboard selector's page, the record of the corners a selection saved, and the
# record of a playback that started again behind its calibration.
PAGE = harness.SCOREBOARD_SELECTOR.search
COMMITTED = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete"
# The two records the shared configurator says under the failure analysis' binding.
SCOPE, CONTEXT = "HSTREAM_FAILURE_SCOPE ", "HSTREAM_FAILURE_CONTEXT "
# The angle the Rotation control is moved to: a whole number of degrees, which is what the control holds.
TURNED = 2
# No proxy stands between a case and a page of its own launch.
DIRECT = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def ask(found, path, points=None):
    """One request of the selector's page, as the desktop's dialog makes them. `found` is the match of the line
    that announced the page; corners are posted, as the page's Save posts them. Returns the answer's status and
    body; a page that has closed refuses the connection, which is status 0."""
    origin, token = found.group(1), found.group(2)
    body = json.dumps({"points": points}).encode() if points is not None else None
    request = urllib.request.Request(origin + path + "?token=" + token, data=body,
                                     method="POST" if body is not None else "GET")
    if body is not None:
        request.add_header("Origin", origin)
        request.add_header("Content-Type", "application/json")
    try:
        with DIRECT.open(request, timeout=30) as answer:
            return answer.status, answer.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except (urllib.error.URLError, OSError):
        return 0, b""


def merged(under, over):
    """A document with another's values over it, map by map."""
    result = dict(under)
    for key, value in over.items():
        result[key] = merged(result[key], value) if isinstance(value, dict) and isinstance(result.get(key), dict) \
            else value
    return result


def told(node, names):
    """A record's settings with the names in braces given: every text of them, a key's or a value's."""
    if isinstance(node, dict):
        return {told(key, names): told(value, names) for key, value in node.items()}
    if isinstance(node, list):
        return [told(value, names) for value in node]
    return names.get(node, node) if isinstance(node, str) else node


def window_time(seconds):
    """A start as the window writes one: hours, minutes and seconds, with thousandths where there are any."""
    thousandths = round(float(seconds) * 1000)
    whole, rest_ms = divmod(thousandths, 1000)
    text = "%02d:%02d:%02d" % (whole // 3600, whole // 60 % 60, whole % 60)
    return text + (".%03d" % rest_ms if rest_ms else "")


class Line:
    """A case's game as the window stages it for a calibration, and the window's lines on it."""

    def __init__(self, context, name):
        self.context, self.name = context, name
        self.case = prompts.Case(context, name)
        # The window names the structural file of its configuration root, a directory that holds the whole
        # configuration, and names that root to its runner.
        self.structural = Path(os.path.realpath(context.structural()))
        assert self.structural.is_file(), (name, "the cases need the structural file", str(self.structural))
        self.baseline = yaml.safe_load((self.structural.parent / "baseline.yaml").read_text())
        self.points = int(self.baseline["stitching"]["control_point_limit"])
        self.count = int(self.baseline["stitching"]["calibration_frame_count"])
        # Where the line starts, in seconds: the window's Playback start, which a game a case stages saves as the
        # cases' start. A case of a game the desktop itself saved takes that game's own.
        self.start = context.start
        # The directory the layout's variable names: the window's is one of its own, and so is the case's.
        self.layout_frames = context.directory / ("%s-%s-layout-frames" % (name, context.role))
        # Whether a launch is given the layout's variable, which the window gives every launch; and the failure
        # analysis' binding, where the case has one: the window makes one for every launch.
        self.layout_variable, self.binding = True, None
        # The output root every launch of a case is given (HM_OUTPUT_WORK_DIR), below which a managed run has
        # its working directory.
        self.output = self.case.root / "output"
        # What the last launch was: its run, its lines, who stood beside it, and its managed run's name.
        self.run = self.log = self.watch = self.managed_run = None

    def staged(self, stage="input", more=None, record=PROGRAMS_RECORD, restart=False, board=None):
        """The game as the window leaves it for the launch of a calibration it planned: the settings of the
        kept record `record` with the first recording of each camera, the playback's start, and what `more`
        adds (a switch the operator moved); the scoreboard switched off; the calibration pending from `stage`
        under a new owner, with the two numbers the window holds it to. A game that was calibrated before keeps
        what that calibration left in its settings, and is published pending again. With `restart` it is the
        game as the window's plan of a Restart publishes it, before the window cleans: a forced plan lets go of
        an edited match set and of the matches kept for inspection, and the calibration's files are still
        there, so the cleanup is not marked done (`cleaned` is what the window does next). With `board` the
        scoreboard is not switched off: what the record's operator switched is taken out, so the game resolves
        the baseline's board with corners nobody has chosen, and `board` is given over that. Returns the
        owner."""
        case = self.case
        owner = str(uuid.uuid4())
        saved = case.saved() if case.config.is_file() else {}
        if ((saved.get("hstream_ui") or {}).get("stitching_calibration") or {}).get("status") != "complete":
            first = {side: case.context.cameras[side][0] for side in ("left", "right")}
            kept = yaml.safe_load((RECORDS / (record + ".yaml")).read_text())
            saved = told(kept["settings"], {"{OWNER}": owner, "{LEFT 1}": first["left"], "{RIGHT 1}": first["right"]})
            start = float(self.start)
            saved.setdefault("playback", {})["start_seconds"] = int(start) if start == int(start) else start
        if board is None:
            saved = merged(saved, NO_BOARD)
        else:
            saved.setdefault("rink", {})["scoreboard"] = dict(perspective_polygon=None)
            saved = merged(saved, board)
        saved = merged(saved, more or {})
        saved.setdefault("stitching", {})["calibration_frame_count"] = self.count
        state = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
        state.update(status="pending", rink_mask_status="pending", stale_from=stage,
                     artifacts_invalidated=not restart, invalidation_id=owner, control_points=self.points,
                     frame_count=self.count)
        if restart:
            saved["stitching"].pop("manual_control_points", None)
            state.pop("match_snapshot", None)
        case.state.mkdir(parents=True, exist_ok=True)
        case.config.write_text(yaml.safe_dump(saved, sort_keys=False))
        return owner

    def cleaned(self, owner, play):
        """The cleanup the window runs, in its own process, for the owner it has just published the game
        pending under, and the mark it sets once that cleanup is complete. A case is no desktop: the program
        under test cleans, by its cleaner's line for an owner, under the variables the window gives the launch
        that follows (`play`). Held: the cleaner ends well, the calibration's files are gone, and the game is
        still pending under the owner with its cleanup not marked; the case then marks it, as the window
        does."""
        case, context = self.case, self.context
        what = "the cleanup for the owner of the Restart"
        words = [context.cli, "-g", case.game.name, "--clean", "--clean-expected-invalidation-id=" + owner,
                 "-c", str(self.structural)]
        began = time.time()
        run = launches().play(words, self.environment(play), [], context.patience)
        read = calibration.Run(run.code, [text for _, text in run.log], run.left)
        case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
        case.keep(read)
        nothing_kept(self, what)
        case.ended_well(read, what)
        left = [name for name in CLEANED if (case.state / name).exists()]
        assert not left, (self.name, what, "the cleanup left files of the calibration", left)
        state = case.state_saved()
        assert state and state["status"] == "pending" and state["invalidation_id"] == owner, (
            self.name, what, "the game is no longer pending under the window's owner", state)
        assert state.get("artifacts_invalidated") is False, (
            self.name, what, "the cleaner marked the cleanup itself", state)
        case.mark(artifacts_invalidated="true")

    def settings(self):
        """What the game resolves, by which an untouched control of the window is filled."""
        return merged(self.baseline, self.case.saved() if self.case.config.is_file() else {})

    def play(self, owner, stage="input", **switched):
        """A state of the window for this game's calibration: its paths, its start, the owner the window
        holds, and what the case switches. The two dialogs are as the game's settings have them."""
        settings = self.settings()
        ui = settings.get("hstream_ui") or {}
        switched.setdefault("crop_dialog", bool(ui.get("show_crop_dialog", True)))
        switched.setdefault("leveling_dialog", bool(ui.get("show_leveling_dialog", True)))
        # Where the DriveGPT database is written: the output root's directory of the game.
        switched.setdefault("telemetry_directory", self.output / self.case.game.name)
        return window.Play(self.case.game.name, str(self.structural), start=window_time(self.start),
                           pending=stage, owner=owner, control_points=self.points, frame_count=self.count,
                           **switched)

    def reserved(self):
        """The owner the window reserves for a Play that needs no calibration, before it starts the process: a
        new one, written into the saved calibration's state, which the line then names by its word and its
        variable. Returns it."""
        owner = str(uuid.uuid4())
        self.case.mark(invalidation_id=owner)
        assert self.case.owner() == owner, (self.name, "the owner the window reserves", self.case.state_saved())
        return owner

    def words(self, play):
        return [self.context.cli, *window.words(play, self.settings())]

    def managed(self, play, words):
        """The line as the managed run the window makes of it where an archive, or the database, is asked for:
        the finalizer makes a run below the output root, as the window does, and runs the line under the run's
        manifest. The window's last word stands behind the line: the database's directory again, the run's own.
        The window's variable names its runner's parent, and either program refuses a launch whose parent is
        another process; a managed run's runner is its supervisor's child, here the finalizer's, which a shell
        becomes once it has named its own process in the variable. Returns the command and the run's name."""
        case, finalizer = self.case, self.context.finalizer
        command, run = case.managed(words, telemetry=not play.archives)
        command += window.started_words(play, self.output / case.game.name / "runs" / run)
        at = command.index(finalizer)
        command[at:at] = ["/bin/sh", "-c", 'HSTREAM_UI_PARENT_PID=$$ exec "$@"', "supervised"]
        return command, run

    def environment(self, play):
        """The window's environment for the launch, with a runtime cache of the case's own, a directory of the
        case's own for the scoreboard layout's picture, a preview that draws into no window and a default
        sound device that plays nothing."""
        case, context = self.case, self.context
        cache = context.directory / (self.name + "-" + context.role + "-runtime")
        # The window's is a temporary directory of its user's own, with no bit for anybody else.
        self.layout_frames.mkdir(mode=0o700, exist_ok=True)
        env = window.environment(play, case.root, self.structural.parent, os.getpid(), runtime_cache=cache,
                                 layout_frames=self.layout_frames if self.layout_variable else None,
                                 binding=self.binding)
        if window.RUNTIME_CACHE in env:
            cache.mkdir(exist_ok=True)
        devices = context.directory / (self.name + "-" + context.role + "-asound.conf")
        devices.write_text("pcm.null { type null }\n"
                           "pcm.!default { type linear slave { pcm null format S16_LE } }\n")
        env.update(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices))
        env = case.environment(env)
        if not self.layout_variable:
            # Whatever the caller's own environment holds.
            env.pop(window.LAYOUT_FRAMES, None)
        return env


def nothing_kept(line, what):
    """The directory the layout's variable names holds nothing behind a launch: a paused run alone keeps
    something for the layout's editor there, and a case that pauses its launch takes what each pause kept away
    itself."""
    kept = sorted(path.name for path in line.layout_frames.iterdir())
    assert not kept, (line.name, what, "a launch that was never paused kept a picture for the layout", kept)


def shown_channel(play):
    """The channel the launch shows first, or nothing where it shows none."""
    if not (play.embedded and play.render):
        return None
    return play.active or ("stitched" if play.calibration_mode else "program")


class Watch:
    """Who stands beside a launch of the window's line: the operator who answers its prompts, the operator of
    the scoreboard's page, where the launch opens one (`page`: what is done at the page, a function of the
    process and of the line that announced it), and the hand that tells it to stop, with the window's `q`, once
    its playback's pairs have come."""

    def __init__(self, line, play, script, page=None):
        self.operator = Operator(line.case, script)
        channel = shown_channel(play)
        # The channel's first picture, under whichever request the program answers its launch's own selection.
        self.ready = "HSTREAM_PREVIEW channel=%s status=ready " % channel if channel else None
        self.shown = not channel
        self.pairs, self.stopped, self.found = 0, False, None
        self.page, self.announced, self.pages = page, None, 0

    def sees(self, text):
        if self.operator.sees(text):
            self.found = "prompt"
            return True
        announced = PAGE(text)
        if announced:
            self.found, self.announced = "page", announced
            return True
        if self.ready and text.startswith(self.ready):
            self.shown = True
        if text.startswith("HSTREAM_AMD_FRAME ") and self.shown:
            self.pairs += 1
        if not self.stopped and self.pairs >= STOPPED_AFTER:
            self.stopped, self.found = True, "stop"
            return True
        return False

    def acts(self, process, _found):
        if self.found == "prompt":
            self.operator.acts(process)
            return None
        if self.found == "page":
            self.pages += 1
            # The first page is answered, by whoever the case has for it. A page nobody answers stands until the
            # launch's patience ends, and a second announcement is counted and left: the case fails on either.
            return self.page(process, self.announced) if self.page and self.pages == 1 else None
        return "q"

    def steps(self):
        return [(self.sees, self.acts)] * 20


def inside_the_canvas(case):
    """Four corners inside the canvas the game's maps record: a rectangle of its middle. The selector's page
    refuses a corner outside the picture it shows."""
    made = case.record()
    width, height = int(made["canvas-width"]), int(made["canvas-height"])
    left, right, top, bottom = width // 4, width // 2, height // 4, 3 * height // 4
    return [[left, top], [right, top], [right, bottom], [left, bottom]]


def answers_page(line, chosen, seen=None, stands=0):
    """The page's operator: looks at the page's draft, and saves the corners `chosen`, or, where `chosen` is a
    function, the corners it gives of the case when the page is announced. Where `seen` is given, what the
    game's file holds for the board's corners when the page is announced is kept there first, and the corners
    the operator saves. With `stands`, the operator leaves the page open for that many seconds before the
    answer, watching the launch: a launch that ends meanwhile is seen when it ends."""
    def act(process, found):
        points = chosen(line.case) if callable(chosen) else chosen
        if seen is not None:
            seen["corners"] = harness.scoreboard_corners(line.case.config)
            seen["chosen"] = points
        code, body = ask(found, "/initial")
        assert code == 200, (line.name, "the page's draft", code, body[:200])
        if stands:
            try:
                status = process.wait(timeout=stands)
            except subprocess.TimeoutExpired:
                status = None
            assert status is None, (line.name, "the launch ended while its page stood open", status)
        code, body = ask(found, "/save", points=points)
        assert code == 200, (line.name, "the page's answer", code, body[:200], points)
        return None
    return act


def stops_at_page(line):
    """The page's operator who changes their mind: looks at the page's draft, and stops the run as the window
    stops one that has shown no picture yet, by an interrupt."""
    def act(process, found):
        code, body = ask(found, "/initial")
        assert code == 200, (line.name, "the page's draft", code, body[:200])
        process.send_signal(signal.SIGINT)
        return None
    return act


def launched(line, play, script=None, page=None, managed=False):
    """One launch of the window's line for `play`, its prompts answered by `script` and its scoreboard's page
    by `page`, stopped by the window's `q`; `managed`, under the finalizer, as the managed run the window makes
    of a Play with an archive or the database on. Returns the launch as the calibration's cases read one, its
    lines with the time each was read at, and the operator."""
    case, context = line.case, line.context
    watch = Watch(line, play, script or {}, page)
    words, line.managed_run = line.words(play), None
    if managed:
        assert play.managed(), (line.name, "the window makes a managed run of a Play with an archive or the database")
        words, line.managed_run = line.managed(play, words)
    began = time.time()
    run = launches().play(words, line.environment(play), watch.steps(), context.patience)
    read = calibration.Run(run.code, [text for _, text in run.log], run.left)
    # Where the cases keep a launch's output, the prompts' case keeps it a second time with each line behind
    # the time it was read at: the times of this launch's lines.
    case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
    case.keep(read)
    nothing_kept(line, "a launch of the window's line")
    assert not watch.operator.problems, (line.name, "what the operator found", watch.operator.problems,
                                         calibration.text_of(read)[-3000:])
    # What the launch said, line by line, for a case that reads more of it than the checks every case shares.
    line.said = [text.strip() for _, text in run.log]
    line.run, line.log, line.watch = read, run.log, watch
    return read, run.log, watch.operator


def played(line, play, run, log, what):
    """What a launch of the window's line that calibrated and then played is held to, by either program: it was
    not refused, it was told to stop and ended well with no failed record, the records of a calibration's end
    and of the playback that follows are the program's own, no pair comes before the calibration is complete,
    the pairs are counted from the first with none left out, the first lies at the start, the channel it shows
    said its first picture once, and the calibration is saved as complete. Returns the pairs."""
    case, context, name = line.case, line.context, line.name
    text = calibration.text_of(run)
    tail = text[-3000:]
    assert "does not yet support" not in text, (name, what, "the line was refused", tail)
    case.ended_well(run, what)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, what, "an error", tail)
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    assert records == context.answers["restart"], (name, what, "the restart's records", records)
    # A graph that prepares the calibration says no pair: the first one is the playback's.
    first = text.find("HSTREAM_AMD_FRAME ")
    complete = text.index("HSTREAM_CALIBRATION stage=calibration status=complete")
    assert first > complete, (name, what, "a pair was reported before the calibration was complete")
    frames = paired(line, play, run, log, what)
    state = case.state_saved()
    assert state and state["status"] == "complete", (name, what, "the saved state", state)
    return frames


def paired(line, play, run, log, what, least=STOPPED_AFTER):
    """The pairs of a launch of the window's line that was told to stop, by either program: at least `least`,
    counted from the first with none left out, the first at the start, as many as the last record counts; and
    the channel the launch shows said its first picture once, and none failed. Returns the pairs."""
    context, name = line.context, line.name
    text = calibration.text_of(run)
    tail = text[-3000:]
    lines = [entry.strip() for _, entry in log]
    pairs = [dict(word.split("=", 1) for word in entry.split()[1:]) for entry in lines
             if entry.startswith("HSTREAM_AMD_FRAME ")]
    frames = [(int(pair["sequence"]), int(pair["time-ns"])) for pair in pairs]
    assert len(frames) >= least and [sequence for sequence, _ in frames] == list(range(len(frames))), (
        name, what, "the pairs", frames[:5], len(frames), tail)
    start_ns = int(float(line.start) * 10**9)
    assert 0 <= frames[0][1] - start_ns < 10**9 // 20, (name, what, "the first pair", frames[0], line.start)
    channel = shown_channel(play)
    ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert ready == ([channel] if channel else []), (name, what, "the preview's first picture", ready, channel)
    assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (name, what, "a channel failed")
    last = [entry for entry in lines if entry.startswith("HSTREAM_AMD_COMPLETE ")]
    counted = "HSTREAM_AMD_COMPLETE frames=%d " % len(frames)
    assert len(last) <= 1 and all(entry.startswith(counted) for entry in last), (
        name, what, "the last record", last, len(frames))
    return len(frames)


def calibrated_under(line, play, owner, script, what, mask=True, asked=("leveling", "crop"), page=None,
                     managed=False):
    """One launch of the window's line that makes the alignment under the window's owner, its prompts
    answered as `script` says, and plays. `asked` are the prompts the launch asks of those the script has an
    answer for: the crop is not asked again for a geometry the game holds as reviewed. The calibration is
    saved under the window's owner, by a forced line too: the window's forced line names its owner. `page` and
    `managed` are the launch's (`launched`). Returns what it found."""
    case = line.case
    run, log, operator = launched(line, play, script, page, managed)
    frames = played(line, play, run, log, what)
    leveling = bool(script.get("leveling"))
    case.solved_under(run, what, leveling=leveling, mask=mask)
    replies = [(prompt, script[prompt][0]) for prompt in asked if script.get(prompt)]
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    if script:
        case.leveled(what, angles=LEVELED if leveling else None, crop=CROPPED if script.get("crop") else None)
    assert case.owner() == owner, (case.name, what, "the window's owner was replaced", owner, case.owner())
    record = case.record()
    accepted = record.get("calibration-frame-diagnostics", "").partition("accepted=")[2]
    assert len(accepted.split(",")) == line.count, (case.name, what, "the solve's pairs", record, line.count)
    if mask:
        frame = case.saved()["rink"]["mask_frame"]
        assert frame["selection"] == "-00:00:01", (case.name, what, "the mask's frame", frame)
    return dict(frames=frames, prompts=operator.prompts(), owner=owner)


BOTH = dict(leveling=[LEVEL], crop=[CROP])


def new_discard(line):
    owner = line.staged()
    play = line.play(owner, embedded=False, render=False, drivegpt=False)
    return calibrated_under(line, play, owner, BOTH, "the window's Play of a game still to calibrate")


def new_preview(line):
    owner = line.staged()
    play = line.play(owner, drivegpt=False)
    return calibrated_under(line, play, owner, BOTH,
                            "the window's Play of a game still to calibrate, under its windows")


def new_stitched(line):
    # From the recording's beginning the line is another launch: the application keeps a graph that is not
    # paced, starts there and has its reference there, and plays the mode's line in it under the stitched
    # monitor since unit 30m's second part (kept_stitched, with the two dialogs on). This case plays the line
    # from behind the recording's beginning, where the application makes the graph again.
    assert float(line.context.start) > 0, (
        line.name, "this case plays from behind the recording's beginning", line.context.start)
    owner = line.staged(more=NO_DIALOGS, record=PANORAMAS_RECORD)
    play = line.play(owner, calibration_mode=True)
    return calibrated_under(line, play, owner, {}, "Stitching Calibration mode of a game still to calibrate",
                            mask=False)


def restart(line):
    """Restart Stage of a run in Stitching Calibration mode: the game calibrated in that mode, published
    pending again and cleaned as the window does for a Restart, and then calibrated again by the window's
    forced line."""
    without_a_window = dict(calibration_mode=True, embedded=False, render=False)
    owner = line.staged(record=PANORAMAS_RECORD)
    first = calibrated_under(line, line.play(owner, **without_a_window), owner, BOTH,
                             "Stitching Calibration mode of a game still to calibrate, without a window", mask=False)
    owner = line.staged(record=PANORAMAS_RECORD, restart=True)
    play = line.play(owner, forced=True, **without_a_window)
    line.cleaned(owner, play)
    # The leveling is answered as before, and the crop is then not asked: the solve is of the frames and the
    # angles the calibration before it had, and that calibration's geometry stands in the game as reviewed.
    again = calibrated_under(line, play, owner, BOTH, "Restart Stage of the calibrated game", mask=False,
                             asked=("leveling",))
    return dict(first=first["frames"], frames=again["frames"], prompts=again["prompts"])


# THE LINES FROM THE RECORDING'S BEGINNING (unit 30m's second part): the window's Playback start as shipped,
# which the line writes as the window writes it and the game a case stages saves (`line.start`).
# A rink mask of the first frame, as the window saves the choice in the game's settings.
FIRST_FRAME = dict(stitching=dict(rink_mask_frame_time="auto"))
# Where a solve says that its features are being found: the first pause is sent there. And how many pairs
# behind the shown channel's first picture the second one is sent.
FEATURES = "HSTREAM_CALIBRATION stage=features status=started"
COMPLETE = "HSTREAM_CALIBRATION stage=calibration status=complete"
PAUSED_AFTER = 12
THREE = dict(leveling=[LEVEL], crop=[CROP], paint=[STROKE])


def kept_there(line):
    """What the directory of the layout's variable holds now: the files' names, and the description where
    there is one."""
    names = sorted(path.name for path in line.layout_frames.iterdir())
    described = json.loads((line.layout_frames / "frame.json").read_text()) if "frame.json" in names else None
    return names, described


def played_from_the_beginning(line, play, run, log, what):
    """`played` for a launch from the recording's beginning, where the application goes on playing in the graph
    that calibrated: not refused, told to stop, ended well with no failed record; the records of a
    calibration's end and of the playback behind it the program's own; no pair before the calibration is
    complete; the pairs counted from nought with none left out, each a period behind the one before, whatever
    pause lay between two; the pair they begin with the program's own (the calibration's cases' `kept_from`:
    the recording's first, or the last pair the stitcher took for the calibration); the application's record
    that it kept its graph, said once, and no such record by the launcher; the shown channel's first picture
    said once; and the calibration saved as complete. Returns the pairs."""
    case, context, name = line.case, line.context, line.name
    text = calibration.text_of(run)
    tail = text[-3000:]
    assert "does not yet support" not in text, (name, what, "the line was refused", tail)
    case.ended_well(run, what)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, what, "an error", tail)
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    assert records == context.answers["restart"], (name, what, "the restart's records", records)
    first = text.find("HSTREAM_AMD_FRAME ")
    complete = text.index(COMPLETE)
    assert first > complete, (name, what, "a pair was reported before the calibration was complete")
    lines = [entry.strip() for _, entry in log]
    pairs = [dict(word.split("=", 1) for word in entry.split()[1:]) for entry in lines
             if entry.startswith("HSTREAM_AMD_FRAME ")]
    frames = [(int(pair["sequence"]), int(pair["time-ns"])) for pair in pairs]
    assert len(frames) >= STOPPED_AFTER and [sequence for sequence, _ in frames] == list(range(len(frames))), (
        name, what, "the pairs", frames[:5], len(frames), tail)
    periods = sorted({later - earlier for (_, earlier), (_, later) in zip(frames, frames[1:])})
    assert periods and periods[0] > 0 and periods[-1] - periods[0] <= 1, (
        name, what, "a period between two pairs", periods)
    begins = frames[0][1] // periods[0]
    wanted = {"first": 0, "last taken": line.count - 1}[context.answers["kept_from"]]
    assert begins == wanted and frames[0][1] - begins * periods[0] < periods[0], (
        name, what, "the pair the records begin with", begins, wanted, frames[0])
    kept = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    assert kept == (["kept"] if context.answers["kept_count"] == "more" else []), (
        name, what, "the restart's own record of its graph", kept)
    channel = shown_channel(play)
    ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert ready == ([channel] if channel else []), (name, what, "the preview's first picture", ready, channel)
    assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (name, what, "a channel failed")
    last = [entry for entry in lines if entry.startswith("HSTREAM_AMD_COMPLETE ")]
    counted = "HSTREAM_AMD_COMPLETE frames=%d " % len(frames)
    assert len(last) <= 1 and all(entry.startswith(counted) for entry in last), (
        name, what, "the last record", last, len(frames))
    state = case.state_saved()
    assert state and state["status"] == "complete", (name, what, "the saved state", state)
    return len(frames)


def calibrated_there(line, play, owner, script, run, log, operator, what, mask, asked):
    """What a launch from the recording's beginning that made the alignment under the window's owner is held
    to beside its pairs: the solve's stages and the prompts asked, each once and answered; the shown channel's
    first picture behind the last prompt, at the size its picture has; what the answers made of the game; the
    owner, and the solve's pairs. Returns what it found."""
    case = line.case
    frames = played_from_the_beginning(line, play, run, log, what)
    case.solved_under(run, what, leveling=bool(script.get("leveling")), mask=mask)
    replies = [(prompt, script[prompt][0]) for prompt in asked if script.get(prompt)]
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what, angles=LEVELED if script.get("leveling") else None, crop=CROPPED if script.get("crop") else None)
    if script.get("paint"):
        case.reviewed(what, strokes=True)
    channel = shown_channel(play)
    drew = calibration.shown(case, run, what, channel)
    text = calibration.text_of(run)
    asked_at = [found.start() for found in
                re.finditer(r"^HSTREAM_(?:RINK_LEVELING|PROJECTION_CROP|RINK_MASK_PAINT) status=ready ", text, re.M)]
    first = text.index("HSTREAM_PREVIEW channel=%s status=ready " % channel)
    assert asked_at and first > asked_at[-1], (
        case.name, what, "the channel's first picture stands behind the prompts", first, asked_at)
    assert case.owner() == owner, (case.name, what, "the window's owner was replaced", owner, case.owner())
    record = case.record()
    accepted = record.get("calibration-frame-diagnostics", "").partition("accepted=")[2]
    assert len(accepted.split(",")) == line.count, (case.name, what, "the solve's pairs", record, line.count)
    if mask:
        frame = case.saved()["rink"]["mask_frame"]
        assert frame["selection"] == "auto", (case.name, what, "the mask's frame", frame)
    else:
        assert not (case.state / "rink_mask_0.png").exists(), (case.name, what, "a mask was made")
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames, prompts=operator.prompts(), drawn=drew, owner=owner)


def paused_twice(line, play, owner, script, what, mask):
    """One launch of the window's line from the recording's beginning, its prompts answered as `script` says,
    paused while its solve runs and again while it plays, and stopped by the window's `q`. A pause is the
    desktop's: the command, the acknowledgment, the process stopped for a while, and the resume once the
    process has gone on for a moment. Where the pause sent during the solve is prepared is each program's own:
    the application prepares it at once, and the launcher behind the calibration, with its prompts answered
    by then. A solve goes on while the process is paused for as long as the process is not stopped, so where
    a prompt of the application's falls, ahead of that pause's resume or behind it, is the host's pace, and
    each is answered where it is asked. Held beside what `calibrated_there` holds: every step taken; the four
    acknowledgments, each once and in their order; the place of the first; what each pause kept in the
    layout's directory, a description alone in the program's own words, and nothing there at the end; and no
    pair between the first pause's acknowledgment and its resume's, nor between the second's and the request
    of its resume. Returns what it found, the order the launch took behind the first pause's command among
    it."""
    case, context, base = line.case, line.context, launches()
    pace, answers = context.pace, context.windows["paused"]
    words = answers["stitched" if play.calibration_mode else "program"]
    asked = [prompt for prompt in ("leveling", "crop", "paint") if script.get(prompt)]
    operator = Operator(case, script)
    # What each pause kept, and the order the first pause's acknowledgments and the prompts came in.
    seen, order = {}, []

    def keeps(tag, resumes=None):
        """A step's act at a pause's acknowledgment: what the pause kept is read and taken away, and the
        process stands still for a while. With `resumes`, a pause's number, the process then goes on for a
        moment and the act asks for that pause's resume itself: every line the launch says from the
        acknowledgment on is then read by the steps behind this one."""
        def act(process, found):
            seen[tag] = kept_there(line)
            for path in line.layout_frames.iterdir():
                path.unlink()
            base.stand_still(pace.still)(process, found)
            if resumes is None:
                return None
            time.sleep(pace.quiet)
            return "@process-resume %d" % resumes
        return act

    def acknowledged(generation):
        """A step's time: the acknowledgment of the pause `generation`. A pause the program says has failed
        is acknowledged by no line, and ends the wait for one here."""
        wanted = base.prepared(generation)

        def found(text):
            assert not text.startswith("runtime process pause failed"), (
                line.name, what, "a pause failed", generation, text.strip())
            return text == wanted
        return found

    def behind_the_first_pause():
        """The steps behind the command of the pause that is sent while the solve runs: that pause's
        acknowledgment, its resume's, and the launch's prompts, each taken where it comes. The order the two
        acknowledgments and the calibration's end have to have is the place's, held below."""
        left = {"prepared": acknowledged(1), "resumed": base.resumed(1)}
        at_the_pause = keeps("solving", resumes=1)

        def found(text):
            which = False
            if "prepared" in left and left["prepared"](text):
                which = "prepared"
            elif "resumed" in left and text == left["resumed"]:
                which = "resumed"
            elif operator.sees(text):
                which = "asked"
            if which:
                left.pop(which, None)
                order.append(which)
            return which

        def act(process, which):
            if which == "prepared":
                return at_the_pause(process, which)
            if which == "asked":
                return operator.acts(process)
            return None
        return [(found, act)] * (len(asked) + 2)

    playing = acknowledged(2)
    steps = ([(FEATURES, "@process-pause 1")] + behind_the_first_pause() +
             [("HSTREAM_PREVIEW channel=%s status=ready " % shown_channel(play), None),
              (base.More(PAUSED_AFTER), "@process-pause 2"), (playing, keeps("playing")),
              (base.After(pace.quiet), "@process-resume 2"), (base.resumed(2), None),
              (base.More(STOPPED_AFTER), "q")])
    began = time.time()
    # A stand-in's launch is read in step, where its test says so: a program's never is.
    run = base.play(line.words(play), line.environment(play), steps, context.patience,
                    in_step=getattr(context, "in_step", False))
    read = calibration.Run(run.code, [text for _, text in run.log], run.left)
    case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
    case.keep(read)
    line.said = [text.strip() for _, text in run.log]
    text = calibration.text_of(read)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    assert not operator.problems, (line.name, what, "what the operator found", operator.problems, text[-3000:])
    assert len(run.taken) == len(steps), (line.name, what, "the launch stopped answering at step", len(run.taken),
                                          len(steps), text[-3000:])
    assert "runtime process pause failed" not in text, (line.name, what, "a pause failed", text[-2000:])
    found = calibrated_there(line, play, owner, script, read, run.log, operator, what, mask, asked)
    lines = [entry for _, entry in run.log]
    told = [entry for entry in lines if entry.startswith("HSTREAM_PROCESS_PAUSE ")]
    assert told == [base.prepared(1), base.resumed(1), base.prepared(2), base.resumed(2)], (
        line.name, what, "the acknowledgments", told)
    at = lines.index(base.prepared(1))
    completed = next(index for index, entry in enumerate(lines) if entry.startswith(COMPLETE))
    restarted = next(index for index, entry in enumerate(lines) if entry.startswith(RESTARTED))
    pairs = [index for index, entry in enumerate(lines) if entry.startswith("HSTREAM_AMD_FRAME ")]
    if answers["place"] == "behind":
        assert completed < at < restarted, (line.name, what, "a pause sent during a solve is prepared behind the "
                                            "calibration", completed, at, restarted)
    else:
        assert at < completed, (line.name, what, "a pause sent during a solve is prepared at once", at, completed)
    assert at < pairs[0] < lines.index(base.prepared(2)), (
        line.name, what, "the second pause lies in the playback, the first ahead of it", at, pairs[0])
    for number, (tag, expected) in enumerate(zip(("solving", "playing"), words), start=1):
        names, described = seen[tag]
        assert names == ["frame.json"] and described.get("error") == expected and "source" not in described, (
            line.name, what, "what the pause kept, " + tag, names, described, expected)
        # A description names the pause it was kept at, by the number its command gave.
        assert described.get("generation") == str(number), (
            line.name, what, "the pause a kept description names, " + tag, described.get("generation"), number)
    # The first pause: from its acknowledgment to its resume's.
    between = [entry for entry in lines[at:lines.index(base.resumed(1))] if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not between, (line.name, what, "a pair was said while the process was paused", 1, between[:2])
    # The second: from its acknowledgment to the step that asks for its resume, the lines read between the two.
    at_step = next(index for index, (when, _) in enumerate(steps) if when is playing)
    between = [entry for _, entry in run.log[run.taken[at_step][1]:run.taken[at_step + 1][1]]
               if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not between, (line.name, what, "a pair was said while the process was paused", 2, between[:2])
    nothing_kept(line, what + ", behind its pauses")
    return dict(found, place=answers["place"], order=order,
                kept=[seen["solving"][1]["error"], seen["playing"][1]["error"]])


def kept_stitched(line):
    line.start = 0
    owner = line.staged(record=PANORAMAS_RECORD)
    play = line.play(owner, calibration_mode=True)
    return paused_twice(line, play, owner, BOTH, "Stitching Calibration mode of a game still to calibrate, from the "
                        "recording's beginning, paused twice", mask=False)


def there(line, play, owner, script, what, mask, asked):
    """One launch of the window's line from the recording's beginning that is not paused, stopped by the
    window's `q`: `launched`, held to what `calibrated_there` holds."""
    run, log, operator = launched(line, play, script)
    return calibrated_there(line, play, owner, script, run, log, operator, what, mask, asked)


def kept_restart(line):
    """Stitching Calibration mode of a new game under the stitched monitor from the recording's beginning, and
    Restart Stage there: the window's plan of a Restart, its cleanup, and its forced line."""
    line.start = 0
    under_the_monitor = dict(calibration_mode=True)
    owner = line.staged(record=PANORAMAS_RECORD)
    first = there(line, line.play(owner, **under_the_monitor), owner, BOTH,
                  "Stitching Calibration mode of a game still to calibrate, from the recording's beginning",
                  mask=False, asked=("leveling", "crop"))
    owner = line.staged(record=PANORAMAS_RECORD, restart=True)
    play = line.play(owner, forced=True, **under_the_monitor)
    line.cleaned(owner, play)
    # The leveling is answered as before, and the crop is then not asked: the game holds that geometry as
    # reviewed.
    again = there(line, play, owner, BOTH, "Restart Stage of the calibrated game, under the stitched monitor",
                  mask=False, asked=("leveling",))
    return dict(first=first["frames"], frames=again["frames"], prompts=again["prompts"], drawn=again["drawn"])


def paused_playing(line, play, owner, script, what, mask, asked):
    """One launch of the window's line from the recording's beginning, its prompts answered as `script` says,
    paused once while it plays and stopped by the window's `q`: `paused_twice` without the pause in the solve.
    Held beside what `calibrated_there` holds: every step taken; the pause's two acknowledgments, each once;
    that the pause lies in the playback; what it kept in the layout's directory, a description alone in the
    program's own words for a pause in the playback, and nothing there at the end; and no pair between the
    pause's acknowledgment and the request of its resume. Returns what it found, with the sentence the pause
    kept."""
    case, context, base = line.case, line.context, launches()
    pace = context.pace
    expected = context.windows["paused"]["stitched" if play.calibration_mode else "program"][1]
    operator = Operator(case, script)
    seen = {}

    def keeps(process, found):
        """The act at the pause's acknowledgment: what the pause kept is read and taken away, and the process
        stands still for a while."""
        seen["playing"] = kept_there(line)
        for path in line.layout_frames.iterdir():
            path.unlink()
        base.stand_still(pace.still)(process, found)
        return None

    def acknowledged(text):
        assert not text.startswith("runtime process pause failed"), (line.name, what, "the pause failed", text.strip())
        return text == base.prepared(1)

    # The launch's prompts, each answered where it is asked, up to the channel's first picture: one step for
    # every prompt the script has an answer for and one for the picture. A launch that asks fewer comes to its
    # picture earlier, and the steps it left are taken by the lines that follow; one that asks a prompt the
    # case does not expect is answered all the same, and what was asked is held behind the launch.
    ready = "HSTREAM_PREVIEW channel=%s status=ready " % shown_channel(play)
    picture = []

    def before_the_picture(text):
        if picture:
            return "behind"
        if operator.sees(text):
            return "asked"
        if text.startswith(ready):
            picture.append(text)
            return "shown"
        return False

    def answers(process, found):
        return operator.acts(process) if found == "asked" else None

    steps = ([(before_the_picture, answers)] * (len(script) + 1) +
             [(base.More(PAUSED_AFTER), "@process-pause 1"), (acknowledged, keeps),
              (base.After(pace.quiet), "@process-resume 1"), (base.resumed(1), None),
              (base.More(STOPPED_AFTER), "q")])
    began = time.time()
    # A stand-in's launch is read in step, where its test says so: a program's never is.
    run = base.play(line.words(play), line.environment(play), steps, context.patience,
                    in_step=getattr(context, "in_step", False))
    read = calibration.Run(run.code, [text for _, text in run.log], run.left)
    case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
    case.keep(read)
    line.said = [text.strip() for _, text in run.log]
    text = calibration.text_of(read)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    assert not operator.problems, (line.name, what, "what the operator found", operator.problems, text[-3000:])
    assert len(run.taken) == len(steps), (line.name, what, "the launch stopped answering at step", len(run.taken),
                                          len(steps), text[-3000:])
    assert "runtime process pause failed" not in text, (line.name, what, "a pause failed", text[-2000:])
    found = calibrated_there(line, play, owner, script, read, run.log, operator, what, mask, asked)
    lines = [entry for _, entry in run.log]
    told = [entry for entry in lines if entry.startswith("HSTREAM_PROCESS_PAUSE ")]
    assert told == [base.prepared(1), base.resumed(1)], (line.name, what, "the acknowledgments", told)
    pairs = [index for index, entry in enumerate(lines) if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert pairs and pairs[0] < lines.index(base.prepared(1)), (
        line.name, what, "the pause lies in the playback", pairs[:1], lines.index(base.prepared(1)))
    names, described = seen["playing"]
    assert names == ["frame.json"] and described.get("error") == expected and "source" not in described, (
        line.name, what, "what the pause kept", names, described, expected)
    assert described.get("generation") == "1", (
        line.name, what, "the pause a kept description names", described.get("generation"))
    # From the pause's acknowledgment to the step that asks for its resume, the lines read between the two.
    at_step = next(index for index, (when, _) in enumerate(steps) if when is acknowledged)
    between = [entry for _, entry in run.log[run.taken[at_step][1]:run.taken[at_step + 1][1]]
               if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not between, (line.name, what, "a pair was said while the process was paused", between[:2])
    nothing_kept(line, what + ", behind its pause")
    return dict(found, kept=described["error"])


# The six places a launch reads its scoreboard's corners from in a game's settings: the canonical key, and the
# cropper's own under either spelling, typed or among its properties or its private properties.
def corners_held(saved):
    """What a game's settings hold for its scoreboard's corners, place by place, where a place holds anything
    but a null."""
    held = {}
    canonical = ((saved.get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")
    if canonical is not None:
        held["rink.scoreboard.perspective_polygon"] = canonical
    cropper = (saved.get("pipeline") or {}).get("hmplaycropper") or {}
    for group in ("", "properties", "private-properties"):
        section = cropper if not group else (cropper.get(group) or {})
        for name in ("scoreboard_perspective_polygon", "scoreboard-perspective-polygon"):
            if isinstance(section, dict) and section.get(name) is not None:
                held["pipeline.hmplaycropper." + (group + "." if group else "") + name] = section[name]
    return held


def kept_restart_corners(line):
    """Restart Stage in Stitching Calibration mode of a game whose scoreboard's corners were chosen, its
    playback paused once: what a desktop's operator does there of a game that has played. The game is the
    window's Play of a new game with the baseline's board, its corners chosen at that launch's page. The
    window's planner and the window write those corners null where they publish the Restart's plan, and the
    cleanup writes them null again, with the output's name; a case is no desktop, stages the plan with the
    corners still in the file, and holds that the cleaner's line leaves none. The forced line under the
    stitched monitor then resolves no corners."""
    line.start = 0
    case = line.case
    # A game that has played: the window's Play of a new game with the baseline's board, into the sink that
    # discards, its calibration made in passes under its prompts, and the corners chosen at its page.
    owner = line.staged(board=BASELINES_BOARD)
    what = "the window's Play of a game still to calibrate, its board's corners chosen at the page"
    first = calibrated_under(line, line.play(owner, embedded=False, render=False, drivegpt=False), owner, BOTH,
                             what, page=answers_page(line, CORNERS))
    page_answered(line, CORNERS, what)
    played = case.saved()
    output = (played.get("rink") or {}).get("stitched_output_generation")
    assert output and corners_held(played) == {"rink.scoreboard.perspective_polygon": CORNERS}, (
        line.name, "the game that has played: its output's name and its corners", output, corners_held(played))
    # The window's plan of a Restart in Stitching Calibration mode, with the corners still in the file.
    owner = line.staged(record=PANORAMAS_RECORD, restart=True,
                        board=dict(rink=dict(scoreboard=dict(perspective_polygon=CORNERS))))
    staged = case.saved()
    assert corners_held(staged) == {"rink.scoreboard.perspective_polygon": CORNERS} and (
        staged["rink"].get("stitched_output_generation") == output), (
            line.name, "the Restart's plan over the chosen corners", corners_held(staged), staged.get("rink"))
    play = line.play(owner, forced=True, calibration_mode=True)
    line.cleaned(owner, play)
    cleaned = case.saved()
    assert not corners_held(cleaned), (
        line.name, "the cleanup left the corners of the output it removed", corners_held(cleaned))
    assert "stitched_output_generation" not in (cleaned.get("rink") or {}), (
        line.name, "the cleanup left the name of the output it removed", cleaned.get("rink"))
    again = paused_playing(line, play, owner, BOTH,
                           "Restart Stage of a game whose corners were chosen, under the stitched monitor, paused "
                           "in its playback", mask=False, asked=("leveling",))
    after = case.saved()
    assert not corners_held(after), (line.name, "the Restart left corners in the game", corners_held(after))
    return dict(first=first["frames"], frames=again["frames"], prompts=again["prompts"], drawn=again["drawn"],
                kept=again["kept"], corners=corners_held(after))


def kept_program(line):
    line.start = 0
    owner = line.staged(more=FIRST_FRAME)
    play = line.play(owner, drivegpt=False, paint=True)
    return paused_twice(line, play, owner, THREE, "the window's Play of a game still to calibrate with a rink mask "
                        "of the first frame, from the recording's beginning, paused twice", mask=True)


def kept_format(case):
    """The format of the frame the game's rink mask keeps, by the frame's manifest; None where the game names
    no frame or holds none of that name."""
    name = ((case.saved().get("rink") or {}).get("mask_frame") or {}).get("input_id")
    manifest = case.state / "rink-mask-input" / str(name) / "manifest.yaml"
    return (yaml.safe_load(manifest.read_text()) or {}).get("format") if name and manifest.is_file() else None


def eight_bits(line):
    """The precision's box at eight bits on a line that calibrates: both programs calibrate and play, each at
    its own precision. The application's is the key's: it says eight bits with every graph it configures, and
    the frame its rink mask keeps is of eight bits. The launcher's is ten bits whatever the key says."""
    context, case = line.context, line.case
    owner = line.staged()
    play = line.play(owner, embedded=False, render=False, drivegpt=False, precision="0")
    what = "the window's Play at eight bits by the box"
    found = calibrated_under(line, play, owner, BOTH, what)
    records = [entry[len(PRECISION):] for entry in line.said if entry.startswith(PRECISION)]
    expected = context.windows["precision"]
    if expected is None:
        assert all(re.match(FORCED_ON, record) for record in records), (
            line.name, what, "the record of the stitch's precision", records)
    else:
        assert records and all(re.match(expected, record) for record in records), (
            line.name, what, "the record of the stitch's precision", records, expected)
    kept = kept_format(case)
    assert kept == context.windows["kept"], (line.name, what, "the format of the frame the rink mask keeps", kept,
                                             context.windows["kept"])
    return dict(found, precision=sorted(set(records)), kept=kept)


def sensors(line):
    """The cameras synchronized by their motion sensors alone, on a line that calibrates: either the stitching
    library's end for recordings whose sensors give no offset, alike by both programs, or a calibration that
    is synchronized by them."""
    context, case = line.context, line.case
    by_sensors = dict(stitching=dict(sync_method="imu"),
                      hstream_ui=dict(saved_calibration_inputs=dict(stitching=dict(sync_method="imu"))))
    owner = line.staged(more=by_sensors)
    play = line.play(owner, embedded=False, render=False, drivegpt=False, sync_method="imu")
    what = "the window's Play with the cameras synchronized by their sensors"
    run, log, operator = launched(line, play, BOTH)
    text = calibration.text_of(run)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    if run.code == 0:
        # Recordings whose sensors give an offset: a calibration like any other, and the method it records
        # is the sensors.
        frames = played(line, play, run, log, what)
        identity = ((case.saved().get("game") or {}).get("stitching") or {}).get("source_identity") or {}
        assert identity.get("sync_method") == "imu" and "falling back to audio" not in text, (
            line.name, what, "synchronized by another method", identity.get("sync_method"))
        return dict(synchronized="sensors", frames=frames)
    said = [entry.strip() for _, entry in log if NO_OFFSET in entry]
    assert said, (line.name, what, "the library's sentence", text[-3000:])
    case.ended(run, context.windows["sensors_status"], what)
    assert not any(entry.startswith("HSTREAM_AMD_FRAME ") for _, entry in log), (line.name, what, "a pair was played")
    assert not operator.asked, (line.name, what, "a prompt was asked", operator.prompts())
    # Nothing of a calibration is made: no stage behind the cameras' roles, and no calibration complete. What
    # the program says of the failure is its own: a record of a calibration that failed, with the sentence.
    stages = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text, re.M)
    assert all(stage in ("input", "orientation") or (stage, status) == ("calibration", "failed")
               for stage, status in stages), (line.name, what, "a stage of the calibration was made", stages)
    failed = [entry.strip() for _, entry in log
              if entry.startswith("HSTREAM_CALIBRATION stage=calibration status=failed ")]
    said_once = len(failed) == (1 if context.windows["sensors_record"] else 0)
    assert said_once and all(NO_OFFSET in entry for entry in failed), (
        line.name, what, "the record of a calibration that failed", failed)
    state = case.state_saved()
    assert state and state["status"] == "pending" and state["invalidation_id"] == owner, (
        line.name, what, "the game is no longer pending under the window's owner", state)
    assert not (case.state / "stitching_generation_id").exists(), (line.name, what, "maps were made")
    return dict(synchronized=None, status=run.code, said=said[0][:200])


def page_answered(line, chosen, what, restarted=True):
    """The scoreboard's page of the last launch, which its operator answered with `chosen`: announced once and
    ahead of every pair, behind the record of the playback's restart where the launch calibrated (`restarted`);
    the corners the game then holds are the ones chosen; the launch's one committed record stands behind the
    page and names the stitched output the game then has; and a channel the launch shows said its first
    picture behind that record, which is the page's answer. Returns the page's place among the launch's
    lines."""
    case, name, lines = line.case, line.name, [text for _, text in line.log]
    announced = [index for index, text in enumerate(lines) if PAGE(text)]
    assert len(announced) == 1 and line.watch.pages == 1, (name, what, "the pages announced", len(announced))
    if restarted:
        acknowledged = [index for index, text in enumerate(lines) if text.startswith(RESTARTED)]
        assert acknowledged and acknowledged[0] < announced[0], (
            name, what, "the restart was not acknowledged before the operator was asked", acknowledged, announced)
    assert not any(text.startswith("HSTREAM_AMD_FRAME ") for text in lines[:announced[0]]), (
        name, what, "a pair was completed before the page")
    corners = harness.scoreboard_corners(case.config)
    assert corners == chosen, (name, what, "the corners saved", corners)
    committed = [index for index, text in enumerate(lines) if text.startswith(COMMITTED)]
    assert len(committed) == 1 and committed[0] > announced[0], (
        name, what, "the committed record, once and behind the page", committed, announced)
    # A stitched output's name is several lines, and a line another thread printed can stand between two.
    wanted = (COMMITTED + case.saved()["rink"]["stitched_output_generation"]).split("\n")
    at = 0
    for text in lines[committed[0]:committed[0] + len(wanted) + 10]:
        if at < len(wanted) and text.rstrip("\n") == wanted[at]:
            at += 1
    assert at == len(wanted), (name, what, "the committed record does not name the game's stitched output",
                               wanted[at:], lines[committed[0]:committed[0] + len(wanted) + 10])
    shown = [index for index, text in enumerate(lines) if text.startswith("HSTREAM_PREVIEW channel=")
             and " status=ready " in text]
    assert all(index > committed[0] for index in shown), (
        name, what, "a first picture was shown before the page was answered", shown, committed)
    return dict(line=announced[0], pairs_before=0)


def bound(line, what):
    """What the last launch said under the failure analysis' binding, by its role: the application says the
    shared configurator's records, a scope for each graph it configures, counted from one, and that graph's
    context, every one under the launch's binding and one name of the launch; the launcher reads no binding
    and says none. Returns how many of each the launch said."""
    context, name = line.context, line.name
    read = {}
    for prefix in (SCOPE, CONTEXT):
        records = []
        for entry in line.said:
            if entry.startswith(prefix):
                try:
                    records.append(json.loads(entry[len(prefix):]))
                except ValueError:
                    raise AssertionError((name, what, "a record under the binding that does not read", entry[:300]))
        read[prefix] = records
    scopes, contexts = read[SCOPE], read[CONTEXT]
    if not context.windows["binding"]:
        assert not scopes and not contexts, (name, what, "a record under a binding this program does not read",
                                            scopes[:1], contexts[:1])
        return dict(scopes=0, contexts=0)
    assert scopes and contexts, (name, what, "the records under the binding", len(scopes), len(contexts))
    named = {(record.get("binding"), record.get("invocation")) for record in scopes + contexts}
    assert len(named) == 1 and next(iter(named))[0] == line.binding, (
        name, what, "the binding and the launch's name in the records", sorted(named), line.binding)
    counted = [record.get("generation") for record in scopes]
    assert counted == list(range(1, len(scopes) + 1)), (name, what, "the scopes, counted from one", counted)
    of = [record.get("generation") for record in contexts]
    assert len(set(of)) == len(of) and set(of) <= set(counted) and all("context" in record for record in contexts), (
        name, what, "a context for a graph the launch configured, once", of, counted)
    return dict(scopes=len(scopes), contexts=len(contexts))


def published_timeline(line, what):
    """The scoreboard's timeline the last launch's managed run published, by its role: the application keeps
    the readings of a run that reads a board and writes an archive, and the run publishes them as one file
    under the archives' number, every line of it a record that reads; the launcher keeps none. Returns the
    file's name and its lines, or nothing."""
    case, context, name = line.case, line.context, line.name
    receipt = yaml.safe_load((case.state / ("hstream-job-" + line.managed_run + ".yaml")).read_text())
    found = [Path(item["destination"]) for item in receipt.get("artifacts") or [] if item.get("kind") == "scoreboard"]
    written = sorted(path.name for path in case.game.glob("*_scoreboard*.jsonl"))
    if not context.windows["timeline"]:
        assert not found and not written, (name, what, "a timeline by a program that keeps none", written)
        return None
    assert len(found) == 1 and found[0].is_file() and written == [found[0].name], (
        name, what, "the timelines the run published", [path.name for path in found], written)
    number = re.fullmatch(re.escape(case.game.name) + r"_scoreboard-(\d+)\.jsonl", found[0].name)
    videos = {match.group(1) for match in (
        re.fullmatch(r".*_output-with-audio-(\d+)\.mp4", Path(item["destination"]).name)
        for item in receipt.get("artifacts") or []) if match}
    assert number and videos == {number.group(1)}, (
        name, what, "the timeline's number against its archives'", found[0].name, sorted(videos))
    records = found[0].read_text().splitlines()
    assert records, (name, what, "a timeline with no line")
    for record in records:
        try:
            json.loads(record)
        except ValueError:
            raise AssertionError((name, what, "a line of the timeline that does not read", record[:300]))
    return dict(name=found[0].name, lines=len(records))


def published(line, play, frames, what, tracked=True):
    """What the last launch's managed run published, and nothing else in the game's directory: for a Play
    without an export the play tracker's database alone; with one, each archive of the line with a picture for
    each pair the run said, the database under the archives' number, and the scoreboard's timeline where the
    program keeps one. The database holds one run, complete, with a sample for each pair the run said; how it
    says the run ended, which the window's `q` ended, is returned with it. `tracked` is whether the run
    tracked a player, where the case knows a run that tracks none. Returns what was published."""
    case = line.case
    if not play.archives:
        name = case.published_telemetry(line.managed_run, what)
        return dict(database=dict(name=name, **case.recorded(case.game / name, what, line.run, frames, STOPPED,
                                                             tracked)))
    archives = case.published_run(line.managed_run, what, frames, ",".join(window.sinks(play)))
    database = case.published_database(line.managed_run, what, line.run, frames, STOPPED)
    return dict(archives=archives, database=database, timeline=published_timeline(line, what))


def board_moved(line):
    """The scoreboard's controls, each moved, on the window's line of a game still to calibrate: the line names
    the board's scale, its two flips, its position, the display, a reading layout, the rate, the generated
    graphic's two sides and Keep timeline's word. The calibration is made under its prompts, and Program then
    asks for the board's corners at its first picture: the page, behind the restart, answered."""
    owner = line.staged(board=BASELINES_BOARD)
    sides = dict(home=dict(name="Harbor", color="#112233"), away=dict(name="Summit", color="#DDEEFF"))
    play = line.play(owner, embedded=False, render=False, drivegpt=False, scoreboard_scale=1.25,
                     flips=dict(flip_horizontal=True, flip_vertical=True), scoreboard_position="upper-right",
                     display="both", layout=READING_LAYOUT, reading_rate=5, teams=sides)
    named = window.launch_keys(window.words(play, line.settings()))
    board = sorted(key for key in named if key.startswith("rink.scoreboard."))
    assert len(board) == 14 and len(set(board)) == 14, (line.name, "the scoreboard's keys on the line", board)
    what = "the window's Play of a game still to calibrate, the scoreboard's controls moved"
    found = calibrated_under(line, play, owner, BOTH, what, page=answers_page(line, CORNERS))
    return dict(found, page=page_answered(line, CORNERS, what), board=len(board))


def new_named(line):
    """What a line that calibrates names by a control its operator moved, beside `new_discard`'s words: the
    players' boxes drawn, a changed detector selection (the inference file's name and the path of another
    backend's compiled detector), and which sweater is Home's. The application calibrates and plays. The
    launcher's own Program runner draws no players' boxes, and refuses the launch before it calibrates."""
    context, case = line.context, line.case
    owner = line.staged(more=dict(game=dict(home_is_dark=True)))
    compiled = case.root / "detector" / "compiled_b1_gpu0_fp16.engine"
    compiled.parent.mkdir(parents=True, exist_ok=True)
    inference = line.settings()["pipeline"]["primary-gie"]["config-file"]
    play = line.play(owner, embedded=False, render=False, drivegpt=False, player_boxes=True,
                     detector=(inference, str(compiled)))
    named = window.launch_keys(window.words(play, line.settings()))
    for key in ("plot.plot_individual_player_tracking", "pipeline.hmplaycropper.plot-player-tracking",
                "pipeline.primary-gie.config-file", "pipeline.primary-gie.model-engine-file", "game.home_is_dark",
                "pipeline.player-analytics.home-is-dark"):
        assert key in named, (line.name, "the line does not name", key)
    what = "the window's Play of a game still to calibrate, the boxes, the detector and Home's sweater named"
    answer = context.windows["named"]
    if answer[0] == "plays":
        return calibrated_under(line, play, owner, BOTH, what)
    _, status, words = answer
    before = case.config.read_bytes()
    run, log, operator = launched(line, play, BOTH)
    text = calibration.text_of(run)
    case.ended(run, status, what)
    assert words in text, (line.name, what, "the refusal's words", text[-3000:])
    assert not operator.asked and not any(entry.startswith("HSTREAM_AMD_FRAME ") for _, entry in log), (
        line.name, what, "a refused launch asked a prompt or played a pair", operator.prompts())
    assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (line.name, what, "a stage was made")
    assert case.config.read_bytes() == before and not (case.state / "stitching_generation_id").exists(), (
        line.name, what, "a refused launch wrote the game's settings or made maps")
    return dict(refused=status, said=words)


def standing(case):
    """What a game holds of the three things a turn of its saved output retires: its rink mask, its stitched
    still, and corners of its scoreboard."""
    corners = harness.scoreboard_corners(case.config)
    return dict(mask=(case.state / "rink_mask_0.png").exists(), still=(case.state / "s.png").exists(),
                corners=bool(corners) and corners != [[0, 0]] * 4)


def turned_stitched(line):
    """Stitching Calibration mode of a calibrated game with the Rotation control moved: the window's line of
    that mode with the rotation's word, under the owner the window reserves for a Play that needs no
    calibration. The launch turns the saved output and calibrates nothing: the turned panorama plays under the
    stitched channel, the alignment is as it was, and no prompt is asked. What the launch leaves of the game's
    rink mask, stitched still and scoreboard corners is each program's own."""
    context, case = line.context, line.case
    owner = line.staged()
    first = calibrated_under(line, line.play(owner, embedded=False, render=False, drivegpt=False), owner, BOTH,
                             "the calibration the case begins from")
    # Corners of the saved output, which its operator chose before the board was switched off.
    harness.write_scoreboard_corners(case.config, CORNERS)
    had, maps = standing(case), case.maps()
    assert had["mask"] and had["corners"], (line.name, "the game the case begins from", had)
    reserved = line.reserved()
    # The launch that turns carries the layout's variable, as every launch of the window's does: it is kept on
    # a launch that turns, and its directory is left empty.
    play = line.play(reserved, stage=None, calibration_mode=True, rotation=TURNED)
    words = window.words(play, line.settings())
    assert "--options=stitching.post_stitch_rotate_degrees=%d" % TURNED in words, (line.name, "the rotation's word")
    what = "Stitching Calibration mode with the Rotation control moved"
    run, log, operator = launched(line, play, {})
    text = calibration.text_of(run)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    case.ended_well(run, what)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (line.name, what, "an error")
    assert not case.stages(run) and not operator.asked, (
        line.name, what, "a stage of a calibration was made, or a prompt asked", case.stages(run), operator.prompts())
    frames = paired(line, play, run, log, what)
    state = case.state_saved()
    assert state and state["status"] == "complete" and state["invalidation_id"] == reserved, (
        line.name, what, "the saved state", state)
    assert case.maps() == maps, (line.name, what, "the alignment was made again")
    left = standing(case)
    keeps = context.windows["turn_keeps"]
    assert left == {part: stood and keeps for part, stood in had.items()}, (
        line.name, what, "what a turn leaves of the mask, the still and the corners", had, left, keeps)
    return dict(first=first["frames"], frames=frames, had=had, left=left)


def whole(line, archives, what, render=True):
    """The window's whole line of a new game in one launch, as the baseline's window writes it: DriveGPT on,
    so a managed run; both dialogs on, each prompt answered; Render on under the embedded windows; the
    baseline's board, whose corners nobody has chosen, its page answered; the layout's variable; the
    calibration's owner by its word, its variable and the game's pending state; and the failure analysis'
    binding. With `archives`, a reading layout is saved in the game, so that the board is read at the corners
    the page saves. Without `render` the Render box is off: the window embeds its previews all the same, so
    the line keeps the render sink, the window's word and the previews' windows, names no channel to show,
    and is not paced. The game is staged and the launch's binding made; returns the owner and the window's
    state."""
    board = merged(BASELINES_BOARD, READS_A_BOARD) if archives else BASELINES_BOARD
    owner = line.staged(board=board)
    line.binding = uuid.uuid4().hex + uuid.uuid4().hex
    play = line.play(owner, archives=list(archives), render=render)
    assert play.managed() and play.capture_telemetry() and play.render == render and play.embedded, (
        line.name, "the state")
    words = window.words(play, line.settings())
    keeps = "--options=rink.scoreboard.readings.record=false"
    assert (keeps in words) == (not archives), (line.name, "Keep timeline's word")
    # What the Render box changes on the line of a window that embeds its previews: the channel it shows
    # first, and nothing of its sinks. The window writes its pace's word with Render on alone.
    sinks = ["RENDER", *archives]
    active = "--ui-preview-active=" + ("program" if render else "none")
    assert window.sinks(play) == sinks and "--enable-sinks=" + ",".join(sinks) in words and "--show" in words and (
        active in words and any(word.startswith("--ui-preview-windows=") for word in words)), (
            line.name, "the sinks and the channel of the window's line", window.sinks(play), words)
    assert "--render-realtime" not in words, (line.name, "the line is paced", words)
    if not render:
        # With Render off the line is the same whatever the normal-speed box says: not paced.
        paced = line.play(owner, archives=list(archives), render=False, realtime=True)
        assert window.words(paced, line.settings()) == words, (line.name, "Render off, at normal speed", words)
    return owner, play


def whole_played(line, owner, play, what, stands=0):
    """That line launched, to its end: the calibration under its prompts and the window's owner, the page
    behind the restart, the pairs under the preview, what the run published, and the records under the
    binding. With `stands` the page is left open for that many seconds before it is answered."""
    found = calibrated_under(line, play, owner, BOTH, what, page=answers_page(line, CORNERS, stands=stands),
                             managed=True)
    found.update(page=page_answered(line, CORNERS, what))
    found.update(binding=bound(line, what))
    return dict(found, published=published(line, play, found["frames"], what))


def whole_play(line):
    """The whole line without an export: the window's first Play of a new game. A managed run for the
    telemetry alone: the calibration is made under its prompts in the run's passes, Program asks for the
    board's corners at a page behind the restart, and the run publishes the play tracker's database and
    nothing else. The line names Keep timeline's word, `false`, and no timeline is kept."""
    what = "the window's first Play of a new game, whole"
    owner, play = whole(line, [], what)
    return whole_played(line, owner, play, what)


def whole_archive(line):
    """The whole line with the Program archive on, of a game whose settings hold a reading layout: the run
    publishes the archive, the database under its number and, where the program keeps one, the scoreboard's
    timeline, read at the corners the page saved."""
    what = "the window's first Play of a new game with the Program archive, whole"
    owner, play = whole(line, ["ENCODE_FILE"], what)
    return whole_played(line, owner, play, what)


def whole_off(line):
    """The whole line without an export and with Render off: the window's first Play of a new game on a desktop
    whose operator has switched the Render box off. The line has the render sink and the previews' windows,
    and names no channel to show; no channel says a first picture (`paired` holds that for a launch that shows
    none). The rest is `whole_play`'s: the calibration under its prompts, the page behind the restart,
    answered, the run to the window's stop, and the play tracker's database published alone."""
    what = "the window's first Play of a new game with Render off, whole"
    owner, play = whole(line, [], what, render=False)
    return whole_played(line, owner, play, what)


def whole_off_archive(line):
    """The whole line with the Program archive on and Render off, of a game whose settings hold a reading
    layout: the render sink beside the archive, no channel shown. The run publishes the archive, the database
    under its number and, where the program keeps one, the scoreboard's timeline."""
    what = "the window's first Play of a new game with the Program archive and Render off, whole"
    owner, play = whole(line, ["ENCODE_FILE"], what, render=False)
    return whole_played(line, owner, play, what)


def whole_begin(line):
    """`whole_play` FROM THE RECORDING'S BEGINNING, with its page answered at a person's pace. The baseline's
    window starts a game at its Playback start, which the baseline has at nought (`--start-time=00:00:00`);
    the other cases of the whole line start at the cases' own start, a minute in. From the beginning too the
    calibration is made in passes of its own, since the baseline's rink mask is of a selected time: the
    application says no record of a graph it kept or made again. The application's page then stands open for a
    minute and a half before its operator answers (the context's `stands`): no pair comes while it stands, the
    managed run under the finalizer and the preview's windows wait it out, and the run then plays to the
    window's stop and publishes the play tracker's database alone. The launcher's page is answered as it
    opens."""
    context = line.context
    line.start = 0
    what = "the window's first Play of a new game from the recording's beginning, whole, its page left open"
    owner, play = whole(line, [], what)
    assert "--start-time=00:00:00" in window.words(play, line.settings()), (
        line.name, "the window's start of a new game", window.words(play, line.settings()))
    stands = context.stands if context.application else 0
    found = whole_played(line, owner, play, what, stands=stands)
    text = calibration.text_of(line.run)
    kept = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)", text, re.M)
    assert not kept, (line.name, what, "the calibration was made in the graph the line asks for", kept)
    # How long the page stood, by the times its line and its answer's record were read at, and the pairs that
    # came meanwhile.
    announced = next(when for when, entry in line.log if PAGE(entry))
    committed = next(when for when, entry in line.log if entry.startswith(COMMITTED))
    stood = committed - announced
    assert stood >= stands, (line.name, what, "how long the page stood open", stood, stands)
    early = [when for when, entry in line.log if entry.startswith("HSTREAM_AMD_FRAME ") and when < committed]
    assert not early, (line.name, what, "a pair came while the page stood open", len(early), early[:3])
    return dict(found, stood=round(stood, 1), start=0)


def whole_stop(line):
    """The operator's Stop at the open page of `whole_archive`'s run: the window stops a run that has shown no
    picture yet by an interrupt. The calibration is complete by then, under the window's owner. Nothing is
    published: no archive, no database and no timeline stands in the game's directory, and no corners are
    saved. What the stopped run leaves is the same by either program (PAGE_STOP): its status, whether the game
    stays claimed, what the game's record of the run and the run's own manifest say, whether its working
    directory stands, and that it plays the pairs that were under way behind the stop. Then the window's same
    Play again, which is
    its Play of a calibrated game: under an owner the window reserves anew, with nothing of a calibration
    asked; the page again, answered, and the run publishes."""
    context, case = line.context, line.case
    what = "a Stop at the open page of the window's first Play with the Program archive"
    owner, play = whole(line, ["ENCODE_FILE"], what)
    answer = PAGE_STOP
    run, log, operator = launched(line, play, BOTH, stops_at_page(line), managed=True)
    text = calibration.text_of(run)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    assert line.watch.pages == 1, (line.name, what, "the page was not reached", text[-3000:])
    assert not run.left, (line.name, what, "a process is left", run.left)
    assert "MIOpen Error" not in text, (line.name, what, "MIOpen could not keep its kernels")
    # A program that plays pairs behind the stop plays the ones that were under way and no more: fewer than a
    # Play that was not stopped is told to stop at, every one behind the page, counted from the first, with the
    # channel's first picture and a last record that counts them.
    lines = [entry for _, entry in log]
    at_page = next(index for index, entry in enumerate(lines) if PAGE(entry))
    assert not any(entry.startswith("HSTREAM_AMD_FRAME ") for entry in lines[:at_page]), (
        line.name, what, "a pair was played before the page")
    behind = sum(1 for entry in lines if entry.startswith("HSTREAM_AMD_FRAME "))
    assert behind < STOPPED_AFTER, (line.name, what, "the stop at the page was not taken", behind)
    if behind:
        paired(line, play, run, log, what, least=1)
    # The calibration was complete before the page: it stays the window's owner's, and no corners are saved.
    case.solved_under(run, what, leveling=True, mask=True)
    state = case.state_saved()
    assert state and state["status"] == "complete" and state["invalidation_id"] == owner, (
        line.name, what, "the saved state", state)
    assert harness.scoreboard_corners(case.config) is None, (line.name, what, "a stopped selection saved corners")
    # Nothing is published.
    gained = sorted(path.name for path in set(case.game.iterdir()) - case.game_held)
    assert not gained, (line.name, what, "a stopped run published", gained)
    record = case.state / ("hstream-job-" + line.managed_run + ".yaml")
    receipt = (yaml.safe_load(record.read_text()) or {}).get("state") if record.is_file() else None
    directory = line.output / case.game.name / "runs" / line.managed_run
    working = directory.exists()
    manifest = directory / "run.yaml"
    marked = (yaml.safe_load(manifest.read_text()) or {}).get("state") if manifest.is_file() else None
    claimed = (case.state / "game-operation.yaml").exists()
    nothing_kept(line, what)
    # What the stopped run leaves: held once the Play that follows has been played, so that a program that
    # answers otherwise is still shown that Play.
    stopped = dict(code=run.code, receipt=receipt, run=marked, working=working, claimed=claimed,
                   plays=bool(behind))
    said = text[-3000:]
    print("=== %s: the stopped run leaves %s" % (line.name, json.dumps(stopped)), file=sys.stderr, flush=True)
    # The window's same Play again: the game is calibrated now.
    again = "the window's Play again, of the game the stopped run calibrated"
    reserved = line.reserved()
    line.binding = uuid.uuid4().hex + uuid.uuid4().hex
    play = line.play(reserved, stage=None, archives=["ENCODE_FILE"])
    maps = case.maps()
    run, log, operator = launched(line, play, {}, answers_page(line, CORNERS), managed=True)
    text = calibration.text_of(run)
    assert "does not yet support" not in text, (line.name, again, "the line was refused", text[-3000:])
    case.ended_well(run, again)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (line.name, again, "an error")
    assert not case.stages(run) and not operator.asked, (
        line.name, again, "a stage of a calibration was made, or a prompt asked", case.stages(run))
    frames = paired(line, play, run, log, again)
    assert case.maps() == maps and case.owner() == reserved, (line.name, again, "the calibration was touched")
    page = page_answered(line, CORNERS, again, restarted=False)
    found = dict(stopped=stopped, frames=frames, page=page, binding=bound(line, again),
                 published=published(line, play, frames, again))
    assert stopped == {part: answer[part] for part in stopped}, (
        line.name, what, "what the stopped run leaves", stopped, said)
    return found


def view_board(line):
    """The window's Play behind a saved view edit, of a game with the baseline's board: the game holds a request
    to frame its saved alignment again, which the desktop's own Save staged, and the corners of its board are
    nobody's. The window's line of that Play: the completion it asks for from the stage that frames, the
    request's owner by its word and its variable, and no prompt's variable, since a view edit is reviewed only
    where its review is asked; as the baseline's window writes it, under the embedded windows with the DriveGPT
    database on, which makes it a managed run for the telemetry alone, with the layout's variable and the
    failure analysis' binding, from the Playback start the game saves, which is the recording's beginning where
    the desktop's Save wrote the baseline's. The view is framed again in a pass of its own and the rink mask
    made in the next, the alignment kept; Program then asks for the board's corners at its first picture, at
    the selector's page, behind the record of its restart, and the case answers: the corners are the game's, on
    the stitched output of the view framed again. The run publishes the play tracker's database and nothing
    else."""
    return view_played(line, "the window's Play behind a saved view edit, the board's corners nobody's")


def view_corners(line):
    """`view_board` on a game whose file holds FOUR REAL CORNERS of its board beside the request. The desktop's
    Save of a changed view takes a game's corners out of its file, except where the alignment is kept and the
    framing is Auto crop: there they stay beside the request until the view is framed
    (StitchingCalibrationControls.cpp, PrepareStitchingCalibrationControlsLocked). The case gives the staged
    request such corners, by that key's lines alone: the ones a page had saved on the output the launch
    replaces. The view is framed in a pass of its own, which retires them with that output, so the graph that
    plays is handed none: at the page the game's file holds no corners, no pair stands ahead of the page, and
    the corners the game holds behind it are the ones chosen there, which are other ones, on the new output."""
    return view_played(line, "the window's Play behind a saved view edit, four real corners beside the request",
                       held=REPLACED_CORNERS)


def view_auto(line):
    """`view_corners` on the state the desktop's own Save leaves where the framing is Auto crop: the plan
    `auto_width`, staged on a base whose file holds four real corners, which that Save keeps beside the request
    (StitchingCalibrationControls.cpp). Nothing is written into the staged game: the corners are the ones the
    desktop left there. Under Auto crop the view that is framed is the content's crop, a canvas of another
    size than the one those corners were chosen on: from the staged request on the reference game both
    programs frame a canvas of 447 by 90, where the `width` request's is 1,418 by 464, and nothing is claimed
    here of whether that canvas is what an operator wants. The page refuses a corner outside the picture it
    shows, so the page's operator chooses other corners inside the canvas the game's maps record when the page
    is announced. On a panorama of that size neither program tracks a player there: the run's last record
    counts no observation of a track, and the play tracker's database, which holds Program's camera from the
    first frame with players, is held to the run's own count: its frames, and no row of the camera."""
    return view_played(line, "the window's Play behind a saved view edit under Auto crop, the corners the "
                       "desktop's Save kept beside the request", plan=STAGED_AUTO, kept=True)


def view_played(line, what, held=None, plan=STAGED_PLAN, kept=False):
    """The staged request of `plan` played by the window's line, its page answered; `held` are corners the
    game's file is given beside the request, or nothing where the board's corners are nobody's; with `kept`
    the staged game holds four real corners of its own beside the request, which the desktop's Save kept."""
    context, case = line.context, line.case
    staged = os.environ.get(STAGED)
    assert staged, (line.name, "this case plays a request the desktop staged: name the staged states' directory in "
                    + STAGED)
    source = Path(staged) / plan / "_hockeymon"
    assert (source / "config.yaml").is_file(), (line.name, "no staged state for the plan", plan, str(source))
    shutil.copytree(source, case.state, symlinks=True)
    state = case.state_saved() or {}
    request = state.get("reframe")
    assert request and state.get("status") == "pending" and state.get("stale_from") == "canvas", (
        line.name, "the staged state holds no pending request", state.get("status"), state.get("stale_from"))
    owner = request["desired_owner"]
    if kept:
        held = harness.scoreboard_corners(case.config)
        assert standing(case)["corners"] and len(held) == 4, (
            line.name, "the staged game holds no corners beside its request", held)
        assert (case.saved().get("stitching") or {}).get("projection_framing", {}).get("auto_crop") is True, (
            line.name, "the staged game's framing is not Auto crop")
    else:
        assert not standing(case)["corners"], (line.name, "the staged game's board has corners", case.config)
    # The page's operator chooses other corners than the game's file holds: under Auto crop, inside the canvas
    # of the view the launch framed, which the game's maps record when the page is announced.
    chosen = inside_the_canvas if kept else CORNERS if held != CORNERS else REPLACED_CORNERS
    if held is not None and not kept:
        harness.write_scoreboard_corners(case.config, held)
        assert harness.scoreboard_corners(case.config) == held and (case.state_saved() or {}).get("reframe"), (
            line.name, "the corners beside the request", harness.scoreboard_corners(case.config))
    # The two numbers the window holds the calibration to are the saved calibration's own, and the line starts
    # at the Playback start the desktop's Save wrote into the game: the window's control is the saved one.
    line.points = int(state.get("control_points", line.points))
    line.count = int(state.get("frame_count", line.count))
    line.start = (case.saved().get("playback") or {}).get("start_seconds", 0)
    maps, output = case.maps(), (case.saved().get("rink") or {}).get("stitched_output_generation")
    line.binding = uuid.uuid4().hex + uuid.uuid4().hex
    play = line.play(owner, stage="canvas", crop_dialog=False, leveling_dialog=False)
    assert play.managed() and play.capture_telemetry() and play.render and play.embedded and not play.archives, (
        line.name, "the state")
    assert "--options=rink.scoreboard.readings.record=false" in window.words(play, line.settings()), (
        line.name, "Keep timeline's word")
    # What the game's file holds for the board's corners when the page is announced.
    at_page = {}
    run, log, operator = launched(line, play, {}, answers_page(line, chosen, at_page), managed=True)
    # The corners the operator saved at the page, where a page came.
    chosen = at_page.get("chosen")
    frames = played(line, play, run, log, what)
    stages = case.stages(run)
    assert set(stages) == REFRAME | {MASK_STAGE} and set(stages.values()) == {"complete"}, (
        line.name, what, "the stages of a view framed again, and the mask's", stages)
    case.once(run, what)
    assert not operator.asked, (line.name, what, "a prompt was asked", operator.prompts())
    after = case.state_saved() or {}
    assert after.get("status") == "complete" and not after.get("reframe") and not after.get("stale_from") and (
        after.get("invalidation_id") == owner), (line.name, what, "the saved state after the view was framed", {
            key: after.get(key) for key in ("status", "stale_from", "invalidation_id")}, bool(after.get("reframe")))
    assert case.maps() != maps and case.saved()["rink"]["stitched_output_generation"] != output, (
        line.name, what, "the view was not made again")
    found = dict(frames=frames, page=page_answered(line, chosen, what), stages=sorted(stages),
                 binding=bound(line, what))
    if held is not None:
        # The corners of the view the launch replaced were retired before the page: the graph that plays was
        # handed none, and asked.
        assert "corners" in at_page and not at_page["corners"], (
            line.name, what, "the corners the game's file held at the page", at_page)
        assert chosen != held, (line.name, what, "the operator chose the corners the game's file held", chosen)
        found.update(held=held, at_page=at_page["corners"])
    tracked = True
    if kept:
        made = case.record()
        found.update(chosen=chosen, canvas=[int(made["canvas-width"]), int(made["canvas-height"])])
        # How many observations of a track the run's last record counts: the play tracker's database holds
        # Program's camera from the first frame with players, and none where the run tracked nobody.
        observed = re.findall(r"^HSTREAM_AMD_COMPLETE frames=\d+ track-observations=(\d+)",
                              calibration.text_of(run), re.M)
        assert len(observed) == 1, (line.name, what, "the run's last record", observed)
        tracked = int(observed[0]) > 0
        found.update(tracked=tracked)
    return dict(found, published=published(line, play, frames, what, tracked))


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("the window's lines that calibrate", "no such case", name)
    line = Line(context, name)
    began = time.monotonic()
    try:
        found = globals()[name](line)
    finally:
        calibration.keep_game(line.case)
    found.update(case=name, role=context.role, seconds=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    finalizer = next((a.split("=", 1)[1] for a in arguments if a.startswith("--finalizer=")), None)
    arguments = [a for a in arguments if a != "--one" and not a.startswith(("--launcher=", "--finalizer="))]
    if len(arguments) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    names = arguments[2:] or CASES
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-window-calibration-") as scratch:
        context = prompts.Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch,
                                  snapshot, launcher=str(Path(launcher).resolve()) if launcher else None,
                                  finalizer=str(Path(finalizer).resolve()) if finalizer else None)
        context.windows, context.stands = ANSWERS[context.role], PAGE_STANDS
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
    sys.exit(main())
