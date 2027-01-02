#!/usr/bin/env python3
"""The built hstream-cli-one, launched: what the one application answers on AMD at this unit, and that a
launch it refuses starts nothing.

    OneApplicationLaunchTest.py CLI CAPTURE LAUNCHER

amd_sides_test holds each AMD side by itself. This holds them in the program that is built, with the
application's own main and option table around them: the five words it answers (`--benchmark-backend` and
`--program-batch-capabilities`, which main answers itself, `--help`, `--version`, `--version-all`), each of
the application's 59 options given alone and given with a question word, a question word given as the value
of each option that takes one, the command lines the desktop sends, and the three words main answers through
a seam.

A launch asks a question only when every word of it is one. `--label -v` names a run `-v`: the option table
would take it, answer no version and go on to claim the game, so the start-up refuses it like any launch.

No GPU is needed. Each launch gets an environment made from nothing, with a home, settings, state, cache and
temporary directory of its own and no GStreamer plugin to load, and a game in that home, saved settings and
all. Every launch but a valid cleanup selects its runtime first, as the AMD launcher does: here that finds no
private runtime, and a launch that goes on to the application says so in one line of its log. A launch that
is refused at the start-up has to leave every one of its places as it was: it ends before diagnostics, before
GStreamer and before the game is claimed. One thing it can leave: where the launch names no registry for
GStreamer, the selection makes the directory of its own under the home, and one case holds that it is that
directory alone. What a launch writes elsewhere (/var/tmp, /dev/shm) this cannot see.

A command line that names a cleanup is the launcher's cleaner's or the launcher's parser's: it ends in the
start-up with the launcher's words, under diagnostics of its own, and those are read here: the name they are
kept under and what the log holds of the launch's lines and of its error. What the
cleaner does to a game is the launcher's clean test's, run against this program (amd_clean_only_one_test): a
valid cleanup here finds no game in its home.

CAPTURE is configurator_guard_one, the same application built to capture the configurator's document: of
the two programs it alone takes a launch that is given the place for the document.

From unit 24 the start-up opens one launch: a stitched playback of a saved game into a sink that discards,
for a game whose saved calibration is complete. That launch needs a device and is not made here (the
function-level test asks the start-up for it, the hardware harness plays it). What is made here is every
launch next to it that must stay refused, on a game that is complete and on games that are not, each leaving
its game and everything else as it was. LAUNCHER is the AMD launcher, hstream-cli: the options a playback's
line may hold are held to both programs' `--help`, which have to give each the same kind.

From unit 26 the start-up also opens Program into its archives (the Program archive, the 4K copy, the mobile
copy, the stitched archive), in a managed run too. Those launches need a device as well; what is made here is
what stays refused beside them: another sink among the archives.

From unit 31b the start-up also opens the rink map on an archive, a camera framed by the rink map, a detector
that passes frames by and an archive at the AMD launcher's own bitrate key. Those launches need a device too.
What is made here is what stays refused of each, in the launcher's words (a detector's interval the launcher's
admission refuses, what the launcher's resolver refuses of the framing's settings, a framed launch of a game
that has no rink map, what the launcher's resolver of its archives refuses of a line that names the key), and
each opened line with a setting of the calibration named beside it that no line may name, which is refused
for that setting: the start-up asks it behind them, so nothing before it refused the line. On a line with the
render sink each of the four is refused by its name, as no launch has played one beside a preview.

From unit 31c the start-up opens the detection benchmark's line and finishes the decode benchmark itself, as
the launcher's main does. The first needs a device; what is made here is what stays refused beside it, on a
game that is complete, in the launcher's words where the launcher's own benchmark would refuse the launch.
The decode benchmark is launched: it selects its runtime, starts its diagnostics and GStreamer, and in this
environment, where GStreamer has no plugin to load, ends at the check of the VA plugin, with the launcher's
line and status and the game as it was. LAUNCHER is asked the same and has to answer the same.

From unit 30a the start-up opens a launch of a game the application calibrates first: a new game, one whose
saved calibration is pending or short of a file or of its mask, and a line that asks for a calibration
(`--force-reconfigure`, `--stitching-calibration-with-ice-mask`, `--stitch-frame-time`,
`--clean-expected-invalidation-id`, eight settings of the calibration). Those launches need a device too
(amd_playing_sides_test asks the start-up for them, the calibration's cases play them). What is made here is
what stays refused beside them, and no launch here may go on: each is given a proxy that is not there, and the
test ends at a launch that reaches the application's stages. A benchmark makes no calibration: either
benchmark's line of a game the start-up sees calibrate is refused by the game's name.
"""
import hashlib
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

VERSION = ("deepstream-app version 9.2.0\n"
           "AMD backend: the batch layer of DeepStream 9.2.0, built from its published sources\n")
PREVIEW_RUN = "5f0b7b9e-3c1a-4d53-9e3b-0d8f3a1b2c4d"

# The application's option table: every long name, with a value where the option takes one. The table is
# PipelineApp.cpp's; the time limit's entry is the start-up seam's, in AMD's form.
OPTIONS = [
    ("--require-telemetry-replay",), ("--output-label", "x"), ("--label", "x"), ("--version",), ("--show",),
    ("--encode-job",), ("--show-stitching", "1.0"), ("--show-playtracker", "1.0"), ("--show-scaled", "1.0"),
    ("--render-window-id", "5"), ("--headless-render-video",), ("--render-realtime",), ("--ui-preview-realtime",),
    ("--stitching-calibration-only",), ("--benchmark-detection",), ("--benchmark-stitching-only",), ("--stitching-calibration-with-ice-mask",),
    ("--stitching-materialize-selected-frames",), ("--stitching-player-scan-output", "x"),
    ("--stitching-player-scan-reference", "x"), ("--stitching-player-scan-playback-start", "x"),
    ("--int8-sample-output", "x"), ("--int8-sample-count", "1"), ("--int8-sample-width", "1"),
    ("--int8-sample-height", "1"), ("--stitching-player-scan-interval-ms", "1"),
    ("--stitching-player-scan-frame-count", "1"), ("--ui-preview-windows", "program:1"),
    ("--web-preview-run-id", PREVIEW_RUN), ("--ui-preview-active", "program"), ("--source-render-window-ids", "1,2"),
    ("--stitch-rotate-degrees", "1.5"), ("--tiledtext",), ("--dump-pipeline-dot",), ("--version-all",),
    ("--gpu-id", "0"), ("--time-limit", "5"), ("--clip-end-time", "x"), ("--progress-ui",),
    ("--progress-bar-lines", "1"), ("--progress-ui-lines", "1"), ("--progress-ui-refresh-ms", "1"),
    ("--progress-ui-start-threshold", "1"), ("--progress-ui-graph",), ("--progress-ui-no-graph",),
    ("--progress-ui-no-capture",), ("--options", "x"), ("--cfg-file", "x"), ("--settings-overlay", "x"),
    ("--enable-sources", "x"), ("--enable-sinks", "x"), ("--game-id", "x"), ("--force-reconfigure",), ("--clean",),
    ("--clean-from-control-points",), ("--clean-expected-invalidation-id", "x"), ("--start-time", "x"),
    ("--stitch-frame-time", "x"), ("--input-uri", "x"),
]
ANSWERED = {"--version", "--version-all"}
# The two cleanups: a command line that names one is the AMD launcher's cleaner's.
CLEANUPS = {"--clean", "--clean-from-control-points"}
# One option of the table is not listed by `--help`: the application hides it.
HIDDEN = {"--ui-preview-realtime"}
# The words that ask the application about itself. A command line of these alone is a question.
QUESTIONS = ["--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all"]
# Options that ask for a mode which needs more than itself: the application's own test of the command line
# refuses them before the version is answered, in its own words, on either backend.
NEEDS_MORE = {
    "--benchmark-stitching-only": "The stitching benchmark needs a time limit and cannot run calibration, cleanup, "
                                  "scans, previews, pacing or publication",
    "--benchmark-detection": "The detection benchmark needs a time limit and cannot run calibration, cleanup, scans, "
                             "previews, pacing or publication",
    "--stitching-calibration-with-ice-mask": "--stitching-calibration-with-ice-mask requires "
                                             "--stitching-calibration-only",
    "--stitching-materialize-selected-frames": "Frame materialization requires --clean-expected-invalidation-id",
    "--stitching-player-scan-output": "Invalid player scan arguments: use a completed baseline, 2..16 frames and "
                                      "-t=1..300",
    "--stitching-player-scan-reference": "A wrapped player scan requires reference, Playback start and report path",
    "--stitching-player-scan-playback-start": "A wrapped player scan requires reference, Playback start and report "
                                              "path",
}
# The game each launch finds in its home: its saved settings, and the lock a claim takes.
GAME = {"_hockeymon/config.yaml": "game:\n  stitching:\n    frame_offsets:\n      left: 0\n      right: 0\n",
        "_hockeymon/.game-operation.lock": "",
        "_hockeymon/hm_project.pto": "# a calibration that a clean would delete\n"}

# What the desktop and the job script send: Play into a window with previews, Play into archives, a
# calibration, a clean and an encode job.
DESKTOP = [
    ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--options=pipeline.hmaudio.enable=1",
     "--render-window-id", "41943046", "--ui-preview-windows=program:41943047,stitched:41943048",
     "--ui-preview-active=program", "--render-realtime", "--progress-ui-lines=0"],
    ["--output-label=", "-g", "game", "--enable-sources=URI-MULTIPLE",
     "--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE",
     "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e", "-c", "ds_hockey_app_config.yaml",
     "-t=5"],
    ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--stitching-calibration-only",
     "--stitching-calibration-with-ice-mask"],
    ["-g", "game", "--clean"],
    ["--encode-job", "-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"],
]

# Unit 24: a saved game whose stitching calibration is complete, as far as the start-up reads it.
COMPLETE_SETTINGS = ("game:\n"
                     "  videos:\n"
                     "    left: [GX010107.MP4, GX020107.MP4]\n"
                     "    right: [GX010106.MP4]\n"
                     "  stitching:\n"
                     "    frame_offsets: {left: 1.062687, right: 0}\n"
                     "hstream_ui:\n"
                     "  stitching_calibration:\n"
                     "    status: complete\n"
                     "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n")
ALIGNMENT = ["hm_project.pto", "autooptimiser_out.pto", "mapping_0000.tif", "mapping_0000_x.tif",
             "mapping_0000_y.tif", "mapping_0001.tif", "mapping_0001_x.tif", "mapping_0001_y.tif", "left.png",
             "right.png", "stitching_canvas_provenance", "seam_file.png"]
# What a refusal for saved maps of another canvas width says beside it where the launch's choices of the solve
# are not the ones the layers below its line give (unit 30g, ViewEditLaunch.h): the test's games save a
# calibration that names no selection of its control points, which is the old one's.
OTHER_SOLVE = (": a choice of the solve is not the one the layers below the line give (the control points' "
               "selection: the launch's quality-coverage, the layers' legacy), so the configurator stages no view "
               "edit and the stitcher would make the alignment again from its input, under an owner it reserves: a "
               "solve, not a view edit")
# How a launch that names a setting of the calibration no line may name is refused, whichever of the two
# rules refuses it (a launch the start-up sees calibrate, or one it sees play): the key in it.
NAMES_A_SETTING = ("The AMD application does not yet support calibrating: the launch's options or overlay name "
                   "%s, ")
# The line the start-up opens for such a game, and the options such a line may hold, with whether each
# takes a value: twenty-three names, four of them with a letter. The rotation of the stitched output is among
# them from unit 30c: a line of another rotation than the saved output's turns that output.
PLAYBACK = ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"]
PLAYBACK_OPTIONS = {"--game-id": True, "--enable-sources": True, "--enable-sinks": True, "--start-time": True,
                    "--time-limit": True, "--clip-end-time": True, "--options": True, "--settings-overlay": True,
                    "--output-label": True, "--label": True, "--stitching-calibration-only": False,
                    # The terminal progress screen and what a line says of it (unit 27): four flags and
                    # four numbers.
                    "--progress-ui": False, "--progress-ui-graph": False, "--progress-ui-no-graph": False,
                    "--progress-ui-no-capture": False, "--progress-bar-lines": True, "--progress-ui-lines": True,
                    "--progress-ui-refresh-ms": True, "--progress-ui-start-threshold": True,
                    # A recording (unit 31a): the structural file a line may name, which has to be the one
                    # the launch reads anyway, and the flag that requires a replay of Program's line.
                    "--cfg-file": True, "--require-telemetry-replay": False,
                    # The detection benchmark's flag (unit 31c).
                    "--benchmark-detection": False,
                    # The rotation of the stitched output (unit 30c).
                    "--stitch-rotate-degrees": True}
PLAYBACK_LETTERS = {"-g": "--game-id", "-s": "--start-time", "-t": "--time-limit", "-c": "--cfg-file"}
# Unit 30a: what a line that calibrates may hold beside those, with whether each takes a value. One of them
# has a letter both tables share, `-f`, which no line takes: a line's letters are the four above.
CALIBRATION_OPTIONS = {"--stitching-calibration-with-ice-mask": False, "--force-reconfigure": False,
                       "--stitch-frame-time": True, "--clean-expected-invalidation-id": True}
# Unit 31g: the job's flag, which a line may hold bare, and the words a job's line is refused with where it
# is none the one application plays as a job (amd_sides/JobLaunch.h).
JOB_OPTIONS = {"--encode-job": False}
JOB_OUTSIDE_A_RUN = ("an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script "
                     "hstream-job exports")
JOB_WATCHED = ("watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job "
               "without --watch-program")
JOB_NO_ENCODER = ("an encode job's line that names a sink that is no file encoder (%s): a job writes archives alone "
                  "(ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, ENCODE_STITCHED_FILE)")
JOB_ON_THE_PANORAMAS_LINE = ("a Stitching Calibration encode job with a Program archive (--encode-job with "
                             "--stitching-calibration-only and %s): Stitching Calibration encoding jobs can only save "
                             "Archive Stitched")
JOB_BENCHMARK = "an encode job that is a benchmark (--encode-job with %s): %s"
JOB_SCANS = ("an encode job that scans for players (--encode-job with %s): a player scan writes its report and no "
             "archive")
JOB_MATERIALIZES = ("an encode job that materializes selected frames (--encode-job with "
                    "--stitching-materialize-selected-frames): Frame materialization cannot run previews, "
                    "publication, scans, masks or cleanup")
JOB_MAP_UNRESOLVED = ("a stitched-only job whose rink map's settings do not resolve: Invalid output.rink-map size, "
                      "position or pool-frames (2..32)")
# What the launcher's resolver says of a scoreboard camera's switch with no crop of the camera's picture
# beside it: the switch alone names no camera it can draw from.
NO_CROP = ("a Program launch the AMD launcher refuses: AMD scoreboard requires a saved polygon; select it before "
           "playback")
JOB_FILMED = ("an encode job with a scoreboard from its own camera (--encode-job with rink.scoreboard.camera.enabled): "
              "no launch has played a job with a scoreboard's camera")
JOB_CALIBRATES = ("an encode job of a game that would be calibrated first: game (%s): a job plays a saved alignment, "
                  "and makes a rink mask only where it is of a selected time, in passes of its own")
# A job that calibrates while a prompt's variable asks for its prompt is refused by the job's name (unit 31j):
# under a finalizer nobody answers, and the stitching library waits for an answer with no deadline.
JOB_UNDER_A_PROMPT = ("an encode job of a game that would be calibrated first: game (%s): a job has no operator to "
                      "answer a calibration's prompt (%s)")
JOB_MASK_UNREVIEWED = ("the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its "
                       "review (rink.mask_frame.manually_reviewed)")
# A job that turns the saved output is its line's launch that turns (unit 31j): Program's job, whose corners the
# turn retires, would ask for them at a page behind the mask's passes, under its archive.
JOB_MAKES_NO_MASK = ("an encode job of a game that would be calibrated first: game (%s): the launch's settings "
                     "switch the stitcher's own rink mask off "
                     "(pipeline.hmstitcher.private-properties.calibrate-field-mask), so the application would make "
                     "none and the job would play without one")
# A job whose board has no corners behind a calibration, with nobody to ask (unit 30d): no launch with the
# job's flag has come to a first picture without corners behind the mask's passes or a turn.
JOB_NOBODY_BEHIND = ("an encode job whose scoreboard has no corners behind a calibration, with nobody to ask "
                     "(--encode-job with %s=1): the launch draws or reads a scoreboard, and Program of game would "
                     "come to its first picture without corners once the game is calibrated; no launch has played a "
                     "job there")
JOB_NOBODY_BEHIND_A_TURN = ("an encode job whose scoreboard has no corners behind a turn of the saved output, with "
                            "nobody to ask (--encode-job with %s=1): the launch draws or reads a scoreboard, and "
                            "Program of game would come to its first picture without corners once the turned output's "
                            "rink mask is made; no launch has played a job there")
# The page behind a turn in a managed run with no preview, which a job's run is: the managed run's refusal, in
# the turn's words.
TURNS_TO_A_PAGE_IN_A_RUN = (
    "selecting the scoreboard's corners behind a turn of the saved output in a managed run: the launch draws or "
    "reads a scoreboard, and Program of game would ask for its corners at its first picture once the turned "
    "output's rink mask is made; ")
# The sentence ends with what the launch is: one with no preview, as a job is and a run into archives alone.
TURNS_TO_A_PAGE_UNDER_A_MANIFEST = TURNS_TO_A_PAGE_IN_A_RUN + (
    "the launch has no preview, and no launch of the one application has played that page under a manifest "
    "without one")
JOB_TURNS_TO_A_PAGE = TURNS_TO_A_PAGE_UNDER_A_MANIFEST
# Hugin's tools, each named by its variable as a program every host has: a launch the start-up sees solving is
# asked for the tools a solve runs, and this test does not depend on Hugin being installed.
TOOLS = {name: "/bin/true" for name in ("HM_PTO_GEN", "HM_AUTOOPTIMISER", "HM_PANO_MODIFY", "HM_PANO_TRAFO",
                                        "HM_NONA", "HM_ENBLEND")}
# Unit 25: Program into the sink that discards is the playback's line without the stage's flag, for a game
# that also has its rink mask, the frame the mask was made from and a record of its maps that reads.
PROGRAM = ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"]
# Unit 26: Program into its archives is the same line with the archives' sinks named.
PROGRAM_OF = ["-g", "game", "--enable-sources=URI-MULTIPLE"]
ARCHIVES = "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE"
STITCHED = "ENCODE_STITCHED_FILE"
# A calibrated game as a calibration leaves one (unit 30a: the start-up decides by the mask's record whether the
# application would play the mask): the stitched output the mask is of, the time of the mask's frame, each
# camera's frame and the frame it keeps, which program_game puts into the store.
KEPT_FRAME = "a" * 64
PROGRAM_SETTINGS = (COMPLETE_SETTINGS +
                    "    rink_mask_status: complete\n"
                    "rink:\n"
                    "  stitched_output_generation: an-output\n"
                    "  mask_frame: {selection: '-00:00:01', recording_time_ns: 100000000, sources: [{video: "
                    "GX010107.MP4, seconds: 0.1}, {video: GX010106.MP4, seconds: 0.1}], input_id: " +
                    KEPT_FRAME + "}\n")
CANVAS = ("version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
          "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
          "max-canvas-dimension-applied=0\n")


def complete_game(settings=COMPLETE_SETTINGS, without=()):
    files = {"_hockeymon/" + name: "alignment\n" for name in ALIGNMENT if name not in without}
    if settings is not None:
        files["_hockeymon/config.yaml"] = settings
    return files


def program_game(settings=PROGRAM_SETTINGS, without=(), canvas=CANVAS):
    files = complete_game(settings, without)
    if "rink_mask_0.png" not in without:
        files["_hockeymon/rink_mask_0.png"] = "a mask\n"
    # The frame a mask of a selected time keeps, as the stitching library's store holds one.
    kept = "_hockeymon/rink-mask-input/%s/" % KEPT_FRAME
    files[kept + "manifest.yaml"] = "a manifest\n"
    files[kept + "input.tiff"] = "a frame\n"
    files[kept + ".rink-mask-input"] = "hstream-rink-mask-input-v1\n"
    if "stitching_canvas_provenance" not in without:
        files["_hockeymon/stitching_canvas_provenance"] = canvas
    return files


def option_table(usage):
    """The options a program's `--help` lists: for each long name, its letter, if it has one, and whether it
    takes a value."""
    table = {}
    for line in usage.splitlines():
        if not line.startswith("  -"):
            continue
        names = line.strip().split("  ")[0].split(", ")
        long_name = names[-1].split("=")[0]
        table[long_name] = (names[0] if len(names) == 2 else None, "=" in names[-1])
    return table


failures = []
launches = 0


def expect(condition, what):
    if not condition:
        failures.append(what)
        print("FAILED:", what, flush=True)


def refusal(function, what):
    return f"The AMD application does not yet support {what} ({function})\n"


def line_forms():
    """The one application's reading of a launch's words for the forms it does not take (LineForms.py, unit
    31h): the line the start-up says of one, or nothing."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("line_forms", Path(__file__).with_name("LineForms.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


FORMS = line_forms()


def refused_as_a_launch(arguments):
    """What the start-up says of a line it reads no playback of: the form of it that the application does not
    take, by its name and with what to write instead, or, where no word of it is one, the launch by its
    words. Every line this test sees refused so holds the Python reading to the built program."""
    asked = ": " + " ".join(arguments) if arguments else ""
    return FORMS.named(arguments) or refusal("hm::application::StartUp", "starting a launch" + asked)


def listed(root, names):
    """Every file and directory below the named places of `root`, with what a file holds and when it changed."""
    found = {}
    for name in names:
        for path in sorted((root / name).rglob("*")):
            status = path.lstat()
            content = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else ""
            found[str(path.relative_to(root))] = (status.st_size, status.st_mtime_ns, content)
    return found


# How many of the logs that were read the writer finished, and how many it did not.
logs = {"finished": 0, "cut": 0}


def log_holds(session, category, expected):
    """Whether the diagnostics' log of `session` holds exactly the records `expected` under `category`, and
    the records it holds there. Each record is a time, a thread, a category and a message, in which the end
    of a line that was said is a space. The log's writer is a thread no producer waits for. A record that
    meets it at the queue is dropped and counted, and the log then says how many were: a log that says so is
    not held to its records. Nor is a log the writer did not finish. The process gives the writer a tenth of
    a second at its exit, and on a busy host the last records miss it. The last record of all is the exit's
    own, which the writer puts into the breadcrumbs beside the log, after every record before it: a session
    whose breadcrumbs lack it was cut."""
    def records(name):
        path = session / name if session is not None else None
        if path is None or not path.is_file():
            return None, ""
        text = path.read_text()
        return [line.split(" ", 3) for line in text.splitlines()], text

    found, text = records("events.log")
    if found is None:
        return False, []
    held = [record[3].rstrip() for record in found if len(record) == 4 and record[2] == category]
    crumbs, _ = records("breadcrumbs.log")
    finished = any(len(record) == 4 and record[2] == "process-exit" for record in crumbs or [])
    logs["finished" if finished else "cut"] += 1
    return held == expected or "diagnostics dropped-records=" in text or not finished, held


class Launch:
    """One launch in a tree of its own, with a game in its home unless it is given none. `made` is every path
    of its home, settings, state, cache, temporary directory and working directory that is new, gone or
    changed after it; `notes` the lines it says of the runtime's selection; `diagnostics` how often it says
    where its diagnostics are, and `session` that place."""

    def __init__(self, cli, root, arguments, more=None, game=True):
        global launches
        launches += 1
        self.root = Path(tempfile.mkdtemp(dir=root))
        kept = ("home", "config", "state", "cache", "tmp", "work")
        places = {name: self.root / name for name in kept + ("plugins",)}
        for place in places.values():
            place.mkdir()
        # A game given as its files is that game; any other true value is the plain one. A name that begins
        # with `~/` is a file of the launch's home and not of the game: the account's settings.
        for name, text in (game if isinstance(game, dict) else GAME).items() if game else ():
            path = places["home"] / name[2:] if name.startswith("~/") else places["home"] / "Videos" / "game" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        before = listed(self.root, kept)
        environment = {
            "PATH": "/usr/bin:/bin",
            "HOME": str(places["home"]),
            "TMPDIR": str(places["tmp"]),
            "XDG_CONFIG_HOME": str(places["config"]),
            "XDG_STATE_HOME": str(places["state"]),
            "XDG_CACHE_HOME": str(places["cache"]),
            # GStreamer starts in the option parse of a launch that goes on: it finds no plugin to load.
            "GST_PLUGIN_SYSTEM_PATH_1_0": str(places["plugins"]),
            "GST_REGISTRY_1_0": str(places["cache"] / "registry.bin"),
            "GST_REGISTRY_FORK": "no",
            # A launch that goes further than its row expects fetches nothing: its proxy is not there.
            **{name: "http://127.0.0.1:9" for name in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY",
                                                       "ALL_PROXY")},
            "no_proxy": "127.0.0.1,localhost",
        }
        # A proxy that is not there: a launch that goes further than this test expects fetches no model into
        # its empty home.
        environment.update({name: "http://127.0.0.1:9"
                            for name in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY")})
        environment["no_proxy"] = "127.0.0.1,localhost"
        environment.update(more or {})
        # A variable given as None is one the launch does not have.
        environment = {name: value for name, value in environment.items() if value is not None}
        self.home = places["home"]
        done = subprocess.run([cli, *arguments], cwd=places["work"], env=environment, capture_output=True,
                              text=True, timeout=120)
        self.status, self.out = done.returncode, done.stdout
        # No launch of this test goes on into the application's stages: one that did would need a device, and
        # its first stage looks for the models. The test ends at such a launch, so that a row which lets a
        # line through is found at its first launch and not at every one after it.
        if any(sign in done.stdout + done.stderr for sign in
               ("HSTREAM_TIMING scope=startup step=assets", "Downloading pretrained asset")):
            raise SystemExit("a launch of this test went on into the application: " + " ".join(arguments))
        # The line that says where the diagnostics of a launch that has them are kept is the application's,
        # and the lines of the runtime's selection are the start-up's record, said once diagnostics run.
        lines = done.stderr.splitlines(keepends=True)
        self.diagnostics = sum(line.startswith("HStream diagnostics: ") for line in lines)
        self.session = next((Path(line[len("HStream diagnostics: "):].rstrip("\n")) for line in lines
                             if line.startswith("HStream diagnostics: ")), None)
        self.notes = [line for line in lines if line.startswith("AMD runtime: ")]
        self.held = []
        self.err = "".join(line for line in lines if not line.startswith(("HStream diagnostics: ", "AMD runtime: ")))
        after = listed(self.root, kept)
        self.made = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))

    def logged(self, category, expected):
        """Whether the diagnostics' log holds exactly the records `expected` under `category`, as
        `log_holds` reads a log."""
        holds, self.held = log_holds(self.session, category, expected)
        return holds

    def noted(self):
        """Whether the log has the one note of a selection that found no private runtime in this home."""
        return (len(self.notes) == 1 and self.diagnostics == 1 and
                self.notes[0].startswith("AMD runtime: no private VA runtime: ") and
                self.notes[0].endswith(". `make perf-rocm` prepares the private builds.\n") and
                (f" under {self.home}/.hstream. " in self.notes[0] or "os-release" in self.notes[0]))


def main():
    cli, capture, launcher = (os.path.abspath(path) for path in sys.argv[1:4])
    root = os.environ.get("TEST_TMPDIR") or tempfile.mkdtemp()

    def launch(*arguments, program=cli, game=True, **more):
        return Launch(program, root, list(arguments), more, game)

    def game_untouched(run, name):
        changed = [path for path in run.made if path.startswith("home/Videos")]
        expect(changed == [], f"{name}: the game is left as it was: {changed}")

    def refused_at_the_start(arguments, program=cli, **more):
        run = launch(*arguments, program=program, **more)
        words = refused_as_a_launch(list(arguments))
        name = " ".join(arguments) or "(no argument)"
        expect(run.status == 78, f"{name}: a refused launch ends with 78, not {run.status}")
        expect(run.err == words, f"{name}: the start-up refuses it by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: a refused launch leaves its game and everything else as it was: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    def not_taken_at_the_start(arguments, what, write, **more):
        """A launch the start-up refuses as a form the application does not take, which it reads from more
        than the line's words (its sinks as a set, its settings, its environment): the second form of words,
        and everything as it was."""
        run = launch(*arguments, **more)
        name = " ".join(arguments)
        expect(run.status == 78, f"{name}: a refused launch ends with 78, not {run.status}")
        expect(run.err == FORMS.sentence(what, write), f"{name}: the start-up names the form: {run.err!r}")
        expect(run.out == "" and run.made == [] and (run.notes, run.diagnostics) == ([], 0),
               f"{name}: a refused launch prints nothing, leaves everything as it was and has no log: {run.made}")

    def turned_down(arguments, words, **more):
        """A command line that names a cleanup and that the launcher's parser turns down: the parser's words
        and the launcher's status, under diagnostics of its own, with its runtime selected and the game as
        it was."""
        run = launch(*arguments, **more)
        name = " ".join(arguments)
        expect((run.status, run.out, run.err) == (1, "", f"hstream-cli: {words}\n"),
               f"{name}: the launcher's parser ends it: {run.status} {run.out!r} {run.err!r}")
        expect(run.noted(), f"{name}: a cleanup that is none selected its runtime and has a log: {run.notes}")
        game_untouched(run, name)
        # Its diagnostics are the launcher's: kept under the launcher's name, with what the launch said
        # through GLib and its error.
        expect(run.session is not None and "-hstream-cli-" in run.session.name,
               f"{name}: the diagnostics are kept under the launcher's name: {run.session}")
        said = [f"HStream diagnostics: {run.session}"] + [note.rstrip("\n") for note in run.notes]
        expect(run.logged("stderr", said), f"{name}: the log holds the lines the launch said through GLib: {run.held}")
        expect(run.logged("amd-error", [words]), f"{name}: the log holds the error: {run.held}")
        return run

    def decoded(arguments, program=cli, **more):
        """The decode benchmark's line: finished by the start-up as the launcher's main finishes it. The
        runtime is selected, diagnostics start under the launcher's name, GStreamer starts, and the VA plugin
        has to be there: in this environment GStreamer has no plugin to load, so the check ends the launch
        with its own line and the launcher's status, before the benchmark reads its command line. Nothing is
        printed, the game is as it was, and what is new is the launch's diagnostics, under its state home, and
        at most what GStreamer keeps under its cache home."""
        run = launch(*arguments, program=program, **more)
        name = " ".join(arguments) + (" (the launcher)" if program == launcher else
                                      " (the capture program)" if program == capture else "")
        expect((run.status, run.out, run.err) ==
               (1, "", "NOT_FOUND: GStreamer plugin va is missing from the registry\n"),
               f"{name}: the check of the VA plugin ends the decode benchmark: {run.status} {run.out!r} {run.err!r}")
        expect(run.noted(), f"{name}: the decode benchmark selected its runtime and has one log: {run.notes}")
        game_untouched(run, name)
        # The session's name whole: the launcher's name stands between the time and the six characters of
        # the directory's own, so a name that only begins with the launcher's is another name.
        expect(run.session is not None and
               re.fullmatch(r"run-[0-9]+-hstream-cli-[A-Za-z0-9]{6}", run.session.name) is not None,
               f"{name}: the diagnostics are kept under the launcher's name: {run.session}")
        said = [f"HStream diagnostics: {run.session}"] + [note.rstrip("\n") for note in run.notes]
        expect(run.logged("stderr", said), f"{name}: the log holds the lines the launch said through GLib: {run.held}")
        places = {path.split("/")[0] for path in run.made}
        expect("state" in places and places <= {"cache", "state"},
               f"{name}: what is new is under the launch's state and cache alone: {sorted(places)} {run.made[:6]}")
        expect(any(path.startswith("state/hstream/diagnostics/run-") for path in run.made),
               f"{name}: the launch's diagnostics are under its state home: {run.made[:6]}")
        return run

    def cleaned(arguments, game="game", more_words="", diagnostics=1, **more):
        """A valid cleanup: the launcher's cleaner, which selects no runtime. It finds no game in this home,
        and says so in the launcher's words."""
        run = launch(*arguments, game=False, **more)
        name = " ".join(arguments)
        words = f"NOT_FOUND: Cannot lock config outside an existing game directory: {run.home}/Videos/{game}"
        expect((run.status, run.out) == (1, "") and run.err.startswith(f"hstream-cli: {words}\n" + more_words) and
               (more_words != "" or run.err == f"hstream-cli: {words}\n"),
               f"{name}: the launcher's cleaner ends it: {run.status} {run.out!r} {run.err!r}")
        expect((run.notes, run.diagnostics) == ([], diagnostics),
               f"{name}: a valid cleanup has its own log and selects no runtime: {run.notes} {run.diagnostics}")
        if diagnostics:
            expect("-hstream-cli-" in run.session.name,
                   f"{name}: the diagnostics are kept under the launcher's name: {run.session}")
            expect(run.logged("stderr", [f"HStream diagnostics: {run.session}"]),
                   f"{name}: the log holds the line the launch said through GLib: {run.held}")
            expect(run.logged("amd-error", [words]), f"{name}: the log holds the error: {run.held}")
        return run

    # The questions.
    run = launch("--benchmark-backend")
    expect((run.status, run.out, run.err) == (0, "amd\n", ""),
           f"--benchmark-backend: {run.status} {run.out!r} {run.err!r}")
    expect(run.made == [] and run.notes == [], f"--benchmark-backend leaves nothing: {run.made} {run.notes}")
    run = launch("--program-batch-capabilities")
    expect((run.status, run.out, run.err) == (0, "program-headless-v1\n", ""),
           f"--program-batch-capabilities: {run.status} {run.out!r} {run.err!r}")
    expect(run.made == [], f"--program-batch-capabilities leaves nothing: {run.made}")
    for word in ("--version", "-v"):
        run = launch(word)
        expect((run.status, run.out, run.err) == (0, VERSION, ""), f"{word}: {run.status} {run.out!r} {run.err!r}")
        game_untouched(run, word)
        # A question selects its runtime as any launch does, and its log says what the selection found.
        expect(run.noted(), f"{word}: the log has the runtime's note, once: {run.notes}")
        expect(not any(path.startswith("home/") for path in run.made), f"{word}: nothing is made in the home: {run.made}")
    # A runtime that is named and cannot be used ends a question before it is answered, in one line.
    run = launch("--version", HSTREAM_AMD_VA_RUNTIME="/no-such-va-runtime")
    expect((run.status, run.out) == (78, "") and run.made == [] and
           run.err == "hstream-cli runtime setup failed: FAILED_PRECONDITION: HSTREAM_AMD_VA_RUNTIME names an "
           "unusable runtime, /no-such-va-runtime: it has no lib/libgstva-1.0.so.0\n",
           f"--version with an unusable runtime: {run.status} {run.err!r} {run.made}")
    run = launch("--version-all")
    lines = run.out.splitlines(keepends=True)
    expect(run.status == 0 and "".join(lines[:2]) == VERSION and len(lines) == 3 and lines[2].startswith("GStreamer "),
           f"--version-all: {run.status} {run.out!r}")
    game_untouched(run, "--version-all")

    # The option table is the application's, introduced with AMD's words, and has every option.
    for word in ("--help", "-h"):
        run = launch(word)
        expect(run.status == 0 and run.err == "", f"{word}: {run.status} {run.err!r}")
        expect(run.out.startswith("Usage:\n  hstream-cli-one [OPTION…] — the one application, built for AMD\n"),
               f"{word}: the first lines: {run.out[:120]!r}")
        for option in OPTIONS:
            listed = any(line.strip().split("  ")[0].split(", ")[-1].split("=")[0] == option[0]
                         for line in run.out.splitlines() if line.startswith("  -"))
            expect(listed != (option[0] in HIDDEN), f"{word} lists {option[0]}: {listed}")
        expect("  -t, --time-limit=SECONDS|HH:MM:SS" in run.out, f"{word}: the time limit in AMD's form")
    expect(len(OPTIONS) == 59 and len({option[0] for option in OPTIONS}) == 59, "the table has 59 options")

    # Each option alone: the two that ask the version are answered; the two that name a cleanup are the
    # launcher's parser's, which wants a game for one; every other launch is refused at the start-up, by
    # name, and leaves its game and everything else as it was.
    refused_at_the_start([])
    for option in OPTIONS:
        if option[0] in CLEANUPS:
            turned_down(list(option), "INVALID_ARGUMENT: --game-id is required")
        elif option[0] not in ANSWERED:
            refused_at_the_start(list(option))
    # The desktop's command lines: its clean is a valid cleanup. It selects no runtime: its log has no note
    # of one, and a runtime that cannot be used does not stop it.
    for arguments in DESKTOP:
        if "--clean" in arguments:
            cleaned(arguments)
            cleaned(arguments, HSTREAM_AMD_VA_RUNTIME="/no-such-va-runtime")
            # With diagnostics switched off it says nothing of them, and cleans as before.
            cleaned(arguments, diagnostics=0, HSTREAM_DIAGNOSTICS_DISABLE="1")
            # A cleanup that fails records the failure of a managed run's publication, as the launcher
            # does for any launch that fails. Here the manifest that is named is none, and it says so.
            cleaned(arguments, more_words="hstream-cli could not record failed publication: ",
                    HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.yaml"))
        elif "--stitching-calibration-with-ice-mask" in arguments:
            # The desktop's calibration under a window is a line the start-up reads (unit 30b): the stitched
            # monitor with the mask's flag, which calibrates in the launch's own graph or in passes. A launch
            # of it that goes on needs a device. Here its game is not there, and it is refused for the game:
            # nothing of the line was refused before the game is looked for.
            run = launch(*arguments, game=False)
            expect((run.status, run.out, run.made, run.notes, run.diagnostics) == (78, "", [], [], 0) and
                   run.err == refusal("hm::application::StartUp",
                                      "a game that is not there: game is no directory under the games' root"),
                   f"the desktop's calibration under a window: {run.status} {run.err!r} {run.made}")
        elif "-c" in arguments:
            # The desktop's Play into archives is a line since its two more words are a line's (the calibration's
            # owner, unit 30a; the structural file's letter, unit 31a): refused by name for the structural file
            # it names, which is the bundled one only where a launch starts beside it.
            run = launch(*arguments)
            expect((run.status, run.out, run.made, run.notes, run.diagnostics) == (78, "", [], [], 0) and
                   run.err == refusal("hm::application::StartUp", "a structural file of the launch's own (--cfg-file "
                                      "ds_hockey_app_config.yaml): the one application for AMD reads the bundled "
                                      "ds_hockey_app_config.yaml alone"),
                   f"the desktop's Play into archives: {run.status} {run.err!r} {run.made}")
        elif "--encode-job" in arguments:
            # The job script's line is a line since the job's flag is a line's word (unit 31g): started as it
            # is here, with no manifest, it is refused by name before anything of the game is read.
            run = launch(*arguments)
            expect((run.status, run.out, run.made, run.notes, run.diagnostics) == (78, "", [], [], 0) and
                   run.err == refusal("hm::application::StartUp", JOB_OUTSIDE_A_RUN),
                   f"the job script's line with no manifest: {run.status} {run.err!r} {run.made}")
        else:
            refused_at_the_start(arguments)
    # A cleanup the launcher's parser turns down ends with the parser's words and never reaches the
    # application's own cleaner, which is what the application's option table would make of the line.
    turned_down(["-g", "game", "--clean", "--gpu-id", "0"], "INVALID_ARGUMENT: Unknown option --gpu-id")
    turned_down(["-g", "game", "--clean=1", "--no-such-option"], "INVALID_ARGUMENT: Unknown option --no-such-option")
    # A question's word beside a cleanup does not make the line a question: the launcher's parser, which
    # has neither word, turns it down, and the start-up prints no usage of its own.
    turned_down(["-g", "game", "--clean", "--version"], "INVALID_ARGUMENT: Unknown option --version")
    turned_down(["-g", "game", "--clean", "--help"], "INVALID_ARGUMENT: Unknown option --help")
    turned_down(["--version", "--clean"], "INVALID_ARGUMENT: Unknown option --version")
    # A cleanup with a question's word as an option's value is a valid cleanup, the launcher's: the label is
    # that word. It does not go on to the application as a question would.
    # One of the words is no label: a label holds letters, numbers, spaces, hyphens and underscores, so the
    # parser turns that line down.
    for word in QUESTIONS:
        if word == "-?":
            turned_down(["-g", "game", "--clean", "--label", word], "INVALID_ARGUMENT: Output label accepts only "
                        "ASCII letters, numbers, spaces, hyphens and underscores")
        else:
            cleaned(["-g", "game", "--clean", "--label", word])
    # A launch with a question's word as an option's value is a launch, and one with a cleanup's word as an
    # option's value is neither a cleanup nor let through: both are refused at the start-up and leave their
    # game as it was, the second in the capture program too, where the application would read the line with
    # its own table.
    for words in (["-g", "game", "--enable-sinks=FAKE", "--label", "-v"],
                  ["-g", "game", "--enable-sinks=FAKE", "--options", "--help"],
                  ["--version", "-g", "game"],
                  ["-g", "game", "--enable-sinks=FAKE", "--label", "--clean"],
                  ["-g", "--clean-from-control-points", "--enable-sinks=FAKE"]):
        refused_at_the_start(words)
        refused_at_the_start(words, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=os.path.join(root, "nowhere"))
    for words in (["-g", "game", "--enable-sinks=FAKE", "--label", "--clean"],
                  ["-g", "--clean-from-control-points", "--enable-sinks=FAKE"],
                  # A capture that asks for the game to be configured anew would have the application clean
                  # the game by its own route: the capture program does not take it.
                  ["-g", "game", "--enable-sinks=FAKE", "--force-reconfigure"],
                  ["-g", "game", "--enable-sinks=FAKE", "-f"]):
        refused_at_the_start(words, program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=os.path.join(root, "nowhere"))
    # The place for the configurator's document makes a launch a capture in the program built to capture,
    # and in no other. The launch here is one the application's own reading refuses, before any game.
    place = os.path.join(root, "capture")
    os.makedirs(place, exist_ok=True)
    mask = ["-g", "game", "--enable-sinks=FAKE", "--stitching-calibration-with-ice-mask"]
    refused_at_the_start(mask, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
    refused_at_the_start(mask, program=capture)
    refused_at_the_start(mask, program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT="")
    run = launch(*mask, program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
    expect((run.status, run.out) == (3, "") and run.noted() and
           run.err == f"INVALID_ARGUMENT: {NEEDS_MORE['--stitching-calibration-with-ice-mask']}\n",
           f"the capture program takes a launch that has the place: {run.status} {run.out!r} {run.err!r}")
    game_untouched(run, "a capture the application refuses")
    expect(os.listdir(place) == [], "and nothing is captured of a launch the application refuses")
    run = launch("--benchmark-backend", program=capture)
    expect((run.status, run.out) == (0, "amd\n"), f"the capture program's backend: {run.out!r}")
    for arguments in (["--versions"], ["--tensorrt-runtime-info", "x"], ["--resolve-engine-path"]):
        refused_at_the_start(arguments)
    # The decode benchmark (unit 31c) is finished by the start-up, whatever follows its word: the benchmark
    # reads its own command line, and here the check of the VA plugin comes first. The capture program
    # finishes it too, with the place for a document or without, and the launcher answers the same line the
    # same way.
    for arguments in (["--benchmark-decode"], ["--benchmark-decode", "game"],
                      ["--benchmark-decode", "game", "--frames=5"], ["--benchmark-decode", "game", "--seconds=1"]):
        ours = decoded(arguments)
        theirs = decoded(arguments, program=launcher)
        expect((ours.status, ours.out, ours.err) == (theirs.status, theirs.out, theirs.err),
               f"{' '.join(arguments)}: the application answers as the launcher does")
        decoded(arguments, program=capture)
        decoded(arguments, program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=os.path.join(root, "nowhere"))
    # A runtime that is named and cannot be used ends the decode benchmark as it ends every launch: one line,
    # the status of a launch that cannot be made, no diagnostics and nothing made.
    run = launch("--benchmark-decode", "game", HSTREAM_AMD_VA_RUNTIME="/no-such-va-runtime")
    expect((run.status, run.out, run.notes, run.diagnostics, run.made) == (78, "", [], 0, []) and
           run.err == "hstream-cli runtime setup failed: FAILED_PRECONDITION: HSTREAM_AMD_VA_RUNTIME names an "
           "unusable runtime, /no-such-va-runtime: it has no lib/libgstva-1.0.so.0\n",
           f"the decode benchmark with an unusable runtime: {run.status} {run.err!r} {run.made}")
    # The launches above name a registry for GStreamer. Where none is named the runtime's selection makes
    # the directory of the one it selects, under the home, as in the AMD launcher: that is what a refused
    # launch leaves there, and all it leaves.
    run = launch("-g", "game", "--enable-sinks=RENDER", GST_REGISTRY_1_0=None)
    expect((run.status, run.out, run.notes, run.diagnostics) == (78, "", [], 0) and
           run.err == refused_as_a_launch(["-g", "game", "--enable-sinks=RENDER"]) and
           run.made == ["home/.hstream", "home/.hstream/gstreamer-1.0"],
           f"a refused launch with no registry named leaves the registry's directory alone: {run.status} "
           f"{run.err!r} {run.made}")

    # Each option with a question word beside it is a launch, in either order: the option table would take
    # the option and answer the version, and with another option's value in the word's place it would not.
    # So the application refuses it at the start-up like any other. The capture program takes such a launch
    # where it is given the place for the document, and there the application's own table reads it: the
    # table takes the option and the version is answered. One the application refuses there itself: preview
    # windows ask the side for the preview's renderer before the version, which the start-up selects for a
    # launch it opens with a render sink and for no capture. Six ask for a mode that needs more than the
    # option, and the application says so itself. The two that name a cleanup are the launcher's parser's in
    # either program, and that parser has no `--version`.
    for option in OPTIONS:
        if option[0] in ANSWERED:
            continue
        if option[0] in CLEANUPS:
            for program in (cli, capture):
                run = launch(*option, "--version", program=program, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
                expect((run.status, run.out, run.err) ==
                       (1, "", "hstream-cli: INVALID_ARGUMENT: Unknown option --version\n"),
                       f"{option[0]} --version: {run.status} {run.out!r} {run.err!r}")
                game_untouched(run, f"{option[0]} --version")
            continue
        refused_at_the_start([*option, "--version"])
        run = launch(*option, "--version", program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
        if option[0] == "--force-reconfigure":
            # The one option the capture program does not take: the application would clean the game.
            expect((run.status, run.out, run.err) ==
                   (78, "", refused_as_a_launch(["--force-reconfigure", "--version"])),
                   f"{option[0]} --version: {run.status} {run.out!r} {run.err!r}")
        elif option[0] == "--ui-preview-windows":
            expect((run.status, run.out, run.err) ==
                   (9, "", "FAILED_PRECONDITION: GPU-native embedded preview is unavailable on this platform; "
                    "no CPU preview fallback was enabled\n"),
                   f"{option[0]} --version: {run.status} {run.out!r} {run.err!r}")
        elif option[0] in NEEDS_MORE:
            expect((run.status, run.out, run.err) == (3, "", f"INVALID_ARGUMENT: {NEEDS_MORE[option[0]]}\n"),
                   f"{' '.join(option)} --version: {run.status} {run.out!r} {run.err!r}")
        else:
            expect((run.status, run.out, run.err) == (0, VERSION, ""),
                   f"{' '.join(option)} --version: {run.status} {run.out!r} {run.err!r}")
        game_untouched(run, f"{' '.join(option)} --version in the capture program")
    for arguments in (["-v", "-g", "game"], ["--help", "--label", "x"],
                      ["--time-limit=5", "--version"], ["-t=5", "--version"], ["-t", "0:00:05.5", "--version"],
                      ["--time-limit", "0", "--version"], ["--ui-preview-windows", "program:1", "--version-all"]):
        refused_at_the_start(arguments)

    # A question word as the value of each option that takes one: by itself it is a launch; behind the
    # decode benchmark's word, which main looks for before the option table is read, the line is the decode
    # benchmark's, whatever its words (unit 31c): no question is answered. In a
    # clean of the game the line is the launcher's parser's: a valid cleanup where the launcher has the
    # option, the parser's refusal where it has not, and in neither case a question or a launch. A valid
    # one finds no game in a home that has none.
    for option in OPTIONS:
        if len(option) == 2:
            refused_at_the_start([option[0], "-v"])
            decoded(["--benchmark-decode", option[0], "-v"])
            arguments = ["-g", "game", "--clean", option[0], "-v"]
            run = launch(*arguments, game=False)
            expect(run.status == 1 and run.out == "" and run.err.startswith("hstream-cli: ") and
                   run.err.count("\n") == 1 and run.diagnostics == 1 and (run.notes == [] or run.noted()),
                   f"{' '.join(arguments)}: the launcher's parser or its cleaner ends it: {run.status} "
                   f"{run.out!r} {run.err!r} {run.notes}")
    for word in QUESTIONS:
        decoded(["--benchmark-decode", word])
    expect(sum(len(option) == 2 for option in OPTIONS) == 37, "37 options take a value")

    # A command line of question words alone is a question.
    run = launch("-v", "--version")
    expect((run.status, run.out, run.err) == (0, VERSION, ""), f"-v --version: {run.status} {run.out!r} {run.err!r}")
    game_untouched(run, "-v --version")
    run = launch("--version", "--help")
    expect(run.status == 0 and run.out.startswith("Usage:\n  hstream-cli-one [OPTION…]"),
           f"--version --help: {run.status} {run.out[:60]!r}")

    # The time limit is read in AMD's form: seconds, or hours, minutes and seconds. The application's
    # table reads it in a launch the capture program takes.
    for form in (["--time-limit=5"], ["-t=5"], ["-t", "0:00:05.5"], ["--time-limit", "1:02:03"]):
        run = launch(*form, "--version", program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
        expect((run.status, run.out) == (0, VERSION), f"{' '.join(form)} --version: {run.status} {run.out!r}")
    for value, words in (("0", "Time limit must be positive"), ("soon", "Invalid --time-limit: ")):
        run = launch("--time-limit", value, "--version", program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
        expect(run.status != 0 and VERSION not in run.out and ("INTERNAL: " + words) in run.err,
               f"--time-limit {value} --version: {run.status} {run.err!r}")

    # The three words main answers through a seam: the function that would answer refuses by its name.
    run = launch("--tensorrt-runtime-info")
    expect((run.status, run.out) == (78, "") and run.err == refusal(
        "hm::application::PrintInferenceRuntime", "reporting its inference runtime and device"),
        f"--tensorrt-runtime-info: {run.status} {run.err!r}")
    for path in ("a{gpu}.engine", "-v"):
        run = launch("--resolve-engine-path", path)
        expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
            "hm::application::DeviceName", "naming a device"),
            f"--resolve-engine-path {path}: {run.status} {run.err!r}")
    run = launch("--int8-sample-verify", "samples")
    expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
        "hm::application::VerifyFrameSamples", "verifying sampled frames"),
        f"--int8-sample-verify: {run.status} {run.err!r}")

    # ---- Unit 24: the stitched playback the start-up opens, and every launch next to it that it refuses ----

    # The options a playback's line may hold have one kind in both programs' tables: a value in both or a
    # flag in both, and the three letters name the same options. (`--options` has another letter in each
    # table, and neither letter is taken.) The launcher's usage says the kind of each. The application's
    # says it only of an option whose value it names, so its table is asked: in a launch the capture
    # program takes, an option that takes a value and is the line's last word lacks its argument, by its
    # long name and by its letter, and the flag is read without one.
    tables = [option_table(launch("--help", program=program).out) for program in (cli, launcher)]
    expect(all(len(table) > 40 for table in tables), f"both programs list their options: {[len(t) for t in tables]}")
    for name, takes_value in {**PLAYBACK_OPTIONS, **CALIBRATION_OPTIONS}.items():
        expect(all(name in table for table in tables), f"{name} is in both tables")
        kind = tables[1].get(name, (None, None))[1]
        expect(kind == takes_value, f"{name} takes a value in the launcher's table, or is a flag there: {kind}")
        expect(not tables[0].get(name, (None, False))[1] or takes_value,
               f"{name} is given no value in the application's usage unless it takes one")
        for spelled in [name] + [letter for letter, long_name in PLAYBACK_LETTERS.items() if long_name == name]:
            run = launch("--version", spelled, program=capture, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=place)
            lacks = f"INTERNAL: Missing argument for {spelled}\n" in run.err
            if takes_value:
                expect(run.status != 0 and VERSION not in run.out and lacks,
                       f"{spelled} takes a value in the application's table: {run.status} {run.out!r} {run.err!r}")
            else:
                expect(not lacks and "Missing argument" not in run.err,
                       f"{spelled} is a flag in the application's table: {run.status} {run.err!r}")
            game_untouched(run, f"--version {spelled} in the capture program")
    for letter, name in PLAYBACK_LETTERS.items():
        letters = [table.get(name, (None, None))[0] for table in tables]
        expect(letters == [letter, letter], f"{name} has the letter {letter} in both tables: {letters}")
    for name in PLAYBACK_OPTIONS:
        if name not in PLAYBACK_LETTERS.values():
            letters = [table.get(name, (None, None))[0] for table in tables]
            expect(letters[0] != letters[1] or letters == [None, None],
                   f"{name} has no letter both tables share: {letters}")
    expect(len(PLAYBACK_OPTIONS) == 23, "twenty-three options")
    # Of the four a line that calibrates may hold beside them, one has a letter in both tables, which a
    # line takes as a word of its own since unit 31h (such a launch calibrates, and is not made here:
    # amd_playing_sides_test asks the start-up for it); the others have none both share.
    for name in CALIBRATION_OPTIONS:
        letters = [table.get(name, (None, None))[0] for table in tables]
        expect(letters == (["-f", "-f"] if name == "--force-reconfigure" else [None, None]),
               f"{name}: its letter in each table: {letters}")
    expect(len(CALIBRATION_OPTIONS) == 4 and not set(CALIBRATION_OPTIONS) & set(PLAYBACK_OPTIONS), "four more")

    complete = complete_game()

    # A game that is complete, and a line that is not the playback: refused as a launch, the game as it was.
    for words in (["-g", "game", "--enable-sinks=RENDER", "--stitching-calibration-only"],
                  ["-g", "game", "--enable-sinks=FAKE,RENDER", "--stitching-calibration-only"],
                  ["-g", "game", "--enable-sinks=ENCODE_FILE", "--stitching-calibration-only"],
                  ["-g", "game", "--enable-sources=URI", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  # A replay is required of Program's line alone, and the flag takes no value.
                  [*PLAYBACK, "--require-telemetry-replay"],
                  [*PLAYBACK, "--require-telemetry-replay=1"],
                  [*PLAYBACK, "-c"],
                  [*PLAYBACK, "-p", "a=b"],
                  [*PLAYBACK, "-o", "a=b"],
                  [*PLAYBACK, "--stitching-calibration-only=1"],
                  # The end of the options, a word that stands alone, a group of letters, a letter with
                  # its value.
                  [*PLAYBACK, "--"],
                  [*PLAYBACK, "--", "word"],
                  [*PLAYBACK, "word"],
                  ["word", *PLAYBACK],
                  ["-sg", "1", "game", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  ["-ggame", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  [*PLAYBACK, "-t"],
                  # The game, the sinks and the sources are each named once: the application takes each
                  # as a list, and would claim both games of a line that names two.
                  [*PLAYBACK, "-g", "other"],
                  [*PLAYBACK, "--game-id=other"],
                  [*PLAYBACK, "--game-id", "other"],
                  [*PLAYBACK, "--enable-sinks=FAKE"],
                  [*PLAYBACK, "--enable-sources=URI-MULTIPLE"],
                  # And each is named: a line without its sources is the saved cameras to the launcher's
                  # parser and no source at all to the application's table, which would claim the game
                  # and configure it before a side refused the launch.
                  ["-g", "game", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  ["--game-id=game", "--enable-sinks", "FAKE", "--stitching-calibration-only", "--start-time=1",
                   "-t=0.251"],
                  ["-g", "game", "--enable-sources=URI-MULTIPLE", "--stitching-calibration-only"],
                  ["--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  # The playback's words as another option's value make no playback.
                  ["-g", "game", "--label", "--stitching-calibration-only", "--enable-sinks=FAKE"],
                  ["-g", "game", "--options", "--enable-sinks=FAKE", "--stitching-calibration-only"],
                  # A cleanup's word and a forced reconfiguration as a value, and any other value that is
                  # a word of its own and begins with a dash.
                  [*PLAYBACK, "--label", "--clean"],
                  [*PLAYBACK, "--label", "--force-reconfigure"],
                  [*PLAYBACK, "--label", "-f"],
                  [*PLAYBACK, "--output-label", "-x"],
                  # The rotation's option where its value is no plain decimal, where a negative angle is a
                  # word of its own, and twice: the two tables' reader takes more spellings than a line may.
                  [*PLAYBACK, "--stitch-rotate-degrees=1e1"],
                  [*PLAYBACK, "--stitch-rotate-degrees=+1.5"],
                  [*PLAYBACK, "--stitch-rotate-degrees=0x10"],
                  [*PLAYBACK, "--stitch-rotate-degrees=1."],
                  [*PLAYBACK, "--stitch-rotate-degrees", "-1.5"],
                  [*PLAYBACK, "--stitch-rotate-degrees=1.5", "--stitch-rotate-degrees=1.5"],
                  [*PLAYBACK, "-s", "-1"],
                  # Four places where the reading's order decides (unit 31h): a benchmark without a duration
                  # on a line that does not name its sources either is named for its duration; a question
                  # that is given a value is a question; of two benchmarks' flags the first names the line;
                  # and a letter neither table has takes the word behind it with it, so that neither is
                  # named.
                  ["-g", "game", "--enable-sinks=FAKE", "--benchmark-detection"],
                  [*PLAYBACK, "--version=1"],
                  ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--benchmark-detection",
                   "--benchmark-stitching-only"],
                  [*PLAYBACK, "-z", "stray"]):
        refused_at_the_start(words, game=complete)
    # Every option of the application's table that a playback's line may not hold, beside the playback. The
    # four of a line that calibrates are read further down (unit 30a).
    for option in OPTIONS:
        if option[0] == "--show-scaled":
            # The panorama's own window, scaled, is a word of the panorama's line with the render sink (unit
            # 31h); beside the sink that discards alone it is refused by its name.
            not_taken_at_the_start([*PLAYBACK, *option],
                                   "the panorama's scaled window without the render sink (--show-scaled)",
                                   "write --enable-sinks=RENDER beside it", game=complete)
        elif (option[0] not in PLAYBACK_OPTIONS and option[0] not in CALIBRATION_OPTIONS
              and option[0] not in CLEANUPS and option[0] not in JOB_OPTIONS):
            refused_at_the_start([*PLAYBACK, *option], game=complete)
    # The terminal progress screen. Its line is opened in the forms both tables read alike: with an
    # overlay that is not there the start-up says so of a stitched playback, which it says only of a line it
    # has read as one, and launches nothing.
    unresolved = "The AMD application does not yet support a stitched playback whose settings do not resolve: "
    missing = "--settings-overlay=" + os.path.join(root, "no-overlay.yaml")
    for words in (["--progress-ui"],
                  ["--progress-ui", "--progress-ui-refresh-ms=100"],
                  ["--progress-ui", "--progress-ui-refresh-ms", "100", "--progress-ui-lines=12",
                   "--progress-ui-start-threshold=0", "--progress-ui-no-graph", "--progress-ui-no-capture"],
                  ["--progress-ui", "--progress-bar-lines", "7", "--progress-ui-graph"]):
        run = launch(*PLAYBACK, *words, missing, game=complete)
        expect(run.status == 78 and run.out == "" and run.made == [] and run.err.startswith(unresolved),
               f"the progress screen's line {words} is read as a playback's: {run.status} {run.err!r} {run.made}")
    # And refused as a launch where the two tables do not read it alike, or the launcher's parser turns it
    # down: a flag with a value; a number with a nought before its digits (eight to the application's table,
    # ten to the launcher's), in another base, with a sign, a space or an exponent, empty, or of ten digits;
    # a number that is not there; the screen's options without the screen; a number below its least; the
    # lines spelled both ways; a graph both shown and hidden.
    for words in (["--progress-ui=1"],
                  ["--progress-ui", "--progress-ui-graph=1"],
                  ["--progress-ui", "--progress-ui-refresh-ms=010"],
                  ["--progress-ui", "--progress-ui-refresh-ms", "010"],
                  ["--progress-ui", "--progress-ui-refresh-ms=0x10"],
                  ["--progress-ui", "--progress-ui-refresh-ms=+5"],
                  ["--progress-ui", "--progress-ui-refresh-ms= 5"],
                  ["--progress-ui", "--progress-ui-refresh-ms=1e2"],
                  ["--progress-ui", "--progress-ui-refresh-ms="],
                  ["--progress-ui", "--progress-ui-refresh-ms=1000000000"],
                  ["--progress-ui", "--progress-ui-refresh-ms"],
                  ["--progress-ui-refresh-ms=100"],
                  ["--progress-ui-no-graph"],
                  ["--progress-ui", "--progress-ui-refresh-ms=0"],
                  ["--progress-ui", "--progress-ui-lines=3", "--progress-bar-lines=3"],
                  ["--progress-ui", "--progress-ui-graph", "--progress-ui-no-graph"]):
        refused_at_the_start([*PLAYBACK, *words], game=complete)
    # The environment asks for a calibration to be completed, names the calibration's revision the launch
    # expects, asks for a managed run or names a runner of the launcher's. The picture a paused run keeps for
    # the scoreboard's layout is no such line from unit 30d on: its rows are below, by name.
    # A calibration a desktop left pending is completed where the variable says 1 (unit 30a: such a launch
    # goes on, and needs a device). Any other value but 0 is one the two programs read differently, and is no
    # line. The owner in the environment is the launcher's fence alone: without the option that names the
    # same owner the line is none, and so it is with an option that names another.
    for value in ("2", "yes", "true"):
        refused_at_the_start(PLAYBACK, game=complete, HSTREAM_CALIBRATION_PENDING=value)
    refused_at_the_start(PLAYBACK, game=complete,
                         HSTREAM_CALIBRATION_INVALIDATION_ID="8829c680-ca2d-4a48-90ac-4c39669a597e")
    refused_at_the_start(PLAYBACK, game=complete, HSTREAM_CALIBRATION_INVALIDATION_ID="")
    refused_at_the_start([*PLAYBACK, "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"],
                         game=complete, HSTREAM_CALIBRATION_INVALIDATION_ID="another-owner")
    refused_at_the_start(PLAYBACK, game=complete, HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.yaml"))
    # A runner of the launcher's that the environment names chooses nothing here (unit 31h): the launch is
    # played and says one line, so it needs a device and is not made here. amd_playing_sides_test asks the
    # start-up for it, and the cases of a line's forms play it.
    # A configuration root the environment names (unit 31h) is the program's own directory, or a view of it:
    # every file under the root the program's own file of its name, and on a line that names no structural
    # file, as these lines do, none of the program's files missing. A root whose two files are copies is
    # refused by the first of them; a root that links the two and lacks the program's others, by the first of
    # the program's files it lacks. (The lines refused for the calibration below are the same line with no
    # root named. A view under a line that names the root's structural file goes on, and needs a device:
    # amd_playing_sides_test asks the start-up for it, and the cases of a line's forms play it.)
    bundled = next((parent / "configs" for parent in Path(os.path.realpath(cli)).parents
                    if (parent / "configs" / "baseline.yaml").is_file()), None)
    expect(bundled is not None and (bundled / "ds_hockey_app_config.yaml").is_file(),
           f"the configuration's directory is found above the program: {bundled}")
    if bundled is not None:
        # The program's own directory as the program names it, and its files in the order of their names.
        own = Path(os.path.realpath(bundled))
        files = sorted(os.path.relpath(os.path.join(place, name), own)
                       for place, _, names in os.walk(own, followlinks=True) for name in names)
        start_with = f"start the desktop or the launch with HM_CONFIG_ROOT={own}, this program's own directory"
        two = ("baseline.yaml", "ds_hockey_app_config.yaml")
        other = Path(tempfile.mkdtemp(dir=root))
        for name in two:
            (other / name).write_bytes((bundled / name).read_bytes())
        not_taken_at_the_start(
            PLAYBACK, "a configuration root whose baseline.yaml is another file than this program's own "
            "(HM_CONFIG_ROOT)", start_with, game=complete, HM_CONFIG_ROOT=str(other))
        linked = Path(tempfile.mkdtemp(dir=root))
        for name in two:
            (linked / name).symlink_to(bundled / name)
        lacking = next(name for name in files if name not in two)
        not_taken_at_the_start(
            PLAYBACK, f"a configuration root without this program's {lacking}, on a line that names no structural "
            "file (HM_CONFIG_ROOT)", "name the root's ds_hockey_app_config.yaml with --cfg-file, or " + start_with,
            game=complete, HM_CONFIG_ROOT=str(linked))
        # A link in the root that points at its own parent: the walk is bounded, and the root is refused by
        # the link's name.
        looped = Path(tempfile.mkdtemp(dir=root))
        for name in two:
            (looped / name).symlink_to(bundled / name)
        (looped / "zz-again").symlink_to(looped, target_is_directory=True)
        not_taken_at_the_start(
            PLAYBACK, "a configuration root whose zz-again leads to a directory that was read before "
            "(HM_CONFIG_ROOT)", start_with, game=complete, HM_CONFIG_ROOT=str(looped))
        (looped / "zz-again").unlink()

    # The playback, on a game whose saved state the start-up does not open: refused by name, with the game
    # and everything else as it was and no claim taken. A game the application calibrates first (one that is
    # new, or whose saved calibration is pending, has no status, lacks its cameras or a file of its
    # alignment) is opened from unit 30a on: such a launch needs a device and is not made here.
    def unopened(files, words, name, **more):
        run = launch(*PLAYBACK, "--start-time=1", "-t=0.251", game=files, **more)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err == refusal("hm::application::StartUp", words), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    def uncalibrated(files, reason, name, **more):
        unopened(files, f"calibrating: the saved stitching calibration of game is not complete ({reason})", name,
                 **more)

    def settings(old, new):
        expect(old in COMPLETE_SETTINGS, f"the test's settings have {old!r}")
        return COMPLETE_SETTINGS.replace(old, new)

    # A calibration that says it is complete and names no owner; a view edit whose request does not read, and
    # a calibration left pending at the stage that frames with no request (unit 30g opens the request that
    # is the launch's to play, which needs a device); settings that do not read.
    uncalibrated(complete_game(settings("    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n", "")),
                 "no owner", "no owner")
    unopened(complete_game(COMPLETE_SETTINGS + "    reframe: {requested: true}\n"),
             "calibrating a game whose view edit is pending: game saves a request to frame its alignment again "
             "(hstream_ui.stitching_calibration.reframe), and the request does not read: Invalid or unsupported "
             "stitching reframe intent", "a saved request to frame the alignment again that does not read")
    uncalibrated(complete_game(settings("status: complete", "status: pending") + "    stale_from: canvas\n"),
                 "it is pending from the stage that frames, with no request to frame its alignment again",
                 "a calibration that is pending from its canvas, with no request")
    uncalibrated(complete_game("not: [a, map"), "settings that cannot be read", "settings that are no YAML")
    uncalibrated(complete_game(COMPLETE_SETTINGS + "# " + "x" * (5 << 20) + "\n"), "settings that cannot be read",
                 "settings of five megabytes")
    # A game that is not there: no directory of that name under the games' root. The game's root is the
    # application's: a complete game under the home is not the game of a launch whose root is elsewhere.
    absent = "a game that is not there: game is no directory under the games' root"
    unopened(False, absent, "no game")
    # The picture a paused run keeps for the scoreboard's layout (unit 30d): kept where the variable's value
    # is an absolute path of a directory, on a launch that then goes on and needs a device. Any other value
    # is refused by name, with everything as it was.
    frame = ("the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR): its "
             "value is no absolute path of a directory")
    for value in (os.path.join(root, "no-such-frames"), "", "frames"):
        unopened(complete, frame, f"the layout's variable set to {value!r}", HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=value)
    unopened(complete, absent, "a root that is elsewhere", HM_GAME_DIR=os.path.join(root, "nowhere"))
    # A saved state that is no text where the start-up reads it is refused for the launch's settings.
    for broken, name in (("    status: [complete]\n", "a status that is a list"),
                         ("    stale_from: {a: 1}\n", "a stage that is a map")):
        run = launch(*PLAYBACK, game=complete_game(settings("    status: complete\n", broken)))
        expect(run.status == 78 and run.out == "" and run.made == [] and
               run.err.startswith("The AMD application does not yet support a stitched playback whose settings do "
                                  "not resolve: hstream_ui.stitching_calibration.") and
               run.err.endswith(" must be text (hm::application::StartUp)\n"),
               f"{name}: {run.status} {run.err!r} {run.made}")

    # Unit 25: Program into the sink that discards. The start-up reads the launch as the AMD launcher
    # would resolve it and writes nothing while it does: every case below is refused before the game is
    # claimed, and the whole tree of the launch (the game, the home, the settings, the state, the cache)
    # is as it was, by every file's bytes and time. No preferences are made for the account, no lock's
    # file in the game, nothing is published.
    def program_refused(arguments, words, name, game, line=PROGRAM, **more):
        run = launch(*line, *arguments, game=game, **more)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err == refusal("hm::application::StartUp", words), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    def calibrating(why):
        return f"calibrating: the AMD launcher would calibrate game before it plays Program ({why})"

    def program_settings(old, new):
        expect(old in PROGRAM_SETTINGS, f"the test's Program settings have {old!r}")
        return PROGRAM_SETTINGS.replace(old, new)

    program = program_game()
    # A game that is not there, as for the stitched playback.
    program_refused([], absent, "Program of no game", False)
    # A game the application calibrates first (unit 30a): one whose calibration is pending, or that lacks its
    # rink mask, or has one that is pending, omitted or of another frame time. The start-up opens such a
    # launch where everything else of it is played. The games of this test draw a scoreboard and have no
    # saved corners: from unit 30d such a launch is opened too, and its cropper asks for the corners at its
    # first picture. Here each of these launches is given a bind host the selector turns down, so that it
    # is refused for the page it could not serve, which is what it would end at once it was calibrated. The
    # reading ran as far as that question: the rotation's, the tools', the variables', the sides', the
    # choices', the claim's and the frames' come behind it.
    unserved = {"HM_SCOREBOARD_BIND_HOST": "192.0.2.1"}
    selector = ("a launch that would end at its first picture: the launch draws or reads a scoreboard, game has no "
                "corners for it, and the scoreboard's selection would end there (HM_SCOREBOARD_BIND_HOST must be "
                "127.0.0.1 or 0.0.0.0)")
    program_refused([], selector, "Program of a pending calibration",
                    program_game(program_settings("    status: complete\n", "    status: pending\n")), **unserved)
    # What the application's configurator reads of the scoreboard camera's settings on every line, whatever the
    # launch does with a board, in no handler (unit 30d): its switch as a boolean, and the layout preview's
    # size as a whole number where the layout's variable asks for a paused run's picture. A value that does
    # not read would end the process with the game claimed: the built program refuses the launch before the
    # claim, with everything as it was. The reader's own words follow the refusal's.
    def unread(arguments, words, name, game, line=PROGRAM, **more):
        run = launch(*line, *arguments, game=game, **more)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err.startswith("The AMD application does not yet support " + words) and
               run.err.endswith(" (hm::application::StartUp)\n"), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    cannot = "a launch whose scoreboard camera's settings the application cannot read once the game is claimed: "
    hidden = "--options=pipeline.hmplaycropper.show-scoreboard=0"
    unread([hidden, "--options=rink.scoreboard.camera.enabled=1"],
           cannot + "rink.scoreboard.camera.enabled is no boolean (",
           "Program with its board hidden and a camera's switch that is no boolean", program)
    unread(["--options=rink.scoreboard.camera.enabled=perhaps"],
           cannot + "rink.scoreboard.camera.enabled is no boolean (",
           "the panorama's line with a camera's switch that is no boolean", complete, line=PLAYBACK)
    kept_frames = os.path.join(root, "frames-kept")
    os.makedirs(kept_frames)
    unread([hidden, "--options=rink.scoreboard.camera.preview_max_dimension=wide"],
           cannot + "rink.scoreboard.camera.preview_max_dimension is no whole number (",
           "the layout's variable and a layout preview's size that is no number", program,
           HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=kept_frames)
    # The four zeros by a layer that is not the game's own file (unit 30d): the configurator hands the cropper
    # no corners for them, the cropper reads the game's own file, which holds none, and asks at its first
    # picture. Under a bind host the selector turns down that launch is refused for the page it could not
    # serve, as the launch of the same game with no corners in any layer is.
    zeros = os.path.join(root, "zeros-by-an-overlay.yaml")
    with open(zeros, "w") as overlay:
        overlay.write("rink:\n  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n")
    program_refused(["--settings-overlay", zeros], selector,
                    "Program with the four zeros by an overlay, of a game whose own file has no corners", program,
                    **unserved)
    # What the configurator's mapping refuses of a scoreboard's settings for a board that is neither drawn nor
    # read (the two sizes, the scale, the position, the two flips, the corners' shape) the start-up does not
    # ask: such a launch goes on and ends once the game is claimed, in the configurator's sentence. No launch
    # of it is made here: a launch that goes on comes first to the stage that looks for the models, before the
    # claim, and in this test's empty home it would end there. The scoreboard's cases launch one on a device
    # (`hidden_scale`), amd_playing_sides_test holds that the start-up opens the line, and
    # amd_resolved_document_test the mapping's nine sentences.
    # The stitching benchmark plays a saved calibration and makes none. Of a game the start-up sees calibrate
    # its line is refused by the game's name before the game is claimed, with nothing made in the game; the
    # configurator's own refusal, behind the claim and before it writes, stands behind that for what the
    # start-up does not see.
    # The game's pending state has an owner and no mark that its files are removed: the configurator removes
    # them and solves from the input. With the mark the stage decides, here the input's.
    program_refused(["--benchmark-stitching-only", "-t=1"],
                    "the stitching benchmark of a game that would be calibrated first: game (the calibration is "
                    "pending under its owner and its files are not yet removed (stage input)): the benchmark plays "
                    "a saved calibration",
                    "the stitching benchmark of a pending calibration",
                    program_game(program_settings("    status: complete\n", "    status: pending\n")))
    program_refused(["--benchmark-stitching-only", "-t=1"],
                    "the stitching benchmark of a game that would be calibrated first: game (the calibration is "
                    "pending from the stage input): the benchmark plays a saved calibration",
                    "the stitching benchmark of a pending calibration whose files are marked as removed",
                    program_game(program_settings("    status: complete\n",
                                                  "    status: pending\n    artifacts_invalidated: true\n")))
    program_refused([], selector, "Program without a rink mask", complete, **unserved)
    program_refused([], selector, "Program without the mask's file", program_game(without=("rink_mask_0.png",)),
                    **unserved)
    for state in ("pending", "omitted"):
        program_refused([], selector, f"Program with a mask that is {state}",
                        program_game(program_settings("rink_mask_status: complete", f"rink_mask_status: {state}")),
                        **unserved)
    program_refused(["--options=stitching.rink_mask_frame_time=-2"], selector, "Program with a mask of another time",
                    program, **unserved)
    # A mask of the first frame is made in the launch's own graph, which the application keeps for the
    # playback where the launch plays unpaced from the recording's beginning and makes again from elsewhere:
    # either launch would go on to the selector.
    program_refused(["--options=stitching.rink_mask_frame_time=auto"], selector,
                    "Program with a mask of the first frame, from the recording's beginning", program, **unserved)
    program_refused(["--options=stitching.rink_mask_frame_time=auto", "--start-time=1"], selector,
                    "the same from a second into the recording", program, **unserved)
    # Saved maps of another canvas width than the launch asks for. The game's calibration names no selection
    # of its control points, so it was made with the old one, which is not the launch's: the configurator
    # stages no view edit for the width, and the stitcher would make the alignment again (unit 30g).
    program_refused(["--options=stitching.max_output_width=1024"],
                    calibrating("the saved maps are of another canvas width") + OTHER_SOLVE,
                    "Program at another canvas width, on a calibration made with another selection", program)
    # A launch the launcher would play, and the one application too from unit 30d on: here with the page
    # it could not serve.
    program_refused([], selector, "Program that needs the scoreboard's selector", program, **unserved)
    program_refused(["--start-time=60", "-t", "60", "--label=x", "--options=rink.camera.zoom_in_aggressiveness=40"],
                    selector, "the same with a window, a label and an option", program, **unserved)
    # With nobody to ask and a layout in use the cropper would end the run at its first picture: refused
    # before the claim, in the cropper's sentence.
    layout = os.path.join(root, "reader.json")
    with open(layout, "w") as reader:
        reader.write('{"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320], '
                     '"fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}}')
    unasked = ("a launch that would end at its first picture: the launch draws or reads a scoreboard, game has no "
               "corners for it, and the scoreboard's selection would end there (Scoreboard readings require saved "
               "scoreboard corners. Select the board before running with prompts disabled.)")
    for variable in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"):
        program_refused(["--options=rink.scoreboard.readings.layout=" + layout], unasked,
                        f"Program that reads a board without corners, under {variable}", program, **{variable: "1"})
    switched_off = program_game(
        PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n")
    # A recording (unit 31a): a replay that is required and that no setting selects, in the launcher's
    # words; a camera planned without a replay of tracks, in the shared resolver's; the structural file a
    # line names, on either line; a telemetry directory an overlay sets to null; and a managed run whose
    # manifest is not there, is not under way, or is not of the line's kind. A replay that the settings
    # select is opened: the application opens the recording behind the claim.
    launchers = "a Program launch the AMD launcher refuses: "
    managed = "a managed run the AMD launcher refuses: "
    program_refused(["--require-telemetry-replay"],
                    launchers + "Historical telemetry was required but no reuse mode was selected",
                    "Program that requires a replay no setting selects", switched_off)
    program_refused(["--options=telemetry.reuse.mode=sometimes"],
                    launchers + "Telemetry replay: unknown reuse mode: sometimes",
                    "Program whose replay's selection does not read", switched_off)
    needs_tracks = ("a camera planned over a recording: rink.camera.look_ahead.enabled plans the camera over a "
                    "recorded run: record the game's telemetry, then set telemetry.reuse.mode to tracks and select "
                    "that recording")
    program_refused(["--options=rink.camera.look_ahead.enabled=true"], needs_tracks,
                    "Program with a planned camera and no replay", switched_off)
    program_refused(["--options=rink.camera.look_ahead.enabled=true", "--options=telemetry.reuse.mode=detections",
                     "--options=telemetry.reuse.database=a.db"], needs_tracks,
                    "Program with a planned camera over replayed detections", switched_off)
    another = ("a structural file of the launch's own (--cfg-file x.yaml): the one application for AMD reads the "
               "bundled ds_hockey_app_config.yaml alone")
    program_refused(["-c", "x.yaml"], another, "Program that names a structural file of its own", switched_off)
    program_refused(["--cfg-file=x.yaml"], another, "a stitched playback that names one", complete, line=PLAYBACK)
    program_refused(["-c", "x.yaml", "--cfg-file", "y.yaml"],
                    "a launch of 2 structural files (--cfg-file): the one application for AMD reads one, the bundled "
                    "ds_hockey_app_config.yaml", "Program that names two structural files", switched_off)
    program_refused(["--enable-sinks=" + ARCHIVES, "-c", "x.yaml"], another,
                    "Program into its archives that names a structural file of its own", switched_off,
                    line=PROGRAM_OF)
    nulled = dict(switched_off)
    nulled["~/nulled.yaml"] = "pipeline: {ds-playtracker: {private-properties: {telemetry_db_dir: ~}}}\n"
    program_refused(["--settings-overlay=../home/nulled.yaml"],
                    "a telemetry directory set to null (pipeline.ds-playtracker.private-properties.telemetry_db_dir): "
                    "the AMD launcher takes it for unset, and the application for a directory of the null's name",
                    "Program whose overlay sets the telemetry directory to null", nulled)
    program_refused([], "a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST): Unable to open run "
                    "manifest: No such file or directory", "a managed run of Program whose manifest is not there",
                    switched_off, HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.yaml"))
    for state, sinks, words, name in (
            ("state: running\ntelemetry_only: true\n", ARCHIVES,
             "Telemetry-only publication cannot start a video archive",
             "a run for the telemetry alone with archives on its line"),
            ("state: running\ntelemetry_only: false\n", "FAKE", "Archive publication requires a video sink",
             "a run that is not for the telemetry alone with no archive on its line"),
            ("state: running\n", "FAKE", "Archive publication requires a video sink",
             "a run whose manifest does not say, with no archive on its line"),
            ("state: created\ntelemetry_only: true\n", "FAKE", "Managed pipeline requires a running manifest",
             "a run that is not under way")):
        run_of = dict(switched_off)
        run_of["~/run.yaml"] = state
        program_refused(["--enable-sinks=" + sinks], managed + words, name, run_of, line=PROGRAM_OF,
                        HSTREAM_JOB_MANIFEST="../home/run.yaml")
    unrecorded = dict(switched_off)
    unrecorded["~/run.yaml"] = "state: running\ntelemetry_only: true\n"
    program_refused(["--options=hstream_ui.job.capture_telemetry=false"],
                    managed + "Publication requires telemetry capture",
                    "a run for the telemetry alone whose job records none", unrecorded,
                    HSTREAM_JOB_MANIFEST="../home/run.yaml")
    # The telemetry's answers that are the launcher's own (docs/amd-gpu.md): a managed run whose settings lack
    # the switch, and a typed string in the place of the play tracker's private settings; the third, a
    # directory set to null, is above. The one application refuses each before the claim.
    unswitched = dict(unrecorded)
    unswitched["~/unswitched.yaml"] = "telemetry: {enabled: ~}\n"
    program_refused(["--settings-overlay=../home/unswitched.yaml"],
                    launchers + "Effective baseline requires telemetry.enabled",
                    "a managed run whose settings lack the telemetry's switch", unswitched,
                    HSTREAM_JOB_MANIFEST="../home/run.yaml")
    typed = dict(switched_off)
    typed["~/typed.yaml"] = ("pipeline: {ds-playtracker: {properties: {plugin-private-config: "
                             "\"telemetry-db-dir=/recordings\"}}}\n")
    program_refused(["--settings-overlay=../home/typed.yaml"],
                    "what the AMD launcher's admission refuses: Streaming Program does not read "
                    "pipeline.ds-playtracker.properties.plugin-private-config; set play tracker settings under "
                    "private-properties", "Program whose play tracker is given a typed private string", typed)
    program_refused(["--options=pipeline.player-analytics.pose.enable=1"],
                    "what the AMD launcher's admission refuses: AMD Program does not yet support player analytics; "
                    "disable pipeline.player-analytics.pose.enable", "Program with player analytics", switched_off)
    # A detector that passes frames by is played from unit 31b on, inside the launcher's admission's bound: an
    # interval below nought, and one of the tracker's lost-frame budget (the baseline's 30), are the
    # admission's to refuse.
    admission = "what the AMD launcher's admission refuses: "
    program_refused(["--options=pipeline.primary-gie.interval=-1"],
                    admission + "pipeline.primary-gie.interval must not be negative",
                    "Program with a detector's interval below nought", switched_off)
    program_refused(["--options=pipeline.primary-gie.interval=30"],
                    admission + "pipeline.primary-gie.interval=30 waits 31 frames for the next detection, which "
                    "runtime.amd.tracker.keep_lost_frames=30 does not let a track that missed one live",
                    "Program with a detector's interval of the tracker's budget", switched_off)
    # A camera framed by the rink map is played from unit 31b on. What the launcher's resolver refuses of the
    # play tracker's rink-framing settings is refused in its words, for a launch that does not frame too; and
    # a framed launch of a game that has no rink map's file, in the words the launcher ends such a launch with.
    framing = "--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1"
    adjustments = ["--options=pipeline.ds-playtracker.private-properties.rink-camera-" + name + "=0"
                   for name in ("anticipate", "frame-goals", "adaptive-zoom")]
    program_refused([framing], launchers + "Rink-aware framing cannot start: Save a reviewed rink map before using "
                    "rink-aware framing or the mini-map. Open Rink map and goals to review and save the map, or turn "
                    "off rink-aware framing.", "Program framed by the rink map, of a game without a map", switched_off)
    program_refused([framing, *adjustments],
                    launchers + "Select a rink-framing adjustment or turn off rink-aware framing",
                    "Program framed by the rink map with no adjustment", switched_off)
    program_refused(["--options=pipeline.ds-playtracker.private-properties.rink-camera-anticipation=1"],
                    launchers + "pipeline.ds-playtracker.private-properties.rink-camera-anticipation is not a "
                    "rink-framing setting", "Program with a rink-framing setting that is none", switched_off)
    program_refused(["--options=pipeline.ds-playtracker.rink-camera-enable=1"],
                    launchers + "pipeline.ds-playtracker.rink-camera-enable is not read there; set "
                    "pipeline.ds-playtracker.private-properties.rink-camera-enable",
                    "Program with a rink-framing setting beside its group", switched_off)
    run = launch(*PROGRAM, "--settings-overlay=" + os.path.join(root, "no-overlay.yaml"), game=switched_off)
    expect(run.status == 78 and run.out == "" and run.made == [] and
           run.err.startswith("The AMD application does not yet support a Program launch whose settings do not "
                              "resolve: ") and run.err.endswith(" (hm::application::StartUp)\n"),
           f"Program with an overlay that is not there: {run.status} {run.err!r} {run.made}")
    # A line that is not Program's, on a game Program would be read for: refused as a launch.
    for words in ([*PROGRAM, "-c"], [*PROGRAM, "--render-realtime"],
                  [*PROGRAM, "--stitching-calibration-with-ice-mask"], [*PROGRAM, "word"],
                  ["-g", "game", "--enable-sinks=FAKE,RENDER"],
                  [*PROGRAM_OF, "--enable-sinks=RENDER", "--ui-preview-windows=program:41943047"],
                  [*PROGRAM_OF, "--enable-sinks=RENDER", "--render-window-id=0x2800006"],
                  [*PROGRAM_OF, "--enable-sinks=FAKE", "--show"],
                  ["-g", "game", "--enable-sources=URI", "--enable-sinks=FAKE"]):
        refused_at_the_start(words, game=switched_off)
    # The sink that discards beside archives, with a preview or without (unit 31h): it adds nothing to such a
    # launch, and the set is refused by its name, with what to write.
    for sinks, beside in (("ENCODE_FILE,FAKE", "archives"), ("ENCODE_STITCHED_FILE,FAKE", "archives"),
                          ("ENCODE_FILE,ENCODE_STITCHED_FILE,RENDER,FAKE", "a preview and archives")):
        not_taken_at_the_start(
            [*PROGRAM_OF, "--enable-sinks=" + sinks],
            "the sink that discards beside %s (--enable-sinks=%s)" % (beside, ",".join(sorted(sinks.split(",")))),
            "leave FAKE out: it adds nothing to a launch that writes an archive", game=switched_off)
    # Program with a preview (unit 28) is read as Program's line: what the AMD launcher refuses of a
    # preview's environment before it starts GStreamer is refused here by name, with everything as it was.
    preview = [*PROGRAM_OF, "--enable-sinks=RENDER"]
    refuses = "a Program launch the AMD launcher refuses: "
    program_refused([], refuses + "AMD Program preview requires GST_GL_PLATFORM=egl",
                    "a preview under a GL platform that is not EGL", switched_off, line=preview, GST_GL_PLATFORM="glx")
    program_refused(["--render-window-id=41943046"],
                    refuses + "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11",
                    "a preview in a named window under another window system", switched_off, line=preview,
                    GST_GL_WINDOW="wayland")
    program_refused(["--ui-preview-windows=program:41943047", "--ui-preview-active=program"],
                    refuses + "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
                    "a preview whose environment says neither 0 nor 1", switched_off, line=preview,
                    HSTREAM_AMD_PREVIEW_OFFSCREEN="2")
    program_refused([], selector, "a preview of a game without a rink mask", complete, line=preview, **unserved)
    # With an operator to ask, the page behind a calibration is played under a preview and into archives
    # alone, as into the sink that discards: that launch goes on and needs a device, and no row launches it.
    # A render sink's own size, clock or lateness, named by a layer: the AMD preview has each by another
    # rule, and the launch is refused by name before the game is claimed, with everything as it was.
    for key, what in (("width", "size"), ("height", "size"), ("sync", "clock"), ("qos", "lateness")):
        program_refused([f"--options=pipeline.sink1.{key}=1"],
                        f"a render sink's {what} by its own section (pipeline.sink1.{key})",
                        f"a preview whose line names its sink's {key}", switched_off, line=preview)
    # What a launch has to do with a recording is played beside a preview that stands alone or beside archives
    # (unit 31e): such a line goes on past the start-up and is launched by no row here. Beside a preview and
    # the sink that discards each kind is refused by name (RecordingLaunch.h, RecordingNotPlayedBesideAPreview):
    # a replay, and a camera planned over it; a managed run; and a telemetry directory the launch names. What
    # the launcher refuses of a recording is said in its words with a preview as without.
    discarded = [*PROGRAM_OF, "--enable-sinks=RENDER,FAKE"]
    beside = "a preview and the sink that discards "
    replayed = beside + "beside a recording's replay (telemetry.reuse.mode with RENDER and FAKE)"
    tracks = ["--options=telemetry.reuse.mode=tracks", "--options=telemetry.reuse.database=game_telemetry-1.db",
              "--options=telemetry.reuse.run_id=run"]
    program_refused(tracks, replayed, "a preview and the sink that discards beside a replay of a recording's tracks",
                    switched_off, line=discarded)
    program_refused([*tracks, "--options=rink.camera.look_ahead.enabled=true"], replayed,
                    "a preview and the sink that discards beside a camera planned over replayed tracks", switched_off,
                    line=discarded)
    program_refused(["--enable-sinks=FAKE,RENDER", "--options=telemetry.reuse.mode=detections",
                     "--options=telemetry.reuse.database=a.db", "--require-telemetry-replay"], replayed,
                    "the two sinks the other way round, beside a replay of detections its line requires",
                    switched_off, line=PROGRAM_OF)
    program_refused(["--require-telemetry-replay"],
                    launchers + "Historical telemetry was required but no reuse mode was selected",
                    "a preview whose line requires a replay no setting selects", switched_off, line=preview)
    program_refused(["--options=rink.camera.look_ahead.enabled=true"], needs_tracks,
                    "a preview with a planned camera and no replay", switched_off, line=preview)
    run_of = dict(switched_off)
    run_of["~/run.yaml"] = "state: running\ntelemetry_only: true\n"
    program_refused([], beside + "in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)",
                    "a managed run for the telemetry alone under a preview and the sink that discards", run_of,
                    line=discarded, HSTREAM_JOB_MANIFEST="../home/run.yaml")
    # What the launcher refuses of a managed run is said in its words, with a preview as without.
    program_refused(["--enable-sinks=RENDER,ENCODE_FILE"],
                    managed + "Telemetry-only publication cannot start a video archive",
                    "a managed run for the telemetry alone with an archive beside its preview", run_of,
                    line=PROGRAM_OF, HSTREAM_JOB_MANIFEST="../home/run.yaml")
    run_of = dict(switched_off)
    run_of["~/run.yaml"] = "state: running\ntelemetry_only: false\n"
    program_refused(["--enable-sinks=RENDER"], managed + "Archive publication requires a video sink",
                    "a managed run into archives whose line has a preview alone", run_of, line=PROGRAM_OF,
                    HSTREAM_JOB_MANIFEST="../home/run.yaml")
    # The selector's page behind a calibration in a managed run is played under a preview behind a calibration
    # made in passes (unit 30n), a launch that needs a device: the start-up's own test holds that one to going
    # on. On every other managed run it is refused by name before the game is claimed: into archives alone,
    # which the desktop's Play into archives of a new game is where the window embeds no preview.
    under_manifest = ("selecting the scoreboard's corners behind a calibration in a managed run: the launch draws "
                      "or reads a scoreboard, and Program of game would ask for its corners at its first picture "
                      "once the game is calibrated; the launch has no preview, and no launch of the one "
                      "application has played that page under a manifest without one")
    run_of = dict(complete)
    run_of["~/run.yaml"] = "state: running\ntelemetry_only: false\n"
    program_refused(["--enable-sinks=ENCODE_FILE"], under_manifest,
                    "a managed run into ENCODE_FILE of a game without a rink mask, with an operator to ask", run_of,
                    line=PROGRAM_OF, HSTREAM_JOB_MANIFEST="../home/run.yaml", HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
    # A new alignment made in the launch's own graph over four real corners of the game's file (unit 30d): a
    # game under a saved owner whose settings name a stitched output and corners, without its six mapping
    # files, launched with a rink mask of the first frame. The cropper of that graph would be handed those
    # corners at the launch and ask nobody: refused by name. The same game with the four zeros for corners
    # is asked for its alignment's settings, as any solve is: the scoreboard's question let it by. So it is
    # over the game's corners where the application's configurator takes the saved output out of its
    # document first (one mapping file gone of six, a forced line) and where the alignment is made in passes.
    gone = tuple(name for name in ALIGNMENT if name.startswith("mapping_"))
    first_frame = ["--options=stitching.rink_mask_frame_time=auto", "--start-time=1"]
    cornered = (PROGRAM_SETTINGS +
                "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n")
    outside = ("calibrating: the launch's options or overlay name stitching.use_cuda_pano_n, and a launch that "
               "calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
               "kWindowCalibrationSettings)")
    outside_key = "--options=stitching.use_cuda_pano_n=true"
    program_refused(first_frame,
                    "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: "
                    "game's alignment would be made in the graph the launch asks for (a file of the alignment is "
                    "missing), and the cropper of that graph is handed, at the launch, the corners the launch's "
                    "settings hold for the output it replaces: it would ask nobody, and draw or read the scoreboard "
                    "at them; make the alignment with a rink mask of a selected time, which is made in passes, or "
                    "from settings that hold no corners",
                    "Program of a game without its mapping files, a mask of the first frame, over the game's corners",
                    program_game(cornered, without=gone), **TOOLS)
    program_refused([*first_frame, outside_key], outside,
                    "the same game with the four zeros for its corners, with a key outside the tables",
                    program_game(PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], "
                                 "[0, 0]]}\n", without=gone), **TOOLS)
    program_refused([*first_frame, outside_key], outside,
                    "the game with one mapping file gone of six, over its corners, with a key outside the tables",
                    program_game(cornered, without=gone[:1]), **TOOLS)
    program_refused([*first_frame, "--force-reconfigure", outside_key], outside,
                    "the game with all its files, forced, over its corners, with a key outside the tables",
                    program_game(cornered), **TOOLS)
    program_refused(["--start-time=1", outside_key], outside,
                    "the game without its mapping files, its alignment made in passes, with a key outside the tables",
                    program_game(cornered, without=gone), **TOOLS)
    # The same game without the saved output's name beside its corners, which a hand's edit or a layer above
    # the game can leave: with the board in use the launcher's resolver is asked of the launch as launched,
    # with its corners, and holds corners to a saved output's name. Refused in the launcher's words, ahead
    # of the sentence of a new alignment over corners.
    output_name = "  stitched_output_generation: an-output\n"
    expect(output_name in cornered, "the test's Program settings name a stitched output")
    program_refused(first_frame,
                    "a Program launch the AMD launcher refuses: Scoreboard requires a saved output-generation "
                    "identity",
                    "Program of a game with its corners and no saved output's name, without its mapping files, a "
                    "mask of the first frame",
                    program_game(cornered.replace(output_name, ""), without=gone), **TOOLS)
    recorded = beside + "beside a recording the launch names (a telemetry directory with RENDER and FAKE)"
    named = "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=../home/recordings"
    program_refused([named], recorded,
                    "a preview and the sink that discards in a launch that records into a directory it names",
                    switched_off, line=discarded)
    # A desktop's launch whose own layer switches its recording off records nothing, and names the directory
    # all the same. The desktop's number is this test's, which is the launch's parent.
    program_refused([named, "--options=hstream_ui.job.capture_telemetry=false"], recorded,
                    "the same line of a desktop's launch that switches its recording off", switched_off,
                    line=discarded, HSTREAM_UI_PARENT_PID=str(os.getpid()), HSTREAM_UI_PREVIEW_OVERLAYS="")
    # The four settings a line without the render sink plays since unit 31b (the rink map on an archive, a
    # camera framed by the rink map, a detector that passes frames by, an archive at the launcher's own bitrate
    # key) are played beside a preview that stands alone or beside archives (unit 31e): such a line goes on
    # past the start-up and is launched by no row here. Beside a preview and the sink that discards a framed
    # camera and an interval are refused by name (SettingsBesideAPreview.h). The game has its map's file, so
    # that a framed line is one the readings before this one play.
    mapped = dict(switched_off)
    mapped["_hockeymon/rink-map.yaml"] = "a map\n"
    program_refused([framing],
                    beside + "beside a camera framed by the rink map "
                    "(pipeline.ds-playtracker.private-properties.rink-camera-enable with RENDER and FAKE)",
                    "a preview and the sink that discards beside a camera framed by the rink map", mapped,
                    line=discarded)
    program_refused(["--options=pipeline.primary-gie.interval=1"],
                    beside + "beside a detector that passes frames by "
                    "(pipeline.primary-gie.interval with RENDER and FAKE)",
                    "a preview and the sink that discards beside a detector that passes frames by", mapped,
                    line=discarded)
    # What the launcher's resolver refuses of the rink map's settings is refused of every Program line, in the
    # launcher's words and before the game is claimed (ProgramLaunchNotPlayed): the launcher ends such a launch
    # whatever its sinks, with the map on and with it off. Into the sink that discards, and under a preview
    # alone and beside that sink; a line into archives is among the archives' rows.
    unmapped = ("a Program launch the AMD launcher refuses: "
                "Invalid output.rink-map size, position or pool-frames (2..32)")
    for line, where in ((PROGRAM, "Program into the sink that discards"), (preview, "a preview alone"),
                        (discarded, "a preview and the sink that discards")):
        program_refused(["--options=output.rink-map.enable=true", "--options=output.rink-map.size=huge"], unmapped,
                        f"{where} with a rink map's size that its resolver does not take", mapped, line=line)
        program_refused(["--options=output.rink-map.pool-frames=1"], unmapped,
                        f"{where} with a count of the map's pool frames that its resolver does not take, the map "
                        "off", mapped, line=line)
    # A calibration a desktop left pending is completed in the launch's own graph (unit 30a): into the sink
    # that discards the launch goes on, and with a preview or an archive on that graph too (unit 30b); each
    # needs a device. What is made here is such a line with a setting of the calibration that no line may
    # name: it is refused for that setting, which is asked behind everything else, with everything as it was.
    def names_a_setting(run, name, key="stitching.projection"):
        expect(run.status == 78 and run.err.startswith(NAMES_A_SETTING % key) and
               run.err.endswith(" (hm::application::StartUp)\n"),
               f"{name}: refused for the setting it names, with 78: {run.status} {run.err!r}")
        expect(run.out == "" and run.made == [] and (run.notes, run.diagnostics) == ([], 0),
               f"{name}: everything is as it was: {run.out!r} {run.made} {run.notes}")

    unnamed = "--options=stitching.projection=cylindrical"
    for line, where in ((preview, "a preview"), ([*PROGRAM_OF, "--enable-sinks=" + ARCHIVES], "archives")):
        names_a_setting(launch(*line, unnamed, game=switched_off, HSTREAM_CALIBRATION_PENDING="1"),
                        f"{where} of a calibration left pending, with a projection named")
    refused_at_the_start(PROGRAM, game=switched_off, HSTREAM_CALIBRATION_PENDING="2")

    # A rotation of the stitched output that is not the one the game's saved output is of, for both lines: the
    # launch TURNS that output (unit 30c). The application's configurator drops the game's rink mask, stitched
    # still and scoreboard corners for it after the game is claimed, and the launch then makes the mask for
    # its own output, or plays the turned panorama. The start-up resolves the launch's layers without writing
    # anything, so the turn is seen whichever layer names the rotation. A launch that turns goes on and needs
    # a device, so what is made here is what a turn is refused for, each with everything as it was: a setting
    # outside its two tables, which a line that plays may name, and an angle that six digits do not
    # hold, each in the turn's own name; and a scoreboard whose corners the turn retires, which is asked as
    # one without corners (unit 30d) and refused where its first picture's page would end the launch, or
    # would open behind the mask's passes under an archive.
    def turned_names(key):
        return (f"turning the stitched output: the launch's options or overlay name {key}, and a launch that turns "
                "the saved output of game names only the settings its two tables open "
                "(kOpenCalibrationSettings, kWindowCalibrationSettings)")

    def playback_refused(arguments, words, name, game, **more):
        run = launch(*PLAYBACK, *arguments, game=game, **more)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err == refusal("hm::application::StartUp", words), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    # The stitcher's untoned corners behind a new alignment made in the launch's own graph (unit 30d): the game
    # without its mapping files and with four real corners, its own settings with a reading layout in use,
    # on the panorama's line, which has no cropper. The configurator gives the stitcher of that graph the
    # corners the settings hold, to leave untoned for the reader: the corners of the output the launch
    # replaces. Refused by name; Program's line of the same game reads its board and is refused for it.
    read_and_cornered = (PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], "
                         "[400, 150], [100, 150]], readings: {layout: %s}}\n" % layout)
    playback_refused([],
                     "leaving the corners of the output a launch replaces untoned on the output it makes: game's "
                     "alignment would be made in the graph the launch asks for (a file of the alignment is "
                     "missing), and the stitcher of that graph is given, at the launch and where the stitch is of "
                     "ten bits, the corners the launch's settings hold for the output it replaces, to leave untoned "
                     "for the reader of its scoreboard: their region of the new output would stay untoned; make the "
                     "alignment with a rink mask of a selected time, which is made in passes, or from settings that "
                     "hold no corners",
                     "the panorama's line of a game without its mapping files, a layout in use, over its corners",
                     program_game(read_and_cornered, without=gone), **TOOLS)
    program_refused(first_frame,
                    "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: "
                    "game's alignment would be made in the graph the launch asks for (a file of the alignment is "
                    "missing), and the cropper of that graph is handed, at the launch, the corners the launch's "
                    "settings hold for the output it replaces: it would ask nobody, and draw or read the scoreboard "
                    "at them; make the alignment with a rink mask of a selected time, which is made in passes, or "
                    "from settings that hold no corners",
                    "Program of the same game, which reads its board: the board in use is refused first",
                    program_game(read_and_cornered, without=gone), **TOOLS)

    # The stitched playback under a window (unit 29b): its line with the render sink, alone or beside the sink
    # that discards, is opened for a game whose calibration is complete. That launch needs a device and is not
    # made here; what is made here is what stays refused next to it, each by its name, with everything as it
    # was: a game that is not there or would be calibrated, what the launcher refuses of a preview's
    # environment, the render sink's own section, a setting of the calibration, and what such a line may not
    # hold (StitchedLaunch.h): an archive beside the window, a window for Program, a managed run, and the
    # stitching benchmark with the render sink. Until this unit each line with the render sink was refused by
    # one name, a stitched playback into a preview, whatever the game.
    def stitched_refused(sinks, more, words, name, game, **environment):
        run = launch("-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                     "--stitching-calibration-only", *more, game=game, **environment)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err == refusal("hm::application::StartUp", words), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    desktop = ["--ui-preview-windows=stitched:41943048,source0:41943049", "--ui-preview-active=stitched"]
    for sinks, more, name in (
            ("RENDER", [], "a stitched playback into a window of no game"),
            ("RENDER,FAKE", [], "a stitched playback into a window and the sink that discards, of no game"),
            ("RENDER", ["--render-realtime"], "a stitched playback at the source's pace, of no game"),
            ("RENDER", desktop, "a stitched playback under the desktop's channels, of no game")):
        stitched_refused(sinks, more, absent, name, False)
    # A calibration under the stitched monitor (unit 30b). A calibration the start-up sees on the monitor's
    # line is made in the launch's own graph, under the monitor: a game that is new or pending, and a
    # completion the environment asks for. And each of the four options of a line that calibrates stands on
    # the line. Those launches need a device. What is made here is each with a setting of the calibration that
    # no line may name, refused for that setting behind everything else, and each of the four of a game that
    # is not there, refused for the game: nothing of the line is refused by the option's name.
    def stitched_names_a_setting(sinks, more, name, game, **environment):
        names_a_setting(launch("-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                               "--stitching-calibration-only", *more, unnamed, game=game, **environment), name)

    for sinks in ("RENDER", "RENDER,FAKE"):
        stitched_names_a_setting(sinks, [], f"a stitched playback under a window of a new game: {sinks}",
                                 complete_game("game: {}\n"), **TOOLS)
    stitched_names_a_setting("RENDER", desktop,
                             "a stitched playback under a window of a game whose calibration is pending",
                             complete_game(COMPLETE_SETTINGS.replace("status: complete", "status: pending")),
                             **TOOLS)
    stitched_names_a_setting("RENDER", [], "a stitched playback under a window with a completion asked", complete,
                             HSTREAM_CALIBRATION_PENDING="1")
    for option in ("--stitching-calibration-with-ice-mask", "--force-reconfigure", "--stitch-frame-time=00:00:00",
                   "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e"):
        for sinks in ("RENDER", "RENDER,FAKE"):
            stitched_names_a_setting(sinks, [option], f"a stitched playback under a window with {option}: {sinks}",
                                     complete, **TOOLS)
            stitched_refused(sinks, [option], absent,
                             f"a stitched playback under a window with {option}, of no game: {sinks}", False)
    stitching = "a stitched playback the AMD launcher refuses: "
    stitched_refused("RENDER", [], stitching + "AMD Program preview requires GST_GL_PLATFORM=egl",
                     "a stitched playback under a GL platform that is not EGL", complete, GST_GL_PLATFORM="glx")
    stitched_refused("RENDER", ["--render-window-id=41943046"],
                     stitching + "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11",
                     "a stitched playback in a named window under another window system", complete,
                     GST_GL_WINDOW="wayland")
    stitched_refused("RENDER,FAKE", desktop, stitching + "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
                     "a stitched playback whose environment says neither 0 nor 1", complete,
                     HSTREAM_AMD_PREVIEW_OFFSCREEN="2")
    for key, what in (("width", "size"), ("height", "size"), ("sync", "clock"), ("qos", "lateness")):
        stitched_refused("RENDER", [f"--options=pipeline.sink1.{key}=1"],
                         f"a render sink's {what} by its own section (pipeline.sink1.{key})",
                         f"a stitched playback whose line names its sink's {key}", complete)
    stitched_refused("RENDER", ["--options=stitching.projection=cylindrical"],
                     "calibrating: the launch's options or overlay name stitching.projection, a setting the "
                     "stitching's calibration of game is made from, and a line that may calibrate names only those "
                     "its table opens", "a stitched playback under a window that names a setting of the calibration",
                     complete)
    for sinks, archive in (("RENDER,ENCODE_FILE", "ENCODE_FILE"),
                           ("ENCODE_STITCHED_FILE,RENDER", "ENCODE_STITCHED_FILE"),
                           ("RENDER,FAKE,ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_4K_FILE")):
        for game in (complete, False):
            stitched_refused(sinks, [], f"a stitched playback into a window with an archive beside it ({archive} "
                             "with the render sink and --stitching-calibration-only)",
                             f"a stitched playback into a window and an archive: {sinks}", game)
    programs = ("a window for Program on a stitched playback (--ui-preview-windows names program with "
                "--stitching-calibration-only)")
    for more in (["--ui-preview-windows=program:41943047", "--ui-preview-active=program"],
                 ["--ui-preview-windows=stitched:41943048,program:41943047", "--ui-preview-active=stitched"],
                 ["--ui-preview-windows", "program:41943047,stitched:41943048", "--ui-preview-active", "program"]):
        for game in (complete, False):
            stitched_refused("RENDER", more, programs, f"a window for Program on a stitched playback: {more[0]}", game)
    run_of = dict(complete)
    run_of["~/run.yaml"] = "state: running\ntelemetry_only: false\n"
    for sinks in ("RENDER", "RENDER,FAKE"):
        stitched_refused(sinks, [], "a stitched playback into a window in a managed run (HSTREAM_JOB_MANIFEST with "
                         "the render sink)", f"a managed run of a stitched playback under a window: {sinks}", run_of,
                         HSTREAM_JOB_MANIFEST="../home/run.yaml")
    benchmark = "the stitching benchmark into a window (--benchmark-stitching-only with the render sink)"
    for more in ([], ["-t=5"], ["--render-realtime", "-t", "5"]):
        for game in (complete, False):
            run = launch("-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER",
                         "--benchmark-stitching-only", *more, game=game)
            name = "the stitching benchmark with the render sink " + " ".join(more)
            expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
            expect(run.err == refusal("hm::application::StartUp", benchmark), f"{name}: refused by name: {run.err!r}")
            expect(run.out == "" and run.made == [], f"{name}: nothing is printed or made: {run.out!r} {run.made}")
            expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")
    # What is no line of a stitched playback under a window: refused as a launch, as it was. The panorama's
    # own window, scaled (`--show-scaled` with a ratio above nought), is a line since unit 31h: it goes on,
    # and is not made here.
    stitched_under = ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER",
                      "--stitching-calibration-only"]
    for more in (["--source-render-window-ids=41943049"],
                 ["--ui-preview-windows=source0:41943049", "--ui-preview-active=source0"],
                 ["--ui-preview-windows=stitched:41943048", "--ui-preview-active=source1"],
                 ["--ui-preview-windows=stitched:41943048"],
                 [*desktop, "--render-window-id=41943046"],
                 ["--ui-preview-windows=programs:7,stitched:8", "--ui-preview-active=stitched"]):
        refused_at_the_start([*stitched_under, *more], game=complete)
    # A managed run's name that is empty names no run: the line is refused as a launch, as the line without
    # a window is under any manifest.
    refused_at_the_start(stitched_under, game=complete, HSTREAM_JOB_MANIFEST="")
    refused_at_the_start(PLAYBACK, game=run_of, HSTREAM_JOB_MANIFEST="../home/run.yaml")

    rotating = {"~/.hstream/hstream.yaml": "stitching:\n  post_stitch_rotate_degrees: 1.5\n"}
    overlay = {"~/rotating.yaml": "stitching: {post_stitch_rotate_degrees: 1.5}\n"}
    built = {"~/rotating.yaml": "stitching: {post_stitch_rotate_degrees: 1.5, use_cuda_pano_n: true}\n"}
    recorded = "stitching:\n  generated_field_mask_post_stitch_rotate_degrees: 1.5\n"
    stitcher = "--options=stitching.use_cuda_pano_n=true"
    # The stitched playback, turned by the option's two settings, by an overlay, by the account's settings,
    # and of a game whose record is of a rotation, played without one: each with the choice of the stitcher a
    # launch builds named beside it, which a line that plays may name and a line that turns may not. Another
    # spelling of the rotation is itself outside the table of a line that turns.
    for option in ("stitching.post_stitch_rotate_degrees=1.5", "pipeline.hmstitcher.post-stitch-rotate-degrees=1.5"):
        playback_refused(["--options=" + option, stitcher], turned_names("stitching.use_cuda_pano_n"),
                         f"a stitched playback turned by {option}", complete)
    playback_refused(["--options=stitching.stitch_rotate_degrees=1.5"],
                     turned_names("stitching.stitch_rotate_degrees"),
                     "a stitched playback turned by another spelling of the rotation", complete)
    # Under the layout's variable, which the desktop sets for every launch, a launch that turns is asked as
    # without it (unit 30d): the variable is kept on a turn, on the panorama's line and on Program's, and the
    # key still answers behind it. A value that is no directory is refused on a turn as on any line.
    turn = "--options=stitching.post_stitch_rotate_degrees=1.5"
    playback_refused([turn, stitcher], turned_names("stitching.use_cuda_pano_n"),
                     "a stitched playback turned under the layout's variable", complete,
                     HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=kept_frames)
    program_refused([turn, hidden, stitcher],
                    "calibrating: the launch's options or overlay name stitching.use_cuda_pano_n, and a launch that "
                    "calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
                    "kWindowCalibrationSettings)",
                    "Program turned under the layout's variable, its board hidden: it makes its mask, and the key "
                    "answers as of a launch that calibrates", program, HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=kept_frames)
    playback_refused([turn], frame, "a stitched playback turned under a layout's variable that names no directory",
                     complete, HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR="frames")
    playback_refused(["--settings-overlay=../home/rotating.yaml"], turned_names("stitching.use_cuda_pano_n"),
                     "a stitched playback turned by an overlay", dict(complete, **built))
    playback_refused([stitcher], turned_names("stitching.use_cuda_pano_n"),
                     "a stitched playback turned by the account's settings", dict(complete, **rotating))
    playback_refused([stitcher], turned_names("stitching.use_cuda_pano_n"),
                     "a stitched playback of a game whose mask was made for a rotation",
                     complete_game(COMPLETE_SETTINGS + recorded))
    # An angle that six digits do not hold, on either line.
    digits = ("turning the stitched output by an angle of more than six digits: the launch's rotation is 12.345678 "
              "degrees, and the application's stitcher is given an angle of six significant digits, 12.3457 for "
              "this one, as NVIDIA's is: set the rotation to 12.3457 degrees or another angle of six digits")
    playback_refused(["--stitch-rotate-degrees=12.345678"], digits,
                     "a stitched playback at an angle of more than six digits", complete)
    run = launch(*PLAYBACK, "--settings-overlay=" + os.path.join(root, "no-overlay.yaml"), game=complete)
    expect(run.status == 78 and run.out == "" and run.made == [] and
           run.err.startswith("The AMD application does not yet support a stitched playback whose settings do "
                              "not resolve: ") and run.err.endswith(" (hm::application::StartUp)\n"),
           f"a stitched playback with an overlay that is not there: {run.status} {run.err!r} {run.made}")
    # Program: a launch of another rotation than the saved output's turns it and makes the mask again, by the
    # launch's resolved rotation, whichever layer names it. The game of these rows switches its board off by
    # its four corners at nought, which the turn retires with the output they were saved for: the launch then
    # draws the board and asks for its corners at its first picture, behind the mask (unit 30d). Into the sink
    # that discards that page is played, which needs a device. What is made here is the same launch with a
    # bind host the selector turns down: it would end at that picture, and is refused for that before the
    # claim, in the selector's sentence.
    program_refused(["--options=stitching.post_stitch_rotate_degrees=1.5"], selector,
                    "Program turned by an option", switched_off, **unserved)
    program_refused(["--stitch-rotate-degrees=1.5"], selector, "Program turned by its line's option",
                    switched_off, **unserved)
    program_refused(["--settings-overlay=../home/rotating.yaml"], selector, "Program turned by an overlay",
                    dict(switched_off, **overlay), **unserved)
    program_refused([], selector, "Program turned by the account's settings",
                    dict(switched_off, **rotating), **unserved)
    program_refused([], selector, "Program of a game whose mask was made for a rotation",
                    program_game(PROGRAM_SETTINGS +
                                 "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n" + recorded),
                    **unserved)
    program_refused(["--stitch-rotate-degrees=12.345678"], digits, "Program at an angle of more than six digits",
                    switched_off)
    # Unit 26: Program into its archives (the Program archive, the 4K copy, the mobile copy, the stitched
    # archive: any of them and no other sink) is Program's line too, read and refused by the same rules
    # before the game is claimed, and it may be a managed run's. The rink map on an archive is drawn from unit
    # 31b on: its line goes on, and settings of the map that do not resolve stay the resolver's to refuse.
    for sinks in ("ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", ARCHIVES, STITCHED,
                  ARCHIVES + "," + STITCHED):
        line = ["--enable-sinks=" + sinks]
        program_refused(line, selector, f"Program into {sinks} without a rink mask", complete, line=PROGRAM_OF,
                        **unserved)
    program_refused(["--enable-sinks=" + ARCHIVES, "--options=output.rink-map.size=huge"],
                    "a Program launch the AMD launcher refuses: Invalid output.rink-map size, position or "
                    "pool-frames (2..32)", "Program into its archives with a rink map that does not resolve",
                    switched_off, line=PROGRAM_OF)
    # The launcher's own bitrate named by a layer (unit 31b): the line is opened, and the launcher's own
    # resolver of its archives is asked what it writes the Program archive and the 4K copy at. What that
    # resolver refuses of such a line is refused in its words before the game is claimed: an archive the
    # launcher does not write, which is an H.264 one here. The key in the game's own settings is such a layer too.
    not_hevc = launchers + "AMD archives require a nonnegative sink ID and hardware HEVC"
    for sinks, sink in (("ENCODE_FILE", 2), ("ENCODE_PROGRAM_4K_FILE", 6), (ARCHIVES + "," + STITCHED, 2)):
        program_refused(["--enable-sinks=" + sinks, "--options=runtime.amd.output.bitrate_kbps=20000",
                         f"--options=pipeline.sink{sink}.codec=1"], not_hevc,
                        f"Program into {sinks} at the launcher's own bitrate, with an H.264 archive", switched_off,
                        line=PROGRAM_OF)
    program_refused(["--enable-sinks=ENCODE_PROGRAM_4K_FILE", "--options=pipeline.sink6.codec=1"], not_hevc,
                    "an H.264 4K copy of a game whose settings name the launcher's own bitrate",
                    program_game(PROGRAM_SETTINGS +
                                 "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n"
                                 "runtime: {amd: {output: {bitrate_kbps: 20000}}}\n"), line=PROGRAM_OF)
    # A container or a profile that a layer names for the sink of one of the line's archives and that the AMD
    # outputs do not write: every archive is MP4, an HEVC archive Main 10. The structural file's sinks: 2 the
    # Program archive's, 5 the stitched archive's, 6 the 4K copy's, 7 the mobile copy's.
    for sinks, option, words in (
            ("ENCODE_FILE", "pipeline.sink2.container=2",
             "an archive in a container other than MP4 (pipeline.sink2.container)"),
            (ARCHIVES, "pipeline.sink7.container=2",
             "an archive in a container other than MP4 (pipeline.sink7.container)"),
            (STITCHED, "pipeline.sink5.container=2",
             "an archive in a container other than MP4 (pipeline.sink5.container)"),
            ("ENCODE_PROGRAM_4K_FILE", "pipeline.sink6.profile=0",
             "an archive's profile that the AMD outputs do not write (pipeline.sink6.profile)"),
            ("ENCODE_PROGRAM_4K_FILE", "pipeline.sink6.profile=4",
             "an archive's profile that the AMD outputs do not write (pipeline.sink6.profile)"),
            (STITCHED, "pipeline.sink5.profile=0",
             "an archive's profile that the AMD outputs do not write (pipeline.sink5.profile)")):
        program_refused(["--enable-sinks=" + sinks, "--options=" + option], words,
                        f"Program into {sinks} with {option}", switched_off, line=PROGRAM_OF)
    # What refuses either playback line refuses an archive's: a calibration left pending, the calibration's
    # revision a launch is given to expect, a runner of the launcher's by name; a rotation as an option of
    # the line, a structural file of the line's own, and a line without its sources.
    for more in ({"HSTREAM_CALIBRATION_PENDING": "2"},
                 {"HSTREAM_CALIBRATION_INVALIDATION_ID": "8829c680-ca2d-4a48-90ac-4c39669a597e"}):
        refused_at_the_start([*PROGRAM_OF, "--enable-sinks=" + ARCHIVES], game=switched_off, **more)
        refused_at_the_start([*PROGRAM_OF, "--enable-sinks=" + STITCHED], game=switched_off, **more)
    # A calibration left pending for a line into archives: completed in the launch's own graph, which has
    # the archives on it (unit 30b). That launch needs a device; with a setting no line may name beside it,
    # it is refused for the setting.
    for sinks in (ARCHIVES, STITCHED):
        names_a_setting(launch(*PROGRAM_OF, "--enable-sinks=" + sinks, unnamed, game=switched_off,
                               HSTREAM_CALIBRATION_PENDING="1"),
                        f"a calibration left pending for {sinks}, with a projection named")
    for words in (["--stitch-rotate-degrees=1e1"], ["--stitch-rotate-degrees", "-1.5"], ["-c"]):
        refused_at_the_start([*PROGRAM_OF, "--enable-sinks=" + ARCHIVES, *words], game=switched_off)
    refused_at_the_start(["-g", "game", "--enable-sinks=" + ARCHIVES], game=switched_off)
    refused_at_the_start(["-g", "game", "--enable-sinks=" + STITCHED], game=switched_off)
    refused_at_the_start([*PROGRAM_OF, "--enable-sinks=" + ARCHIVES, "--stitching-calibration-only"],
                         game=switched_off)
    refused_at_the_start([*PROGRAM_OF, "--enable-sinks=" + STITCHED, "--stitching-calibration-only"],
                         game=switched_off)
    # A rotation of the stitched output, for an archive's line as for Program's other one: a launch of
    # another rotation than the saved output's turns it, whichever sinks it names, and the board this game
    # switches off by its corners would be drawn once the turn has retired them, and its corners asked for
    # behind the mask (unit 30d). That page is played on every set of sinks, so the launch goes on and needs
    # a device: what is made here is what such a turn is refused for behind the scoreboard's question, a key
    # outside the calibration's tables. In a managed run with no preview, as into archives alone, the page is
    # refused by name before the game is claimed, in the managed run's sentence: a turn makes its rink mask,
    # and no launch has played the page under a manifest without a preview. Under a preview it is played
    # where that mask is made in passes (below).
    behind_the_page = ("calibrating: the launch's options or overlay name stitching.use_cuda_pano_n, and a launch "
                       "that calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
                       "kWindowCalibrationSettings)")
    for sinks in (ARCHIVES, STITCHED, ARCHIVES + "," + STITCHED):
        program_refused(["--enable-sinks=" + sinks, "--options=stitching.post_stitch_rotate_degrees=1.5", stitcher],
                        behind_the_page, f"Program into {sinks} turned by an option, with a key outside the tables",
                        switched_off, line=PROGRAM_OF)
        program_refused(["--enable-sinks=" + sinks, stitcher], behind_the_page,
                        f"Program into {sinks} of a game whose mask was made for a rotation, with such a key",
                        program_game(PROGRAM_SETTINGS +
                                     "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n" +
                                     recorded), line=PROGRAM_OF)
    run_of = dict(switched_off)
    run_of["~/run.yaml"] = "state: running\ntelemetry_only: false\n"
    program_refused(["--enable-sinks=" + ARCHIVES, "--options=stitching.post_stitch_rotate_degrees=1.5"],
                    TURNS_TO_A_PAGE_UNDER_A_MANIFEST, "Program into archives turned by an option, in a managed run",
                    run_of,
                    line=PROGRAM_OF, HSTREAM_JOB_MANIFEST="../home/run.yaml")
    # Under a preview a managed run's page is played behind a calibration made in passes (unit 30n), and a
    # turn's rink mask is made in passes too: that launch goes on and needs a device (the scoreboard's case
    # turn_page_managed plays it). What is made here is what it is refused for behind the scoreboard's
    # question, a key outside the calibration's tables.
    program_refused(["--enable-sinks=RENDER,ENCODE_FILE", "--options=stitching.post_stitch_rotate_degrees=1.5",
                     stitcher],
                    behind_the_page,
                    "Program under a preview beside its archive turned by an option, in a managed run, with a key "
                    "outside the tables", run_of,
                    line=PROGRAM_OF, HSTREAM_JOB_MANIFEST="../home/run.yaml", HSTREAM_AMD_PREVIEW_OFFSCREEN="1")

    # A scoreboard in use on Program's line. The camera's switch alone is no camera to the launcher's
    # resolver, which draws from the camera's own crop: refused in the launcher's words on every line of
    # Program's (unit 31i: a camera with its crop and a recording goes on and needs a device). Saved corners at
    # which the board is drawn are played from unit 30d on: such a launch goes on too, and its rows are
    # below, with a closed key beside the board. Four corners at nought are no scoreboard.
    program_refused(["--options=rink.scoreboard.camera.enabled=true"], NO_CROP,
                    "Program with the scoreboard camera's switch alone", switched_off)
    # A camera with its crop and a recording, which this test makes (ffmpeg on the CPU; its header alone is
    # read). The settings are the ones the scoreboard's cases play (the harness's `scoreboard_camera_settings`:
    # 640 by 320, the crop 638 by 319, at the baseline's sizes, scale and display). The plan of that board is
    # made, which the start-up asks before the claim with the library's own function: from five seconds in,
    # past the recording's two, the launch is refused for the recording's end, the question behind the plan's.
    # The same camera with a board three pixels wide is refused for its plan, in the library's sentence.
    recording = os.path.join(root, "scoreboard-camera.mp4")
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i",
                    "color=c=0x2010A0:s=640x320:r=30:d=2", "-c:v", "libx264", "-pix_fmt", "yuv420p", recording],
                   check=True, timeout=60)
    filmed = program_game(PROGRAM_SETTINGS +
                          "  scoreboard: {camera: {enabled: true, files: ['%s'], source_dimensions: [640, 320], "
                          "polygon: [[0, 0], [638, 0], [638, 319], [0, 319]], start_offset: '00:00:00.0000'}}\n"
                          % recording)
    program_refused(["--start-time=5"],
                    "a launch that would end at its first picture: the scoreboard camera's recording is 2.000 s "
                    "long, and the launch starts 5.000 s into it (No scoreboard frame covers the requested output "
                    "time)",
                    "Program from past the recording of a scoreboard camera as the cases play one", filmed)
    program_refused(["--options=rink.scoreboard.projected_width=3"],
                    "a launch that would end at its first picture: the scoreboard camera's board cannot be placed "
                    "in Program's picture (Scoreboard aspect-adjusted height exceeds output)",
                    "Program with a scoreboard camera's board three pixels wide", filmed)

    # A setting of the stitching's calibration that the options or the overlay name, for both lines. The
    # application's configurator decides what a launch does to a game's calibration by such settings, by
    # their rank as well as by their value. A line may name the ones a table opens (unit 30a: eight of the
    # calibration's own, beside what a playback reads): a launch that names one of those and is opened needs
    # a device. Every other one is refused by the key, whatever value it gives, with everything as it was.
    def naming(key):
        return (f"calibrating: the launch's options or overlay name {key}, a setting the stitching's calibration "
                "of game is made from, and a line that may calibrate names only those its table opens")

    for option in ("hstream_ui.stitching_calibration.frame_count=3", "pipeline.hmstitcher.calibration_frame_count=3",
                   "stitching.projection=cylindrical", "stitching.mapping_backend=nona",
                   "hstream_ui.camera_controls.Use_10_Bit_Grading=0", "game.videos.left=other.mp4",
                   "video_in.rotate_degrees=90"):
        key = option.split("=")[0]
        playback_refused(["--options=" + option], naming(key), f"a stitched playback that names {key}", complete)
        program_refused(["--options=" + option], naming(key), f"Program that names {key}", switched_off)
    # The desktop's main window's two settings of the calibration (unit 30h): the cameras' synchronization
    # method and the stitcher's precision are lines of the playback's table, and each is open only where naming
    # it changes nothing the configurator decides. A launch that names the method the game is saved with, or
    # the precision's own mode, is opened and needs a device. Refused by name, with everything as it was:
    # another method, and a precision that names no mode.
    another_method = ("synchronizing the cameras again: the launch's options or overlay name "
                      "stitching.sync_method=imu, and the settings of game under the launch's own give audio; for "
                      "another method than a game's cameras were synchronized with the application's configurator "
                      "can drop the game's saved camera roles and offsets and synchronize the cameras again, which a "
                      "line that plays does not")
    no_mode = ("a stitch precision that does not read: pipeline.hmstitcher.properties.high-bit-depth must be auto, "
               "true, false, 1, or 0")
    for option, words, what in (("stitching.sync_method=imu", another_method, "names another synchronization method"),
                                ("pipeline.hmstitcher.properties.high-bit-depth=2", no_mode,
                                 "names a stitch precision that is no mode")):
        playback_refused(["--options=" + option], words, f"a stitched playback that {what}", complete)
        program_refused(["--options=" + option], words, f"Program that {what}", switched_off)
    # The stitcher's own switch: the stitched playback is refused by the key, Program by the launcher's
    # admission, which is asked first and has its own words for a stitcher that is off.
    playback_refused(["--options=pipeline.hmstitcher.enable=0"], naming("pipeline.hmstitcher.enable"),
                     "a stitched playback that names the stitcher's switch", complete)
    program_refused(["--options=pipeline.hmstitcher.enable=0"],
                    "what the AMD launcher's admission refuses: AMD Program currently requires "
                    "stitching.enabled=true", "Program with the stitcher switched off", switched_off)
    # The stitcher's own preview (unit 30e) is a constant of the desktop's lines: a line names it at the value
    # the desktop writes, nought, and at another it is refused by that, with everything as it was.
    shown = ("a constant of the desktop's lines at another value: the launch's options or overlay name "
             "pipeline.hmstitcher.show at 1, and a line names it at 0 alone")
    playback_refused(["--options=pipeline.hmstitcher.show=1"], shown,
                     "a stitched playback that switches the stitcher's own preview on", complete)
    program_refused(["--options=pipeline.hmstitcher.show=1"], shown,
                    "Program that switches the stitcher's own preview on", switched_off)
    # A key that is closed, by an overlay.
    closed = {"~/closed.yaml": "stitching: {mapping_backend: nona}\n"}
    playback_refused(["--settings-overlay=../home/closed.yaml"], naming("stitching.mapping_backend"),
                     "a stitched playback with a closed key by an overlay", dict(complete, **closed))
    program_refused(["--settings-overlay=../home/closed.yaml"], naming("stitching.mapping_backend"),
                    "Program with a closed key by an overlay", dict(switched_off, **closed))
    # The number of frame pairs a solve takes, where the start-up sees the launch solve (a game without its
    # cameras here): the AMD launcher reads the stitcher's own key and the application's configurator writes
    # that key over with the settings' count, so a line the two would solve from another number of pairs is
    # refused by both numbers. The baseline's count is 4.
    new_game = complete_game("game: {}\n")
    def counted_twice(theirs, ours):
        return ("a calibration's frame count that the two programs read differently: the AMD launcher takes "
                f"{theirs} and the application {ours} (the application takes the count from "
                "stitching.calibration_frame_count or the game's saved one, and the stitcher's own key only "
                "against a saved frame plan)")
    playback_refused(["--options=pipeline.hmstitcher.calibration-frame-count=1"], counted_twice(1, 4),
                     "a new game solved from the stitcher's own count", new_game, **TOOLS)
    playback_refused(["--options=pipeline.hmstitcher.calibration-frame-count=2,stitching.calibration_frame_count=3"],
                     counted_twice(2, 3), "a new game with two counts", new_game, **TOOLS)
    # A tool of Hugin's that a solve runs and that is no program: refused before the game is claimed.
    for tool in ("HM_PTO_GEN", "HM_AUTOOPTIMISER", "HM_PANO_MODIFY", "HM_PANO_TRAFO"):
        run = launch(*PLAYBACK, game=dict(new_game, **{"~/no-tool": "#!/bin/sh\n"}),
                     **dict(TOOLS, **{tool: "../home/no-tool"}))
        words = refusal("hm::application::StartUp", "calibrating without Hugin's tools: " + tool +
                        " is not executable: ../home/no-tool")
        expect((run.status, run.out, run.made) == (78, "", []) and run.err == words,
               f"a new game without {tool}: {run.status} {run.err!r} {run.made}")
    # One of the two variables a desktop sets for a calibration, where it is not the number the settings give:
    # both programs end such a launch, and the start-up says so in the launcher's words.
    conflicts = "a launch the AMD launcher refuses: {} conflicts with the calibration settings"
    playback_refused([], conflicts.format("HM_STITCH_CALIBRATION_FRAME_COUNT"),
                     "a new game with another frame count in the environment", new_game,
                     HM_STITCH_CALIBRATION_FRAME_COUNT="2", **TOOLS)
    playback_refused([], conflicts.format("HM_MAX_CONTROL_POINTS"),
                     "a new game with another number of control points in the environment", new_game,
                     HM_MAX_CONTROL_POINTS="7", **TOOLS)
    # No solve is opened that a changed choice asks for (unit 30a). A calibration saved under a claim of its
    # owner, made with the control points' two filters on: a line that names neither asks for the baseline's,
    # which the application's configurator refuses once the game is written. Said before the claim, in its
    # words; a line that names the claim's own filters is opened, and that needs a device.
    claimed = complete_game(COMPLETE_SETTINGS +
                            "    backend_generation:\n"
                            "      invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"
                            "      control_point_matcher: akaze-hamming\n"
                            "      control_point_filtering: {epipolar_ransac: true, homography_consistency: true}\n")
    superseded = ("a launch the application's configurator refuses: Stitching backend choices were superseded for "
                  "this calibration generation (the launch asks for {} and the saved calibration of game was "
                  "reserved with {})")
    filtering = "the control points' filtering {{epipolar-ransac={}, homography-consistency={}}}"
    playback_refused([], superseded.format(filtering.format("false", "false"), filtering.format("true", "true")),
                     "a line that names no filter, on a calibration reserved with both", claimed)
    playback_refused(["--options=stitching.control_point_filtering.epipolar_ransac=true"],
                     superseded.format(filtering.format("true", "false"), filtering.format("true", "true")),
                     "a line that names one of the claim's two filters", claimed)
    playback_refused(["--options=stitching.control_point_filtering.epipolar_ransac=true,"
                      "stitching.control_point_filtering.homography_consistency=true,"
                      "stitching.control_point_matcher=loftr"],
                     superseded.format("the matcher loftr", "the matcher akaze-hamming"),
                     "another matcher than the claim's", claimed)
    # The four options of a line that calibrates (unit 30a). A reference that is no time and an owner that is
    # not the saved calibration's are refused by name before anything is claimed. (A line with one of the
    # four that the start-up opens needs a device: a forced line of a game whose view edit is pending among
    # them, which cancels the request; amd_playing_sides_test holds that it is opened.)
    for words in (["--stitch-frame-time", "x"], ["--stitch-frame-time=soon"]):
        playback_refused(words, "a calibration's reference that is no time (--stitch-frame-time " +
                         words[-1].split("=")[-1] + ")", "a reference that is no time: " + " ".join(words), complete)
    held = ("a calibration another owner holds: the line names the owner {} and the saved calibration of game {} "
            "(Stitching invalidation was superseded)")
    playback_refused(["--clean-expected-invalidation-id", "x"],
                     held.format("x", "has 8829c680-ca2d-4a48-90ac-4c39669a597e"),
                     "an owner that is not the saved calibration's", complete)
    playback_refused(["--clean-expected-invalidation-id=x"], held.format("x", "has none"),
                     "an owner named for a game that has none", new_game)
    program_refused(["--clean-expected-invalidation-id=x", "--force-reconfigure"],
                    held.format("x", "has 8829c680-ca2d-4a48-90ac-4c39669a597e"),
                    "Program forced under an owner that is not the game's", switched_off)
    # An archive or a preview on a graph that itself calibrates (unit 30b): a forced calibration with a mask
    # of the first frame makes its alignment and its mask in the graph that writes the archives. That launch
    # needs a device; with a setting no line may name beside it, it is refused for the setting.
    names_a_setting(launch(*PROGRAM_OF, "--enable-sinks=" + ARCHIVES, "--force-reconfigure",
                           "--options=stitching.rink_mask_frame_time=auto",
                           "--options=pipeline.hmplaycropper.show-scoreboard=0", unnamed, game=switched_off,
                           **TOOLS),
                    "a forced calibration with a first-frame mask into archives, with a projection named")

    # The kind closed by construction (unit 30a, CalibrationLaunch.h), by the built programs. A launch the
    # start-up sees calibrate names only the settings its tables open: a forced line that names the matcher's
    # resolution is refused by the key, and one that switches the sound off by the window's constant, which
    # a line names at 1 alone (unit 30i). The sample application's timed remake is refused on every line. And
    # a game under no owner that has lost every mapping file, whose settings still name a stitched output: the
    # solve could not replace it. Each with everything as it was.
    playback_refused(["--force-reconfigure", "--options=stitching.control_point_resolution=1k"],
                     "calibrating: the launch's options or overlay name stitching.control_point_resolution, and a "
                     "launch that calibrates game names only the settings its two tables open "
                     "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
                     "a forced calibration that names a setting outside its tables", complete)
    playback_refused(["--force-reconfigure", "--options=pipeline.hmaudio.enable=0"],
                     "a constant of the desktop's lines at another value: the launch's options or overlay name "
                     "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
                     "a forced calibration that switches the sound off", complete)
    # The window's settings that a calibration reads (unit 30i). A memory profile that is none of the three is
    # asked of every playback's line ahead of the tables (unit 31h) and refused there, in that unit's form of
    # words. The window's word of no label, which the parser makes a key of, is a key of the window's table:
    # a forced line with it is refused for the sound's constant, which is asked behind the tables' keys. And two
    # values the window's table opens that the application's own parsers refuse once the game is written, on
    # Program's forced line: the other backend's compiled detector by a path the detector's parser does not
    # resolve, and the game's name in the play tracker's database with a semicolon, on a launch that records
    # nothing. Each is refused before the claim, in the parser's words, with everything as it was.
    not_taken_at_the_start(
        [*PLAYBACK, "--force-reconfigure", "--output-label=", "--options=runtime.gpu_memory_profile=tiny"],
        "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard (got 'tiny'))",
        "write auto, low or standard", game=complete)
    playback_refused(["--force-reconfigure", "--output-label=", "--options=pipeline.hmaudio.enable=0"],
                     "a constant of the desktop's lines at another value: the launch's options or overlay name "
                     "pipeline.hmaudio.enable at 0, and a line names it at 1 alone",
                     "a forced calibration with the window's word of no label that switches the sound off", complete)
    program_refused(["--force-reconfigure", "--options=pipeline.primary-gie.model-engine-file=/dev/null/x.engine"],
                    "calibrating with a setting that does not read: pipeline.primary-gie.model-engine-file is a path "
                    "the detector's parser does not resolve (/dev/null/x.engine): Could not parse model-engine-file "
                    "in primary-gie",
                    "Program forced with an engine's path that does not resolve", switched_off, **TOOLS)
    program_refused(["--force-reconfigure",
                     "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=g;h"],
                    "calibrating with a setting that does not read: "
                    "pipeline.ds-playtracker.private-properties.telemetry-game-id: Private plugin property value for "
                    "'telemetry-game-id' must not contain '=' or ';' (the launch records nothing, so the play "
                    "tracker's parser reads the name as it stands)",
                    "Program forced with a game's name the private properties' parser refuses", switched_off, **TOOLS)
    # A line's sinks and sources are named by its two options alone: the application applies a line's other
    # options after it has switched the pipeline's sinks and sources by those two, so one that names a sink's
    # or a source's switch or type would make a sink or a source the start-up never saw. Refused by its name
    # on every kind of line, with everything as it was.
    def switched(key, why="the application applies an option after it has switched those sections by the two, so "
                          "the section would be as the option says"):
        return ("a sink or a source that a setting of the launch's own names: the launch's options name " + key +
                ", and a line's sinks and sources are named by --enable-sinks and --enable-sources alone (" + why +
                ")")
    archive_on = "--options=pipeline.sink5.enable=1"
    playback_refused([archive_on], switched("pipeline.sink5.enable"),
                     "a stitched playback that switches an archive on by an option", complete)
    playback_refused(["--force-reconfigure", archive_on], switched("pipeline.sink5.enable"),
                     "a forced calibration that switches an archive on by an option", complete)
    program_refused([archive_on], switched("pipeline.sink5.enable"),
                    "Program into the sink that discards that switches an archive on by an option", switched_off)
    program_refused(["--enable-sinks=RENDER", archive_on], switched("pipeline.sink5.enable"),
                    "Program under a preview that switches an archive on by an option", switched_off,
                    line=PROGRAM_OF)
    program_refused(["--enable-sinks=" + ARCHIVES, "--options=pipeline.sink1.type=3"],
                    switched("pipeline.sink1.type"),
                    "Program into its archives that gives another sink a file's type", switched_off,
                    line=PROGRAM_OF)
    playback_refused(["--options=pipeline.source1.enable=0"], switched("pipeline.source1.enable"),
                     "a stitched playback that switches a camera off", complete)
    # The table of a launch that calibrates names leaves and closes the values too: three lines that would end
    # behind the game's writes are refused before the game is claimed, with everything as it was. A table
    # key made a map on a forced line; a filter that is no YAML boolean on a line of another reference; a
    # reference that is no time on a forced line.
    playback_refused(["--force-reconfigure", "--options=pipeline.hmaudio.alsa-dest-device.x=1"],
                     "calibrating: the launch's options or overlay name pipeline.hmaudio.alsa-dest-device.x, and a "
                     "launch that calibrates game names only the settings its two tables open "
                     "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
                     "a forced calibration that makes the sound device a map", complete)
    for arguments, part, name in (
            (["--stitch-frame-time=00:00:05", "--options=stitching.control_point_filtering.epipolar_ransac=1"],
             "Invalid stitching.control_point_filtering: ", "a filter spelled 1 on a line of another reference"),
            (["--force-reconfigure", "--options=stitching.stitch_frame_time=no-time"],
             "stitching.stitch_frame_time: ", "a reference that is no time on a forced line"),
            # A time to the claim's reader and none to the application's strict one, which it asks once the
            # game is cleaned and claimed.
            (["--force-reconfigure", "--options=stitching.stitch_frame_time=5"],
             "Invalid stitching.stitch_frame_time: ", "a reference of 5 on a forced line")):
        run = launch(*PLAYBACK, *arguments, game=complete)
        said = "The AMD application does not yet support calibrating with a setting that does not read: " + part
        expect(run.status == 78 and run.err.startswith(said) and
               run.err.endswith(" (hm::application::StartUp)\n"),
               f"{name}: refused by name with 78: {run.status} {run.err!r}")
        expect(run.out == "" and run.made == [] and (run.notes, run.diagnostics) == ([], 0),
               f"{name}: everything is as it was: {run.out!r} {run.made} {run.notes}")
    # The review of a saved ice mask (unit 30f: the prompts): where the environment asks for it as the stitching
    # library reads the request and the saved mask is not marked reviewed, the application's configurator makes
    # the mask again under the prompt and the AMD launcher opens the saved mask's review. The start-up sees the
    # launch calibrate. A calibration that has an owner is opened under its prompt, which needs a device and
    # is not made here. A game with no saved state, as the application leaves one it calibrated itself, has no
    # owner: it is refused by name, on Program's line and on the panorama's line with its mask, with
    # everything as it was; and so is a forced line under the leveling's variable.
    saved_state = ("hstream_ui:\n  stitching_calibration:\n    status: complete\n"
                   "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n    rink_mask_status: complete\n")
    unowned = program_game(program_settings(saved_state, "") +
                           "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n")

    def no_owner(variable, why, ends):
        return ("calibrating with a prompt and no owner: " + variable + " asks for it, and game would be calibrated "
                "(" + why + ") under no owner: " + ends + "; the AMD launcher reserves an owner for every "
                "calibration")
    unplayed = ("a prompt is answered for a calibration that has an owner, and no launch of the one application has "
                "played one that has none")
    unreviewed = no_owner("HSTREAM_RINK_MASK_PAINT_FLOW",
                          "the saved rink mask is not marked reviewed and HSTREAM_RINK_MASK_PAINT_FLOW asks for its "
                          "review (rink.mask_frame.manually_reviewed)", unplayed)
    program_refused([], unreviewed,
                    "Program under the review's variable, the saved mask not marked reviewed, a game with no owner",
                    unowned, HSTREAM_RINK_MASK_PAINT_FLOW="1")
    playback_refused(["--stitching-calibration-with-ice-mask"], unreviewed,
                     "the panorama with its mask under the review's variable, the mask not marked, a game with no "
                     "owner", unowned, HSTREAM_RINK_MASK_PAINT_FLOW="1")
    playback_refused(["--force-reconfigure"],
                     no_owner("HSTREAM_RINK_LEVELING_FLOW", "--force-reconfigure",
                              "the solve would end at its prompt with the game written (Interactive rink leveling "
                              "requires a reserved stitching calibration generation)"),
                     "a forced line under the leveling's variable, a game with no owner",
                     unowned, HSTREAM_RINK_LEVELING_FLOW="1")
    playback_refused(["--force-reconfigure"],
                     no_owner("HSTREAM_PROJECTION_CROP_FLOW", "--force-reconfigure",
                              "the solve would end at its prompt with the game written (Interactive cropping "
                              "requires a reserved calibration generation)"),
                     "a forced line under the crop's variable, a game with no owner",
                     unowned, HSTREAM_PROJECTION_CROP_FLOW="1")
    # A calibration under its owner whose operator could ask for a tool that is not there: refused before the
    # game is claimed, with everything as it was.
    playback_refused(["--force-reconfigure"],
                     "calibrating with a prompt without Hugin's tools: HM_ENBLEND is not executable: /no/such/tool "
                     "(an operator's answer can ask for the crop by the content, or for a geometry the in-process "
                     "renderer declines, and nona and enblend render both)",
                     "a forced line under the crop's variable, under an owner, with a tool an answer can call for "
                     "missing", complete, HSTREAM_PROJECTION_CROP_FLOW="1", HM_ENBLEND="/no/such/tool")
    # A key as it is written is not the setting: the resolver's setter and the application's drop an empty
    # component of a key, so this is the archive's switch, refused as the plain spelling is.
    playback_refused(["--options=pipeline..sink5.enable=1"], switched("pipeline.sink5.enable"),
                     "a stitched playback that switches an archive on by a key with an empty component", complete)
    program_refused(["--options=.pipeline.source1.enable.=0"], switched("pipeline.source1.enable"),
                    "Program that switches a camera off by a key with empty components", switched_off)
    # Two options that name a setting and one below it: the launcher's resolver applies a line's option groups
    # in the line's order and the application every option in the order of its key. The sound device, a value
    # by the second group, would be a map to the application, once the forced clean has removed the calibration.
    device = "pipeline.hmaudio.alsa-dest-device"
    playback_refused(["--force-reconfigure", f"--options={device}.x=1", f"--options={device}=null"],
                     f"options that the two programs apply in two orders: the line's options name {device} and "
                     f"{device}.x, of which one is the other's setting or a setting below it; the AMD launcher "
                     "applies a line's option groups in the line's order and the application applies every option "
                     "in the order of its key, so the two would not read one document",
                     "a forced calibration whose options make the sound device a value and a map", complete)
    program_refused(["--options=pipeline.application.use-nvmultiurisrcbin=1"],
                    switched("pipeline.application.use-nvmultiurisrcbin",
                             "the setting brings sources of another kind than the recorded cameras"),
                    "Program with sources of another kind", switched_off)
    playback_refused(["--options=pipeline.tests.pipeline-recreate-sec=5"],
                     "a pipeline that is made again on a timer (pipeline.tests.pipeline-recreate-sec 5): the "
                     "application would destroy its pipeline and make it again while game plays, which no launch of "
                     "the one application has done",
                     "a stitched playback that asks for the timed remake", complete)
    unowned = (COMPLETE_SETTINGS[:COMPLETE_SETTINGS.index("hstream_ui:")] +
               "rink:\n  stitched_output_generation: an-output\n")
    playback_refused([],
                     "calibrating a game whose saved output the solve could not replace: game has none of its "
                     "mapping files left and its settings still name a stitched output "
                     "(rink.stitched_output_generation) under no owner: the application's configurator would make "
                     "the alignment again with nothing removed (a file of the alignment is missing), and the rink "
                     "mask of that alignment could not be published",
                     "a stitched playback of a game under no owner without its mapping files",
                     complete_game(unowned, without=tuple(name for name in ALIGNMENT if name.startswith("mapping_"))))

    # The saved maps against the canvas the launch's settings ask for, on the stitched line as on Program's:
    # an account's settings name a width where the line cannot, and the launcher makes the calibration
    # again for it. Refused where the maps' record reads and is of another canvas, with everything as it was.
    narrower = {"~/.hstream/hstream.yaml": "stitching:\n  max_output_width: 1024\n"}
    playback_refused([], "calibrating: the AMD launcher would calibrate game before it plays its stitched panorama "
                     "(the saved maps are of another canvas width)" + OTHER_SOLVE,
                     "a stitched playback at a narrower canvas by the account's settings",
                     dict(program_game(), **narrower))
    program_refused([], calibrating("the saved maps are of another canvas width") + OTHER_SOLVE,
                    "Program at a narrower canvas by the account's settings", dict(switched_off, **narrower))

    # A rotation of the stitched output that the game's saved settings hold as authorized while the game
    # played, for both lines (unit 30c): read as the configurator's settling reads the saved settings. One
    # nobody holds is settled when the configurator loads the game, and its launch goes on, which needs a
    # device. What is made here is what the settling itself would end the launch for, refused in its words
    # with everything as it was: an authorization whose output the settings do not name.
    unsettled = ("a rotation of the stitched output whose authorization does not read: Pending stitched-output "
                 "generation must be a nonempty scalar")
    playback_refused([], unsettled, "a stitched playback of a game with an authorization and no output for it",
                     complete_game(COMPLETE_SETTINGS + "rink:\n  stitched_output_pending_authorization_id: one\n"))
    program_refused([], unsettled, "Program of a game with an authorization and no output for it",
                    program_game(PROGRAM_SETTINGS +
                                 "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n"
                                 "  stitched_output_pending_authorization_id: one\n"))
    # The job's telemetry choice (unit 26) is the one key of `hstream_ui` a playback line may name: the
    # exporter and the desktop put it on every line they write, a managed run's among them. A line that goes
    # on needs a device, so here the key stands beside one that is refused, and the refusal names that one:
    # the keys are read in their own order, and the telemetry choice comes first. The saved job's other
    # keys stay refused by name.
    chosen = "--options=hstream_ui.job.capture_telemetry=false"
    counted = "--options=stitching.mapping_backend=nona"
    playback_refused([chosen, counted], naming("stitching.mapping_backend"),
                     "a stitched playback with the job's telemetry choice beside a closed key", complete)
    program_refused([chosen, counted], naming("stitching.mapping_backend"),
                    "Program with the job's telemetry choice beside a closed key", switched_off)
    playback_refused(["--options=hstream_ui.job.arguments=x"], naming("hstream_ui.job.arguments"),
                     "a stitched playback that names the saved job's arguments", complete)
    program_refused(["--options=hstream_ui.job.arguments=x", chosen], naming("hstream_ui.job.arguments"),
                    "Program that names the saved job's arguments beside the telemetry choice", switched_off)
    # Unit 25's two rules above hold for an archive's line as for Program's other one (unit 26): they are
    # asked after the archives' own, of the same resolved launch.
    for sinks in (ARCHIVES, STITCHED, ARCHIVES + "," + STITCHED):
        program_refused(["--enable-sinks=" + sinks, counted], naming("stitching.mapping_backend"),
                        f"Program into {sinks} that names a closed key", switched_off, line=PROGRAM_OF)
        program_refused(["--enable-sinks=" + sinks], unsettled,
                        f"Program into {sinks} of a game with an authorization and no output for it",
                        program_game(PROGRAM_SETTINGS +
                                     "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n"
                                     "  stitched_output_pending_authorization_id: one\n"), line=PROGRAM_OF)
    # What unit 31b opens, each with a closed setting of the calibration named beside it: the line is refused
    # for that setting, which the start-up asks behind them, so the rink map on an archive, the launcher's own
    # bitrate, a detector that passes frames by and a camera framed by the rink map of a game that has its
    # map's file refuse no line.
    mapped = dict(switched_off)
    mapped["_hockeymon/rink-map.yaml"] = "a map\n"
    for words, name, game in (
            (["--enable-sinks=" + ARCHIVES, "--options=output.rink-map.enable=true"], "the rink map", switched_off),
            (["--enable-sinks=" + ARCHIVES + "," + STITCHED, "--options=output.rink-map.enable=true",
              "--start-time=60", "-t", "4", "--label=x"], "the rink map on its four archives", switched_off),
            (["--enable-sinks=" + ARCHIVES, "--options=runtime.amd.output.bitrate_kbps=20000"],
             "the launcher's own bitrate", switched_off),
            (["--enable-sinks=" + ARCHIVES, "--options=pipeline.primary-gie.interval=2"],
             "a detector that passes frames by", switched_off),
            (["--enable-sinks=FAKE", "--options=pipeline.primary-gie.interval=1"],
             "a detector that passes a frame by, into the sink that discards", switched_off),
            (["--enable-sinks=" + ARCHIVES, framing], "a camera framed by the rink map", mapped),
            (["--enable-sinks=FAKE", framing], "a camera framed by the rink map, into the sink that discards",
             mapped)):
        program_refused([*words, counted], naming("stitching.mapping_backend"),
                        f"Program with {name} and a closed setting", game, line=PROGRAM_OF)
    # A scoreboard in use (units 26 and 30d): saved corners at which the board is drawn are played into
    # archives, into the sink that discards and beside a preview. A line that goes on needs a device, so here
    # it also names a closed key, and the refusal names that key: the board is not what refuses it. The
    # camera's switch alone is refused into archives too.
    drawn = program_game(PROGRAM_SETTINGS +
                         "  scoreboard: {perspective_polygon: [[100, 50], [400, 50], [400, 150], [100, 150]]}\n")
    for sinks in ("FAKE", "RENDER", "RENDER,FAKE", ARCHIVES + ",RENDER"):
        program_refused(["--enable-sinks=" + sinks, counted], naming("stitching.mapping_backend"),
                        f"Program into {sinks} of a game whose scoreboard is drawn, with a closed key", drawn,
                        line=PROGRAM_OF)
    for sinks in (ARCHIVES, STITCHED, ARCHIVES + "," + STITCHED):
        program_refused(["--enable-sinks=" + sinks, counted], naming("stitching.mapping_backend"),
                        f"Program into {sinks} of a game whose scoreboard is drawn, with a closed key", drawn,
                        line=PROGRAM_OF)
        program_refused(["--enable-sinks=" + sinks, "--options=rink.scoreboard.camera.enabled=true"], NO_CROP,
                        f"Program into {sinks} with the scoreboard camera's switch alone", switched_off,
                        line=PROGRAM_OF)

    # ---- Unit 31c: the detection benchmark's line, and every launch next to it that the start-up refuses ----

    # The line the start-up opens: the benchmark's flag on a playback's line, with a time limit, into the
    # sink that discards and without the stage's flag. It needs a device and is not made here. Next to it,
    # on the complete game: a line that is none is refused as a launch, and what the AMD launcher's own
    # benchmark would end a launch for is refused before the claim in the launcher's words; every one of
    # them leaves the game and everything else as it was.
    benchmark = ["--benchmark-detection", "-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                 "--time-limit=86400"]
    for words in (benchmark[:-1],
                  [*benchmark[:-1], "--clip-end-time=0:03"],
                  [*benchmark, "--stitching-calibration-only"],
                  ["--benchmark-detection=1", *benchmark[1:]],
                  ["--benchmark-detection", "-g", "game", "--enable-sources=URI-MULTIPLE",
                   "--enable-sinks=ENCODE_FILE", "--time-limit=86400"],
                  ["--benchmark-detection", "-g", "game", "--enable-sinks=FAKE", "--time-limit=86400"],
                  [*benchmark, "--benchmark-stitching"],
                  ["--benchmark-stitching", *benchmark[1:]],
                  [*benchmark, "--require-telemetry-replay"],
                  [*benchmark, "--stitch-rotate-degrees=0"],
                  [*benchmark, "--gpu-id", "0"],
                  [*benchmark, "--render-realtime"]):
        refused_at_the_start(words, game=complete)
    refused_at_the_start(benchmark, game=complete, HSTREAM_CALIBRATION_PENDING="2")
    refused_at_the_start(benchmark, game=complete, HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.yaml"))
    # With the render sink the benchmark's line is no line either, alone or beside the sink that discards
    # (unit 31e): what the start-up refuses of a recording and of two settings beside a preview and that sink
    # is Program's, and a benchmark's line, which is read as the stitched playback's, never comes to those
    # readings. With a telemetry directory or a detector's interval named, which such a Program line is
    # refused for by name, the benchmark's line is refused as a launch all the same, the game as it was.
    for sinks in ("RENDER", "RENDER,FAKE", "FAKE,RENDER"):
        shown = [*benchmark[:4], "--enable-sinks=" + sinks, benchmark[5]]
        for named in ([], ["--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=../home/recordings"],
                      ["--options=pipeline.primary-gie.interval=2"]):
            refused_at_the_start([*shown, *named], game=complete)

    def benchmark_refused(arguments, words, name, game, **more):
        run = launch(*benchmark, *arguments, game=game, **more)
        expect(run.status == 78, f"{name}: refused with 78, not {run.status}")
        expect(run.err == refusal("hm::application::StartUp", words), f"{name}: refused by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: the game and everything else are as they were: {run.made}")
        expect((run.notes, run.diagnostics) == ([], 0), f"{name}: a refused launch has no log: {run.notes}")

    launchers = "a benchmark the AMD launcher refuses: "
    turned = (launchers + "A benchmark measures the unrotated stitch: its settings rotate the stitched output "
              "(stitching.post_stitch_rotate_degrees)")
    replays = launchers + "The detection benchmark needs a detector: turn off historical telemetry reuse"
    benchmark_refused(["--options=stitching.post_stitch_rotate_degrees=1.5"], turned,
                      "a detection benchmark at a rotation", complete)
    benchmark_refused([], turned, "a detection benchmark turned by the account's settings",
                      dict(complete, **{"~/.hstream/hstream.yaml": "stitching:\n  post_stitch_rotate_degrees: 1.5\n"}))
    # The saved output's own rotation, at which the stitched playback is opened, is refused of a benchmark.
    benchmark_refused([], turned, "a detection benchmark of a game saved at a rotation",
                      complete_game(COMPLETE_SETTINGS + "stitching:\n  post_stitch_rotate_degrees: 1.5\n"
                                    "  generated_field_mask_post_stitch_rotate_degrees: 1.5\n"))
    benchmark_refused([], launchers + "The detection benchmark measures stitched frames",
                      "a detection benchmark of a game that is not stitched",
                      complete_game(COMPLETE_SETTINGS + "stitching:\n  enabled: false\n"))
    benchmark_refused(["--options=telemetry.reuse.mode=detections", "--options=telemetry.reuse.database=a.db"],
                      replays, "a detection benchmark that replays a recording's detections", complete)
    benchmark_refused(["--options=telemetry.reuse.mode=tracks", "--options=telemetry.reuse.database=a.db"],
                      replays, "a detection benchmark that replays a recording's tracks", complete)
    benchmark_refused(["--options=telemetry.reuse.mode=sometimes"],
                      launchers + "Telemetry replay: unknown reuse mode: sometimes",
                      "a detection benchmark whose replay's selection does not read", complete)
    # The stitched playback's rules hold for the line: a setting of the calibration that no line may name, a
    # rotation left authorized, settings that do not resolve. And a benchmark makes no calibration (unit 30a):
    # of a game the start-up sees calibrate, and under a completion the environment asks for, the line is
    # refused by the game's name.
    benchmark_refused(["--options=stitching.mapping_backend=nona"],
                      naming("stitching.mapping_backend"),
                      "a detection benchmark that names a setting of the calibration no line may name", complete)

    def calibrated_first(why):
        return (f"the detection benchmark of a game that would be calibrated first: game ({why}): the benchmark "
                "plays a saved calibration")

    benchmark_refused([], calibrated_first("the calibration is pending under its owner and its files are not yet "
                                           "removed (stage input)"),
                      "a detection benchmark of a game whose calibration is pending",
                      complete_game(COMPLETE_SETTINGS.replace("status: complete", "status: pending")))
    benchmark_refused([], calibrated_first("a completion the environment asks for (HSTREAM_CALIBRATION_PENDING)"),
                      "a detection benchmark under a completion the environment asks for", complete,
                      HSTREAM_CALIBRATION_PENDING="1")
    benchmark_refused([], "a rotation of the stitched output whose authorization does not read: Pending "
                      "stitched-output generation must be a nonempty scalar",
                      "a detection benchmark of a game with an authorization and no output for it",
                      complete_game(COMPLETE_SETTINGS + "rink:\n  stitched_output_pending_authorization_id: one\n"))
    run = launch(*benchmark, "--settings-overlay=" + os.path.join(root, "no-overlay.yaml"), game=complete)
    expect(run.status == 78 and run.out == "" and run.made == [] and
           run.err.startswith("The AMD application does not yet support a stitched playback whose settings do "
                              "not resolve: "),
           f"a detection benchmark whose overlay is not there, in the stitched playback's words: {run.status} "
           f"{run.err!r} {run.made}")

    # A player scan (unit 31f): the report, both numbers, the search's seconds and where the scan starts, on a
    # line that is otherwise Program's into the sink that discards. The start-up reads its game as it reads
    # Program's and writes nothing. A scan the start-up opens needs a device (the scan's cases play it): what
    # is made here is what a scan's line is refused for before its game is claimed, by the built program.
    scan = [*PROGRAM, "--stitching-player-scan-output=" + os.path.join(root, "scan.yaml"),
            "--stitching-player-scan-interval-ms=500", "--stitching-player-scan-frame-count=2", "-t=4"]
    starts = ["--start-time=60"]
    wraps = ["--stitching-player-scan-reference=-00:00:02", "--stitching-player-scan-playback-start=00:01:00"]
    # No line: a number the line leaves out, which the two programs would read as two scans; where the scan
    # starts said not at all, or twice; a label, which names an output a scan does not have.
    for words in (scan, [*scan, *starts, *wraps], [*scan[:-3], *scan[-2:], *starts], [*scan[:-2], scan[-1], *starts],
                  [*scan, *starts, "--label=x"]):
        refused_at_the_start(words, game=program)
    # Nor a scan under a managed run's manifest.
    refused_at_the_start([*scan, *starts], game=program, HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.json"))
    first = "a player scan of a game that would be calibrated first: game (%s): Player frame scanning requires a " \
            "completed baseline calibration"
    # A game the application would calibrate first, in the application's own sentence: by what the start-up
    # sees of Program's line of the same game, and by saved maps of another canvas than the launch asks for.
    program_refused(starts, first % "no saved rink mask", "a scan of a game without its rink mask",
                    program_game(without=("rink_mask_0.png",)), line=scan)
    program_refused(wraps, first % "the calibration is pending under its owner and its files are not yet removed "
                    "(stage input)", "the desktop's scan of a game whose calibration is pending",
                    program_game(program_settings("status: complete", "status: pending")), line=scan)
    program_refused([*starts, "--options=stitching.max_output_width=1536"],
                    first % "the saved maps are of another canvas width than the launch asks for",
                    "a scan at another canvas than the saved maps'", program, line=scan)
    # What a scan's line names, and the model cache: under another calibration's environment too, which a
    # scan's line is not asked for.
    stale = dict(HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="features",
                 HSTREAM_CALIBRATION_INVALIDATION_ID="another-calibration-run")
    for environment in ({}, stale):
        program_refused([*starts, "--options=stitching.projection=cylindrical"],
                        "calibrating: the launch's options or overlay name stitching.projection, a setting the "
                        "stitching's calibration of game is made from, and a scan's line names only those a line "
                        "that plays may, the stitcher's show and the control points' selection",
                        "a scan that names the projection", program, line=scan, **environment)
        program_refused([*starts, "--options=runtime.amd.model_cache.enable=false"],
                        "a player scan the AMD launcher refuses: A player scan identifies its detector by the "
                        "compiled model's cache key: enable runtime.amd.model_cache",
                        "a scan whose settings turn the model cache off", program, line=scan, **environment)
    # A scan at another rotation than the saved output's would turn that output, which drops the saved rink
    # mask once the game is claimed: it is refused as a scan of a game that would be calibrated first, with
    # the two angles (unit 31h; a scan at the saved output's own rotation goes on, and needs a device). Nor
    # is a launch scanned that names a setting the two programs read in two places.
    program_refused([*starts, "--options=stitching.post_stitch_rotate_degrees=1.5"],
                    "a player scan of a game that would be calibrated first: game (the game's record of the "
                    "rotation its rink mask was made for is none and the launch's stitched output is rotated by "
                    "1.5): Player frame scanning requires a completed baseline calibration",
                    "a scan whose option turns the stitched output", program, line=scan)
    program_refused([*wraps, "--options=pipeline.primary-gie.gie-unique-id=7"],
                    "a player scan whose settings name pipeline.primary-gie.gie-unique-id, which the two AMD "
                    "programs read in two places: the application's detector takes the component its section names "
                    "and the AMD launcher's scan the inference file's",
                    "a scan whose option names the detector's component by its section", program, line=scan)
    expect(not os.path.exists(os.path.join(root, "scan.yaml")), "no refused scan left a report")

    # The exported job (unit 31g, amd_sides/JobLaunch.h): the line `hstream-job` writes into a script, which is
    # Program's line into archives in a managed run with the job's flag. No launch here goes on, so what is
    # made is each refusal of a job's line by the built program: what such a line may not hold, by name and
    # before the game is read; a line that is none with the flag as without; and the refusals of the line the
    # job is read as, which the job's line gets too. Each leaves the game and everything else as it was.
    job = ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE", "--encode-job",
           "--options=pipeline.hmaudio.enable=1"]

    def job_of(sinks, *more):
        return ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--encode-job", *more]

    def job_refused(arguments, words, name, game, **more):
        run = launch(*arguments, game=game, **more)
        expect((run.status, run.out, run.made, run.notes, run.diagnostics) == (78, "", [], [], 0) and
               run.err == refusal("hm::application::StartUp", words),
               f"{name}: {run.status} {run.err!r} {run.made}")

    running = dict(switched_off)
    running["~/run.yaml"] = "state: running\ntelemetry_only: false\n"
    under = dict(HSTREAM_JOB_MANIFEST="../home/run.yaml")
    job_refused(job, JOB_OUTSIDE_A_RUN, "the exporter's own line with no manifest", switched_off)
    job_refused(job, JOB_OUTSIDE_A_RUN, "a job under a manifest's name that is empty", switched_off,
                HSTREAM_JOB_MANIFEST="")
    for directory in ("", "/games/game"):
        job_refused(job, JOB_WATCHED, f"a job under a browser's watch [{directory}]", running,
                    HSTREAM_BATCH_PREVIEW_DIR=directory, **under)
    job_refused(job_of("FAKE"), JOB_NO_ENCODER % "FAKE", "a job into the sink that discards", running, **under)
    job_refused(job_of("RENDER,ENCODE_FILE"), JOB_NO_ENCODER % "RENDER",
                "a job with the render sink beside its archive", running, **under)
    job_refused([*PLAYBACK, "--encode-job"], JOB_NO_ENCODER % "FAKE",
                "the stitched playback's line with the job's flag", complete)
    # The stitched-only job, as the exporter writes it, is a line the start-up opens under a running manifest
    # of a run into archives: no launch here is that one. Each of these is refused.
    stitched_only = job_of(STITCHED, "--stitching-calibration-only",
                           "--options=hstream_ui.job.capture_telemetry=false")
    job_refused(stitched_only, JOB_OUTSIDE_A_RUN, "the stitched-only job with no manifest", switched_off)
    job_refused(stitched_only, JOB_WATCHED, "the stitched-only job under a browser's watch", running,
                HSTREAM_BATCH_PREVIEW_DIR="/games/game", **under)
    job_refused(job_of(STITCHED + ",ENCODE_FILE", "--stitching-calibration-only"),
                JOB_ON_THE_PANORAMAS_LINE % "ENCODE_FILE", "a Program archive on the panorama's line of a job",
                running, **under)
    # The rink map on the stitched-only job's archive: settings of the map that its resolver refuses are refused
    # by name before the game is claimed, with the map on and with it off; the sinks' side would say them behind
    # the claim.
    job_refused(job_of(STITCHED, "--stitching-calibration-only", "--options=output.rink-map.enable=true",
                       "--options=output.rink-map.size=huge"),
                JOB_MAP_UNRESOLVED, "the stitched-only job with a rink map's size its resolver does not take",
                running, **under)
    job_refused(job_of(STITCHED, "--stitching-calibration-only", "--options=output.rink-map.pool-frames=1"),
                JOB_MAP_UNRESOLVED, "the stitched-only job with the map's pool frames its resolver does not take",
                running, **under)
    for flag in ("--benchmark-detection", "--benchmark-stitching-only"):
        job_refused(job_of("FAKE", flag, "-t=5"), JOB_BENCHMARK % (flag, NEEDS_MORE[flag]),
                    f"{flag} with the job's flag", complete)
    # A line that is no playback's line is none with the flag either: the flag given a value, which is named
    # by that form (unit 31h), and a line the launcher's parser turns down without the flag.
    refused_at_the_start(["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE",
                          "--encode-job=1"], game=running, **under)
    refused_at_the_start(job_of("ENCODE_FILE,ENCODE_FILE"), game=running, **under)
    # Nor does a line's form that the application does not take change with the flag (unit 31h): a letter one
    # of the two tables does not have, an option of the NVIDIA application's, the launcher's own benchmark, a
    # question among the words and a line without its sources are each refused by the form's name, on the
    # job's line as on the same line without the flag; and the flag's own word in a value's place is a value
    # that begins with a dash.
    managed_run = ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"]
    for more in (["-p", "playback.realtime=false"], ["-o", "playback.realtime=false"], ["-e", "URI-MULTIPLE"],
                 ["-k", "ENCODE_FILE"], ["-x", "0"], ["-d", "graph.dot"], ["-i", "file:///a.mp4"],
                 ["--gpu-id", "0"], ["--benchmark-stitching", "-t=5"], ["--version"]):
        for line in ([*managed_run, "--encode-job", *more], [*managed_run, *more]):
            expect(FORMS.named(line) is not None, f"{' '.join(line)}: the reading names a form of the line")
            refused_at_the_start(line, game=running, **under)
    for line in (["-g", "game", "--enable-sinks=ENCODE_FILE", "--encode-job"],
                 [*managed_run, "--label", "--encode-job"]):
        expect(FORMS.named(line) is not None, f"{' '.join(line)}: the reading names a form of the line")
        refused_at_the_start(line, game=running, **under)
    # A job's line that is a benchmark's without a time limit is a playback's line: the job's own refusal
    # answers, where the same line without the flag is refused by the form of a benchmark without a limit.
    for flag in ("--benchmark-detection", "--benchmark-stitching-only"):
        job_refused([*managed_run, "--encode-job", flag], JOB_BENCHMARK % (flag, NEEDS_MORE[flag]),
                    f"{flag} without a time limit, with the job's flag", running, **under)
        expect(FORMS.named([*managed_run, flag]) is not None, f"{flag} without a limit: the reading names the form")
        refused_at_the_start([*managed_run, flag], game=running, **under)
    # The refusals of the managed run a job's line is read as.
    for state, words, name in (
            ("state: running\ntelemetry_only: true\n", "Telemetry-only publication cannot start a video archive",
             "a job under a manifest for the telemetry alone"),
            ("state: created\n", "Managed pipeline requires a running manifest", "a job whose run is not under way")):
        run_of = dict(switched_off)
        run_of["~/run.yaml"] = state
        job_refused(job, managed + words, name, run_of, **under)
        job_refused(stitched_only, managed + words, name + ", the stitched-only job", run_of, **under)
    job_refused(job, "a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST): Unable to open run manifest: "
                "No such file or directory", "a job whose manifest is not there", switched_off,
                HSTREAM_JOB_MANIFEST=os.path.join(root, "no-manifest.yaml"))
    # A job is played of a game that plays, of one that is short of its rink mask alone where the mask is of
    # a selected time, which is made in passes, and at a rotation that turns the saved output (unit 31j). One
    # that calibrates while a prompt's variable asks for its prompt, one that makes its alignment and one that
    # calibrates in the graph it asks for is refused by the job's name before every other question of the
    # calibration.
    job_refused(job, JOB_UNDER_A_PROMPT % (JOB_MASK_UNREVIEWED, "HSTREAM_RINK_MASK_PAINT_FLOW"),
                "a job under the variable of the mask's review, of a mask not marked reviewed", running,
                HSTREAM_RINK_MASK_PAINT_FLOW="1", **under)
    unmasked = program_game(
        PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n",
        without=("rink_mask_0.png",))
    unmasked["~/run.yaml"] = running["~/run.yaml"]
    # The job of a game without its rink mask goes on and needs a device. Here it also names a key that
    # neither table of a line that calibrates opens, and the refusal names that key: the job's name is not
    # what refuses it, and the exporter's own switch of the recorded sound is a line of the closed table.
    job_refused([*job, "--options=pipeline.hmaudio.source-id=1"],
                "calibrating: the launch's options or overlay name pipeline.hmaudio.source-id, and a launch that "
                "calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
                "kWindowCalibrationSettings)",
                "a job of a game without its rink mask, with a key outside its two tables", unmasked,
                **under)
    # The window's table (unit 30i) is a job's line's too (unit 30n): the recipe the window saves for a job
    # names the window's settings. The tone's key goes on with such a job and needs a device; a tone past its
    # bounds is the AMD launcher's own resolver's to refuse, of every line and ahead of the tables, and the
    # synchronization method the window names is the window's table's own question of a job's line: another
    # than the saved game's is refused by name.
    not_taken_at_the_start(
        [*job, "--options=video_out.tone.exposure=9"],
        "settings the AMD launcher ends a launch for (Program tone controls exceed their supported range)",
        "correct the setting that sentence names", game=unmasked, **under)
    job_refused([*job, "--options=stitching.sync_method=imu"],
                "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's "
                "options or overlay name stitching.sync_method as imu and game resolves audio without it: the "
                "application takes a game's generated camera roles for expired where the method is not the one they "
                "were made with",
                "a job of a game without its rink mask whose line names another method than the game's", unmasked,
                **under)
    # The same game with corners nobody has chosen (unit 30d). The job's page behind the mask's passes is the
    # managed run's refusal, as its line's. With nobody to ask the job would come to its first picture without
    # corners, which a job of a game that plays has played and no job behind passes: by the job's name.
    unchosen = program_game(without=("rink_mask_0.png",))
    unchosen["~/run.yaml"] = running["~/run.yaml"]
    job_refused(job, under_manifest, "a job of a game without its rink mask whose board's corners nobody has chosen",
                unchosen, **under)
    for variable in ("HSTREAM_PROGRAM_BATCH", "HM_NO_SCOREBOARD"):
        job_refused(job, JOB_NOBODY_BEHIND % variable,
                    f"the same job with nobody to ask behind the mask's passes, under {variable}", unchosen, **under,
                    **{variable: "1"})
    job_refused([*job_of("ENCODE_PROGRAM_4K_FILE"), "--options=pipeline.hmaudio.enable=true"],
                "calibrating with a setting that does not read: pipeline.hmaudio.enable is no switch of the "
                "recorded sound: it reads as 0 or 1",
                "a job of a game without its rink mask, with the sound's switch spelled as a boolean", unmasked,
                **under)
    # A mask of the first frame is made in the graph the job asks for, which the application keeps from the
    # recording's beginning and makes again from later: by the job's name either way. And under a prompt's
    # variable a job whose mask would be made in passes is refused by the job's name too, whichever of the
    # three variables asks.
    job_refused([*job, "--options=stitching.rink_mask_frame_time=auto"],
                JOB_CALIBRATES % "no saved rink mask",
                "a job whose rink mask would be made in the graph it asks for, which the application would keep",
                unmasked, **under)
    for variable in ("HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_PROJECTION_CROP_FLOW", "HSTREAM_RINK_MASK_PAINT_FLOW"):
        job_refused(job, JOB_UNDER_A_PROMPT % ("no saved rink mask", variable),
                    "a job of a game without its rink mask under " + variable, unmasked,
                    **{variable: "1"}, **under)
    job_refused([*job, "--options=stitching.rink_mask_frame_time=auto", "--start-time=5"],
                JOB_CALIBRATES % "no saved rink mask",
                "the same job from later in the recording, whose graph the application would make again",
                unmasked, **under)
    # The stitcher's own switch of the mask, by a layer below the line: the application asks it where it
    # decides whether a mask is made, and with it off makes no pass and no mask. The job the start-up sees
    # make its mask is refused by the job's name, under each form the configurator's reader takes for off. On
    # it goes on and needs a device: here it also names a key outside its two tables, and the tables refuse.
    for value in ("0", "false", "off", "'0'", "maybe"):
        switched = program_game(
            PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n"
            "pipeline:\n  hmstitcher:\n    private-properties:\n      calibrate-field-mask: %s\n" % value,
            without=("rink_mask_0.png",))
        switched["~/run.yaml"] = running["~/run.yaml"]
        job_refused(job, JOB_MAKES_NO_MASK % "no saved rink mask",
                    f"a job of a game without its rink mask whose settings switch the stitcher's mask off [{value}]",
                    switched, **under)
    for value in ("1", "true", "'TRUE'", "~"):
        switched = program_game(
            PROGRAM_SETTINGS + "  scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}\n"
            "pipeline:\n  hmstitcher:\n    private-properties:\n      calibrate-field-mask: %s\n" % value,
            without=("rink_mask_0.png",))
        switched["~/run.yaml"] = running["~/run.yaml"]
        job_refused([*job, "--options=pipeline.hmaudio.source-id=1"],
                    "calibrating: the launch's options or overlay name pipeline.hmaudio.source-id, and a launch "
                    "that calibrates game names only the settings its two tables open (kOpenCalibrationSettings, "
                    "kWindowCalibrationSettings)",
                    f"the same job with the switch on [{value}] and a key outside its two tables",
                    switched, **under)
    job_refused([*job, "--force-reconfigure"], JOB_CALIBRATES % "--force-reconfigure",
                "a job with a forced calibration", running, **under)
    job_refused([*stitched_only, "--force-reconfigure"], JOB_CALIBRATES % "--force-reconfigure",
                "the stitched-only job with a forced calibration", running, **under)
    # A job that turns the saved output is its line's launch that turns. Program's job would ask for its
    # board's corners at a page behind the mask's passes, in a managed run: the scoreboard's own refusal. The
    # stitched-only job goes on and needs a device; here it also names a key neither of its tables opens.
    job_refused([*job, "--stitch-rotate-degrees=1.5"], JOB_TURNS_TO_A_PAGE,
                "a job that turns the saved output, whose board would be asked for at a page", running, **under)
    # Run detached the same job would come to its first picture without corners: the job's own refusal, in
    # the turn's words.
    job_refused([*job, "--stitch-rotate-degrees=1.5"], JOB_NOBODY_BEHIND_A_TURN % "HSTREAM_PROGRAM_BATCH",
                "a detached job that turns the saved output", running, **under, HSTREAM_PROGRAM_BATCH="1")
    job_refused([*stitched_only, "--stitch-rotate-degrees=1.5", "--options=pipeline.sink5.codec=2"],
                "turning the stitched output: the launch's options or overlay name pipeline.sink5.codec, and a "
                "launch that turns the saved output of game names only the settings its two tables open "
                "(kOpenCalibrationSettings, kWindowCalibrationSettings)",
                "the stitched-only job that turns the saved output, with a key outside its tables", running, **under)
    # The stitched archive's filter and bitrate are read before the claim as the application reads them behind
    # it, where that archive is among the line's sinks: a turn has written its game by then.
    job_refused([*stitched_only, "--stitch-rotate-degrees=1.5", "--options=pipeline.sink5.bitrate=0"],
                "calibrating with a setting that does not read: pipeline.sink5.bitrate is no bitrate of the stitched "
                "archive (0): the application reads a whole number above nought that an int holds",
                "the stitched-only job that turns the saved output, with its archive's bitrate at nought", running,
                **under)
    job_refused([*stitched_only, "--stitch-rotate-degrees=1.5",
                 "--options=pipeline.sink5.interpolation-method=none-such"],
                "calibrating with a setting that does not read: pipeline.sink5.interpolation-method is no filter's "
                "name (none-such): the application reads default, nearest, bilinear, algo1 to algo4, cubic or "
                "bicubic, super, lanczos, nicest, or 0 to 6",
                "the stitched-only job that turns the saved output, with a filter that is none", running, **under)
    # A job under the variable of the layout's editor is no line, either of them.
    refused_at_the_start(job, game=running, HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR="/tmp", **under)
    refused_at_the_start(stitched_only, game=running, HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR="/tmp", **under)
    # A player scan's line and a materialization's with the job's flag (unit 31f made every word of either a
    # playback's word, so each comes to the job's question): by the job's name, and nothing is made.
    job_refused(job_of("FAKE", "--stitching-player-scan-output=" + os.path.join(root, "job-scan.yaml"),
                       "--stitching-player-scan-interval-ms=500", "--stitching-player-scan-frame-count=2",
                       "--start-time=60", "-t=4"),
                JOB_SCANS % "--stitching-player-scan-output", "a player scan's line with the job's flag", running,
                **under)
    job_refused(job_of("FAKE", "--stitching-materialize-selected-frames",
                       "--clean-expected-invalidation-id=another-calibration-run", "-t=1"),
                JOB_MATERIALIZES, "a materialization's line with the job's flag", running, **under)
    expect(not os.path.exists(os.path.join(root, "job-scan.yaml")), "no refused job left a scan's report")
    # The stitched-only job's archive: the launcher's outputs' settings, which the sinks' side resolves behind
    # the claim, are asked before it. The launcher's main ends every launch for settings that do not resolve,
    # and the line's remaining forms ask them of every line (unit 31h): the form's name answers.
    not_taken_at_the_start([*stitched_only, "--options=runtime.amd.output.keyframe_interval=0"],
                           "settings the AMD launcher ends a launch for (Invalid Program output configuration: "
                           "Output setting must fit a positive integer: runtime.amd.output.keyframe_interval)",
                           "correct the setting that sentence names", game=running, **under)
    # A cleanup's word beside the job's flag is no playback's line: the launcher's reading stays the one of
    # the line as it is, and the launch ends in the parser's words for the flag, as a cleanup that is none.
    turned_down(["-g", "game", "--clean", "--encode-job"], "INVALID_ARGUMENT: Unknown option --encode-job")
    # A job's scoreboard. No launch has played a job with a scoreboard's camera: it is refused by the job's name
    # (JobsScoreboardNotPlayed). The camera's switch alone is no camera to the launcher's resolver: the job's
    # question says nothing of it, and the line's own refuses it in the launcher's words. A camera with its
    # crop and its source's size is one, and a job with it is refused by the job's name.
    # Corners nobody has chosen are the line's own question (unit 31j): a job is answered as the same line
    # without the flag, by the environment it runs in. A job that asks, asks nobody or saves the zeros goes on
    # and needs a device; here it is refused where the line is: under a page the selector could not serve,
    # and with a layout in use and nobody to ask, each in the line's own sentence and not by the job's name.
    # A board that is drawn at saved corners is played by a job as by every line into archives: such a line
    # goes on and needs a device, so here it also names a closed key, and the refusal names that key: the
    # board is not what refuses the job.
    job_refused([*job, "--options=rink.scoreboard.camera.enabled=true"], NO_CROP,
                "a job with the scoreboard camera's switch alone", running, **under)
    filmed = program_game(PROGRAM_SETTINGS +
                          "  scoreboard: {camera: {enabled: true, polygon: [[10, 10], [200, 10], [200, 100], "
                          "[10, 100]], source_dimensions: [1920, 1080]}}\n")
    filmed["~/run.yaml"] = running["~/run.yaml"]
    job_refused(job, JOB_FILMED, "a job with the scoreboard's own camera", filmed, **under)
    unselected = dict(program)
    unselected["~/run.yaml"] = running["~/run.yaml"]
    job_refused(job, selector, "a job of a game whose scoreboard's corners nobody has chosen, under a page the "
                "selector could not serve", unselected, **under, **unserved)
    for variable in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"):
        job_refused([*job, "--options=rink.scoreboard.readings.layout=" + layout], unasked,
                    f"a job that reads a board without corners, under {variable}", unselected, **under,
                    **{variable: "1"})
    drawn_under = dict(drawn)
    drawn_under["~/run.yaml"] = running["~/run.yaml"]
    job_refused([*job, counted], naming("stitching.mapping_backend"),
                "a job of a game whose scoreboard is drawn at saved corners, with a closed key", drawn_under, **under)

    # The reading of a log. One the writer finished is held to its records; one that says it dropped records
    # and one that was cut at the exit are not; and the launches above left logs the writer finished, so the
    # records were read.
    read = dict(logs)
    expect(read["finished"] > 0, f"the launches left logs their writer finished: {read}")

    def session(events, crumbs):
        place = Path(tempfile.mkdtemp(dir=root))
        for name, text in (("events.log", events), ("breadcrumbs.log", crumbs)):
            if text is not None:
                (place / name).write_text(text)
        return place

    said = "1 tid=2 stderr one line \n"
    error = "3 tid=2 amd-error the error\n"
    left = "4 tid=2 process-exit 1\n"
    for name, events, crumbs, category, expected, holds, held in (
            ("a finished log with the record", said + error, left, "amd-error", ["the error"], True, ["the error"]),
            ("a finished log without it", said, left, "amd-error", ["the error"], False, []),
            ("a finished log with another", said + error, left, "amd-error", ["an error"], False, ["the error"]),
            ("a finished log with one more", said + error + error, left, "amd-error", ["the error"], False,
             ["the error"] * 2),
            ("a line's end is a space", said, left, "stderr", ["one line"], True, ["one line"]),
            ("a log cut before the record", said, "0 tid=2 process started\n", "amd-error", ["the error"], True, []),
            ("a log cut with no breadcrumb", said, None, "amd-error", ["the error"], True, []),
            ("an exit that is part of another word", said, "4 tid=2 process-exited 1\n", "amd-error", ["the error"],
             True, []),
            ("a log that says it dropped records", said + "diagnostics dropped-records=1\n", left, "amd-error",
             ["the error"], True, []),
            ("a session without a log", None, left, "amd-error", ["the error"], False, []),
    ):
        expect(log_holds(session(events, crumbs), category, expected) == (holds, held), f"the reading of {name}")
    expect(log_holds(None, "amd-error", ["the error"]) == (False, []), "the reading of a launch with no session")

    print(f"{launches} launches, {len(failures)} failed expectations; logs read: {read['finished']} finished, "
          f"{read['cut']} cut at the exit")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
