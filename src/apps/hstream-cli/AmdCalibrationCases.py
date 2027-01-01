#!/usr/bin/env python3
"""The calibration's cases, for the AMD launcher and for the one application.

    AmdCalibrationCases.py CLI SNAPSHOT [--editor=EDITOR] [--one --launcher=LAUNCHER [--capture=CAPTURE]] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT is the user configuration every launch is given
(HSTREAM_USER_CONFIG_SNAPSHOT), as the launcher's own calibration test is given one. The cases are that test's
(AmdOnePassCalibrationTest.py), as functions of a program and its role, each on a game of its own so that a
case can be played alone: a private recording that holds the two cameras and nothing else, made of links.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

LAUNCHER is the AMD launcher, for the one application's cases that begin from a calibration saved under an
owner. The application, as on NVIDIA, saves no state for a solve of its own whose line names no owner and
whose reference is the recording's beginning, so such a game is made as the games a deployment holds were:
by the launcher. A case that needs it and is not given it fails by name.

CAPTURE is the one application built to capture its configurator's document (`configurator_guard_one`): where
it is given, the case of the dialog's lines holds that the word `--show` changes nothing of the pipeline the
configurator makes of the preview's line.

EDITOR is the program that makes an edited match set without the desktop (`amd_edited_match_set`), for the
case that solves from manual control points. That case fails by name where it is not given.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game whose saved settings list the two cameras'
recordings (only that list is read), HSTREAM_AMD_TEST_START_SECONDS, Hugin's tools, the rink model, ffmpeg and
PyYAML. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch; with
HSTREAM_AMD_TEST_KEEP, a directory, each case's game is kept there as far as its saved settings and a listing.
Without a case's name every case is played, and the test fails at its end with the cases that failed.

amd_calibration_case_test plays every case against a stand-in program (AmdCalibrationStandIn.py): no GPU.
"""

from collections import Counter, namedtuple
from fractions import Fraction
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import queue
import re
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import uuid

import yaml

from AmdOnePassCalibrationTest import check_db_restart_edit, launch, request_owner_stop, set_saved_scalar
from AmdProgramLifecycleTest import clean_environment, launched_apart, left_by_a_killed_test

CASES = ["fresh", "pending", "stale", "missing_file", "mask_only", "retimed", "stopped", "owner_stopped",
         "restart", "kept", "kept_four", "restart_edit", "completed", "forced", "reference", "owner", "with_mask",
         "desk_pending",
         "archive", "preview", "reference_edit", "choice_edit", "maps_gone", "neural", "forced_choice",
         "reference_choice", "candidate", "edited",
         # A calibration in the graph the launch asks for, with outputs on that graph (unit 30b).
         "restart_outputs", "kept_outputs", "completed_outputs", "monitor", "monitor_kept", "replay_refused",
         "framed_refused",
         # Outputs on a graph the application keeps (unit 30m): where the alignment stands, and where the
         # launch makes it.
         "kept_completed", "kept_owed", "kept_monitor", "monitor_kept_plain", "kept_stitched", "kept_program",
         "kept_preview", "kept_channels", "kept_camera", "kept_commands",
         # Three more launches of a kept graph: a forced line of a calibrated game with every output, a stop
         # inside the calibration with outputs on the line, and the panorama into the sink that discards.
         "kept_forced", "kept_stopped", "kept_panorama",
         # A kept graph under the monitor that is paused with the scoreboard layout's variable, and keeps a
         # picture (unit 30m's second part).
         "kept_layout_picture"]

# The stages of a solve and of a rink mask, by the names the stitcher's records give them.
SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
MASK = "rink-mask"

# The launcher's words for a line's reference that is not the saved calibration's.
REFERENCE_FIXED = "AMD playback requires --stitch-frame-time to match the saved calibration reference"

# A reference past the end of any recording that is shorter than a day, and the last the grammar takes.
PAST_END = "23:59:59"

# What a claim of a game leaves in its state directory once it is given back: the locks' files and the rink
# journal, each empty or as the claim wrote it.
CLAIM_LEAVES = (".game-operation.lock", ".hstream-config.lock", ".hstream-rink-journal-v1", ".hstream-rink.lock")

# What each program says where the answer is the launcher's own.
#   state          when a calibration is saved with a state of its own (`hstream_ui.stitching_calibration`:
#                  status, owner, the mask's status): `always` for the launcher, which reserves an owner for
#                  every calibration; `owned` for the application, which as on NVIDIA saves none for a solve
#                  whose line names no owner and whose reference is the recording's beginning: such a game's
#                  calibration is its files
#   stale          a game whose project file is newer than the maps made from it: what the program does
#                  (`refuses` with a status and words, or `calibrates`)
#   pending_owner  whether a calibration left pending keeps its owner when a launch finishes it
#   restart        the records of a calibration's end and of the playback that follows it, in their order: the
#                  launcher says that its playback starts and that it has restarted; the application says the
#                  second alone, as NVIDIA's does
#   interrupted    the status of a launch whose calibration an interrupt stopped: the signal's for the
#                  launcher, the application's own for the application
#   interrupted_own  that status where the calibration is made in the graph the launch asks for (a mask of
#                  the first frame): the launcher makes that calibration in passes too, and ends with the
#                  signal's status; the application ends with status 0 and says `App run successful`. Its one
#                  stage ends as a run that was stopped, and no pass of a mask follows it, whose
#                  cancellation is the application's 1 of `interrupted`
#                  (PipelineApp.cpp: `Rink mask preparation stopped before completion`)
#   mask_only      a game marked as pending from the mask's stage whose mask's file is still there: the
#                  launcher goes by the saved state and makes the mask again (`masks`); the application goes by
#                  the files, as on NVIDIA, plays the mask it finds and leaves the saved state as it was
#                  (`plays`). With the file gone, as a desktop that marked the game leaves it, both make it.
#   forced_owner   the owner after `--force-reconfigure`: a new one for the launcher (`new`); the application
#                  stages none for a game that had none (`none`)
#   completed      the stages a launch says, each with its last status, where a desktop asks for the
#                  completion of a calibration that is complete already: none for the launcher; the
#                  application's stitcher finds the mask and says that stage complete, with no start
#   reference_edit a line's reference that is another time than a complete calibration's, inside the
#                  recording: the launcher `refuses` the line with a status and words and leaves the game as
#                  it was; the application `solves` again at that reference, as its configurator does on
#                  NVIDIA
#   past_end       the status and the words of a launch whose reference by the line is past the recording's
#                  end, on a complete calibration: the launcher's refusal of every reference that is not the
#                  saved one's; the application's start-up's, before it claims the game
#   choice_edit    a line whose choice of the calibration (a filter of the control points) is not the saved
#                  calibration's own: the launcher `plays` and the choice does nothing; the application
#                  `refuses` before it claims the game, with a status and the words for a game whose
#                  calibration is saved under an owner (`owned`), for one the program calibrated itself
#                  (`own`), and for a line that names no filter after a calibration that named one, whose
#                  choice the calibration wrote into the game's settings (`generated`): the application's
#                  configurator takes such a choice back before it resolves the launch, and the launch then
#                  asks for the layers' own
#   reference_count the status and the words of a line whose reference is another time, with the line's own
#                  frame count, on a game the program calibrated itself: the launcher's refusal of every
#                  reference that is not its saved one's; the application's start-up's, for the count its
#                  configurator would save for such a game, the baseline's
#   reference_choice the status and the words of a line whose reference is another time, with another choice
#                  than the saved calibration's, at the saved maps' canvas width: the launcher's refusal of
#                  every reference that is not its saved one's; the application's start-up's, before it claims
#                  the game. A launch of the application that went on solved at the new reference, framed the
#                  alignment again in a pass of its own, made its mask in a third pass and ended there by the
#                  application's count of preparation passes, with status 10 and nothing played
#   reference_width a line whose reference is another time, with another canvas width than the saved maps':
#                  the launcher takes the calibration's way in for the canvas and `solves` again there, at the
#                  line's reference; the application `refuses` the line before it claims the game, with a
#                  status and words. Its configurator would publish a request to frame the saved alignment
#                  again beside the pending calibration, and a launch that went on solved, framed again, made
#                  its mask and ended the same way
#   maps_gone      a game the program calibrated itself that has lost every mapping file: the launcher
#                  `solves` again, under a new owner; the application, whose game has no owner, `refuses`
#                  before it claims the game, with a status and words: the alignment made again could not
#                  publish its rink mask over the output the game has saved
#   kept_from      the pair a launch's records begin with where it calibrates with more than one pair in
#                  the graph it asks for, from the recording's beginning: the launcher makes that calibration
#                  in passes and plays from the recording's `first` pair; the application keeps the graph
#                  that calibrated, whose stitcher hands on the `last taken` of its calibration pairs as its
#                  first output, and its records begin there
#   kept_count     how many pairs such a launch says against the line's limit, which is a time: the launcher
#                  counts the pairs it reads and says `the limit`'s; the application's graph that still
#                  calibrates is not bounded by a count of pairs (PipelineApplication::bound_playback_frames),
#                  so the pairs in the graph follow the one that reached the limit and it says `more`, a
#                  number that is a run's
#   unmasked       what the saved state says of the rink mask after a solve that makes none, the stitched stage's
#                  without its mask: the launcher writes `omitted`; the application leaves the mask's status as
#                  the game had it, `pending` for a candidate
#   shown          the stitched stage under a window on a game whose calibration is complete and has no mask, as
#                  the Stitching Experiments dialog previews a candidate: the launcher takes the calibration's
#                  way in for a mask that was left out, makes nothing, says the calibration complete and its
#                  playback restarted, and writes the game's settings (`restarts`); the application plays the
#                  saved calibration, says no record and writes nothing (`plays`)
#   restart_edit   who holds a game that is edited while its playback restarts: the launcher's own check of
#                  its four edits (AmdOnePassCalibrationTest.check_db_restart_edit), which holds the launcher's
#                  records and the words of its three refusals. What the application says of the mask's two
#                  edits is the prompts' cases' (AmdPromptCases.py, `restart_edit`); nothing stands here.
#   archives       the archives a Program line with outputs names beside its preview: Program's archive for
#                  the launcher, whose own runner writes no stitched archive; Program's and the stitched one
#                  for the application
#   layers         the layers a preview is launched with (HSTREAM_UI_PREVIEW_OVERLAYS), or nothing: the
#                  launcher's own runner draws no Rink layer; the application's preview is launched with the
#                  three, and says the rink mask its Rink layer loaded
#   drawn          whether the case reads, of a preview that draws into no window, how many pictures each
#                  channel drew (HSTREAM_AMD_PREVIEW_DRAWN, said at the run's end). The application's preview
#                  says the count on every such line. The launcher's own Program runner says none; its shared
#                  graph, which plays the panorama's line under a window, says one, and these cases do not
#                  read it there: the launcher's preview is held by the channel's first picture alone
#   replay         the status and the words of Program's launch that replays a recording on a game that is
#                  still to be calibrated, and what the refusal may leave in the game's state that was not
#                  there: the launcher's own sentence, said once it holds the game, whose claim leaves its
#                  three lock files and the rink journal in a new game; the application's start-up's, which
#                  holds the application's own sentence, before it claims the game, and leaves nothing
#   framed         the status and the words of a forced launch of a game whose own settings frame the camera
#                  by the rink map: the application's start-up's, before it claims the game. The launcher's
#                  own runner takes no framed camera, and its case is not played
#   key            what the key `p` gets: the application's pipeline waits until `r` and says nothing (nothing
#                  here); the launcher has no keys but `q` and says so, in these words
#   budget         the budget of one preview, which a shown channel's first picture is fitted to (`fitted`):
#                  the application says it where it builds a preview under the desktop's channels (`said`:
#                  HSTREAM_PREVIEW_MEMORY per-route-budget-bytes); the launcher says none (`unsaid`), and its
#                  monitor of the panorama is fitted to one of the two the settings hold, the ordinary one
#                  or the low memory profile's, whichever its card gives it
#   program_shown  the size Program's channel says its first picture at: `fitted` to that budget for the
#                  application, as every channel of its preview is; Program's `own` size for the launcher,
#                  whose own runner shows the picture its Program output has
ANSWERS = {
    "launcher": dict(state="always",
                     stale=("refuses", 1, "Program requires compatible saved stitching artifacts"),
                     pending_owner="kept",
                     restart=[("calibration", "complete"), ("playback-restart", "started"),
                              ("playback-restart", "complete")],
                     interrupted=128 + signal.SIGINT, interrupted_own=128 + signal.SIGINT,
                     mask_only="masks", forced_owner="new",
                     completed={}, restart_edit=check_db_restart_edit,
                     reference_edit=("refuses", 1, REFERENCE_FIXED), past_end=(1, REFERENCE_FIXED),
                     choice_edit=("plays",), reference_count=(1, REFERENCE_FIXED), maps_gone=("solves",),
                     reference_choice=(1, REFERENCE_FIXED), reference_width=("solves",), unmasked="omitted",
                     shown="restarts",
                     archives="ENCODE_FILE", layers=None, drawn=False,
                     replay=(1, "Historical telemetry requires its original completed calibration", CLAIM_LEAVES),
                     framed=None,
                     key="runtime command failed: unsupported or malformed AMD Program command\n",
                     budget="unsaid", program_shown="own",
                     kept_from="first", kept_count="the limit"),
    "one": dict(state="owned", stale=("calibrates",), pending_owner="kept",
                restart=[("calibration", "complete"), ("playback-restart", "complete")],
                interrupted=1, interrupted_own=0, mask_only="plays", forced_owner="none",
                completed={MASK: "complete"}, restart_edit=None,
                reference_edit=("solves",),
                past_end=(78, "First calibration frame is outside the synchronized recording"),
                choice_edit=("refuses", 78,
                             dict(owned="Stitching backend choices were superseded for this calibration generation",
                                  own="calibrating again for another choice of the calibration",
                                  generated="calibrating again for another choice of the calibration")),
                reference_count=(78, "a calibration's frame count that a reference by the line would save as another"),
                maps_gone=("refuses", 78, "calibrating a game whose saved output the solve could not replace"),
                reference_choice=(78, "calibrating again at another reference with another choice than the saved "
                                      "calibration's"),
                reference_width=("refuses", 78, "the saved maps are of another canvas width"),
                unmasked="pending", shown="plays",
                archives="ENCODE_FILE,ENCODE_STITCHED_FILE", layers="players,play,rink", drawn=True,
                replay=(78, "a launch the application refuses once the game is claimed: Historical telemetry "
                            "requires completed, unchanged stitching calibration", ()),
                framed=(78, "a camera framed by the rink map on a launch that makes its alignment"),
                key=None,
                budget="said", program_shown="fitted",
                kept_from="last taken", kept_count="more"),
}

# The cases a role does not play, each with why. Named by hand such a case fails with that sentence.
NOT_PLAYED = {
    "one": dict(restart_edit="the edits of a game while its playback restarts are the launcher's own check, made "
                             "with a prompt's variable and a telemetry database: the application's answers to "
                             "the mask's two edits are the prompts' cases' (AmdPromptCases.py, restart_edit)"),
    "launcher": dict(framed_refused="the launcher's own runner takes no camera framed by the rink map; on the "
                                    "graph of its that frames it calibrates such a game and then ends at the "
                                    "map's load, which this case does not play",
                     kept_stitched="the launcher's own runner writes no stitched archive",
                     kept_channels="the launcher's own runner shows no channel of Stitched's on Program's line",
                     kept_camera="the launcher's own runner shows no channel of a camera's on Program's line"),
}

# The maps a launch that makes the alignment writes: two of them tell a new solve by their times.
MAPS = ["mapping_0000.tif", "mapping_0001.tif"]

# What a launch says where it is given another owner than the pending calibration's: the stitching library's
# words, which both programs' reservations end with.
SUPERSEDED = "Stitching invalidation was superseded"

Run = namedtuple("Run", "code log left")

# How long the case that sends a run commands waits where it waits (kept_commands): how long the process
# stands stopped inside its pause; how long a paused run is then watched for a pair it must not say; how long
# a pipeline that a key pauses is given to stand; and how long it is then watched. A stand-in's test gives
# its own.
Pace = namedtuple("Pace", "still quiet settle key_quiet")
PACE = Pace(still=1.0, quiet=0.5, settle=3.0, key_quiet=2.0)


def commands():
    """The pause and command cases' file, whose runner the one case here that sends a run commands shares
    (AmdPauseCommandCases.py, beside this file): a launch with its input open, and steps that wait for a
    line, for pairs or for a time."""
    if not hasattr(commands, "module"):
        spec = importlib.util.spec_from_file_location(
            "pause_command_cases", Path(__file__).with_name("AmdPauseCommandCases.py"))
        commands.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(commands.module)
    return commands.module


def text_of(run):
    return "".join(run.log)


def structural_file(cli):
    """The one structural file a launch that names none reads: `ds_hockey_app_config.yaml` of the
    configuration's directory, found as the programs find that directory (common/BaselineConfig.cpp,
    resolve_root; the recording cases' AmdRestCases.structural_file is the same rule): the first of these
    places that holds the baseline."""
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


def play(args, env, steps=(), patience=900):
    """One launch, read to its end. `steps` are (when, act) pairs, each taken once, in the order given: `when`
    is a text a line begins with, or a function of a line that returns something true for it; `act` is called
    with the process. Returns the exit code, every line, and the processes the launch left behind: it is
    started in a session of its own, and whatever still runs in that session when it has ended is one. A run
    that outlives `patience` seconds is killed, and that fails. A launch ends with the test that made it
    (AmdProgramLifecycleTest.py, launched_apart)."""
    process = launched_apart(args, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    began = time.monotonic()
    log, pending = [], list(steps)
    try:
        while True:
            try:
                line = lines.get(timeout=1)
            except queue.Empty:
                assert time.monotonic() - began < patience, ("no end", "".join(log)[-3000:])
                continue
            if line is None:
                break
            log.append(line)
            if pending:
                when, act = pending[0]
                if line.startswith(when) if isinstance(when, str) else when(line):
                    pending.pop(0)
                    act(process)
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        reader.join(timeout=2)
        process.stdout.close()
    # What is still running in the launch's session. A process that has ended and waits to be reaped is
    # not one: under a test's runner that reaps for nobody it would stand there for good.
    listed = subprocess.run(["ps", "-o", "pid=,stat=", "--sid", str(process.pid)], capture_output=True,
                            text=True).stdout.splitlines()
    left = [fields[0] for fields in (line.split() for line in listed) if len(fields) == 2 and "Z" not in fields[1]]
    return Run(code, log, left)


class Context:
    """What the cases are played with: the program and its role, where the cameras' recordings are, the
    second a launch starts at, where to write, and the user configuration every launch is given."""

    def __init__(self, cli, application, source, start, directory, snapshot, patience=900, launcher=None,
                 capture=None, editor=None, pace=PACE):
        self.cli, self.application, self.launcher, self.capture = cli, application, launcher, capture
        self.editor, self.pace = editor, pace
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.source, self.start, self.directory = Path(source), start, Path(directory)
        self.snapshot, self.patience = snapshot, patience
        self.cameras = yaml.safe_load((self.source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
        self.kept = 0

    def structural(self):
        """The structural file the desktop names on its lines: the one a launch that names none reads."""
        return str(structural_file(self.cli))


class Case:
    """One case's game, and the launches made on it."""

    def __init__(self, context, name):
        self.context, self.name = context, name
        self.root = context.directory / (name + "-" + context.role)
        self.game = self.root / "game"
        source = context.source
        for side in ("left", "right"):
            for chapter in context.cameras[side]:
                path = source / chapter
                destination = self.game / (path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"

    def environment(self, more=None):
        env = clean_environment()
        for name in ("HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_INVALIDATION_ID",
                     "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_AMD_PROGRAM_RUNNER", "HM_NO_SCOREBOARD"):
            env.pop(name, None)
        env.update(HM_GAME_DIR=str(self.root), HM_OUTPUT_WORK_DIR=str(self.root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=self.context.snapshot)
        env.update(more or {})
        return env

    def line(self, *extra, start=None, **more):
        """The launcher's own test line: Program into the sink that discards, a quarter of a second, a rink
        mask of a selected time, on this case's game. That line names the solve's one frame pair by the
        stitcher's own key, which the launcher reads and the application's configurator writes over, as on
        NVIDIA; so the pair is named by the setting the application reads as well, and both programs solve
        from one pair."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        named = ["--options=runtime.amd.model_cache.directory=" + cache] if cache else []
        named.append("--options=stitching.calibration_frame_count=1")
        return launch(self.context.cli, self.game, self.context.start if start is None else start, *named, *extra,
                      **more)

    def launch(self, args, steps=(), env=None):
        run = play(args, self.environment(env), steps, self.context.patience)
        self.keep(run)
        return run

    def keep(self, run):
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.context.kept += 1
            Path(logs, "%02d-%s-%s.log" % (self.context.kept, self.name, self.context.role)).write_text(text_of(run))

    def saved(self):
        return yaml.safe_load(self.config.read_text())

    def calibration(self):
        return self.saved()["hstream_ui"]["stitching_calibration"]

    def state_saved(self):
        """The saved state of the calibration, or nothing for a game that has none."""
        return (self.saved().get("hstream_ui") or {}).get("stitching_calibration")

    def owner(self):
        """The saved calibration's owner, or nothing for a game without a saved state."""
        return (self.state_saved() or {}).get("invalidation_id")

    def generation(self):
        return (self.state / "stitching_generation_id").read_bytes()

    def maps(self):
        """The maps as they stand, by their files' times: a launch that made the alignment again wrote them
        again. (The identity beside them does not tell that for a solve without an owner: two such solves of
        one pair of frames have one identity.)"""
        return tuple((name, (self.state / name).stat().st_mtime_ns) for name in MAPS)

    def listing(self):
        """Every file of the game's saved state with its size and its bytes' hash: two listings are equal
        where a launch made, removed and wrote nothing."""
        return {str(path.relative_to(self.state)): (path.stat().st_size, hashlib.sha256(path.read_bytes()).hexdigest())
                for path in sorted(self.state.rglob("*")) if path.is_file()} if self.state.is_dir() else {}

    def archives(self):
        """The video files a launch of this case wrote: everything below the case's root that is a video by
        its name and is no link to a recording."""
        return sorted(path for path in self.root.rglob("*")
                      if path.suffix.lower() in (".mp4", ".mkv") and path.is_file() and not path.is_symlink())

    def mark(self, **values):
        """Writes values of the saved calibration's state, each as text, every other byte of the settings as
        it was."""
        text = self.config.read_text()
        for key, value in values.items():
            text = set_saved_scalar(text, ["hstream_ui", "stitching_calibration", key], value)
        self.config.write_text(text)

    def calibrated(self, owned=False):
        """This case's game calibrated with the launcher's own test line: where a case begins from a saved
        calibration. By the program under test; where the case begins from a calibration saved under an owner
        (`owned`) and that program saves none for a solve of its own, by the AMD launcher, as the games a
        deployment holds were. Returns that launch's text."""
        args, answers = self.line(), self.context.answers
        if owned and answers["state"] != "always":
            assert self.context.launcher, (self.name, "this case begins from a calibration saved under an owner, "
                                           "which this program does not save for a solve of its own: name the "
                                           "AMD launcher with --launcher=PATH")
            args, answers = [self.context.launcher] + args[1:], ANSWERS["launcher"]
        run = self.launch(args)
        self.ended_well(run, "the calibration the case begins from")
        self.played(run, "the calibration the case begins from", answers=answers)
        if owned:
            assert self.owner(), (self.name, "the calibration the case begins from has no owner", self.state_saved())
        return text_of(run)

    def ended(self, run, code, what):
        """What every launch is held to: its status, no claim and no process left, and no line that says
        MIOpen could not keep its kernels."""
        text = text_of(run)
        assert run.code == code, (self.name, what, "the status", run.code, text[-4000:])
        assert not (self.state / "game-operation.yaml").exists(), (self.name, what, "claimed")
        assert not run.left, (self.name, what, "a process is left", run.left)
        assert "MIOpen Error" not in text, (self.name, what, "MIOpen could not keep its kernels")

    def ended_well(self, run, what):
        self.ended(run, 0, what)
        text = text_of(run)
        assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (
            self.name, what, "a failed record", text[-4000:])

    def played(self, run, what, tracks=True, answers=None):
        """A launch that calibrated and then played: the records of a calibration's end and of the playback
        that follows, in their order and each once, as the program says them; no pair before the calibration is
        complete; pairs, as many records as the last one counts; and a calibration that is saved as complete,
        or, for a program that saves no state for it, not saved as anything else. `answers` is the row of the
        program that made the launch, where that is not the one under test. Returns the pairs."""
        answers = answers or self.context.answers
        text = text_of(run)
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == answers["restart"], (self.name, what, "the restart's records", records)
        summaries = re.findall(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
        assert len(summaries) == 1, (self.name, what, "the last record, once", summaries, text[-3000:])
        counted, observed = int(summaries[0][0]), int(summaries[0][1])
        assert (observed > 0) == tracks, (self.name, what, "the track observations", observed)
        # A graph that prepares the calibration says no pair: the first one is the playback's.
        first = text.find("HSTREAM_AMD_FRAME ")
        complete = text.index("HSTREAM_CALIBRATION stage=calibration status=complete")
        assert first > complete, (self.name, what, "a pair was reported before the calibration was complete")
        frames = len(re.findall(r"^HSTREAM_AMD_FRAME ", text, re.M))
        assert frames == counted > 0, (self.name, what, "the pairs", frames, counted)
        state = self.state_saved()
        assert state is not None or answers["state"] != "always", (self.name, what, "no saved state")
        assert state is None or state["status"] == "complete", (self.name, what, "the saved state", state)
        return frames

    def stages(self, run):
        """The stages a launch's records name, in the order they first appear, with each one's last status."""
        last = {}
        for name, status in re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text_of(run), re.M):
            if name not in ("calibration", "playback-restart"):
                last[name] = status
        return last

    def once(self, run, what):
        """Nothing of a calibration is made twice in a launch, whichever graph it was made in and however
        often the launch made its graph again: every stage that says it is complete says so once."""
        said = Counter(re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=complete", text_of(run), re.M))
        twice = {stage: count for stage, count in said.items() if count > 1}
        assert not twice, (self.name, what, "a stage completed more than once", twice)

    def solved(self, run, what, mask=True, stages=SOLVE):
        """The launch made the alignment: every stage of a solve, each ended complete, in their order and
        once; and the mask's stage after them where one is made. `stages` are the solve's where they are not
        all of them: a solve that starts from the control points says neither of the first two."""
        last = self.stages(run)
        expected = list(stages) + ([MASK] if mask else [])
        assert list(last) == expected and set(last.values()) == {"complete"}, (self.name, what, "the stages", last)
        self.once(run, what)

    def record(self):
        """The record of the game's maps (`stitching_canvas_provenance`), by its lines' names: what the
        alignment was made with, as both programs' solves write it."""
        lines = (self.state / "stitching_canvas_provenance").read_text().splitlines()
        return dict(line.split("=", 1) for line in lines if "=" in line)

    def masked(self, run, what):
        """The launch made the rink mask alone, once."""
        last = self.stages(run)
        assert last == {MASK: "complete"}, (self.name, what, "the stages of a mask alone", last)
        self.once(run, what)


def named_otherwise(line, **values):
    """A line with another value for settings its options name: each of `values`, a setting's name with its
    dots as two underscores, is named once by the line, and its value is replaced."""
    for key, value in values.items():
        key = key.replace("__", ".")
        found = re.compile(r"(?<![\w.-])%s=[^,]*" % re.escape(key))
        assert sum(len(found.findall(word)) for word in line if word.startswith("--options=")) == 1, (
            "the line names %s once" % key, line)
        line = [found.sub("%s=%s" % (key, value), word) if word.startswith("--options=") else word for word in line]
    return line


# What the desktop writes on every line it makes for a stitched playback (StitchingExperimentDialog.cpp,
# kStitchedPreviewOptions): six settings, each at one value, as one option.
DESKTOP_OPTIONS = ("pipeline.streammux.batch-size=2,pipeline.streammux.sync-inputs=0,"
                   "pipeline.streammux.batched-push-timeout=2147483647,"
                   "pipeline.streammux.frame-num-reset-on-stream-reset=0,"
                   "pipeline.streammux.frame-num-reset-on-eos=0,pipeline.hmstitcher.show=0")

# The stages of a solve that starts from the control points, as a candidate's does: the stitcher says
# neither that it takes its frames nor that it reads the cameras' orientation.
FROM_FEATURES = SOLVE[2:]

# What the settings of a game name of a stitched output, which a candidate has none of
# (StitchingExperimentBackend.cpp, remove_downstream_generation).
OUTPUT_KEYS = ["stitched_output_generation", "stitched_output_persisted_rotation_degrees",
               "stitched_output_pending_generation", "stitched_output_pending_authorization_id",
               "stitched_output_pending_owner_process", "stitched_output_pending_previous_generation",
               "stitched_output_pending_previous_authorization_id", "stitched_output_pending_previous_owner_process",
               "stitched_output_pending_completed_scoreboard_polygon",
               "stitched_output_pending_scoreboard_polygon_invalidated", "ice_contours_mask_count",
               "ice_contours_mask_centroid", "ice_contours_combined_bbox"]


class Candidate(Case):
    """A candidate of Stitching Experiments as the dialog leaves one before its solve, and the dialog's lines
    for it (StitchingExperimentBackend.cpp, configure_candidate; StitchingExperimentDialog.cpp,
    base_arguments and the two launches).

    The candidate is a game of its own: the recordings linked, and the settings of the game it was made from
    written as the dialog writes them. Its calibration is pending under an owner of the candidate's own, from
    the control points' stage, with nothing removed and no claim; the count of frame pairs, the reference, the
    limit of control points and the selection's method are in the candidate's own settings; and the settings
    name nothing of a stitched output. It has none of the source game's files: the solve makes them. The
    canvas width is in its settings as well, as in a game the desktop saved with one.

    `blend` is the mode of the dialog's seam blend selector, which starts at the game's own, and `feather` the
    alpha blend's width: the dialog names the mode on every line it makes, and the width beside it in one
    option where the mode is alpha (blend_options)."""

    def __init__(self, source, count, reference, method, points=400, width=2048, blend="laplacian", feather=None):
        super().__init__(source.context, source.name + "_candidate")
        self.count, self.reference, self.method, self.points = count, reference, method, points
        assert (blend == "alpha") == (feather is not None), ("the alpha blend alone has a width", blend, feather)
        self.blend = "stitching.blend_mode=" + blend
        if feather is not None:
            self.blend += ",stitching.blend_feather_fraction=%s" % feather
        self.owned_by = "stitch-experiment-%d-%d-1" % (os.getpid(), time.monotonic_ns())
        saved = yaml.safe_load(source.config.read_text())
        stitching = saved.setdefault("stitching", {})
        stitching.update(calibration_frame_count=count, control_point_selection=method, stitch_frame_time=reference,
                         max_output_width=width)
        for key in ("calibration_frame_selection", "calibration_frame_inputs_fingerprint", "manual_control_points",
                    "control_points", "generated_field_mask_post_stitch_rotate_degrees"):
            stitching.pop(key, None)
        desktop = saved.setdefault("hstream_ui", {})
        for key in ("generated_stitching_backend_choices", "generated_control_point_filtering",
                    "generated_control_point_selection"):
            desktop.pop(key, None)
        roles = desktop.setdefault("video_roles", {})
        if not roles.get("left") and not roles.get("right"):
            roles.update((side, list(saved["game"]["videos"][side])) for side in ("left", "right"))
        calibration = desktop.setdefault("stitching_calibration", {})
        for key in ("reframe", "backend_generation", "match_snapshot"):
            calibration.pop(key, None)
        calibration.update(control_points=points, frame_count=count, status="pending", rink_mask_status="pending",
                           stale_from="features", artifacts_invalidated=False, invalidation_id=self.owned_by)
        ((saved.get("game") or {}).get("stitching") or {}).pop("control_points", None)
        rink = saved.setdefault("rink", {})
        for key in OUTPUT_KEYS:
            rink.pop(key, None)
        rink.setdefault("scoreboard", {})["perspective_polygon"] = None
        self.state.mkdir(parents=True)
        self.config.write_text(yaml.safe_dump(saved, sort_keys=False))

    def takes(self, fingerprint):
        """The candidate is one of an edited match set, as the match editor's Save makes it: its settings
        name the set as the control points its calibration is solved from, and as its snapshot."""
        saved = yaml.safe_load(self.config.read_text())
        saved["stitching"]["manual_control_points"] = fingerprint
        saved["hstream_ui"]["stitching_calibration"]["match_snapshot"] = fingerprint
        self.config.write_text(yaml.safe_dump(saved, sort_keys=False))

    def environment(self, more=None):
        """The dialog's environment of every launch it makes of a candidate (candidate_environment)."""
        env = super().environment(dict(HM_MAX_CONTROL_POINTS=str(self.points),
                                       HM_STITCH_CALIBRATION_FRAME_COUNT=str(self.count),
                                       HSTREAM_RENDER_AUDIO_MUTED="1",
                                       HSTREAM_EXPERIMENT_PROCESS_TOKEN=str(uuid.uuid4())))
        env.update(more or {})
        return env

    def base(self):
        """What every line the dialog makes of a candidate begins with."""
        return [self.context.cli, "-g", self.game.name, "--enable-sources=URI-MULTIPLE", "--stitching-calibration-only",
                "-c", self.context.structural(), "--options=" + DESKTOP_OPTIONS,
                "--options=stitching.control_point_selection=" + self.method, "--options=" + self.blend]

    def solve(self):
        """The dialog's line of a candidate's solve, and the variables it sets for it."""
        line = self.base() + ["--enable-sinks=FAKE", "--clean-expected-invalidation-id=" + self.owned_by,
                              "--options=pipeline.hmstitcher.calibration-frame-count=%d" % self.count,
                              "--stitch-frame-time=" + self.reference, "-t=1"]
        return line, dict(HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="features",
                          HSTREAM_CALIBRATION_INVALIDATION_ID=self.owned_by, HSTREAM_STITCH_CALIBRATION_INSPECTION="1")

    def preview(self, start, seconds):
        """The dialog's line of a candidate's preview: the stitched panorama under the dialog's window, at
        normal speed. Here the preview draws into no window, the window's number only names its channel, and
        the sound, which the dialog mutes, plays to a device that plays nothing: the case makes that one the
        default, because the dialog's line names no device."""
        devices = self.root / "asound.conf"
        devices.write_text("pcm.hstream_null { type null }\n"
                           "pcm.!default { type linear slave { pcm hstream_null format S16_LE } }\n"
                           "ctl.!default { type null }\n")
        line = self.base() + ["--enable-sinks=RENDER", "--render-realtime", "--show", "--start-time=" + start,
                              "--time-limit=%d" % seconds, "--ui-preview-windows=stitched:1002",
                              "--ui-preview-active=stitched"]
        return line, dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices))


def fresh(case):
    """A game that holds the two cameras and nothing else is calibrated and played."""
    run = case.launch(case.line())
    case.ended_well(run, "a new game")
    frames = case.played(run, "a new game")
    case.solved(run, "a new game")
    saved = case.saved()
    state = case.state_saved()
    if case.context.answers["state"] == "always":
        assert state["rink_mask_status"] == "complete" and state["invalidation_id"], (case.name, state)
    else:
        # A first solve whose line names no owner, from the recording's beginning: no state is saved.
        assert state is None, (case.name, "a saved state", state)
    frame = saved["rink"]["mask_frame"]
    assert frame["selection"] == "-00:00:01" and len(frame["sources"]) == 2, (case.name, "the mask's frame", frame)
    assert case.generation(), (case.name, "the generation's identity")
    assert not case.archives(), (case.name, "an archive was written", case.archives())
    return dict(frames=frames, owner=case.owner())


def pending(case):
    """A calibration that was left pending from its first stage, its files still there, as a desktop leaves one
    it has published and not cleaned yet: the launch removes that generation's files and makes it again."""
    case.calibrated(owned=True)
    owner, maps = case.owner(), case.maps()
    case.mark(status="pending", rink_mask_status="pending", stale_from="input", artifacts_invalidated="false")
    run = case.launch(case.line())
    case.ended_well(run, "a pending game")
    frames = case.played(run, "a pending game")
    case.solved(run, "a pending game")
    calibration = case.calibration()
    assert calibration["rink_mask_status"] == "complete", (case.name, calibration)
    assert case.maps() != maps, (case.name, "the maps were not made again")
    kept = calibration["invalidation_id"] == owner
    assert kept == (case.context.answers["pending_owner"] == "kept"), (
        case.name, "the owner", owner, calibration["invalidation_id"])
    return dict(frames=frames, owner_kept=kept)


def stale(case):
    """A game whose project file is newer than the maps made from it."""
    case.calibrated()
    named, maps = case.owner(), case.maps()
    with open(case.state / "hm_project.pto", "ab") as project:
        project.write(b"\n")
    run = case.launch(case.line())
    text = text_of(run)
    answer = case.context.answers["stale"]
    if answer[0] == "refuses":
        # The launcher: it reads the saved state, which says complete, goes on to Program, and finds there
        # that the saved maps are not the ones the game's identity names. It ends the launch and leaves the
        # calibration as it was.
        case.ended(run, answer[1], "a stale game")
        assert answer[2] in text, (case.name, "the refusal's words", text[-3000:])
        assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, "a record")
        assert case.maps() == maps and case.owner() == named, (case.name, "the calibration was replaced")
        return dict(frames=0, answer=answer[0])
    # The application: its configurator finds the game stale, and the application calibrates it.
    case.ended_well(run, "a stale game")
    frames = case.played(run, "a stale game")
    case.solved(run, "a stale game")
    assert case.maps() != maps, (case.name, "the maps were not made again")
    return dict(frames=frames, answer=answer[0])


def missing_file(case):
    """A game whose saved state says complete and whose alignment lacks a file is calibrated again."""
    case.calibrated()
    maps = case.maps()
    (case.state / "seam_file.png").unlink()
    run = case.launch(case.line())
    case.ended_well(run, "a missing file")
    frames = case.played(run, "a missing file")
    case.solved(run, "a missing file")
    assert (case.state / "seam_file.png").exists(), (case.name, "the seam is still missing")
    assert case.maps() != maps, (case.name, "the maps were not made again")
    return dict(frames=frames)


def mask_only(case):
    """The desktop keeps a valid alignment when only the rink mask is stale: the mask alone is made. First with
    the mask's file still there, where the two programs differ; then with it gone, as a desktop that marked
    the game leaves it, where both make the mask."""
    case.calibrated(owned=True)
    owner, maps = case.owner(), case.maps()
    pending = dict(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated="true")
    case.mark(**pending)
    marked = case.state_saved()
    run = case.launch(case.line())
    answer = case.context.answers["mask_only"]
    if answer == "masks":
        case.ended_well(run, "a pending mask")
        frames = case.played(run, "a pending mask")
        case.masked(run, "a pending mask")
        calibration = case.calibration()
        assert calibration["rink_mask_status"] == "complete" and calibration["invalidation_id"] == owner, (
            case.name, calibration)
    else:
        # The application goes by the files: the mask is there and is the launch's, so nothing is made, the
        # game is played, and its saved state is left as it was marked.
        case.ended_well(run, "a pending mask whose file is there")
        text = text_of(run)
        assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, "a record", text[-3000:])
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
        assert summary and int(summary[1]) > 0, (case.name, "the game was not played", text[-3000:])
        frames = int(summary[1])
        assert case.state_saved() == marked, (case.name, "the saved state was written", case.state_saved())
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    # The mask's file gone: the mask alone is made by both, in the calibration's own owner.
    case.mark(**pending)
    (case.state / "rink_mask_0.png").unlink()
    run = case.launch(case.line())
    case.ended_well(run, "a pending mask whose file is gone")
    frames = case.played(run, "a pending mask whose file is gone")
    case.masked(run, "a pending mask whose file is gone")
    calibration = case.calibration()
    assert calibration["rink_mask_status"] == "complete" and calibration["invalidation_id"] == owner, (
        case.name, calibration)
    assert (case.state / "rink_mask_0.png").exists(), (case.name, "the mask is still missing")
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    return dict(frames=frames, answer=answer)


def retimed(case):
    """An ordinary Play that changes only the frame the mask is made from keeps the solved alignment."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    run = case.launch(case.line("--options=stitching.rink_mask_frame_time=-2"))
    case.ended_well(run, "a mask of another time")
    frames = case.played(run, "a mask of another time")
    case.masked(run, "a mask of another time")
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "-00:00:02", (case.name, saved["rink"]["mask_frame"])
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    return dict(frames=frames)


def stopped_at_first_record(case, by_owner):
    """A calibration that is stopped has not failed: no failed record, which a desktop would show as a
    failure. An interrupt ends the launcher with the signal's status and the application with its own; a stop
    of the owner's, where no signal came, ends both with 1."""
    def stop(process):
        if by_owner:
            try:
                request_owner_stop(case.game)
            except FileNotFoundError:
                # The game's claim is gone: the launch ended, or gave the game back, before its stop could be
                # recorded with its owner. That is an expectation of the case, not an error of its test.
                raise AssertionError((case.name, "the game's claim was gone when the stop was to be recorded with "
                                      "its owner", str(case.game))) from None
        else:
            process.send_signal(signal.SIGINT)

    run = case.launch(case.line(), [("HSTREAM_CALIBRATION stage=", stop)])
    text = text_of(run)
    assert "HSTREAM_CALIBRATION stage=" in text, (case.name, "the launch ended before a record", text[-4000:])
    case.ended(run, 1 if by_owner else case.context.answers["interrupted"], "a stopped calibration")
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (
        case.name, "a failed record", text[-4000:])
    assert "CANCELLED" in text, (case.name, "the stop is not said", text[-4000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, "a record of a run")
    return dict(status=run.code)


def stopped(case):
    """The desktop's Stop calibration, an interrupt."""
    return stopped_at_first_record(case, False)


def owner_stopped(case):
    """A stop recorded with the game's owner; no signal follows it."""
    return stopped_at_first_record(case, True)


def restart(case):
    """A rink mask of the first frame: one pass in the graph that plays, which is then made again where the
    launch begins after the recording's start."""
    run = case.launch(case.line("--options=stitching.rink_mask_frame_time=auto"))
    case.ended_well(run, "a first-frame mask")
    frames = case.played(run, "a first-frame mask")
    case.solved(run, "a first-frame mask")
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    state = case.state_saved()
    assert state is None or state["rink_mask_status"] == "complete", (case.name, "the mask", state)
    return dict(frames=frames)


def kept(case):
    """That pass where the launch begins at the recording's start and its reference is the start: the
    launcher makes it in passes and plays; the application keeps the graph that calibrated and plays on it,
    and says its pairs from the stitcher's first output on."""
    run = case.launch(case.line("--options=stitching.rink_mask_frame_time=auto", start="0"))
    case.ended_well(run, "a first-frame mask at the start")
    frames = case.played(run, "a first-frame mask at the start")
    case.solved(run, "a first-frame mask at the start")
    return dict(frames=frames)


def against_the_limit(case, what, line, run, frames):
    """The pairs a launch said against its line's limit, which is a time (`-t=`): the pairs whose time from the
    first is less than it. How many a launch says is each program's own where the application keeps the graph
    that calibrated (`kept_count`): the limit's pairs, or more. The records count from nought, each a period
    behind the one before. Returns the records, the period and the limit's pairs."""
    records = [(int(sequence), int(at)) for sequence, at in
               re.findall(r"^HSTREAM_AMD_FRAME sequence=(\d+) time-ns=(\d+)", text_of(run), re.M)]
    assert [sequence for sequence, _ in records] == list(range(frames)), (
        case.name, what, "the sequences", records[:8])
    steps = sorted({later - earlier for (_, earlier), (_, later) in zip(records, records[1:])})
    assert steps and steps[0] > 0 and steps[-1] - steps[0] <= 1, (
        case.name, what, "a period between two records", steps)
    seconds = [word[3:] for word in line if word.startswith("-t=")]
    assert len(seconds) == 1, (case.name, what, "the line names its limit once", line)
    limit = math.ceil(Fraction(seconds[0]) * 10**9 / steps[0])
    counted = {"the limit": frames == limit, "more": frames > limit}[case.context.answers["kept_count"]]
    assert counted, (case.name, what, "the pairs against the line's limit", frames, limit,
                     case.context.answers["kept_count"])
    return records, steps[0], limit


def kept_four(case):
    """`kept` with the baseline's four calibration pairs, where every other case's line names one. With four
    the stitcher takes batches that it does not hand on while it calibrates, and the application's source,
    which keeps its cameras open until every pair it took has come out, has to count those as out: the
    launch ends well, with its last record, and names no pair that did not come. The stitcher says the
    fourth of its calibration pairs in its own line, in both programs. The records count from nought, each a
    period behind the one before. Which pair of the recording they begin with is each program's own
    (`kept_from`): the first, or the last of the four the stitcher took. And so is how many they are against
    the line's limit (`kept_count`): the limit's pairs, or more."""
    line = case.line("--options=stitching.rink_mask_frame_time=auto", start="0")
    four = [word.replace("calibration-frame-count=1", "calibration-frame-count=4")
            .replace("calibration_frame_count=1", "calibration_frame_count=4") for word in line]
    assert four != line, (case.name, "the line names its frame count", line)
    what = "a first-frame mask at the start, four calibration pairs"
    run = case.launch(four)
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    text = text_of(run)
    # The calibration took the four pairs the line names: the stitcher's own line of the fourth.
    assert re.search(r"^hmstitcher: captured stitching calibration frame pair 4/4$", text, re.M), (
        case.name, what, "the stitcher's line of the fourth calibration pair",
        re.findall(r"^hmstitcher: captured stitching calibration frame pair .*$", text, re.M))
    records, period, limit = against_the_limit(case, what, four, run, frames)
    # The launch begins at the recording's start, so a pair's place in the recording is its time in periods.
    begins = records[0][1] // period
    wanted = {"first": 0, "last taken": 3}[case.context.answers["kept_from"]]
    assert begins == wanted, (case.name, what, "the pair the records begin with", begins, wanted, records[0])
    return dict(frames=frames, first_ns=records[0][1], period_ns=period, begins=begins, limit=limit)


def restart_edit(case):
    """What a playback's restart accepts of a game that is edited while it restarts: a camera, the mask's
    selection, the mask's picture, and nothing."""
    check = case.context.answers["restart_edit"]
    assert check, (case.name, "not played by this program: " + NOT_PLAYED[case.context.role]["restart_edit"])
    case.calibrated()
    before = case.config.read_text()
    # The launcher's own check writes its lines itself and names no model cache on them. Its launches take the
    # cache the variable names from a user configuration of the case's own: the one every launch is given,
    # with that one value.
    environment = case.environment()
    cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
    if cache:
        settings = case.root / "restart-edit-user-config.yaml"
        settings.write_text('schema: 1\nsource_path: ""\nvalues:\n  runtime:\n    amd:\n      model_cache:\n'
                            "        directory: %s\n" % json.dumps(cache))
        environment["HSTREAM_USER_CONFIG_SNAPSHOT"] = str(settings)
    check(case.context.cli, case.game, case.context.start, environment)
    assert case.config.read_text() == before, (case.name, "the settings were not put back")
    return dict(edits=4)


def completed(case):
    """A completion a desktop asks for of a calibration that is complete already (the variable, and the owner
    by the line and by its variable where the game has one): no stage of a solve runs and no mask is made,
    the maps and the mask are kept, the calibration is said complete, and the playback restarts. It is what
    the launcher's check of a restart holds of the stages themselves, without its edits of the game."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    mask = (case.state / "rink_mask_0.png").stat().st_mtime_ns
    env = dict(HSTREAM_CALIBRATION_PENDING="1")
    extra = []
    if owner:
        env["HSTREAM_CALIBRATION_INVALIDATION_ID"] = owner
        extra.append("--clean-expected-invalidation-id=" + owner)
    run = case.launch(case.line(*extra), env=env)
    case.ended_well(run, "a completion of a complete calibration")
    frames = case.played(run, "a completion of a complete calibration")
    last = case.stages(run)
    assert last == case.context.answers["completed"], (case.name, "the stages of a completion", last)
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    assert (case.state / "rink_mask_0.png").stat().st_mtime_ns == mask, (case.name, "the launch replaced the mask")
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    return dict(frames=frames)


def forced(case):
    """`--force-reconfigure` calibrates whatever the game holds: a new owner and new maps."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    run = case.launch(case.line("--force-reconfigure"))
    case.ended_well(run, "a forced calibration")
    frames = case.played(run, "a forced calibration")
    case.solved(run, "a forced calibration")
    if case.context.answers["forced_owner"] == "new":
        assert case.owner() and case.owner() != owner, (case.name, "the owner was kept", owner)
    else:
        # A game without an owner is given none by a forced calibration.
        assert owner is None and case.owner() is None, (case.name, "an owner", owner, case.owner())
    assert case.maps() != maps, (case.name, "the maps were not made again")
    return dict(frames=frames)


def reference(case):
    """`--stitch-frame-time` names the solve's reference frame over the settings' own."""
    run = case.launch(case.line("--options=stitching.stitch_frame_time=00:00:30", "--stitch-frame-time=00:00:00"))
    case.ended_well(run, "a reference by the line")
    frames = case.played(run, "a reference by the line")
    case.solved(run, "a reference by the line")
    state = case.state_saved()
    if state is not None:
        assert state["backend_generation"]["stitch_frame_time"] == "00:00:00", (
            case.name, "the reference", state["backend_generation"])
    else:
        # The line's reference is the one the layers below the game give, so the application publishes
        # nothing for it; the settings' own, which the line took back, is not saved either.
        assert case.context.answers["state"] != "always", (case.name, "no saved state")
        assert (case.saved().get("stitching") or {}).get("stitch_frame_time") in (None, "00:00:00"), (
            case.name, "the settings' reference was saved", case.saved().get("stitching"))
    return dict(frames=frames)


def owner(case):
    """`--clean-expected-invalidation-id` names the owner a pending calibration has to have."""
    case.calibrated(owned=True)
    named, maps = case.owner(), case.maps()
    case.mark(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated="true")
    # As a desktop that marked the mask stale leaves the game: without the mask's file.
    (case.state / "rink_mask_0.png").unlink()
    before = case.config.read_text()
    refused = case.launch(case.line("--clean-expected-invalidation-id=another-owner"))
    text = text_of(refused)
    assert refused.code != 0 and not (case.state / "game-operation.yaml").exists() and not refused.left, (
        case.name, "another owner", refused.code, text[-3000:])
    assert SUPERSEDED in text, (case.name, "another owner's refusal", text[-3000:])
    assert "HSTREAM_AMD_FRAME " not in text, (case.name, "a launch of another owner played")
    assert case.config.read_text() == before and case.maps() == maps, (
        case.name, "a launch of another owner changed the game")
    run = case.launch(case.line("--clean-expected-invalidation-id=" + named))
    case.ended_well(run, "the pending calibration's owner")
    frames = case.played(run, "the pending calibration's owner")
    case.masked(run, "the pending calibration's owner")
    assert case.owner() == named and case.maps() == maps, (case.name, "the owner or the maps changed")
    return dict(frames=frames)


def with_mask(case):
    """The stitched panorama alone, with its rink mask: a new game is calibrated and its panorama played, and
    no stage of Program runs."""
    run = case.launch(case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask"))
    case.ended_well(run, "the panorama with its mask")
    frames = case.played(run, "the panorama with its mask", tracks=False)
    case.solved(run, "the panorama with its mask")
    state = case.state_saved()
    assert state is None or state["rink_mask_status"] == "complete", (case.name, state)
    assert (case.state / "rink_mask_0.png").exists(), (case.name, "no mask was made")
    return dict(frames=frames)


def with_sinks(args, sinks):
    """A case's line with other sinks than the one that discards."""
    assert args.count("--enable-sinks=FAKE") == 1, args
    return ["--enable-sinks=" + sinks if word == "--enable-sinks=FAKE" else word for word in args]


def pictures(path):
    """How many pictures a video file holds, each decoded."""
    read = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames", "-show_entries",
                           "stream=nb_read_frames", "-of", "csv=p=0", str(path)],
                          stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=300)
    assert read.returncode == 0 and read.stdout.strip(), ("ffprobe", str(path), read.stderr[-500:])
    return int(read.stdout.strip().split(",")[0])


def archive(case):
    """A new game with Program's archive on its line, the mask of a selected time: the calibration is made in
    passes of their own, which discard whatever the line's sinks are, and the launch's own graph is then a
    calibrated game's playback, which writes the archive: one file, with a picture for each pair the run
    said."""
    what = "a calibration with an archive on its line"
    run = case.launch(with_sinks(case.line(), "ENCODE_FILE"))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    written = case.archives()
    assert len(written) == 1, (case.name, "the archives written", [str(path) for path in written])
    held = pictures(written[0])
    assert held == frames, (case.name, "the archive's pictures", held, frames)
    return dict(frames=frames, archive=written[0].name)


def preview(case):
    """A new game with a preview on its line, the mask of a selected time: the passes discard, and the launch's
    own graph is then a calibrated game's playback under its preview, which draws into no window here and
    plays its sound to a device that plays nothing. No archive is written."""
    what = "a calibration with a preview on its line"
    devices = case.root / "asound.conf"
    devices.parent.mkdir(parents=True, exist_ok=True)
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    run = case.launch(with_sinks(case.line("--options=pipeline.hmaudio.alsa-dest-device=hstream_null"), "RENDER"),
                      env=dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices)))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    assert not case.archives(), (case.name, "an archive was written", case.archives())
    return dict(frames=frames)


def desk_pending(case):
    """A launch as the desktop makes one for a calibration it left pending: the two variables it sets."""
    case.calibrated(owned=True)
    named, maps = case.owner(), case.maps()
    case.mark(status="pending", rink_mask_status="pending", stale_from="input", artifacts_invalidated="false")
    # The desktop names the owner in the environment, which is the launcher's fence, and by the line's own
    # option, which is the application's: a line with both is one both programs read alike.
    run = case.launch(case.line("--clean-expected-invalidation-id=" + named),
                      env=dict(HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_INVALIDATION_ID=named))
    case.ended_well(run, "the desktop's pending calibration")
    frames = case.played(run, "the desktop's pending calibration")
    case.solved(run, "the desktop's pending calibration")
    assert case.owner() == named, (case.name, "the desktop's owner was replaced")
    assert case.maps() != maps, (case.name, "the maps were not made again")
    return dict(frames=frames)


def unplayed(case, run, status, words, before, what, leaves=()):
    """A launch that is refused and leaves the game as it was: its status and words, no record of a
    calibration, no pair, and the game's state listed before and after and the same, but for the files
    `leaves` names where they were not there before."""
    case.ended(run, status, what)
    text = text_of(run)
    assert words in text, (case.name, what, "the refusal's words", text[-3000:])
    assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record", text[-3000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, what, "a pair")
    after = case.listing()
    changed = sorted(name for name in set(before) | set(after)
                     if before.get(name) != after.get(name) and not (name in leaves and name not in before))
    assert not changed, (case.name, what, "the launch changed the game", changed)


def reference_edit(case):
    """A reference by the line on a game whose calibration is complete and saved under an owner. One that is
    another time, inside the recording: the launcher refuses the line and leaves the game as it was; the
    application publishes the calibration as pending, removes what it had and solves again at that reference.
    One past the recording's end: both refuse, the game listed before and after and the same."""
    case.calibrated(owned=True)
    owner, maps, before = case.owner(), case.maps(), case.listing()
    run = case.launch(case.line("--stitch-frame-time=00:00:05"))
    answer = case.context.answers["reference_edit"]
    if answer[0] == "refuses":
        unplayed(case, run, answer[1], answer[2], before, "another reference by the line")
        frames = 0
    else:
        case.ended_well(run, "another reference by the line")
        frames = case.played(run, "another reference by the line")
        case.solved(run, "another reference by the line")
        state = case.state_saved()
        assert state and state["invalidation_id"] and state["invalidation_id"] != owner, (
            case.name, "the owner of the calibration made again", owner, state)
        assert (case.saved().get("stitching") or {}).get("stitch_frame_time") == "00:00:05", (
            case.name, "the reference was not saved", case.saved().get("stitching"))
        assert case.maps() != maps, (case.name, "the maps were not made again")
    status, words = case.context.answers["past_end"]
    before = case.listing()
    past = case.launch(case.line("--stitch-frame-time=" + PAST_END))
    unplayed(case, past, status, words, before, "a reference past the recording's end")
    # On a game the program calibrated itself. The application saves no state for such a solve, and for a
    # reference by the line its configurator saves the pending calibration with the baseline's four frame
    # pairs: the line's own count is refused before the game is claimed, the game listed before and after
    # and the same; with four pairs by both keys the calibration is made again and saved under an owner. The
    # launcher's own game has an owner and a saved reference, and it refuses both lines.
    own = Case(case.context, case.name + "_own")
    own.calibrated()
    status, words = case.context.answers["reference_count"]
    before = own.listing()
    counted = own.launch(own.line("--stitch-frame-time=00:00:05"))
    unplayed(own, counted, status, words, before,
             "another reference with the line's own count, a game of the program's own")
    line = own.line("--stitch-frame-time=00:00:05")
    four = [word.replace("calibration-frame-count=1", "calibration-frame-count=4")
            .replace("calibration_frame_count=1", "calibration_frame_count=4") for word in line]
    assert four != line, (case.name, "the line names its frame count", line)
    owner, maps, before = own.owner(), own.maps(), own.listing()
    run = own.launch(four)
    what = "another reference with the baseline's count, a game of the program's own"
    if answer[0] == "refuses":
        unplayed(own, run, answer[1], answer[2], before, what)
        again = 0
    else:
        own.ended_well(run, what)
        again = own.played(run, what)
        own.solved(run, what)
        state = own.state_saved()
        assert state and state["invalidation_id"] and state["invalidation_id"] != owner, (
            case.name, what, "the owner of the calibration made again", owner, state)
        assert (own.saved().get("stitching") or {}).get("stitch_frame_time") == "00:00:05", (
            case.name, what, "the reference was not saved", own.saved().get("stitching"))
        assert own.maps() != maps, (case.name, what, "the maps were not made again")
    return dict(frames=frames, own=again, answer=answer[0])


def choice_edit(case):
    """A line whose choice of the calibration is not the saved calibration's own: one filter of the control
    points turned off. On a game whose calibration is saved under an owner, and on one the program calibrated
    itself. The launcher plays each and the choice does nothing. The application opens no solve that a changed
    choice asks for: it refuses each before it claims the game, the game listed before and after and the
    same."""
    answer = case.context.answers["choice_edit"]
    found = {}
    for kind in ("owned", "own"):
        game = case if kind == "owned" else Case(case.context, case.name + "_own")
        game.calibrated(owned=kind == "owned")
        line = game.line()
        on = "stitching.control_point_filtering.epipolar_ransac=true"
        assert sum(word.count(on) for word in line) == 1, (case.name, "the line names the filter once", line)
        changed = [word.replace(on, on[:-len("true")] + "false") for word in line]
        owner, maps, before = game.owner(), game.maps(), game.listing()
        run = game.launch(changed)
        what = "another filter than the calibration's, a game of the kind `%s`" % kind
        if answer[0] == "refuses":
            unplayed(game, run, answer[1], answer[2][kind], before, what)
            found[kind] = 0
        else:
            game.ended_well(run, what)
            text = text_of(run)
            assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record")
            summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
            assert summary and int(summary[1]) > 0, (case.name, what, "the game was not played", text[-3000:])
            assert game.maps() == maps and game.owner() == owner, (case.name, what, "the calibration was replaced")
            found[kind] = int(summary[1])
    # A choice the calibration wrote into the game's settings. A new game is calibrated by the line with one
    # filter turned off; the next line names neither filter. The application's configurator takes the
    # calibration's own choice back out of the game's settings before it resolves a launch, so that line asks
    # for the layers' filters, which are not the calibration's: refused as any other changed choice, the game
    # listed before and after and the same. The launcher plays it.
    game = Case(case.context, case.name + "_generated")
    line = game.line()
    off = "stitching.control_point_filtering.homography_consistency=true"
    assert sum(word.count(off) for word in line) == 1, (case.name, "the line names the filter once", line)
    first = game.launch([word.replace(off, off[:-len("true")] + "false") for word in line])
    what = "a new game calibrated with one filter turned off"
    game.ended_well(first, what)
    game.played(first, what)
    game.solved(first, what)
    unnamed = []
    for word in line:
        if word.startswith("--options="):
            kept = [item for item in word[len("--options="):].split(",")
                    if not item.startswith("stitching.control_point_filtering.")]
            word = "--options=" + ",".join(kept)
        unnamed.append(word)
    assert unnamed != line, (case.name, "the line names its filters", line)
    owner, maps, before = game.owner(), game.maps(), game.listing()
    run = game.launch(unnamed)
    what = "a line that names no filter, after a calibration that named one"
    if answer[0] == "refuses":
        unplayed(game, run, answer[1], answer[2]["generated"], before, what)
        found["generated"] = 0
    else:
        game.ended_well(run, what)
        text = text_of(run)
        assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record")
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
        assert summary and int(summary[1]) > 0, (case.name, what, "the game was not played", text[-3000:])
        assert game.maps() == maps and game.owner() == owner, (case.name, what, "the calibration was replaced")
        found["generated"] = int(summary[1])
    return dict(frames=found["owned"], own=found["own"], generated=found["generated"], answer=answer[0])


def maps_gone(case):
    """A game the program calibrated itself that has lost every mapping file. The launcher's game has an
    owner: it calibrates again under a new one. The application's has none, and its settings still name the
    stitched output its rink mask is of: the configurator would make the alignment again with nothing
    removed, and the mask of that alignment could not be published over the saved output. The application
    refuses the launch before it claims the game, the game listed before and after and the same."""
    case.calibrated()
    gone = sorted(path.name for path in case.state.glob("mapping_000*.tif"))
    assert len(gone) >= 2, (case.name, "the game's mapping files", gone)
    for name in gone:
        (case.state / name).unlink()
    owner, before = case.owner(), case.listing()
    run = case.launch(case.line())
    answer = case.context.answers["maps_gone"]
    what = "a game without its mapping files"
    if answer[0] == "refuses":
        unplayed(case, run, answer[1], answer[2], before, what)
        return dict(frames=0, answer=answer[0], removed=len(gone))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    assert all((case.state / name).exists() for name in gone), (case.name, what, "a mapping file is still missing")
    assert case.owner() and case.owner() != owner, (case.name, what, "the owner of the calibration made again")
    return dict(frames=frames, answer=answer[0], removed=len(gone))


# A matcher that runs a model, which a solve reads from the account's model store: SuperPoint with LightGlue.
MODEL_MATCHER = "superpoint-lightglue"

# Another choice of the calibration than the test line's: that matcher, one filter of the control points
# turned off, and the selection's other method; what the record of maps made with them says; and another
# canvas, narrower maps.
OTHER_CHOICE = dict(stitching__control_point_matcher=MODEL_MATCHER,
                    stitching__control_point_filtering__epipolar_ransac="false")
OTHER_METHOD = "--options=stitching.control_point_selection=legacy"
OTHER_RECORD = {"control-point-matcher": MODEL_MATCHER, "control-point-filtering": "0,1",
                "control-point-selection": "legacy"}
OTHER_WIDTH = dict(stitching__max_output_width="1536")


def made_with_the_lines_choices(case, what, width):
    """The game's maps are made with the choices of OTHER_CHOICE and OTHER_METHOD and at the canvas width
    `width`, by the maps' own record."""
    made = case.record()
    found = {key: made.get(key) for key in OTHER_RECORD}
    assert found == OTHER_RECORD, (case.name, what, "the record of the maps", found)
    assert made.get("max-output-width") == width and 0 < int(made["canvas-width"]) <= int(width), (
        case.name, what, "the canvas", made.get("max-output-width"), made.get("canvas-width"))


def neural(case):
    """A new game solved with a matcher that runs a model: calibrated and played as with the baseline's
    matcher, and the maps are made with that matcher, by their record."""
    what = "a new game solved with a matcher that runs a model"
    run = case.launch(named_otherwise(case.line(), stitching__control_point_matcher=MODEL_MATCHER))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    made = case.record().get("control-point-matcher")
    assert made == MODEL_MATCHER, (case.name, what, "the matcher", made)
    return dict(frames=frames)


def forced_choice(case):
    """`--force-reconfigure` with another choice of the calibration than the saved one's and another canvas.
    Both programs make the calibration again, with the line's choices and at the line's width."""
    case.calibrated()
    owner, maps, before = case.owner(), case.maps(), case.record()
    assert (before["control-point-matcher"], before["control-point-filtering"], before["max-output-width"]) == (
        "akaze-hamming", "1,1", "2048"), (case.name, "the calibration the case begins from", before)
    line = named_otherwise(case.line("--force-reconfigure", OTHER_METHOD), **OTHER_CHOICE, **OTHER_WIDTH)
    run = case.launch(line)
    what = "a forced calibration with another choice and width"
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    if case.context.answers["forced_owner"] == "new":
        assert case.owner() and case.owner() != owner, (case.name, what, "the owner was kept", owner)
    else:
        assert owner is None and case.owner() is None, (case.name, what, "an owner", owner, case.owner())
    assert case.maps() != maps, (case.name, what, "the maps were not made again")
    made_with_the_lines_choices(case, what, "1536")
    return dict(frames=frames)


def reference_choice(case):
    """A reference by the line that is another time than a complete calibration's, with another choice of the
    calibration, on a game whose calibration is saved under an owner. At the saved maps' canvas width both
    programs refuse the line and leave the game as it was, listed before and after and the same: the launcher
    as it refuses every reference that is not its saved one's, the application before it claims the game.
    With another canvas width beside the choices, on a game of its own: the launcher makes the calibration
    again for the canvas, at the line's reference and with the line's choices; the application refuses that
    line too, for the width."""
    wide = Case(case.context, case.name + "_width")
    wide.calibrated(owned=True)
    owner, maps, before = wide.owner(), wide.maps(), wide.listing()
    run = wide.launch(named_otherwise(wide.line("--stitch-frame-time=00:00:05", OTHER_METHOD), **OTHER_CHOICE,
                                      **OTHER_WIDTH))
    widened = case.context.answers["reference_width"]
    what = "another reference by the line with another choice and another canvas width"
    if widened[0] == "refuses":
        unplayed(wide, run, widened[1], widened[2], before, what)
    else:
        wide.ended_well(run, what)
        wide.played(run, what)
        wide.solved(run, what)
        assert wide.owner() and wide.owner() != owner, (case.name, what, "the owner was kept", owner)
        assert wide.maps() != maps, (case.name, what, "the maps were not made again")
        made_with_the_lines_choices(wide, what, "1536")
    case.calibrated(owned=True)
    before = case.listing()
    line = named_otherwise(case.line("--stitch-frame-time=00:00:05", OTHER_METHOD), **OTHER_CHOICE)
    status, words = case.context.answers["reference_choice"]
    unplayed(case, case.launch(line), status, words, before, "another reference by the line with another choice")
    keep_game(wide)
    return dict(frames=0, widened=widened[0])


def candidate(case):
    """The Stitching Experiments dialog's two lines on a candidate. A game is calibrated, and a candidate is
    made from it as the dialog makes one: a game of its own, pending under the candidate's owner from the
    control points' stage, with none of the source's files. The dialog's line of the candidate's solve
    calibrates it under that owner, from two frame pairs at the candidate's reference and with the method the
    candidate names, makes no rink mask, and plays a second of its panorama. The dialog's line of its preview
    then plays the solved candidate's panorama under the dialog's window, and makes nothing."""
    case.calibrated()
    game = Candidate(case, count=2, reference="00:00:05", method="legacy")
    assert not (game.state / "stitching_generation_id").exists(), (case.name, "a candidate with maps")
    line, variables = game.solve()
    run = game.launch(line, env=variables)
    what = "the dialog's solve of a candidate"
    game.ended_well(run, what)
    frames = game.played(run, what, tracks=False, answers=dict(case.context.answers, state="always"))
    game.solved(run, what, mask=False, stages=FROM_FEATURES)
    answers = case.context.answers
    state = game.state_saved()
    assert state["invalidation_id"] == game.owned_by, (case.name, what, "the candidate's owner", state)
    assert state["frame_count"] == 2, (case.name, what, "the candidate's count", state)
    assert state["rink_mask_status"] == answers["unmasked"], (case.name, what, "the mask's status", state)
    assert game.saved()["stitching"]["stitch_frame_time"] == "00:00:05", (
        case.name, what, "the candidate's reference", game.saved()["stitching"])
    made = game.record()
    assert made.get("control-point-selection") == "legacy", (case.name, what, "the selection", made)
    assert 0 < int(made["canvas-width"]) <= 2048, (case.name, what, "the canvas", made["canvas-width"])
    # Each pair the solve took says how many of its control points were accepted.
    accepted = made.get("calibration-frame-diagnostics", "").partition("accepted=")[2]
    assert len(accepted.split(",")) == 2 and all(accepted.split(",")), (case.name, what, "the solve's pairs", made)
    # The frames the dialog inspects, which its variable asks the solve to keep under the candidate's owner.
    assert (game.state / "calibration-frame-inspection" / game.owned_by / "frames.yaml").is_file(), (
        case.name, what, "the inspection's frames")
    assert not (game.state / "rink_mask_0.png").exists(), (case.name, what, "a rink mask was made")
    maps, before = game.maps(), game.config.read_text()
    line, variables = game.preview(case.context.start, 2)
    shown = game.launch(line, env=variables)
    what = "the dialog's preview of a solved candidate"
    game.ended_well(shown, what)
    text = text_of(shown)
    assert not game.stages(shown), (case.name, what, "a stage of a calibration", game.stages(shown))
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    expected = answers["restart"] if answers["shown"] == "restarts" else []
    assert records == expected, (case.name, what, "the preview's records", records)
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
    assert summary and int(summary[1]) > 0, (case.name, what, "the panorama was not played", text[-3000:])
    assert int(summary[2]) == 0, (case.name, what, "the track observations", summary[2])
    assert len(re.findall(r"^HSTREAM_AMD_FRAME ", text, re.M)) == int(summary[1]), (case.name, what, "the pairs")
    assert game.maps() == maps, (case.name, what, "the launch replaced the maps")
    if answers["shown"] == "plays":
        assert game.config.read_text() == before, (case.name, what, "the launch wrote the candidate's settings")
    state = game.state_saved()
    assert state["status"] == "complete" and state["invalidation_id"] == game.owned_by, (
        case.name, what, "the candidate's saved state", state)
    assert not game.archives() and not case.archives(), (case.name, what, "an archive was written")
    # The word `--show` on that line. The application takes it for "the render sink is on", which the line's
    # sinks have said already: the configurator's document of the line with the word and without it is one
    # document, where the program built to capture that document is given. The line is captured without the
    # desktop's two words for its window: the capture program ends a launch that names the desktop's
    # channels before it has run the configurator.
    captured = 0
    if case.context.capture:
        documents = []
        shown_line = [word for word in line if not word.startswith(("--ui-preview-windows=", "--ui-preview-active="))]
        assert "--show" in shown_line and len(shown_line) == len(line) - 2, (case.name, "the preview's line", line)
        for words in (shown_line, [word for word in shown_line if word != "--show"]):
            place = game.root / ("document-%d" % len(documents))
            place.mkdir()
            run = game.launch([case.context.capture] + words[1:],
                              env=dict(variables, HSTREAM_CONFIGURATOR_GUARD_OUTPUT=str(place)))
            game.ended_well(run, "the configurator's document of the preview's line")
            documents.append({path.name: path.read_bytes() for path in sorted(place.iterdir())})
        assert documents[0].get("stage-0.status", b"").strip() == b"OK", (
            case.name, "the configurator's status for the preview's line", documents[0].get("stage-0.status"))
        assert documents[0].get("stage-0-0.yaml") and documents[0] == documents[1], (
            case.name, "the pipeline with --show and without it", sorted(documents[0]), sorted(documents[1]))
        assert game.maps() == maps and game.config.read_text() == before, (
            case.name, "a capture changed the candidate")
        captured = len(documents[0]["stage-0-0.yaml"])
    keep_game(game)
    return dict(frames=frames, shown=int(summary[1]), document=captured)


def edited(case):
    """A solve from manual control points. A game is calibrated, a candidate is made from it and solved by the
    dialog's line, which keeps the snapshot of its automatic matches. That set is made into an edited one
    without the desktop, as the match editor's Save makes one (one match of each frame pair taken out, by the
    stitching library's own writer), for a second candidate whose settings name it. The dialog's line of that
    candidate's solve calibrates it from the edited set: under its owner, with the stitcher saying that it
    takes the retained pairs with their manual matches and looks for none itself, and the maps' record names
    the set. Both lines name the alpha blend with its width, as the dialog does while its selector is there."""
    editor = case.context.editor
    assert editor, (case.name, "this case makes an edited match set without the desktop: name the program that "
                               "makes one with --editor=PATH")
    case.calibrated()
    first = Candidate(case, count=2, reference="00:00:05", method="legacy", blend="alpha", feather="0.05")
    line, variables = first.solve()
    run = first_run = first.launch(line, env=variables)
    what = "the solve whose matches are edited"
    first.ended_well(run, what)
    first.played(run, what, tracks=False, answers=dict(case.context.answers, state="always"))
    first.solved(run, what, mask=False, stages=FROM_FEATURES)
    snapshot = first.state_saved().get("match_snapshot")
    assert snapshot, (case.name, what, "no snapshot of the matches", first.state_saved())
    second = Candidate(first, count=2, reference="00:00:05", method="legacy", blend="alpha", feather="0.05")
    made = subprocess.run([editor, str(first.game), str(second.game)], stdin=subprocess.DEVNULL, capture_output=True,
                          text=True, timeout=300)
    fingerprint = made.stdout.strip()
    assert made.returncode == 0 and re.fullmatch(r"[0-9a-f]{64}", fingerprint) and fingerprint != snapshot, (
        case.name, "the edited match set", made.returncode, made.stdout[-300:], made.stderr[-1000:])
    second.takes(fingerprint)
    line, variables = second.solve()
    run = second.launch(line, env=variables)
    what = "the dialog's solve of a candidate from manual control points"
    second.ended_well(run, what)
    frames = second.played(run, what, tracks=False, answers=dict(case.context.answers, state="always"))
    second.solved(run, what, mask=False, stages=FROM_FEATURES)
    state = second.state_saved()
    assert state["invalidation_id"] == second.owned_by, (case.name, what, "the candidate's owner", state)
    assert second.saved()["stitching"].get("manual_control_points") == fingerprint, (
        case.name, what, "the settings' manual control points", second.saved()["stitching"])
    made = second.record()
    assert made.get("manual-control-points") == fingerprint, (case.name, what, "the manual set", made)
    # The stitcher's own word that the solve was from the set: it takes the pairs the set retained, with their
    # manual matches, and matches nothing itself.
    reused = re.search(r"reusing (\d+) retained frame pairs with manual matches; automatic matching is bypassed",
                       text_of(run))
    assert reused and int(reused[1]) == 2, (case.name, what, "the stitcher does not say that it solves from the set",
                                            text_of(run)[-3000:])
    assert not re.search(r"reusing \d+ retained frame pairs with manual matches", text_of(first_run)), (
        case.name, "the first solve says that it solves from a set")
    assert not (second.state / "rink_mask_0.png").exists(), (case.name, what, "a rink mask was made")
    keep_game(first)
    keep_game(second)
    return dict(frames=frames, set=fingerprint[:12])


# The sound device a preview of these cases plays to, and the desktop's channels of Program's line and of the
# panorama's.
SOUND = "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"
CHANNELS = ["--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program"]
MONITORS = ["--ui-preview-windows=stitched:1002,source0:1003", "--ui-preview-active=stitched"]


def unseen(case, more=None):
    """What a launch with a preview is given: no window to draw into, and a device that plays nothing."""
    devices = case.root / "asound.conf"
    devices.parent.mkdir(parents=True, exist_ok=True)
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    env = dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices))
    env.update(more or {})
    return env


# What a preview's picture is fitted by and what Program's size is, where a line names none of it, as a line
# that calibrates may not (its settings are a closed table for the application): the bounds of a side, the two
# budgets of one preview (the ordinary one, and the low memory profile's, which is never above it), the
# surfaces a preview's pool holds, and Program's size.
Limits = namedtuple("Limits", "side budgets pool program")


def limits(context):
    """Those limits as a launch of the cases resolves them: the baseline's, under the user configuration every
    launch is given. The baseline is the one beside the structural file, where the programs find it."""
    layers = [(yaml.safe_load(Path(context.snapshot).read_text()) or {}).get("values") or {},
              yaml.safe_load(structural_file(context.cli).with_name("baseline.yaml").read_text())]

    def named(*keys):
        for layer in layers:
            value = layer
            for key in keys:
                value = value.get(key) if isinstance(value, dict) else None
            if value is not None:
                return int(value)
        raise AssertionError(("no layer names", ".".join(keys)))

    ordinary = named("desktop_preview", "max_gpu_bytes")
    return Limits(side=(named("desktop_preview", "max_width"), named("desktop_preview", "max_height")),
                  budgets=(ordinary, min(ordinary, named("desktop_preview", "low_memory_max_gpu_bytes"))),
                  pool=named("runtime", "amd", "output_pool_frames"),
                  program=(named("runtime", "amd", "output", "width"), named("runtime", "amd", "output", "height")))


def fitted(picture, budget, bounds):
    """A picture as a preview shows it (hm::preview::NativePreviewSize; the lifecycle harness's
    native_preview_size is the same arithmetic for limits its cases name on their lines): in its own shape, as
    large as the budget of one preview allows. The budget counts the pool's surfaces and two more for the
    texture, each of four bytes a pixel in rows of a multiple of 256 bytes. A picture that fits is shown at
    its own size, each side rounded down to an even number, and is never enlarged; one that does not is
    scaled down, both sides alike."""
    width, height = picture

    def size(scale):
        return max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)

    def stored(sized):
        return ((sized[0] * 4 + 255) & ~255) * sized[1] * (bounds.pool + 2)

    scale = min(1.0, bounds.side[0] / width, bounds.side[1] / height)
    while stored(size(scale)) > budget:
        scale *= min(0.999, math.sqrt(budget / stored(size(scale))))
    return size(scale)


def canvas_of(case, run, what):
    """The size of the launch's stitched canvas, as its stitcher says it once it has one: one size in a
    launch, however often the line is said (once by a graph that made its alignment and is kept, in each pass
    by the launcher)."""
    said = sorted(set(re.findall(r"Stitched canvas size: (\d+) x (\d+)$", text_of(run), re.M)))
    assert len(said) == 1, (case.name, what, "the stitcher's line of its canvas's size", said)
    return int(said[0][0]), int(said[0][1])


def camera_picture(case):
    """The size the first camera's picture is displayed at: its first chapter's, turned as its display matrix
    says (the lifecycle harness's camera_picture, asked of this case's own recording)."""
    chapter = case.context.source / case.context.cameras["left"][0]
    read = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                           "stream=width,height:stream_side_data=rotation", "-of", "json", str(chapter)],
                          stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
    assert read.returncode == 0 and read.stdout.strip(), ("ffprobe", str(chapter), read.stderr[-500:])
    stream = json.loads(read.stdout)["streams"][0]
    turned = any(abs(int(data.get("rotation", 0))) % 180 == 90 for data in stream.get("side_data_list", []))
    return (stream["height"], stream["width"]) if turned else (stream["width"], stream["height"])


def sized(case, run, what, channel):
    """A shown channel says its first picture at the size a preview shows its picture at. The picture is
    Program's for Program's channel, the launch's own canvas for Stitched's channel and for the stitched
    monitor, and the first camera's for a camera's channel; it is fitted to the budget of one preview
    (`fitted`), which the application says and the launcher does not (ANSWERS, `budget`), but for Program's
    channel by the launcher's own runner, which shows Program's picture at its own size (`program_shown`).
    A channel behind a stitcher that sizes its canvas late is held to the canvas so: the cameras' size, which
    that stitcher says first and a play tracker's caps keep, is another."""
    answers, bounds = case.context.answers, limits(case.context)
    text = text_of(run)
    if channel == "program":
        picture = bounds.program
    elif channel == "stitched":
        picture = canvas_of(case, run, what)
    else:
        assert channel == "source0", (case.name, what, "no picture is known for the channel", channel)
        picture = camera_picture(case)
    if channel == "program" and answers["program_shown"] == "own":
        expected = {picture}
    else:
        budgets = sorted(set(int(budget) for budget in
                             re.findall(r"^HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=(\d+) ", text, re.M)))
        if answers["budget"] == "said":
            assert len(budgets) == 1, (case.name, what, "the budget of one preview, as the run says it", budgets)
        expected = {fitted(picture, budget, bounds) for budget in budgets or bounds.budgets}
    # Every first picture the channel says names its size, and all of them the one size.
    said = re.findall(r"^HSTREAM_PREVIEW channel=%s status=ready (.*)$" % re.escape(channel), text, re.M)
    sizes = [re.search(r"(?:^| )resolution=(\d+)x(\d+)$", record) for record in said]
    sizes = list(dict.fromkeys((int(size[1]), int(size[2])) if size else None for size in sizes))
    assert len(sizes) == 1 and sizes[0] in expected, (
        case.name, what, "the size of the channel's first picture", sizes, sorted(expected), picture)
    return sizes[0]


def shown(case, run, what, channel, times=1):
    """A launch under the desktop's channels showed `channel` and no other: that channel said once that its
    first picture was presented, at the size a preview shows that channel's picture at (`sized`), no channel
    failed, and, where the role's program says such a count, the channel says at the run's end how many
    pictures it drew, more than none. A graph that is retired for its calibration shows none: a second first
    picture would be its. `times` is how often the channel says its first picture where that is not once: a
    seek that is taken has it said again. Returns the count, or nothing."""
    text = text_of(run)
    ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert ready == [channel] * times, (case.name, what, "the channels that said a first picture", ready)
    assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (
        case.name, what, "a channel failed", text[-3000:])
    sized(case, run, what, channel)
    if not case.context.answers["drawn"]:
        return None
    drawn = dict((name, int(count)) for name, count in
                 re.findall(r"^HSTREAM_AMD_PREVIEW_DRAWN channel=(\S+) pictures=(\d+) ", text, re.M))
    assert drawn.get(channel, 0) > 0, (case.name, what, "the pictures the channel drew", drawn)
    return drawn[channel]


def archive_sizes(case, run, what):
    """The size a launch says each of its archives is encoded at, by the archive's kind: the archive's record
    of the sink that the output's record names. A launch that makes its graph more than once says an
    output's record for each: every sink has one kind and one size all the same, and every archive one sink."""
    text = text_of(run)
    kinds = set(re.findall(r"^HSTREAM_OUTPUT type=archive sink=(\d+) kind=(\S+) ", text, re.M))
    records = set(re.findall(r"^HSTREAM_AMD_ARCHIVE sink=(\d+) width=(\d+) height=(\d+) ", text, re.M))
    by_sink = dict(kinds)
    assert (len(by_sink) == len(kinds) == len(set(by_sink.values())) == len(records) and
            {sink for sink, _, _ in records} == set(by_sink)), (
        case.name, what, "the archives' records", sorted(kinds), sorted(records))
    return {by_sink[sink]: (int(width), int(height)) for sink, width, height in records}


def written(case, what, frames, sinks, run=None):
    """The archives a launch wrote: one for each archive its line names, each with a picture for each pair the
    run said. A graph that is retired for its calibration opens no archive: a file too many would be its.
    Given the launch (`run`), each archive is also held to the size the launch says it is encoded at.
    Program's archive has Program's size. The stitched archive has the size of the launch's own canvas as an
    archive is fitted (hm::fit_encoder_dimensions): each side rounded down to an even number, for a canvas
    inside what the encoder takes, as every canvas of these lines is, whose width the line bounds at 2048. A
    stitched archive behind a stitcher that sizes its canvas late is held to the canvas so, and not to the
    cameras' size that stitcher says first. The cases of this file give the launch; a caller that gives none
    holds the files and their pictures alone, as before the sizes were read."""
    named = [sink for sink in sinks.split(",") if sink.startswith("ENCODE_")]
    files = case.archives()
    assert len(files) == len(named), (case.name, what, "the archives written", [str(path) for path in files], named)
    for path in files:
        held = pictures(path)
        assert held == frames, (case.name, what, "the pictures of " + path.name, held, frames)
    if run is None:
        return sorted(path.name for path in files)
    expected = {}
    if "ENCODE_FILE" in named:
        expected["program"] = limits(case.context).program
    if "ENCODE_STITCHED_FILE" in named:
        width, height = canvas_of(case, run, what)
        expected["stitched"] = (width & ~1, height & ~1)
    sizes = archive_sizes(case, run, what)
    assert sizes == expected, (case.name, what, "the sizes of the archives", sizes, expected)
    return sorted(path.name for path in files)


def outputs_line(case, *extra, start=None, env=None):
    """Program's line of the case into the role's archives and under a preview with the desktop's channels,
    and what it is launched with, the role's layers among it. Returns the line, the environment and the
    sinks."""
    answers = case.context.answers
    sinks = answers["archives"] + ",RENDER"
    environment = unseen(case, env)
    if answers["layers"]:
        environment["HSTREAM_UI_PREVIEW_OVERLAYS"] = answers["layers"]
    return with_sinks(case.line(SOUND, *CHANNELS, *extra, start=start), sinks), environment, sinks


def outputs(case, what, *extra, start=None, env=None, calibrated=False, kept=False):
    """That line launched and played to its end. Returns the run, its pairs, its archives and the pictures its
    preview drew. `kept` says that the application keeps the graph the launch calibrates in: its pairs are then
    held against the line's limit as each program counts them (`kept_count`)."""
    answers = case.context.answers
    line, environment, sinks = outputs_line(case, *extra, start=start, env=env)
    run = case.launch(line, env=environment)
    case.ended_well(run, what)
    frames = case.played(run, what)
    if not calibrated:
        case.solved(run, what)
    if kept:
        against_the_limit(case, what, line, run, frames)
    names = written(case, what, frames, sinks, run=run)
    drew = shown(case, run, what, "program")
    layered(case, run, what, "program")
    return run, frames, names, drew


def layered(case, run, what, channel):
    """A preview that is launched with the Rink layer says once the mask the layer of the channel it shows
    loaded, the game's own as the launch leaves it, and says of no mask that it could not be read: a graph
    the application keeps is built before its calibration, and its layer asks for no mask until a frame of
    that graph names its output. A camera's channel has no such layer: its picture is the camera's, and no
    mask is said for it."""
    if not case.context.answers["layers"]:
        return
    text = text_of(run)
    mask = "HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=%s status=loaded" % (channel, case.state / "rink_mask_0.png")
    if channel.startswith("source"):
        own = re.findall(r"^HSTREAM_PREVIEW_OVERLAY channel=%s .*$" % re.escape(channel), text, re.M)
        assert not own, (case.name, what, "a mask is said for a camera's channel", own)
    else:
        assert text.count(mask + "\n") == 1, (case.name, what, "the Rink layer's mask", text[-3000:])
    unread = re.findall(r"^HSTREAM_PREVIEW_OVERLAY .* status=(?:validation-failed|texture-upload-failed).*$", text, re.M)
    assert not unread, (case.name, what, "the Rink layer says a mask it could not read", unread)


def restart_outputs(case):
    """A new game, a rink mask of the first frame, from after the recording's start, with archives and a
    preview on the line. The launcher calibrates in passes and plays. The application calibrates in the graph
    the line asks for, with every output closed, retires it and makes it again: the archives are written and
    the preview is shown by the graph that replaces it, once each."""
    what = "a first-frame mask with outputs on its graph"
    _, frames, names, drew = outputs(case, what, "--options=stitching.rink_mask_frame_time=auto")
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    return dict(frames=frames, archives=names, drawn=drew)


def kept_with(case, what, sinks, active="program"):
    """A new game's Program line with a rink mask of the first frame, from the recording's start and not paced,
    its reference the start, into `sinks`. The launcher calibrates in passes from any start, and plays. The
    application makes the alignment and the mask in the graph the line asks for, keeps that graph and goes on
    playing in it, with the outputs on it (unit 30m): its stitcher says its caps a second time once its canvas
    is sized, and the outputs behind a batch demux are handed them. Held: the calibration, made once; the
    pairs against the line's limit, as each program counts them; an archive for each one the line names, with
    a picture for each pair; and, with the render sink, the channel `active` shown once under the desktop's
    channels, with the Rink layer's mask where the role's preview is launched with its layers and the
    channel has that layer."""
    answers = case.context.answers
    preview = "RENDER" in sinks.split(",")
    more, environment = [], None
    if preview:
        more = [SOUND, CHANNELS[0], "--ui-preview-active=" + active]
        environment = unseen(case)
        if answers["layers"]:
            environment["HSTREAM_UI_PREVIEW_OVERLAYS"] = answers["layers"]
    line = with_sinks(case.line(*more, "--options=stitching.rink_mask_frame_time=auto", start="0"), sinks)
    run = case.launch(line, env=environment)
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    against_the_limit(case, what, line, run, frames)
    names = written(case, what, frames, sinks, run=run)
    drew = None
    if preview:
        drew = shown(case, run, what, active)
        layered(case, run, what, active)
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    return dict(frames=frames, archives=names, drawn=drew)


def kept_outputs(case):
    """A new game with a first-frame mask at the recording's start, not paced, into the role's archives and
    under a preview (kept_with): Program's archive, the stitched one where the role's program writes it, and
    Program's channel."""
    return kept_with(case, "a first-frame mask at the start with outputs on its graph",
                     case.context.answers["archives"] + ",RENDER")


def kept_stitched(case):
    """That launch into the stitched archive alone: the panorama's copy is the one output, and Program's
    pictures are counted and dropped."""
    assert case.name not in NOT_PLAYED.get(case.context.role, {}), (
        case.name, "not played by this program: " + NOT_PLAYED[case.context.role][case.name])
    return kept_with(case, "a first-frame mask at the start into the stitched archive alone", "ENCODE_STITCHED_FILE")


def kept_program(case):
    """That launch into Program's archive alone: the output behind the cropper, whose caps are Program's from
    the graph's start."""
    return kept_with(case, "a first-frame mask at the start into Program's archive alone", "ENCODE_FILE")


def kept_preview(case):
    """That launch under a preview alone, Program's channel shown."""
    return kept_with(case, "a first-frame mask at the start under a preview alone", "RENDER")


def kept_channels(case):
    """That launch under a preview alone, with Stitched's channel shown: the channel behind the tracked
    panorama, which has a batch demux of its own. The caps that come to it are the play tracker's, which
    keep the cameras' size when the stitcher sizes its canvas: the channel takes the size of its pictures
    from the stitcher's own caps."""
    assert case.name not in NOT_PLAYED.get(case.context.role, {}), (
        case.name, "not played by this program: " + NOT_PLAYED[case.context.role][case.name])
    return kept_with(case, "a first-frame mask at the start under a preview, Stitched shown", "RENDER",
                     active="stitched")


def kept_camera(case):
    """That launch under a preview alone, with a camera's channel shown: the channel behind the sources,
    before the stitcher, whose caps are the camera's own and are said once."""
    assert case.name not in NOT_PLAYED.get(case.context.role, {}), (
        case.name, "not played by this program: " + NOT_PLAYED[case.context.role][case.name])
    return kept_with(case, "a first-frame mask at the start under a preview, a camera shown", "RENDER",
                     active="source0")


def kept_forced(case):
    """A calibrated game's Program line with `--force-reconfigure` and a rink mask of the first frame, from
    the recording's start and not paced, into the role's archives and under a preview. The forced line makes
    the calibration again whatever the game holds: the launcher in passes; the application removes the saved
    calibration and makes the alignment and the mask in the graph the line asks for, which it keeps and goes
    on playing in, with the outputs on it. Held: what a new game's launch with those outputs is held to
    (kept_outputs), the maps made again, and the owner as a forced line leaves it (`forced_owner`)."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    what = "a forced line of a calibrated game at the start with outputs on its graph"
    _, frames, names, drew = outputs(case, what, "--force-reconfigure", "--options=stitching.rink_mask_frame_time=auto",
                                     start="0", kept=True)
    if case.context.answers["forced_owner"] == "new":
        assert case.owner() and case.owner() != owner, (case.name, "the owner was kept", owner)
    else:
        assert owner is None and case.owner() is None, (case.name, "an owner", owner, case.owner())
    assert case.maps() != maps, (case.name, "the maps were not made again")
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    return dict(frames=frames, archives=names, drawn=drew)


def kept_stopped(case):
    """A new game's Program line with a rink mask of the first frame, from the recording's start and not paced,
    into the role's archives and under a preview, interrupted at its calibration's first record: the desktop's
    Stop calibration. The application's kept graph has the line's outputs on it, and none has opened: they
    open at the graph's first picture, behind its calibration. Held: the status, each program's own for an
    interrupt inside a calibration that is made in the launch's own graph (`interrupted_own`); what a stopped
    calibration is held to besides (no failed record, the stop said, no pair and no last record, no claim and
    no process left); no channel's first picture; no archive's file; and the same line launched again, which
    finds a game that is still to be calibrated, calibrates it and plays with its outputs as a new game's
    launch does. Returns, with the second launch's pairs, the status of the stopped one and what it left
    below its output directory."""
    what = "a calibration with outputs on its graph, stopped at its first record"
    line, environment, _ = outputs_line(case, "--options=stitching.rink_mask_frame_time=auto", start="0")
    run = case.launch(line, [("HSTREAM_CALIBRATION stage=", lambda process: process.send_signal(signal.SIGINT))],
                      env=environment)
    text = text_of(run)
    assert "HSTREAM_CALIBRATION stage=" in text, (case.name, "the launch ended before a record", text[-4000:])
    case.ended(run, case.context.answers["interrupted_own"], what)
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (
        case.name, what, "a failed record", text[-4000:])
    assert "CANCELLED" in text, (case.name, what, "the stop is not said", text[-4000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (
        case.name, what, "a record of a run")
    shown_early = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert not shown_early, (case.name, what, "a channel said a first picture", shown_early)
    # What the stopped launch left: the files below its output directory, and the archives among them. The
    # line is launched again whatever was left, so that one play says both.
    output = case.root / "output"
    left = sorted("%s %d" % (path.relative_to(output), path.stat().st_size)
                  for path in output.rglob("*") if path.is_file()) if output.is_dir() else []
    archives = sorted("%s %d" % (path.relative_to(case.root), path.stat().st_size) for path in case.archives())
    maps = [name for name in MAPS if (case.state / name).exists()]
    again = "the same line after the stop"
    if archives:
        second = case.launch(line, env=environment)
        case.ended_well(second, again)
        frames = case.played(second, again)
        raise AssertionError((case.name, what, "an archive was left", archives, left,
                              "the same line again said", frames, "pairs and wrote",
                              [str(path.relative_to(case.root)) for path in case.archives()]))
    assert not maps, (case.name, what, "the stopped launch left maps", maps)
    _, frames, names, drew = outputs(case, again, "--options=stitching.rink_mask_frame_time=auto", start="0", kept=True)
    return dict(status=run.code, left=left, frames=frames, archives=names, drawn=drew)


def kept_panorama(case):
    """The stitched panorama alone with its rink mask of the first frame, a new game, from the recording's
    start and not paced, into the sink that discards: no output stands on the graph. The launcher calibrates
    in passes and plays. The application keeps the graph that calibrated; its batch demux is handed the
    stitcher's second caps there (unit 30m), and the sink behind it reads none of them. Held: the calibration,
    made once, its mask with it; the pairs against the line's limit as each program counts a kept graph's; no
    track observed; and no archive."""
    what = "the panorama with its mask into the sink that discards, at the start"
    line = case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask",
                     "--options=stitching.rink_mask_frame_time=auto", start="0")
    run = case.launch(line)
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    case.solved(run, what)
    against_the_limit(case, what, line, run, frames)
    assert (case.state / "rink_mask_0.png").exists(), (case.name, "no mask was made")
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames)


def completion_with_outputs(case, what, start=None):
    """A completion a desktop asks for of a calibration that is complete already, with archives and a preview
    on the line, from `start`: nothing of the calibration is made again, and the outputs are the launch's
    own."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    mask = (case.state / "rink_mask_0.png").stat().st_mtime_ns
    env = dict(HSTREAM_CALIBRATION_PENDING="1")
    extra = []
    if owner:
        env["HSTREAM_CALIBRATION_INVALIDATION_ID"] = owner
        extra.append("--clean-expected-invalidation-id=" + owner)
    run, frames, names, drew = outputs(case, what, *extra, start=start, env=env, calibrated=True, kept=start == "0")
    last = case.stages(run)
    assert last == case.context.answers["completed"], (case.name, "the stages of a completion", last)
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    assert (case.state / "rink_mask_0.png").stat().st_mtime_ns == mask, (case.name, "the launch replaced the mask")
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    return dict(frames=frames, archives=names, drawn=drew)


def completed_outputs(case):
    """A completion a desktop asks for of a calibration that is complete already, with archives and a preview
    on the line: nothing of the calibration is made again, and the outputs are the launch's own."""
    return completion_with_outputs(case, "a completion of a complete calibration with outputs on its graph")


def kept_completed(case):
    """That completion from the recording's start, not paced, its reference the start. The launcher plays. The
    application completes the calibration in the graph the line asks for, keeps that graph and goes on playing
    in it, with the outputs on it. Its stitcher starts with the game's saved maps and has its canvas there,
    so what it hands the outputs is of the size it said: the archives are written and the preview is shown,
    once each."""
    return completion_with_outputs(
        case, "a completion of a complete calibration at the start with outputs on its graph", start="0")


def kept_owed(case):
    """A calibrated game whose line asks for a rink mask of the first frame, from the recording's start and not
    paced, with archives and a preview on the line. The alignment stands and the mask alone is made: by the
    launcher in a pass of its own; by the application in the graph the line asks for, which it keeps and goes
    on playing in, with the outputs on it. Its stitcher starts with the game's saved maps, as for a
    completion."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    what = "a first-frame mask owed on a calibrated game at the start with outputs on its graph"
    run, frames, names, drew = outputs(case, what, "--options=stitching.rink_mask_frame_time=auto", start="0",
                                       calibrated=True, kept=True)
    case.masked(run, what)
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    return dict(frames=frames, archives=names, drawn=drew)


def monitored_line(case, *extra, start=None):
    """The panorama's line of the case under the stitched monitor and the desktop's channels."""
    return with_sinks(case.line(SOUND, "--stitching-calibration-only", *MONITORS, *extra, start=start), "RENDER")


def monitored(case, what, *extra, start=None, kept=False):
    """That line launched: a new game is calibrated and its panorama shown. Returns the pairs and the pictures
    the monitor drew. `kept` says that the application keeps the graph the launch calibrates in: its pairs are
    then held against the line's limit as each program counts them."""
    line = monitored_line(case, *extra, start=start)
    run = case.launch(line, env=unseen(case))
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    if kept:
        against_the_limit(case, what, line, run, frames)
    drew = shown(case, run, what, "stitched")
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return run, frames, drew


def monitor(case):
    """The stitched panorama alone under its monitor, at the source's pace: a new game's alignment is made in
    the graph the line asks for, which the application retires and makes again; the monitor shows the
    panorama of the graph that replaces it."""
    what = "the panorama under its monitor"
    run, frames, drew = monitored(case, what, "--render-realtime")
    case.solved(run, what, mask=False)
    return dict(frames=frames, drawn=drew)


def monitor_kept(case):
    """The panorama with its rink mask of the first frame under its monitor, from the recording's start and
    not paced. The launcher calibrates in passes and shows the panorama. The application keeps the graph that
    calibrated and goes on playing in it, with the monitor on it (unit 30m): the stitcher's second caps, of
    its canvas's size, are handed on behind the application's batch demux, and the monitor shows the
    panorama at that size."""
    what = "the panorama with its mask under its monitor, at the start"
    extra = ["--stitching-calibration-with-ice-mask", "--options=stitching.rink_mask_frame_time=auto"]
    run, frames, drew = monitored(case, what, *extra, start="0", kept=True)
    case.solved(run, what)
    assert (case.state / "rink_mask_0.png").exists(), (case.name, "no mask was made")
    return dict(frames=frames, drawn=drew)


def monitor_kept_plain(case):
    """That launch in the shape the desktop's main window gives the panorama's line of a new game: with no
    word for the mask, and with the word that switches the render sink on. The alignment is made and no mask;
    the monitor shows the panorama."""
    what = "the panorama without a mask under its monitor, at the start"
    run, frames, drew = monitored(case, what, "--show", start="0", kept=True)
    case.solved(run, what, mask=False)
    assert not (case.state / "rink_mask_0.png").exists(), (case.name, "a mask was made")
    return dict(frames=frames, drawn=drew)


def timelines(case, what, run):
    """A run's pairs by timeline: a seek that is taken begins another, whose records count from nought again.
    In every timeline a record is a period behind the one before. Returns the timelines, each the times of
    its pairs, and the period."""
    stretches = []
    for sequence, at in re.findall(r"^HSTREAM_AMD_FRAME sequence=(\d+) time-ns=(\d+)", text_of(run), re.M):
        if int(sequence) == 0:
            stretches.append([])
        assert stretches and int(sequence) == len(stretches[-1]), (case.name, what, "the sequences", sequence)
        stretches[-1].append(int(at))
    steps = sorted({later - earlier for times in stretches for earlier, later in zip(times, times[1:])})
    assert steps and steps[0] > 0 and steps[-1] - steps[0] <= 1, (
        case.name, what, "a period between two records", steps)
    return stretches, steps[0]


def kept_commands(case):
    """monitor_kept_plain's launch for half a minute of the recording, sent what a desktop sends a run behind
    its first picture: a seek; a pause of the process, the process stopped in between, and its resume; the
    keys `p` and `r`; and the stop. The launcher calibrates in passes and plays. The application plays on in
    the graph that calibrated, which takes a seek from its first picture on. Held: the calibration, made once;
    every step taken; the seek taken: a second run of pairs, which begins with the first pair at or after the
    seek's place, and the monitor's first picture said again behind it; the pause and the resume
    acknowledged, each once, and no pair said in between; the key as each program takes it (`key`): the
    application's pipeline waits, says no pair while it does, and plays again at `r`; the launcher has no
    such key, says so and plays on; and the run ended by its `q`, with status 0 and its last record the
    count of every pair it said."""
    base, context = commands(), case.context
    pace, key = context.pace, context.answers["key"]
    what = "the panorama under its monitor at the start, sent commands behind its first picture"
    line = ["-t=30" if word.startswith("-t=") else word for word in monitored_line(case, "--show", start="0")]
    assert line.count("-t=30") == 1, (case.name, "the line names its limit once", line)
    first = "HSTREAM_PREVIEW channel=stitched status=ready "
    answered = "HSTREAM_SEEK status=ok generation=1 position_ns="
    place = 2 * 10**9

    def both(*begins):
        """A step's time: a line for each of these beginnings, in whichever order they come."""
        left = list(begins)

        def found(text):
            match = next((begin for begin in left if text.startswith(begin)), None)
            if match is not None:
                left.remove(match)
            return not left
        return found

    steps = [(first, None),
             # A few pairs behind the first picture: the application's kept graph takes a seek once a picture
             # of it is out, which is its calibration's end.
             (base.More(3), "@seek %d 1" % place),
             # The seek's answer and the monitor's first picture of the new place, in whichever order: the
             # launcher answers a seek before the place's first pair, the application once it has seen it.
             (both(answered, first), None),
             (base.More(6), "@process-pause 7"),
             (base.prepared(7), base.stand_still(pace.still)),
             (base.After(pace.quiet), "@process-resume 7"),
             (base.resumed(7), None),
             (base.More(6), "p")]
    stopped, resumes = 4, 5
    if key is None:
        steps += [(base.After(pace.settle), None), (base.After(pace.key_quiet), "r")]
        waits = (len(steps) - 2, len(steps) - 1)
    else:
        steps += [(key, None)]
        waits = None
    steps.append((base.More(6), "q"))
    sent = base.play(line, case.environment(unseen(case)), steps, context.patience)
    run = Run(sent.code, [text for _, text in sent.log], sent.left)
    case.keep(run)
    case.ended_well(run, what)
    text = text_of(run)
    assert len(sent.taken) == len(steps), (case.name, what, "the run stopped answering at step", len(sent.taken),
                                           text[-3000:])
    frames = case.played(run, what, tracks=False)
    case.solved(run, what, mask=False)
    # The seek: a second run of pairs, from the first pair at or after its place. The launch begins at the
    # recording's start, so a place is a time of the recording.
    stretches, period = timelines(case, what, run)
    assert len(stretches) == 2, (case.name, what, "the run's timelines", len(stretches))
    assert 0 <= stretches[1][0] - place < period, (
        case.name, what, "the seek landed on another pair", stretches[1][0], place, period)
    drew = shown(case, run, what, "stitched", times=2)

    def said_between(since, until):
        return [text for _, text in sent.log[sent.taken[since][1]:sent.taken[until][1]]
                if text.startswith("HSTREAM_AMD_FRAME ")]

    # The process's pause: acknowledged, and no pair from there to the resume's request.
    told = [text for text in run.log if text.startswith("HSTREAM_PROCESS_PAUSE ")]
    assert told == [base.prepared(7), base.resumed(7)], (case.name, what, "the acknowledgments", told)
    paused = said_between(stopped, resumes)
    assert not paused, (case.name, what, "a pair was said while the process was paused", paused[:2])
    # The key: each program's own.
    if waits:
        waited = said_between(*waits)
        assert not waited, (case.name, what, "a pair was said while the pipeline waited", waited[:2])
        assert base.REFUSED_COMMAND not in text, (case.name, what, "the key was refused")
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    assert not (case.state / "rink_mask_0.png").exists(), (case.name, "a mask was made")
    return dict(frames=frames, sought_ns=stretches[1][0], period_ns=period, drawn=drew)


# The variable the desktop names a directory by on every launch of the native runner: a paused run keeps the
# picture for the scoreboard layout's editor there.
LAYOUT_FRAMES = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"
# The corners a case chooses on the canvas of a game the cases calibrate, which is 2048 wide.
CORNERS = [[100, 20], [300, 20], [300, 120], [100, 120]]


def with_corners(text, corners):
    """A game's settings with the scoreboard's corners (`rink.scoreboard.perspective_polygon`) written as a
    writer of the game writes them: that key's value alone, every other byte of the text as it was. The key
    can be there with a value on its line or with one written over the lines below it, or not be there, and
    so can the board's map."""
    value = json.dumps(corners)
    board = (yaml.safe_load(text).get("rink") or {}).get("scoreboard")
    if not (isinstance(board, dict) and board):
        return set_saved_scalar(text, ["rink", "scoreboard"], json.dumps(dict(perspective_polygon=corners)))
    if "perspective_polygon" not in board:
        return set_saved_scalar(text, ["rink", "scoreboard", "perspective_polygon"], value)
    node = yaml.compose(text)
    for name in ("rink", "scoreboard"):
        node = next(child for key, child in node.value if key.value == name)
    key, held = next((key, child) for key, child in node.value if key.value == "perspective_polygon")
    # A value written over the lines below its key ends where the next line's first word begins: the key's
    # line and those lines are replaced by one. A value on its key's line is replaced where it stands.
    line = text.rfind("\n", 0, held.end_mark.index) + 1
    if held.end_mark.line > key.start_mark.line and not text[line:held.end_mark.index].strip():
        return text[:key.start_mark.index] + "perspective_polygon: " + value + "\n" + text[line:]
    return text[:held.start_mark.index] + value + text[held.end_mark.index:]


def choose_corners(case, corners):
    """The scoreboard's corners written into the game's settings (`with_corners`)."""
    case.config.write_text(with_corners(case.config.read_text(), corners))
    saved = ((case.saved().get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")
    assert saved == corners, (case.name, "the corners were not written", saved)


def kept_picture(directory):
    """What a paused run kept for the layout's editor: the files' names, the description, and the size its
    picture's own header names (a PNG's first chunk), or nothing where there is no picture."""
    names = sorted(path.name for path in directory.iterdir())
    described = json.loads((directory / "frame.json").read_text()) if "frame.json" in names else None
    size = None
    if "frame.png" in names:
        data = (directory / "frame.png").read_bytes()
        if data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR":
            size = struct.unpack(">II", data[16:24])
    return names, described, size


def kept_layout_picture(case):
    """A calibrated game with its scoreboard's corners chosen, whose panorama's line asks for a rink mask of the
    first frame under the stitched monitor, from the recording's start and not paced, with the scoreboard
    layout's variable; paused behind the monitor's first picture as a desktop pauses it: the command, the
    acknowledgment, the process stopped for a while, and the resume. The alignment stands, and the corners
    with it, which were chosen on its output; the mask alone is made: by the launcher in a pass of its own, by
    the application in the graph the line asks for, which it keeps and goes on playing in, with the monitor
    on it. Under the variable the application asks its pipeline to wait before it acknowledges the pause.
    Held: the pause and its resume acknowledged, each once, and no pair said between the acknowledgment and
    the request of the resume; what the pause kept for the layout's editor, a description without an error
    and a picture, the stitched picture inside the corners, of the source `stitched`, under the pause's
    number, with as many pixels as the description says; the mask made, alone and once; the maps, the owner,
    the corners and the output's name as they were; the monitor's first picture, once, at the canvas's size;
    and the run ended by its `q` with status 0."""
    base, context = commands(), case.context
    pace = context.pace
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    choose_corners(case, CORNERS)
    output = case.saved()["rink"]["stitched_output_generation"]
    what = "the panorama with a first-frame mask owed under its monitor at the start, paused with the layout's variable"
    kept = case.root / "layout-frames"
    # A run publishes its paused picture only into a directory that is its user's alone.
    kept.mkdir(mode=0o700, parents=True, exist_ok=True)
    line = ["-t=30" if word.startswith("-t=") else word for word in monitored_line(
        case, "--show", "--stitching-calibration-with-ice-mask", "--options=stitching.rink_mask_frame_time=auto",
        start="0")]
    assert line.count("-t=30") == 1, (case.name, "the line names its limit once", line)
    seen = {}

    def keeps(process, found):
        seen["kept"] = kept_picture(kept)
        for path in kept.iterdir():
            path.unlink()
        return base.stand_still(pace.still)(process, found)

    def acknowledged(text):
        # A pause the program says has failed is acknowledged by no line: the wait for one ends here.
        assert not text.startswith("runtime process pause failed"), (case.name, what, "the pause failed", text.strip())
        return text == base.prepared(3)

    steps = [("HSTREAM_PREVIEW channel=stitched status=ready ", None), (base.More(6), "@process-pause 3"),
             (acknowledged, keeps), (base.After(pace.quiet), "@process-resume 3"), (base.resumed(3), None),
             (base.More(6), "q")]
    sent = base.play(line, case.environment(unseen(case, {LAYOUT_FRAMES: str(kept)})), steps, context.patience)
    run = Run(sent.code, [text for _, text in sent.log], sent.left)
    case.keep(run)
    case.ended_well(run, what)
    text = text_of(run)
    assert len(sent.taken) == len(steps), (case.name, what, "the run stopped answering at step", len(sent.taken),
                                           text[-3000:])
    assert "runtime process pause failed" not in text, (case.name, what, "the pause failed", text[-2000:])
    frames = case.played(run, what, tracks=False)
    case.masked(run, what)
    drew = shown(case, run, what, "stitched")
    told = [entry for entry in run.log if entry.startswith("HSTREAM_PROCESS_PAUSE ")]
    assert told == [base.prepared(3), base.resumed(3)], (case.name, what, "the acknowledgments", told)
    paused = [entry for _, entry in sent.log[sent.taken[2][1]:sent.taken[3][1]]
              if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not paused, (case.name, what, "a pair was said while the process was paused", paused[:2])
    names, described, size = seen["kept"]
    assert names == ["frame.json", "frame.png"] and "error" not in described, (
        case.name, what, "what the pause kept", names, described)
    assert described.get("source") == "stitched" and described.get("generation") == "3", (
        case.name, what, "the description of the picture the pause kept", described)
    assert size and size == (int(described["width"]), int(described["height"])) and size[0] * size[1] > 0, (
        case.name, what, "the picture's size by its own header and by its description", size, described)
    assert not sorted(kept.iterdir()), (case.name, what, "the launch kept more behind its pause",
                                       sorted(path.name for path in kept.iterdir()))
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "auto", (case.name, saved["rink"]["mask_frame"])
    assert saved["rink"]["scoreboard"]["perspective_polygon"] == CORNERS and (
        saved["rink"]["stitched_output_generation"] == output), (case.name, what, "the corners or the output's name",
                                                                 saved["rink"])
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames, drawn=drew, picture=list(size), source=described["source"])


def kept_monitor(case):
    """The panorama of a calibrated game under its monitor, with a completion a desktop asks for, from the
    recording's start and not paced. Nothing of the calibration is made. The launcher plays. The application
    completes in the graph the line asks for, keeps it and goes on playing in it, with the monitor on it: its
    stitcher starts with the game's saved maps, so the panorama it hands on is of the size it said, and the
    monitor shows it."""
    case.calibrated()
    owner, maps = case.owner(), case.maps()
    mask = (case.state / "rink_mask_0.png").stat().st_mtime_ns
    env = dict(HSTREAM_CALIBRATION_PENDING="1")
    extra = []
    if owner:
        env["HSTREAM_CALIBRATION_INVALIDATION_ID"] = owner
        extra.append("--clean-expected-invalidation-id=" + owner)
    what = "the panorama under its monitor with a completion asked, at the start"
    line = monitored_line(case, *extra, start="0")
    run = case.launch(line, env=unseen(case, env))
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    against_the_limit(case, what, line, run, frames)
    drew = shown(case, run, what, "stitched")
    # No stage of a solve is said; the mask's, where a program says it of a mask it finds, ends complete.
    last = case.stages(run)
    assert set(last) <= {MASK} and set(last.values()) <= {"complete"}, (case.name, what, "the stages", last)
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    assert (case.state / "rink_mask_0.png").stat().st_mtime_ns == mask, (case.name, "the launch replaced the mask")
    assert case.owner() == owner, (case.name, "the owner", owner, case.owner())
    return dict(frames=frames, drawn=drew, stages=sorted(last))


def replay_refused(case):
    """A recording's replay on Program's line of a game that is still to be calibrated, into an archive: both
    programs refuse it, each in its own words, and make nothing of a calibration. The application refuses
    before it claims the game: nothing of the game is listed after that was not there before. The launcher
    refuses once it holds the game: what its claim leaves is there, and nothing else."""
    status, words, leaves = case.context.answers["replay"]
    before = case.listing()
    run = case.launch(with_sinks(case.line(), "ENCODE_FILE") + ["--options=telemetry.reuse.mode=tracks"])
    unplayed(case, run, status, words, before, "a replay over a game that is still to be calibrated", leaves)
    assert not case.archives(), (case.name, "an archive was written", case.archives())
    return dict(frames=0, status=status)


def framed_refused(case):
    """A forced launch of a calibrated game whose own settings frame the camera by the rink map, the game
    holding a map's file. The map is of the alignment the launch replaces: the application refuses the launch
    before it claims the game, the game listed before and after and the same."""
    answer = case.context.answers["framed"]
    assert answer, (case.name, "not played by this program: " + NOT_PLAYED[case.context.role]["framed_refused"])
    case.calibrated()
    # The game's own settings frame the camera: one section more at their end, every other byte as it was.
    settings = case.config.read_text()
    assert not re.search(r"^pipeline:", settings, re.M), (case.name, "the game's settings hold a pipeline's section")
    case.config.write_text(settings + ("" if settings.endswith("\n") else "\n") +
                           "pipeline:\n  ds-playtracker:\n    private-properties:\n      rink-camera-enable: 1\n")
    (case.state / "rink-map.yaml").write_text("a map of the alignment the game has\n")
    maps, before = case.maps(), case.listing()
    run = case.launch(case.line("--force-reconfigure"))
    unplayed(case, run, answer[0], answer[1], before, "a forced launch of a game whose settings frame the camera")
    assert case.maps() == maps, (case.name, "the launch replaced the maps")
    return dict(frames=0, status=answer[0])


def keep_game(case):
    """With HSTREAM_AMD_TEST_KEEP, a directory: what the case's game holds when the case is over, kept there
    under the case's name and role: its saved settings, and a listing of its state directory."""
    kept = os.environ.get("HSTREAM_AMD_TEST_KEEP")
    if not kept:
        return
    place = Path(kept, case.root.name)
    place.mkdir(parents=True, exist_ok=True)
    if case.config.is_file():
        (place / "config.yaml").write_bytes(case.config.read_bytes())
    listing = sorted("%s %d" % (path.relative_to(case.state), path.stat().st_size)
                     for path in case.state.rglob("*") if path.is_file()) if case.state.is_dir() else []
    (place / "state.txt").write_text("".join(line + "\n" for line in listing))


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("no such case", name)
    case = Case(context, name)
    began = time.monotonic()
    try:
        found = globals()[name](case)
    finally:
        keep_game(case)
    found.update(case=name, role=context.role, seconds=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    capture = next((a.split("=", 1)[1] for a in arguments if a.startswith("--capture=")), None)
    editor = next((a.split("=", 1)[1] for a in arguments if a.startswith("--editor=")), None)
    arguments = [a for a in arguments if a != "--one" and not a.startswith(("--launcher=", "--capture=", "--editor="))]
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    role = "one" if application else "launcher"
    names = arguments[2:] or [name for name in CASES if name not in NOT_PLAYED.get(role, {})]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-calibration-cases-") as scratch:
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot,
                          launcher=str(Path(launcher).resolve()) if launcher else None,
                          capture=str(Path(capture).resolve()) if capture else None,
                          editor=str(Path(editor).resolve()) if editor else None)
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
