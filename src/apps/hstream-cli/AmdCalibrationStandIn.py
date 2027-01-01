#!/usr/bin/env python3
"""A program that calibrates and plays as far as the calibration's cases read one (AmdCalibrationCases.py):
no GPU, no recording, no tool.

It takes a launch's command line and environment, reads the game's saved state, decides what the launch has
to make as each of the two programs decides it (CALIBRATION_STAND_IN says which role it plays: the AMD
launcher's, or the one application's), says the records of that, writes into the game what a calibration
leaves there, and plays a quarter of a second of pairs. Told one fault, it does that one thing wrong: the
cases' own test (AmdCalibrationCaseTest.py) holds each case to refusing the fault named beside it.

The two roles differ as the cases' table says (AmdCalibrationCases.ANSWERS). The launcher goes by a game's
saved state and reserves an owner for every calibration. The application goes by a game's files, saves a
state only under an owner the game or its line has, refuses an owner that is not the saved one's before it
takes the game, and ends an interrupted calibration with a status of its own.

A calibration records the choices it was made with, the control points' two filters: in the claim of its
saved state where it has an owner, and in the record of its maps; and where they are not the ones a game's
own settings read by themselves (both on), it writes them into the game's settings, marked as generated. A
line's reference that is not the saved calibration's is refused by the launcher and solved again by the
application, which refuses one past the recording's end before it takes the game (the stand-in's recording
is six hours long), and one whose frame count is not the count its configurator saves for it: the saved
calibration's, else four. A line whose filter is not the saved calibration's is played by the launcher,
which reads no filter for a playback, and refused by the application before it takes the game; the
application reads a launch's filters from its line, else as the layers below the game give them (both off),
never from what a calibration generated into the game. A game without an owner that names a saved output
and has lost every mapping file is refused by the application before it takes the game, and calibrated
again by the launcher, whose games have owners.

A calibration also records the method its control points were selected with, which a launch asks for by its
line, else as the game's own settings name it, else as the baseline does. A forced line makes the
calibration again with its own choices and at its own canvas width, in both roles; the application refuses
another choice on any other line, a line of another reference among them. On a line of another reference a
width that is not the saved maps' is each program's own: the launcher takes the calibration's way in for
the canvas and solves at the line's reference; the application refuses the line before it takes the game. A solve that starts from the control points, as the Stitching Experiments dialog asks for a
candidate's, says neither of a solve's first two stages, and keeps the owner the candidate is pending under.
A solve that is asked for its inspection keeps the snapshot of its matches, a set of the game's own; a game
whose settings name an edited set as its manual control points is solved from that set, which the stitcher
says and its maps' record then names, and is refused where the game does not hold the set. The dialog names
its seam blend on every line of a candidate, the alpha blend with its width: both programs take it.

Outputs. A line's archives are written and its preview is shown by the graph that plays: an archive is a text
that says how many pictures it holds, under a name of the role's program; a preview under the desktop's
channels says once that the channel shown first presented its first picture, and, where it is the
application's and draws into no window, says at the run's end how many pictures that channel drew; launched
with the Rink layer it says the rink mask the layer of the channel it shows loaded, once, behind the
calibration. The launcher calibrates in passes of their own, whatever the line's sinks are. The application
calibrates in the graph the line asks for where the mask is of the first frame, where none is made, and where
a completion is asked for: it retires that graph, with every output closed, and makes it again, or keeps it
where the launch is not paced, begins at the recording's start and has its reference there. A graph it keeps
has the line's outputs on it, whatever is made in it: an alignment, a mask alone, a completion. A recording's
replay on Program's line of a game that is calibrated first is refused by both, each in its own words, the
application before it takes the game; so is, by the application, a launch that makes the alignment of a game
whose own settings frame the camera by the rink map.

Sizes. A solve's maps have a canvas, which their record names: as wide as the width they are made at allows,
and of odd sides where the solve's frame is not the recording's first. A launch's stitcher says that canvas
in a line of its own. Each archive of a line's sink says the size it is encoded at: Program's for Program's
archive, the canvas's with each side rounded down to an even number for the stitched one. A channel says its
first picture at the size of the picture it shows (Program's, the canvas, a camera's) fitted to the budget of
one preview, which the application says and the launcher does not; the launcher's own runner shows Program's
picture at its own size.

Commands. A launch whose input is a pipe is sent commands, as a desktop sends them, and says its pairs at a
pace: a seek begins another run of pairs at the first pair at or after its place, and the channel shown says
its first picture again; a pause of the process is acknowledged, and no pair is said until its resume, which
is acknowledged too; the key `p` makes the application wait until `r` and is refused by the launcher, which
has no such key; `q` ends the run. Where the launch's environment names a directory for the scoreboard
layout's picture (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) and the game's settings hold the scoreboard's corners,
a pause keeps there, before it is acknowledged, a description and a picture: the source `stitched`, the
pause's number, and a size that the picture's own header names too.

The application says in its restart's own record what became of a graph it calibrated in
(`HSTREAM_TIMING scope=calibration step=restart ms=N detail=kept`, or `rebuild`); of passes of their own it
says none, and the launcher, which calibrates in passes, says none.

CALIBRATION_STAND_IN is JSON: `application` (true: the one application's role), `fault` (a name or null),
`pace` (seconds between two records), `answers` (the role's row of the cases' table).
"""

import hashlib
import json
import math
import os
from pathlib import Path
import select
import signal
import stat
import struct
import sys
import time
import uuid
import zlib

import yaml

SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
ALIGNMENT = ["hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png",
             "stitching_canvas_provenance"]
MAPS = ["mapping_0000.tif", "mapping_0001.tif"]
MASK = "rink_mask_0.png"
PAIRS = 15
# The time between two pairs, in nanoseconds.
PERIOD = 16683333
# The stand-in's recording, in seconds: a reference at or past it has no pair.
LENGTH = 6 * 3600
FILTERS = ("stitching.control_point_filtering.epipolar_ransac",
           "stitching.control_point_filtering.homography_consistency")
# The sizes the stand-in says. Program's picture and a camera's; the budget of one preview, the low memory
# profile's, with the ordinary one; the surfaces a preview's pool holds and the bound of a side. The cases'
# test writes them into the baseline the cases read, and has its `ffprobe` say the camera's.
PROGRAM, CAMERA = (3840, 2160), (7680, 4320)
BUDGET, ORDINARY, POOL, SIDE = 32 * 1024 * 1024, 512 * 1024 * 1024, 8, 16384
# What a solve's crop takes of the width its maps are made at, and the canvas's height: for a solve whose
# frame is the recording's first, and for any other, whose canvas has odd sides.
CANVASES = ((122, 614), (141, 613))


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


def fitted(picture, budget=BUDGET):
    """A picture as a preview shows it: in its own shape, as large as the budget of one preview allows
    (hm::preview::NativePreviewSize, for the stand-in's pool and bound)."""
    width, height = picture

    def size(scale):
        return max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)

    def stored(sized):
        return ((sized[0] * 4 + 255) & ~255) * sized[1] * (POOL + 2)

    scale = min(1.0, SIDE / width, SIDE / height)
    while stored(size(scale)) > budget:
        scale *= min(0.999, math.sqrt(budget / stored(size(scale))))
    return size(scale)


class Stopped(Exception):
    def __init__(self, status):
        super().__init__(status)
        self.status = status


class Launch:
    def __init__(self, arguments, told):
        self.told = told
        self.fault = told.get("fault")
        self.application = bool(told.get("application"))
        self.answers = told["answers"]
        self.pace = told.get("pace", 0.01)
        self.options, self.flags, self.values = {}, set(), {}
        index = 0
        while index < len(arguments):
            word = arguments[index]
            if word == "-g":
                index += 1
                self.values["game"] = arguments[index]
            elif word.startswith("--options="):
                for item in word[len("--options="):].split(","):
                    key, _, value = item.partition("=")
                    self.options[key] = value
            elif word.startswith("--") and "=" in word:
                key, _, value = word[2:].partition("=")
                self.values[key] = value
            elif word.startswith("-t="):
                self.values["time-limit"] = word[3:]
            elif word.startswith("--"):
                self.flags.add(word[2:])
            index += 1
        self.game = Path(os.environ["HM_GAME_DIR"]) / self.values["game"]
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"
        self.claim = self.state / "game-operation.yaml"
        self.interrupted = False
        # Whether the launch's calibration is made in the graph its line asks for (run), and whether an
        # interrupt ended it as a run that was stopped (wait).
        self.in_its_own_graph = self.stopped_well = False
        # Whether the game had maps when the launch began.
        self.had_maps = (self.state / "stitching_generation_id").exists()
        signal.signal(signal.SIGINT, self.interrupt)

    def interrupt(self, *_):
        self.interrupted = True

    # What the launch asks for.
    def mask_time(self):
        time_named = self.options.get("stitching.rink_mask_frame_time", "-00:00:01")
        if time_named == "auto" or time_named.count(":") == 2:
            return time_named
        sign = "-" if time_named.startswith("-") else ""
        return "%s00:00:%02d" % (sign, int(time_named.lstrip("-")))

    def makes_mask(self):
        return "stitching-calibration-only" not in self.flags or "stitching-calibration-with-ice-mask" in self.flags

    def reference(self):
        return self.values.get("stitch-frame-time", self.options.get("stitching.stitch_frame_time", "00:00:00"))

    def solved_reference(self):
        """The reference a solve is made at: the line's, which a faulty program passes over for the
        settings'."""
        if self.fault == "reference_ignored":
            return self.options.get("stitching.stitch_frame_time", "00:00:00")
        return self.reference()

    def kept_graph(self):
        """Whether a calibration of this launch is made in the graph it asks for and that graph goes on
        playing: Program with a mask of the first frame, from the recording's beginning, the reference that
        beginning."""
        return ("stitching-calibration-only" not in self.flags and self.mask_time() == "auto" and
                float(self.values.get("start-time", "0")) == 0 and self.reference() == "00:00:00")

    def named_reference(self):
        """The reference the line itself names (`--stitch-frame-time`), or nothing."""
        return self.values.get("stitch-frame-time")

    def sinks(self):
        return self.values.get("enable-sinks", "").split(",")

    def shown_first(self):
        """The channel a preview under the desktop's channels shows first, or nothing."""
        return self.values.get("ui-preview-active") if "RENDER" in self.sinks() else None

    def own_graph(self, what):
        """Whether the application makes this launch's calibration in the graph the line asks for (one that
        is not made in passes of their own: a mask of the first frame, no mask, a completion asked for), and
        whether it then keeps that graph: a launch that is not paced, begins at the recording's start and
        has its reference there."""
        completes = what == "play" and os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1"
        own = completes or (what in ("solve", "mask") and (self.mask_time() == "auto" or not self.makes_mask()))
        kept = ("render-realtime" not in self.flags and float(self.values.get("start-time", "0")) == 0 and
                self.reference() == "00:00:00")
        return own, kept

    def retires(self, what):
        """Whether the application calibrates in the graph the line asks for and then retires that graph. The
        launcher retires none: it calibrates in passes."""
        own, kept = self.own_graph(what)
        return self.application and own and not kept

    def frames_by_the_map(self, saved):
        """Whether the game's own settings frame the camera by the rink map."""
        properties = ((saved.get("pipeline") or {}).get("ds-playtracker") or {}).get("private-properties") or {}
        return str(properties.get("rink-camera-enable", 0)) in ("1", "True", "true")

    def filtering(self):
        """The control points' two filters as the launch asks for them: the baseline has both off. A choice a
        calibration generated into the game's settings is not the launch's; a faulty program takes it for
        that where the line names none."""
        if self.fault == "generated_kept" and not any(key in self.options for key in FILTERS):
            generated = (self.saved().get("hstream_ui") or {}).get("generated_control_point_filtering")
            if generated:
                return list(generated["generated"])
        return [self.options.get(key, "false") == "true" for key in FILTERS]

    def asks_as_the_layers(self):
        """The filters the application's configurator resolves for the launch, whatever a faulty start-up
        took them for."""
        return [self.options.get(key, "false") == "true" for key in FILTERS]

    def own(self, key, otherwise):
        """A setting of the calibration as the launch asks for it: by its line, else as the game's own
        settings name it, else as the layers below the game do."""
        if "stitching." + key in self.options:
            return self.options["stitching." + key]
        return (self.saved().get("stitching") or {}).get(key, otherwise)

    def count(self):
        """The solve's number of frame pairs as the launch asks for it: the baseline has four."""
        return int(self.own("calibration_frame_count", 4))

    def selection(self):
        """The method the control points are selected with, as the launch asks for it."""
        return self.own("control_point_selection", "quality-coverage")

    def matcher(self):
        """The matcher that finds the control points, as the launch asks for it."""
        return self.own("control_point_matcher", "akaze-hamming")

    def canvas(self):
        """The stitched canvas of the game's maps, as their record names it; a first solve's where it names
        none."""
        try:
            size = int(self.recorded("canvas-width") or 0), int(self.recorded("canvas-height") or 0)
        except ValueError:
            size = (0, 0)
        return size if min(size) > 0 else (2048 - CANVASES[0][0], CANVASES[0][1])

    def says_its_canvas(self, what):
        """How often the launch says the stitcher's line of its canvas's size. The application's graph says it
        once where it made the alignment and twice where its stitcher began with the game's maps. The launcher
        says it in each of its passes and on its graph of the panorama, and not where its own Program runner
        plays a game that needed nothing made."""
        if self.application:
            return 1 if what == "solve" else 2
        return 3 if what != "play" or "stitching-calibration-only" in self.flags else 0

    def shown_size(self, channel):
        """The size a channel says its first picture at: the picture it shows (Program's, the launch's canvas,
        a camera's) fitted to the budget of one preview; Program's own size by the launcher, whose own runner
        shows Program's picture as its output has it. A faulty program says the cameras' size, as a channel
        that went by a play tracker's caps behind a stitcher that sized its canvas late would."""
        if self.fault == "picture_unfitted":
            return CAMERA
        if channel == "program":
            return fitted(PROGRAM) if self.application else PROGRAM
        return fitted(CAMERA if channel.startswith("source") else self.canvas())

    def budget_said(self):
        """The application says the budget of one preview where it builds a preview under the desktop's
        channels; the launcher says none. A faulty application says none either."""
        if self.application and self.shown_first() and self.fault != "budget_unsaid":
            say("HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=%d routes=%d" % (
                BUDGET, self.values.get("ui-preview-windows", "").count(":")))

    def recorded(self, name):
        """A line of the record of the game's maps, or nothing."""
        record = self.state / "stitching_canvas_provenance"
        for line in record.read_text().splitlines() if record.exists() else []:
            if line.startswith(name + "="):
                return line.partition("=")[2]
        return None

    def method_made_with(self, calibration):
        """The method the saved calibration was made with: the claim's where the saved state has one, else
        the maps' record's, else nothing."""
        claimed = (calibration.get("backend_generation") or {}).get("control_point_selection")
        return claimed if claimed is not None else self.recorded("control-point-selection")

    def made_with(self, calibration):
        """The filters the saved calibration was made with, and whether its claim says so: the claim's where
        the saved state has one, else the maps' record's, else nothing."""
        claimed = (calibration.get("backend_generation") or {}).get("control_point_filtering")
        if claimed is not None:
            return list(claimed), True
        record = self.state / "stitching_canvas_provenance"
        if record.exists():
            for line in record.read_text().splitlines():
                if line.startswith("control-point-filtering="):
                    return [word == "1" for word in line.partition("=")[2].split(",")], False
        return None, False

    def expected_owner(self):
        return (self.values.get("clean-expected-invalidation-id") or
                os.environ.get("HSTREAM_CALIBRATION_INVALIDATION_ID"))

    # The game.
    def saved(self):
        return yaml.safe_load(self.config.read_text()) if self.config.exists() else {}

    def write(self, saved):
        self.state.mkdir(parents=True, exist_ok=True)
        self.config.write_text(yaml.safe_dump(saved, sort_keys=False))

    def take(self):
        self.state.mkdir(parents=True, exist_ok=True)
        self.claim.write_text(yaml.safe_dump(dict(owner=str(uuid.uuid4()), revision=1, cancel_requested=False)))

    def give_back(self):
        if self.fault != "claim_left" and self.claim.exists():
            self.claim.unlink()

    def wait(self):
        """Between two records: the owner's stop and the interrupt are looked for, as a calibration looks."""
        time.sleep(self.pace)
        if self.interrupted:
            # The signal's status for the launcher, the application's own for the application: its 1 where
            # the calibration is made in passes of its own, and where it is made in the graph the launch asks
            # for, the status of a run that was stopped, with the application's word for a stage that ended
            # without an error.
            status = self.answers["interrupted"]
            if self.in_its_own_graph and "interrupted_own" in self.answers:
                status = self.answers["interrupted_own"]
                if self.application:
                    self.stopped_well = True
            if self.fault == "stop_other":
                status = 1 if status != 1 else 128 + signal.SIGINT
            raise Stopped(0 if self.fault == "stop_status" else status)
        if self.claim.exists() and yaml.safe_load(self.claim.read_text()).get("cancel_requested"):
            raise Stopped(1)

    def record(self, stage, status, message):
        say("HSTREAM_CALIBRATION stage=%s status=%s message=%s" % (stage, status, message))
        self.wait()

    # What a launch makes.
    def solve(self, saved, owner):
        stages = [stage for stage in SOLVE if not (self.fault == "missing_stage" and stage == "projection")]
        # A solve that starts from the control points says neither that it takes its frames nor that it reads
        # the cameras' orientation.
        if os.environ.get("HSTREAM_CALIBRATION_START_STAGE") == "features" and self.fault != "candidate_from_input":
            stages = stages[2:]
        for stage in stages:
            if stage == "features":
                # The stitcher says each calibration pair it takes, in its own line: as many as the launch
                # asks for. A faulty program takes one.
                pairs = 1 if self.fault == "one_pair_taken" else self.count()
                for pair in range(1, pairs + 1):
                    say("hmstitcher: captured stitching calibration frame pair %d/%d" % (pair, pairs))
            self.record(stage, "started", "working")
            if stage == "optimizer":
                self.record(stage, "started", "working again")
            self.record(stage, "complete", "done")
            if self.fault == "stage_twice" and stage == "features":
                self.record(stage, "complete", "done again")
        # What the maps are made with: the launch's own choices and width. A faulty program makes a
        # calibration again with what the saved one was made with, or passes over the line's method.
        width, matcher = str(self.own("max_output_width", "0")), self.matcher()
        filters, method = "%d,%d" % tuple(self.filtering()), self.selection()
        if self.fault == "choice_again_kept" and self.had_maps:
            matcher, filters, method = (self.recorded("control-point-" + name)
                                        for name in ("matcher", "filtering", "selection"))
        if self.fault == "width_kept" and self.had_maps:
            width = self.recorded("max-output-width")
        if self.fault == "method_ignored":
            method = "quality-coverage"
        if self.fault == "matcher_ignored":
            matcher = "akaze-hamming"
        # A game whose settings name an edited match set is solved from it: no control point is looked for,
        # and the maps' record names the set. A faulty program matches by itself.
        manual = (saved.get("stitching") or {}).get("manual_control_points")
        if self.fault == "manual_ignored":
            manual = None
        # The stitcher says that it solves from the set. A faulty program does not say it, or says it of a
        # solve that has no set.
        if (manual and self.fault != "manual_unsaid") or (not manual and self.fault == "set_said_unasked"):
            say("hmstitcher: reusing %d retained frame pairs with manual matches; automatic matching is bypassed"
                % self.count())
        kept = self.fault == "maps_kept" and self.had_maps
        for name in ALIGNMENT:
            if self.fault == "seam_missing" and name == "seam_file.png" and self.had_maps:
                continue
            if kept and name in MAPS:
                continue
            (self.state / name).write_text("%s of %s\n" % (name, owner))
        # The canvas: as wide as the width the maps are made at allows, less what the crop takes, and of odd
        # sides where the solve's frame is not the recording's first, as the canvases of two frames differ.
        # A solve at no width is as wide as one at 2048.
        cap = int(width) if str(width).isdigit() and int(width) > max(taken for taken, _ in CANVASES) else 2048
        taken, height = CANVASES[0 if float(self.values.get("start-time", "0")) == 0 else 1]
        (self.state / "stitching_canvas_provenance").write_text(
            "version=2\nmax-output-width=%s\ncanvas-width=%d\ncanvas-height=%d\ncontrol-point-matcher=%s\n"
            "control-point-filtering=%s\ncontrol-point-selection=%s\n"
            "calibration-frame-diagnostics=representative=0;pooled=1;accepted=%s\n%s" % (
                width, cap - taken, height, matcher, filters, method,
                ",".join(["192"] * (1 if self.fault == "one_pair" else self.count())),
                "manual-control-points=%s\n" % manual if manual else ""))
        # The frames a desktop inspects, kept under the calibration's owner where its variable asks for them.
        if (os.environ.get("HSTREAM_STITCH_CALIBRATION_INSPECTION") == "1" and owner is not None and
                self.fault != "no_inspection"):
            kept_frames = self.state / "calibration-frame-inspection" / owner
            kept_frames.mkdir(parents=True, exist_ok=True)
            (kept_frames / "frames.yaml").write_text("frames: %d\n" % self.count())
            # And the snapshot of the solve's matches: the set the solve was made from, an edited one where
            # the game names one, else a set of the solve's own.
            snapshot = manual or hashlib.sha256(("matches of " + owner).encode()).hexdigest()
            if not manual:
                sets = self.state / "calibration-matches" / "sets"
                sets.mkdir(parents=True, exist_ok=True)
                (sets / snapshot).write_text(yaml.safe_dump(dict(manual=False, pairs=self.count())))
            if self.fault != "no_snapshot":
                saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})["match_snapshot"] = snapshot
        if not kept:
            (self.state / "stitching_generation_id").write_text(uuid.uuid4().hex)
        saved.setdefault("game", {})["videos"] = dict(left=["left.mp4"], right=["right.mp4"])
        saved["game"].setdefault("stitching", {})["frame_offsets"] = dict(left=1.25, right=0)
        # The launch's filters, where they are not what the game's own settings read by themselves (both
        # on), are written into the game's settings as generated ones.
        if self.filtering() != [True, True]:
            saved.setdefault("stitching", {})["control_point_filtering"] = list(self.filtering())
            saved.setdefault("hstream_ui", {})["generated_control_point_filtering"] = dict(
                generated=list(self.filtering()))
        if owner is None:
            # A solve without an owner saves no state, and its reference is the one the layers below give.
            return
        calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
        calibration["invalidation_id"] = owner
        calibration["frame_count"] = self.count()
        calibration["backend_generation"] = dict(stitch_frame_time=self.solved_reference(),
                                                 control_point_filtering=self.filtering(),
                                                 control_point_selection=self.selection())
        saved.setdefault("stitching", {})["stitch_frame_time"] = self.solved_reference()

    def mask(self, saved):
        if self.fault == "mask_solves":
            self.record("canvas", "started", "working")
            self.record("canvas", "complete", "done")
        self.record("rink-mask", "started", "working")
        self.record("rink-mask", "complete", "done")
        if self.fault == "mask_twice":
            self.record("rink-mask", "complete", "done again")
        (self.state / MASK).write_text("a mask of %s\n" % self.mask_time())
        if self.fault == "mask_replaces_maps":
            (self.state / MAPS[0]).write_text("%s of a mask\n" % MAPS[0])
        selection = "-00:00:01" if self.fault == "retime_ignored" else self.mask_time()
        saved.setdefault("rink", {})["mask_frame"] = dict(selection=selection, sources=["left", "right"])
        # The stitched output the mask is of: the alignment's, by its identity.
        saved["rink"]["stitched_output_generation"] = "the output of " + (
            self.state / "stitching_generation_id").read_text()

    def stale(self):
        """The project file is newer than the identity of the maps made from it."""
        project, identity = self.state / "hm_project.pto", self.state / "stitching_generation_id"
        return project.exists() and identity.exists() and project.stat().st_mtime_ns > identity.stat().st_mtime_ns

    def plan(self, saved):
        """What the launch makes: (`solve`, owner), (`mask`, owner), (`play`, owner) or (`refuse`, (status,
        words)). An owner of None is a calibration without a saved state: the application's, for a game that
        has none and a line that names none."""
        calibration = saved.get("hstream_ui", {}).get("stitching_calibration") or {}
        owner, expected = calibration.get("invalidation_id"), self.expected_owner()
        status = calibration.get("status")
        present = all((self.state / name).exists() for name in ALIGNMENT)
        frame = saved.get("rink", {}).get("mask_frame", {})
        current = (self.state / MASK).exists() and frame.get("selection") == self.mask_time()
        pending_mask = status == "pending" and calibration.get("stale_from") == "rink-mask"
        stale = self.answers["stale"]
        if self.fault == "stale_other":
            stale = ["calibrates"] if stale[0] == "refuses" else [
                "refuses", 1, "Program requires compatible saved stitching artifacts"]
        # Which of the two a game marked as pending from the mask's stage is read by: its saved state (the
        # launcher: the mask is made) or its files (the application: a mask that is there is played).
        by_state = (self.answers["mask_only"] == "masks") != (self.fault == "mask_other")
        if self.answers["state"] == "always":
            # The launcher: every calibration has an owner and a saved state, and the state decides.
            if status and expected and expected != owner and self.fault != "wrong_owner_plays":
                return "refuse", (1, "hstream-cli: ABORTED: Stitching invalidation was superseded")
            made, _ = self.made_with(calibration)
            if self.fault == "choice_other" and present and made is not None and made != self.filtering():
                # The launcher reads no filter for a playback; a faulty one calibrates again for it.
                return "solve", str(uuid.uuid4())
            has = (calibration.get("backend_generation") or {}).get("stitch_frame_time", "00:00:00")
            edits = (status == "complete" and present and "force-reconfigure" not in self.flags and
                     self.named_reference() not in (None, has))
            # Saved maps of another canvas width than the launch asks for: the launcher calibrates again for
            # the canvas, and takes the line's reference there. A faulty one refuses the reference all the same.
            wide = (present and self.fault != "wide_refused" and
                    self.recorded("max-output-width") not in (None, str(self.own("max_output_width", "0"))))
            if edits and not wide and self.fault != "reference_edit_other":
                # The launcher plays a complete calibration at its own reference and at no other.
                return "refuse", (1, "hstream-cli: FAILED_PRECONDITION: AMD playback requires --stitch-frame-time "
                                     "to match the saved calibration reference")
            if not status:
                what, owner = "solve", str(uuid.uuid4())
            elif edits:
                what, owner = "solve", str(uuid.uuid4())
            elif "force-reconfigure" in self.flags:
                what, owner = "solve", owner if self.fault == "forced_keeps" else str(uuid.uuid4())
            elif status == "pending" and pending_mask and present:
                if not by_state and current:
                    what = "play"
                else:
                    what, owner = "mask", str(uuid.uuid4()) if self.fault == "owner_replaced" else owner
            elif status == "pending":
                kept = self.answers["pending_owner"] == "kept" and self.fault != "pending_owner_replaced"
                what, owner = "solve", owner if kept else str(uuid.uuid4())
            elif not present:
                if self.fault == "maps_gone_refused" and not any((self.state / name).exists() for name in MAPS):
                    return "refuse", (78, "hstream-cli: FAILED_PRECONDITION: no mapping file is left")
                what, owner = "solve", str(uuid.uuid4())
            elif self.stale():
                if stale[0] == "refuses":
                    return "refuse", (stale[1], "hstream-cli: FAILED_PRECONDITION: " + stale[2])
                what, owner = "solve", str(uuid.uuid4())
            elif self.makes_mask() and (calibration.get("rink_mask_status") != "complete" or
                                        frame.get("selection") != self.mask_time()):
                what = "mask"
            else:
                what = "play"
        else:
            # The application: its start-up refuses an owner the line names that is not the saved one's
            # before the game is claimed; then the game's files decide, and its saved state where it has one.
            if expected and expected != owner and self.fault != "wrong_owner_plays":
                return "refuse", (78, "The AMD application does not yet support a calibration another owner "
                                      "holds: the line names the owner %s and the saved calibration of %s has %s "
                                      "(Stitching invalidation was superseded) (hm::application::StartUp)" % (
                                          expected, self.game.name, owner or "none"))
            # A reference by the line that is another time than the game's: the calibration is made again
            # under a new owner; one at or past the recording's end has no pair and is refused first.
            has = (calibration.get("backend_generation") or {}).get("stitch_frame_time") or (
                saved.get("stitching") or {}).get("stitch_frame_time", "00:00:00")
            edits = (self.named_reference() not in (None, has) and present and
                     "force-reconfigure" not in self.flags)
            # Another canvas width than the saved maps' on a line of another reference, asked before the
            # choices: the configurator would publish a request to frame the saved alignment again beside the
            # pending calibration. A faulty program goes on, and ends at its count of preparation passes.
            if edits and self.recorded("max-output-width") not in (None, str(self.own("max_output_width", "0"))):
                if self.fault == "width_again_opens":
                    return "refuse", (10, "ABORTED: Rink mask preparation did not produce a reusable mask")
                return "refuse", (78, "The AMD application does not yet support calibrating: the AMD launcher "
                                      "would calibrate %s before it plays Program (the saved maps are of another "
                                      "canvas width) (hm::application::StartUp)" % self.game.name)
            # No solve is opened that a changed choice asks for on a line that is not forced: a matcher, a
            # filter or a method that is not the saved calibration's own is refused before the game is
            # taken, in the configurator's words where the saved state has a claim, and by name where the
            # game has none or the line's reference is another time. A forced line makes the calibration
            # again with its own choices; a faulty program refuses that too.
            again = "force-reconfigure" in self.flags and self.fault != "choice_again_refused"
            made, claimed = self.made_with(calibration)
            method = self.method_made_with(calibration)
            if (self.fault == "generated_kept" and made is not None and made == self.filtering() and
                    made != self.asks_as_the_layers()):
                # As before the generated choice was taken back: the launch is opened as a playback, the
                # configurator resolves the layers' filters, makes the alignment again with nothing removed,
                # and that alignment's rink mask cannot be published.
                return "stuck", None
            other_filter = made is not None and made != self.filtering()
            other_method = method is not None and method != self.selection()
            other_matcher = self.recorded("control-point-matcher") not in (None, self.matcher())
            if (other_filter or other_method or other_matcher) and not again and self.fault != "choice_other":
                words = ("calibrating again at another reference with another choice than the saved calibration's"
                         if edits else
                         "a launch the application's configurator refuses: Stitching backend choices were "
                         "superseded for this calibration generation" if claimed else
                         "calibrating again for another choice of the calibration")
                if edits and self.fault == "reference_choice_opens":
                    # As a launch that went on: it solves, frames the alignment again and ends without a mask.
                    return "refuse", (10, "ABORTED: Rink mask preparation did not produce a reusable mask")
                if self.fault == "choice_writes":
                    saved.setdefault("stitching", {})["control_point_filtering"] = dict(
                        zip(("epipolar_ransac", "homography_consistency"), self.filtering()))
                    self.write(saved)
                which, asked, had = (
                    ("matcher", self.matcher(), self.recorded("control-point-matcher")) if other_matcher else
                    ("control points' filtering", self.filtering(), made) if other_filter else
                    ("control points' selection", self.selection(), method))
                return "refuse", (78, "The AMD application does not yet support %s: the launch asks for the %s %s "
                                      "and the saved calibration of %s has %s (hm::application::StartUp)" % (
                                          words, which, asked, self.game.name, had))
            if edits:
                hours, minutes, seconds = (float(part) for part in self.named_reference().split(":"))
                if hours * 3600 + minutes * 60 + seconds >= LENGTH:
                    if self.fault == "past_end_drops":
                        # As before the place was asked: the game is published as pending with that
                        # reference and what its calibration had is removed, before the launch is refused.
                        calibration.update(status="pending", stale_from="input", invalidation_id=str(uuid.uuid4()))
                        saved.setdefault("hstream_ui", {})["stitching_calibration"] = calibration
                        saved.setdefault("stitching", {})["stitch_frame_time"] = self.named_reference()
                        self.write(saved)
                        for name in ALIGNMENT + [MASK]:
                            (self.state / name).unlink(missing_ok=True)
                    return "refuse", (78, "The AMD application does not yet support a calibration whose "
                                          "reference frame is outside the recording: First calibration frame "
                                          "is outside the synchronized recording (--stitch-frame-time %s) "
                                          "(hm::application::StartUp)" % self.named_reference())
                if self.fault == "reference_edit_other":
                    return "refuse", (1, "hstream-cli: FAILED_PRECONDITION: AMD playback requires "
                                         "--stitch-frame-time to match the saved calibration reference")
                # The count the configurator saves for the pending calibration is the saved game's, four
                # where it saves none: a launch that asks for another is refused before the game is taken.
                saves = calibration.get("frame_count", 4)
                if saves != self.count() and self.fault != "count_ignored":
                    if self.fault == "count_published":
                        # As before the count was asked: the game is published as pending with the count the
                        # configurator saves, and the launch is then refused for the two counts.
                        calibration.update(status="pending", stale_from="input", invalidation_id=str(uuid.uuid4()),
                                           frame_count=saves)
                        saved.setdefault("hstream_ui", {})["stitching_calibration"] = calibration
                        saved.setdefault("stitching", {})["stitch_frame_time"] = self.named_reference()
                        self.write(saved)
                        return "refuse", (3, "hstream-cli: INVALID_ARGUMENT: hstream_ui.stitching_calibration."
                                             "frame_count conflicts with stitching.calibration_frame_count")
                    return "refuse", (78, "The AMD application does not yet support a calibration's frame count "
                                          "that a reference by the line would save as another: the application's "
                                          "configurator saves a pending calibration of %d frame pairs for %s and "
                                          "the launch asks for %d (hm::application::StartUp)" % (
                                              saves, self.game.name, self.count()))
                return "solve", str(uuid.uuid4())
            # A solve under no owner cannot replace the output the game has saved: where no mapping file is
            # left the configurator drops nothing, and the new alignment's rink mask could not be published.
            if (owner is None and not present and "force-reconfigure" not in self.flags and
                    (saved.get("rink") or {}).get("stitched_output_generation") and
                    not any((self.state / name).exists() for name in MAPS)):
                if self.fault == "maps_gone_opens":
                    return "stuck", None
                return "refuse", (78, "The AMD application does not yet support calibrating a game whose saved "
                                      "output the solve could not replace: %s has none of its mapping files left "
                                      "(hm::application::StartUp)" % self.game.name)
            if self.fault == "forced_owns" and "force-reconfigure" in self.flags:
                owner = str(uuid.uuid4())
            if self.fault == "state_written" and owner is None:
                owner = str(uuid.uuid4())
            if owner is None and self.solved_reference() != "00:00:00":
                # A reference that is not the layers' own is published under a new owner.
                owner = str(uuid.uuid4())
            if "force-reconfigure" in self.flags or not present:
                what = "solve"
            elif status == "pending" and not pending_mask:
                what = "solve"
            elif self.stale():
                if stale[0] == "refuses":
                    return "refuse", (stale[1], "hstream-cli: FAILED_PRECONDITION: " + stale[2])
                what = "solve"
            elif self.makes_mask() and (not current or (by_state and pending_mask)):
                what = "mask"
            else:
                what = "play"
            if what == "solve" and status == "pending" and self.fault == "pending_owner_replaced":
                owner = str(uuid.uuid4())
        # A calibration in the graph that goes on playing is played; the fault refuses it.
        if what != "play" and self.kept_graph() and self.fault == "kept_refused":
            return "refuse", (78, "The AMD application does not yet support calibrating in the graph that goes "
                                  "on playing (%s would be calibrated in the launch's own graph) "
                                  "(hm::application::StartUp)" % self.game.name)
        return what, owner

    def archive(self, name, pictures, sink=None, kind=None, size=None):
        """An archive of the launch, in the output directory of its game, and, for an archive of a sink of the
        line, the two records a program says of it: the output's, which names the sink's kind, and the
        archive's, which names the size it is encoded at."""
        output = Path(os.environ["HM_OUTPUT_WORK_DIR"]) / self.game.name
        output.mkdir(parents=True, exist_ok=True)
        (output / name).write_text("%d pictures\n" % pictures)
        if sink is not None:
            say("HSTREAM_OUTPUT type=archive sink=%d kind=%s existed=0 size=-1 mtime-ms=-1 codec=hevc path=%s" % (
                sink, kind, output / name))
            say("HSTREAM_AMD_ARCHIVE sink=%d width=%d height=%d bitrate-kbps=29506" % ((sink,) + tuple(size)))

    def commanded(self):
        """Whether the launch is sent commands: its input is a pipe, as the cases' runner that sends them
        opens it."""
        return stat.S_ISFIFO(os.fstat(0).st_mode)

    def keeps_for_the_layout(self, generation):
        """What a pause of the process keeps for the scoreboard layout's editor, where the launch is given the
        directory and the game has the board's corners: a description, and the picture inside the corners. A
        faulty program keeps a description that says why there is no picture, and none; a picture of another
        size than its description says; another source's; or nothing."""
        directory = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
        corners = ((self.saved().get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")
        if not directory or not corners or self.fault == "layout_keeps_nothing":
            return
        described = dict(version=1, generation=str(generation))
        if self.fault == "layout_no_picture":
            described["error"] = "Waiting for a current scoreboard frame."
        else:
            width, height = 200, 100
            described.update(width=width, height=height, time_ns="0", flip_horizontal=False, flip_vertical=False,
                             source="program" if self.fault == "layout_other_source" else "stitched")
            if self.fault == "layout_other_size":
                width += 2
            # A picture as far as a case reads one: its signature, and a first chunk that names its size.
            header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
            chunk = b"IHDR" + header
            (Path(directory) / "frame.png").write_bytes(
                b"\x89PNG\r\n\x1a\n" + struct.pack(">I", len(header)) + chunk + struct.pack(">I", zlib.crc32(chunk)))
        (Path(directory) / "frame.json").write_text(json.dumps(described))

    def play_commanded(self, first):
        """A run that is sent commands: its pairs from the pair `first` on, at a pace, to the line's limit,
        and each command taken when its line has ended. Returns the pairs it said. A faulty program refuses
        the seek, takes it without a new run of pairs, lands it three pairs on, or does not say the first
        picture again; says a pair inside the process's pause; a faulty application refuses the key as the
        launcher does, and a faulty launcher says nothing of it."""
        limit = math.ceil(float(self.values.get("time-limit", "0.25")) * 10**9 / PERIOD)
        sequence, at, total, held = 0, first, 0, b""
        paused = waiting = leaks = False
        waits = self.application and self.fault != "key_refused"
        while total < limit:
            readable, _, _ = select.select([0], [], [], 0.01 if paused or waiting else 0)
            if readable:
                read = os.read(0, 4096)
                if not read:
                    break
                held += read
            while b"\n" in held:
                line, _, held = held.partition(b"\n")
                words = line.decode().split()
                if not words:
                    continue
                if words[0] == "q":
                    return total
                if words[0] == "@seek" and self.fault == "seek_refused":
                    say("HSTREAM_SEEK status=failed generation=%s reason=not-admitted" % words[2])
                elif words[0] == "@seek":
                    place = int(words[1])
                    say("HSTREAM_SEEK status=ok generation=%s position_ns=%d" % (words[2], place))
                    if self.fault != "seek_no_timeline":
                        # The first pair at or after the place begins a run of pairs of its own.
                        sequence, at = 0, -(-place // PERIOD) + (3 if self.fault == "seek_elsewhere" else 0)
                    if self.fault != "seek_unshown":
                        # The preview's side says its budget again where a seek's source is made.
                        self.budget_said()
                        self.first_picture()
                elif words[0] == "@process-pause":
                    paused, leaks = True, self.fault == "pause_says_pairs"
                    # A faulty program says that its pipeline did not come to wait.
                    if self.fault == "pause_fails":
                        say("runtime process pause failed: paced pipeline did not quiesce")
                    self.keeps_for_the_layout(words[1])
                    say("HSTREAM_PROCESS_PAUSE status=prepared generation=%s" % words[1])
                elif words[0] == "@process-resume":
                    paused = False
                    # A resume is acknowledged once; a faulty program says it twice.
                    for _ in range(2 if self.fault == "resume_twice" else 1):
                        say("HSTREAM_PROCESS_PAUSE status=resumed generation=%s" % words[1])
                elif words[0] in ("p", "r") and waits:
                    waiting = words[0] == "p"
                elif words[0] in ("p", "r") and self.fault != "key_unsaid":
                    say("runtime command failed: unsupported or malformed AMD Program command")
            if (paused and not leaks) or waiting:
                continue
            leaks = False
            say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, at * PERIOD))
            sequence, at, total = sequence + 1, at + 1, total + 1
            time.sleep(0.002)
        return total

    def first_picture(self):
        # A faulty program's channel of Stitched's or of a camera's on Program's line fails at its first
        # picture, in the words of an output that is given a picture of another size than its caps, and the
        # run goes on without it.
        channel = self.shown_first()
        if self.fault == "channel_fails" and channel != "program" and "stitching-calibration-only" not in self.flags:
            say("HSTREAM_PREVIEW channel=%s status=failed generation=2 message=Program surface disagrees with "
                "its negotiated caps" % channel)
            return
        say("HSTREAM_PREVIEW channel=%s status=ready generation=1 message=First GPU frame presented "
            "resolution=%dx%d" % ((channel,) + self.shown_size(channel)))

    def restart(self, saved, before):
        """The playback's restart: the detector's file is opened, which a case can hold, and the game is read
        again: a camera or a mask that changed since the calibration ends the launch."""
        detector = self.options.get("pipeline.primary-gie.config-file")
        if detector and os.path.isabs(detector):
            with open(detector, "rb") as held:
                held.read(1)
        now = self.saved()
        offsets = lambda document: document.get("game", {}).get("stitching", {}).get("frame_offsets")
        frame = lambda document: document.get("rink", {}).get("mask_frame", {}).get("selection")
        mask = self.state / MASK
        if self.fault == "edit_unseen":
            return None
        if offsets(now) != offsets(saved):
            return "Camera sources changed during calibration"
        if frame(now) != frame(saved) or (mask.exists() and mask.read_bytes() != before):
            return "Rink mask changed before playback could restart"
        return None

    def leave_a_claims_files(self):
        """What a claim of the game leaves in its state once it is given back."""
        self.state.mkdir(parents=True, exist_ok=True)
        for name in (".game-operation.lock", ".hstream-config.lock", ".hstream-rink-journal-v1",
                     ".hstream-rink.lock"):
            (self.state / name).touch()

    def refused_for_its_outputs(self, saved, what):
        """What both programs refuse of a launch that calibrates, by what else the launch asks for: a
        recording's replay on Program's line, each in its own words; and, the application alone, a camera
        framed by the rink map on a launch that makes the alignment. Nothing where the launch goes on."""
        program = "stitching-calibration-only" not in self.flags
        replays = self.options.get("telemetry.reuse.mode", "off") != "off"
        if program and replays and what in ("solve", "mask") and self.fault != "replay_opens":
            mine = self.application != (self.fault == "replay_other")
            if mine:
                # The application refuses before it claims the game, and leaves nothing.
                if self.fault == "replay_claims":
                    self.leave_a_claims_files()
                return 78, ("The AMD application does not yet support a launch the application refuses once the "
                            "game is claimed: Historical telemetry requires completed, unchanged stitching "
                            "calibration (%s would be calibrated first) (hm::application::StartUp)" % self.game.name)
            # The launcher says so once it holds the game: what its claim makes in the state stays.
            self.leave_a_claims_files()
            return 1, ("hstream-cli: INVALID_ARGUMENT: Historical telemetry requires its original completed "
                       "calibration")
        if (self.application and program and what == "solve" and self.frames_by_the_map(saved) and
                self.fault != "framed_opens"):
            return 78, ("The AMD application does not yet support a camera framed by the rink map on a launch "
                        "that makes its alignment: the reviewed rink map of %s is of the alignment the launch "
                        "replaces (hm::application::StartUp)" % self.game.name)
        # An archive, a preview or the monitor on a graph the application keeps is played, whatever is made in
        # that graph, and the launcher plays the line in passes. A faulty program refuses such a line, as the
        # application did before unit 30m.
        own, kept = self.own_graph(what)
        outputs = any(sink == "RENDER" or sink.startswith("ENCODE_") for sink in self.sinks())
        if own and kept and outputs and self.fault == "kept_outputs_refused":
            return 78, ("The AMD application does not yet support an archive, a preview or the stitched monitor "
                        "on a graph that calibrates and goes on playing: %s would be calibrated in the launch's "
                        "own graph (hm::application::StartUp)" % self.game.name)
        return None

    def run(self):
        saved = self.saved()
        place = os.environ.get("HSTREAM_CONFIGURATOR_GUARD_OUTPUT")
        if place:
            # As the program built to capture: the configurator's document of the launch and its status, and
            # nothing played. The word that switches the render sink on changes nothing of a pipeline whose
            # render sink the line's sinks name; a faulty program's document holds the word.
            words = sorted(self.flags - (set() if self.fault == "show_changes_pipeline" else {"show"}))
            Path(place, "stage-0-0.yaml").write_text(yaml.safe_dump(
                dict(sinks=self.values.get("enable-sinks"), words=words, options=self.options)))
            Path(place, "stage-0.status").write_text("OK\n")
            return 0
        what, owner = self.plan(saved)
        # The stitched panorama under a window, with the word that switches the render sink on: the
        # desktop's preview of a calibration. It plays what the game has; a faulty program refuses the
        # word, or makes the calibration again.
        shows = "show" in self.flags and "RENDER" in self.values.get("enable-sinks", "").split(",")
        # A game whose settings name manual control points: the set has to be the game's, and an edited one.
        # The application asks before it takes the game, in the stitcher's words; the launcher's stitcher
        # ends the launch. A faulty application refuses every such game, as before a solve from one was shown.
        named = (saved.get("stitching") or {}).get("manual_control_points")
        if named and what == "solve":
            held = self.state / "calibration-matches" / "sets" / str(named)
            edited_set = held.exists() and (yaml.safe_load(held.read_text()) or {}).get("manual")
            if not edited_set or (self.application and self.fault == "manual_refused"):
                words = ("The AMD application does not yet support a solve from manual control points that the "
                         "stitcher refuses where it starts: %s (hm::application::StartUp)" % self.game.name)
                what, owner = "refuse", ((78, words) if self.application else
                                         (1, "hstream-cli: NOT_FOUND: Calibration match set is unavailable"))
        if shows and self.application and self.fault == "show_refused" and what != "refuse":
            what, owner = "refuse", (78, "The AMD application does not yet support a launch whose line says "
                                         "--show (hm::application::StartUp)")
        # The dialog names its blend on every line it makes: a faulty application refuses the mode, or the
        # alpha blend's width, on a line that calibrates.
        for fault, key in (("blend_refused", "stitching.blend_mode"),
                           ("feather_refused", "stitching.blend_feather_fraction")):
            if self.application and self.fault == fault and key in self.options and what == "solve":
                what, owner = "refuse", (78, "The AMD application does not yet support calibrating: the launch's "
                                             "options or overlay name %s (hm::application::StartUp)" % key)
        if shows and self.fault == "preview_solves" and what == "play":
            what = "solve"
        # The stitched stage on a game whose calibration is complete and whose mask was left out: the
        # launcher takes the calibration's way in, makes nothing, says the calibration complete and its
        # playback restarted, and writes the game's settings; the application plays. A faulty program does
        # what the other one does.
        left_out = ((saved.get("hstream_ui") or {}).get("stitching_calibration") or {}).get("rink_mask_status") in (
            "omitted", "pending")
        restarts = (what == "play" and "stitching-calibration-only" in self.flags and left_out and
                    (self.answers["shown"] == "restarts") != (self.fault == "shown_other"))
        if what not in ("refuse", "stuck"):
            refusal = self.refused_for_its_outputs(saved, what)
            if refusal:
                what, owner = "refuse", refusal
        if what == "refuse":
            status, words = owner
            if self.fault == "wrong_owner_writes" and "superseded" in words:
                saved["hstream_ui"]["stitching_calibration"]["status"] = "complete"
                self.write(saved)
            say(words)
            return status
        if self.fault == "miopen_error":
            say("MIOpen Error: unable to open database file")
        self.take()
        if self.fault == "claim_gone":
            # A calibration that says its records with the game given back already.
            self.claim.unlink()
        self.in_its_own_graph = what in ("solve", "mask") and self.own_graph(what)[0]
        try:
            # A channel says its first picture behind the launch's calibration. A faulty program's says one
            # before it, as an output that opened at its graph's build would.
            if self.fault == "shows_early" and what != "play" and self.shown_first():
                self.first_picture()
            # A graph the application keeps is built before its calibration, and its Rink layer asks for no
            # mask there. A faulty application's asks the game at the build, where the mask is the one the
            # launch is about to make again, or none: each channel of Program's line says that it cannot be
            # read.
            if (self.fault == "layer_early" and self.application and what in ("solve", "mask") and
                    self.makes_mask() and all(self.own_graph(what)) and self.shown_first() and
                    "rink" in os.environ.get("HSTREAM_UI_PREVIEW_OVERLAYS", "").split(",")):
                for channel in ("program", "stitched"):
                    say("HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=%s status=validation-failed "
                        "message=FAILED_PRECONDITION: Field mask was generated with a different rink mask "
                        "frame time" % (channel, self.state / MASK))
            if what == "stuck":
                # The alignment is made again with nothing removed; its rink mask is not published.
                self.solve(saved, None)
                self.record("rink-mask", "started", "working")
                say("HSTREAM_CALIBRATION stage=calibration status=failed message=Pipeline failed during "
                    "stitching calibration")
                return 13
            if self.application and self.fault == "pass_says_pairs":
                say("HSTREAM_AMD_FRAME sequence=0 time-ns=0")
            if what == "solve":
                self.solve(saved, owner)
            if what in ("solve", "mask") and (self.makes_mask() or what == "mask"):
                self.mask(saved)
            if what != "play" or os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1" or restarts:
                if restarts:
                    self.write(saved)
                if what != "play":
                    if owner is not None:
                        calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
                        calibration["status"] = "complete"
                        # A solve that makes no mask: the launcher says so, the application leaves the
                        # mask's status as the game had it.
                        if self.makes_mask():
                            calibration["rink_mask_status"] = "complete"
                        elif self.answers["unmasked"] == "omitted" or "rink_mask_status" not in calibration:
                            calibration["rink_mask_status"] = "omitted"
                        calibration["invalidation_id"] = owner
                        for key in ("stale_from", "artifacts_invalidated"):
                            calibration.pop(key, None)
                        if self.fault == "left_pending" and self.had_maps:
                            calibration["status"] = "pending"
                    self.write(saved)
                mask = self.state / MASK
                if what == "play" and not restarts:
                    # A completion asked of a calibration that is complete: the role's stages, each said with
                    # its last status alone; a faulty program says the other role's, or makes the mask again.
                    said = self.answers["completed"]
                    if self.fault == "completed_other":
                        said = {} if said else {"rink-mask": "complete"}
                    for stage, status in said.items():
                        self.record(stage, status, "found")
                    if self.fault == "completion_masks":
                        mask.write_text("a mask made again\n")
                before = mask.read_bytes() if mask.exists() else b""
                # A graph the application retires for its calibration has every output closed: it writes no
                # archive and shows no channel. A faulty one does one of the two.
                if self.retires(what):
                    if self.fault == "retired_writes":
                        self.archive("retired_output.mkv", 0)
                    if self.fault == "retired_shows" and self.shown_first():
                        self.first_picture()
                self.record("calibration", "complete", "Stitching calibration complete")
                # The launcher says that its playback starts; the application does not.
                if self.application == (self.fault == "others_restart"):
                    self.record("playback-restart", "started", "Starting playback")
                changed = self.restart(saved, before)
                if changed:
                    say("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start")
                    say("hstream-cli: ABORTED: " + changed)
                    return 1
                # The application says in its restart's own record what became of a graph it calibrated in:
                # `kept` where it goes on playing in it, `rebuild` where it made the graph again. Of passes of
                # their own it says no such record, and the launcher, which calibrates in passes, says none. A
                # faulty application says nothing of it, or that it made again a graph it keeps. (A view
                # framed again says the record where it frames: AmdViewEditStandIn.py.)
                own, stays = self.own_graph(what)
                if self.application and own and not getattr(self, "reframed", False) and self.fault != "graph_unsaid":
                    say("HSTREAM_TIMING scope=calibration step=restart ms=0.0 detail=%s" % (
                        "kept" if stays and self.fault != "graph_rebuilt" else "rebuild"))
                if self.fault == "restart_twice":
                    self.record("playback-restart", "complete", "Playback restarted")
                self.record("playback-restart", "complete", "Playback restarted")
            if self.options.get("telemetry.enabled") == "1":
                say("HSTREAM_TELEMETRY manifest=" + str(self.game.parent / "telemetry.json"))
            if self.fault == "archive_written":
                (self.game.parent / "program.mp4").write_text("an archive\n")
            # An archive on the line is written by the playback, under the name the role's program gives it:
            # a text that says how many pictures it holds, which the cases' test reads in ffprobe's place.
            sinks = self.sinks()
            # The stitcher's line of its canvas's size, which the launch's stitched outputs are of. A faulty
            # program's stitcher says another size behind it.
            canvas = self.canvas()
            for _ in range(self.says_its_canvas(what)):
                say("Stitched canvas size: %d x %d" % canvas)
            if self.fault == "canvas_resized":
                say("Stitched canvas size: %d x %d" % CAMERA)
            # A calibration with several pairs in the graph that goes on playing (one the application makes
            # in the launch's own graph and keeps: own_graph): the application's records begin with the last
            # pair its stitcher took, the launcher's, which calibrates in passes, with the first. A faulty
            # program begins as the other does.
            own, stays = self.own_graph(what)
            kept = what == "solve" and own and stays
            taken = self.count() - 1 if kept else 0
            first = taken if self.application != (self.fault in ("kept_from_first", "kept_from_last")) else 0
            # How many pairs a launch says whose graph the application keeps, whatever was made in it (an
            # alignment, a mask alone, a completion): the launcher the pairs of the line's limit; the
            # application, whose kept graph is not bounded by a count of pairs, some more. A faulty program
            # says as many as the other does. An archive holds a picture for each pair the run says.
            more = own and stays and self.application != (self.fault in ("kept_at_limit", "kept_past_limit"))
            said = PAIRS + 7 if more else PAIRS
            held = said - 1 if self.fault == "archive_short" else said
            # Each archive says its size: Program's, and the canvas's with each side rounded down to an even
            # number. A faulty program says the cameras' size of one of them, as an archive that went by the
            # caps a stitcher said before it sized its canvas would.
            if ("ENCODE_FILE" in sinks and self.fault != "archive_missing") or (
                    "RENDER" in sinks and self.fault in ("preview_archives", "monitor_archives")):
                self.archive("program_8k_output-with-audio.mkv" if self.application else "program_8k_output.mp4", held,
                             2, "program", CAMERA if self.fault == "program_unfitted" else PROGRAM)
            if "ENCODE_STITCHED_FILE" in sinks and self.fault != "stitched_missing":
                self.archive("stitched_output-with-audio.mkv" if self.application else "stitched_output.mp4", held,
                             5, "stitched",
                             CAMERA if self.fault == "stitched_unfitted" else (canvas[0] & ~1, canvas[1] & ~1))
            # A preview under the desktop's channels: the channel shown first presents its first picture, and
            # a preview launched with the Rink layer says the mask the layer loaded.
            channel = self.shown_first()
            if channel:
                self.budget_said()
                self.first_picture()
                # The Rink layer of the channel shown, on Program's line: the panorama's monitor draws none,
                # and a camera's channel has none. A faulty program says a mask for a camera's channel, or
                # says the mask of the channel it shows twice.
                layers = os.environ.get("HSTREAM_UI_PREVIEW_OVERLAYS", "").split(",")
                layer = not channel.startswith("source") or self.fault == "layer_camera"
                if ("rink" in layers and "stitching-calibration-only" not in self.flags and layer and
                        self.fault != "layer_unloaded"):
                    for _ in range(2 if self.fault == "layer_twice" else 1):
                        say("HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=%s status=loaded" % (
                            channel, self.state / MASK))
            if self.commanded():
                said = self.play_commanded(first)
            for pair in range(0 if self.commanded() else said):
                # A faulty program leaves a number out of its records' count, or says one record half a
                # period late.
                sequence = pair + 1 if self.fault == "pair_skipped" and pair >= 3 else pair
                late = 8341666 if self.fault == "period_off" and pair == 5 else 0
                say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, (first + pair) * PERIOD + late))
            # The application's preview says what each channel drew into no window. The launcher's own Program
            # runner says no count and its shared graph says one, which the cases do not read: none is said here.
            if channel and self.application and os.environ.get("HSTREAM_AMD_PREVIEW_OFFSCREEN") == "1":
                say("HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%d cleared=0" % (
                    channel, 0 if self.fault in ("no_draw", "channel_fails") else min(said, PAIRS)))
            tracks = 0 if "stitching-calibration-only" in self.flags else 247
            if self.fault == "tracks_in_panorama":
                tracks = 247
            # The last record is said once; a faulty program says it twice.
            for _ in range(2 if self.fault == "last_twice" else 1):
                say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (
                    said - 1 if self.fault == "fewer_pairs" else said, tracks))
            if shows and self.fault == "preview_writes":
                saved.setdefault("stitching", {})["control_point_selection"] = "quality-coverage"
                self.write(saved)
            # The panorama's line without its mask makes none. A faulty program leaves a mask's file behind it.
            if self.fault == "mask_left" and "stitching-calibration-only" in self.flags and not self.makes_mask():
                (self.state / MASK).write_text("a mask nobody asked for\n")
            return 3 if self.fault == "status" else 0
        except Stopped as stopped:
            if self.fault == "failed_on_stop":
                say("HSTREAM_CALIBRATION stage=features status=failed message=Stopped")
            # A launch that is stopped in its calibration has opened no output. A faulty program leaves an
            # archive's file.
            if self.fault == "stopped_archive" and any(sink.startswith("ENCODE_") for sink in self.sinks()):
                self.archive("program_8k_output-with-audio.mkv" if self.application else "program_8k_output.mp4", 0)
            if self.fault != "no_cancel_word":
                say("CANCELLED: Stitching calibration cancelled")
                # The application's own last line says the status it ends with: the stop, or, where its one
                # stage ended as a run that was stopped, that the run went well.
                say("App run successful" if self.stopped_well else
                    "hstream-cli: CANCELLED: Stitching calibration cancelled")
            return stopped.status
        finally:
            self.give_back()
            if self.fault == "leaves_a_process" and os.fork() == 0:
                # A helper the launch forgot: in the launch's session, with nothing of the launch's open.
                devnull = os.open(os.devnull, os.O_RDWR)
                for descriptor in (0, 1, 2):
                    os.dup2(devnull, descriptor)
                time.sleep(20)
                os._exit(0)


def main():
    told = json.loads(os.environ["CALIBRATION_STAND_IN"])
    return Launch(sys.argv[1:], told).run()


if __name__ == "__main__":
    sys.exit(main())
