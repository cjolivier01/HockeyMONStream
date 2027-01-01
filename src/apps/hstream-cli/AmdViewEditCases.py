#!/usr/bin/env python3
"""The view edit, as cases for the AMD launcher and for the one application.

    AmdViewEditCases.py CLI SNAPSHOT [--one --launcher=LAUNCHER] [--finalizer=FINALIZER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT, LAUNCHER and the environment are the calibration's cases' own
(AmdCalibrationCases.py), with two variables more: HSTREAM_AMD_TEST_STAGED, a directory that holds the saved
requests the desktop staged, each as PLAN/_hockeymon, and HSTREAM_AMD_TEST_CONTROL, a file of the lines the
launcher's run of these cases printed. FINALIZER is the build's `hstream-finalize`, through which a case that
is a managed run starts its line (the prompts' Case.managed); such a case asks for it by name where it is not
given.

A view is the panorama's projection, its framing and its width limit. On a completed calibration whose
mapping is Hugin's, a change of the view alone is saved as a request beside the calibration
(`hstream_ui.stitching_calibration.reframe`, the state pending from the stage `canvas`), and the next launch
frames the saved alignment again: the projection, the maps, the seam and the panorama are made again with
`pano_modify`, the control points and the lenses are kept, and neither `pto_gen` nor `autooptimiser` runs
(docs/preserve-stitching-alignment-design.md).

A request is staged by the desktop's own Save and by nothing here. The games it is staged on begin from one
base: a game the AMD launcher calibrated under an owner, by its own test line less the two filters of the
control points (`--base=DIRECTORY` makes it: the calibration cases' game, calibrated, its saved state copied
to DIRECTORY/_hockeymon). The line is without the filters because a view edit has a source only where the
saved calibration's claim is what the game's own settings give: a calibration writes the filters its line
named into the game's settings only where they are not the ones a game's file reads by itself (both on), so
the test line's are not written, the layers then give the baseline's (both off), and the claim says on. The
desktop's
opt-in case (SavedViewEditE2E.h) then makes one edit through the Stitched controls of a copy of that game,
offscreen and with no play, and what Save leaves is a staged state: the view's request, and the calibration's
choices as the game's own settings, which the window writes with every Save. A case copies a staged state
into a game of its own, with its files' times, and plays it by the desktop's line: the completion a desktop
asks for, the stage, the owner by the line and in the environment, and the two numbers the desktop holds the
calibration to. Such a line names no matcher, no filter, no count and no width: a saved request is played as
it was saved. The staged plans are the classes of the saved-view edits (docs/amd-gpu.md), each one edit
of the opt-in case's plan (its `edit` map, by the keys SavedViewEditE2E.h reads) on a copy of the base, whose
maps were made under a width limit of 2048:
    width       {max_width: 1536}                                  the limit brought from 2048 to 1536
    in_process  {projection: cylindrical, max_width: 2048}         a projection the in-process renderer takes
    tools       {projection: orthographic, max_width: 2048}        one it declines: `nona` and `enblend` render
    crop        {max_width: 2048, crop: {mode: manual, trims: [10, 12, 20, 25]}}
    leveling    {max_width: 2048, pitch: -30}
and, on a base the launcher calibrated by the base's line without its width limit (`--base-whole=DIRECTORY`),
whose maps are of the whole canvas:
    whole       {projection: cylindrical}                          a projection and no width
A staged directory holds each as PLAN/_hockeymon, with `base` beside them.

The canvas width by an option is the one setting of a view a calibrating line may name, and it needs no
desktop. What the application's configurator makes of it is decided by two comparisons with the layers below
the line (the baseline, the account, the game's own file), not with the saved maps: whether the launch's
choices of the SOLVE are theirs, and whether its WIDTH is. The base has no width of its own (the launcher
made its maps at the width its line named and wrote none into the game's settings). So, on the base: the
base's line with another width is a view edit for the application and a calibration for the launcher
(`view_width`, `view_width_kept` in the graph that goes on playing, and `view_width_stop`, stopped inside it
and played by the same line again); the base's own line, the maps' own
width, is a view edit for the application once, and a playback after it, and a playback for the launcher
(`view_width_same`); the launcher's test line with its two filters and another width, on a game calibrated
with them, is no view edit: the application would make the alignment again from its input, which it refuses
by name, and the launcher calibrates again (`view_width_choice`); and a game the application calibrated
itself, which saves no state, is solved again at the new width (`view_width_own`). A width's case reads from
the launch's records what the launch made, says it, holds it to the rules of that kind, and compares it with
the table last.

WITH THE BOARD DRAWN (unit 30n). Every line above switches the scoreboard off. `view_width_kept`'s line without
that switch frames the view in the graph the launch asks for, and what the cropper of that graph has of the
board's corners decides (`view_own_page`, `view_own_zeros`, `view_own_corners`; each from the recording's
beginning, where the application keeps the graph, and from the cases' own start behind it, where it makes the
graph again). A game whose file holds no corners, or the four zeros that switch a board off, comes to the
selector's page behind the framing, by either program: the case leaves the page open for longer than a launch
gives any wait of its own, and no pair comes ahead of its answer. A game whose file holds four real corners
is each program's own: the launcher calibrates again in passes, which retires them, and asks at one page;
the application's cropper would be handed them at the launch and keep them, so the application refuses the
launch before it takes the game (ANSWERS, own_corners). And `view_width`'s line without the switch, whose
view is framed in passes, comes to the page on each set of sinks a launch with no manifest has
(`view_page_outputs`: into the sink that discards, into the role's archives alone, and under a preview).

The games the width's cases begin from are copies of staged states where the staged directory holds them
(`base`, the base; `base_filters`, a game the launcher calibrated by its test line with the filters), and
are calibrated in the case by the launcher where it does not.

What both programs are held to alike is written once. Where the answer is each program's own, the case names
what each says (ANSWERS): those are the differences between the two, and nothing else is. In the one
application's role a case that plays a staged request compares what it published with what the launcher
published for the same staged state: from the launcher's own run of the cases where its output is named
(HSTREAM_AMD_TEST_CONTROL, the lines the launcher's cases printed), else from a copy of the request it plays
by the launcher there and then.

amd_view_edit_case_test plays every case against a stand-in program (AmdViewEditStandIn.py): no GPU.
"""

from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.error
import urllib.request

import yaml

import AmdCalibrationCases as calibration
import AmdProgramLifecycleTest as harness
import AmdPromptCases as prompts
from AmdCalibrationCases import MASK, SOLVE, text_of
from AmdPromptCases import CROP, CROPPED, KEEP, LEVEL, LEVELED, Operator

CASES = ["view_saved", "class_in_process", "class_tools", "class_crop", "class_leveling", "class_whole", "view_stop",
         "view_tool_fails", "view_review", "view_forced", "view_width", "view_width_same", "view_width_unnamed",
         "view_width_kept", "view_width_choice", "view_width_own", "view_width_stop",
         # A view edit under outputs (the unit's second part).
         "view_saved_outputs", "view_saved_archive", "view_saved_preview", "view_monitor", "view_width_outputs",
         "view_stop_outputs", "view_tool_fails_outputs", "view_review_outputs",
         # A view edit in a managed run, which is what a desktop's Play with an export on is.
         "view_width_managed", "view_own_managed", "view_own_managed_recording", "view_saved_managed",
         # And into archives alone, the desktop's Play with an export on and no preview.
         "view_width_managed_archives",
         # A view edit in the graph that goes on playing, under a preview (unit 30m's second part).
         "view_monitor_kept", "view_width_monitor_kept", "view_width_kept_preview",
         # A view framed in the graph the launch asks for, before a board that is drawn.
         "view_own_page", "view_own_zeros", "view_own_corners",
         # And a view framed in passes before such a board, on three sets of sinks.
         "view_page_outputs"]

# The selector's page of a launch that draws its board: the line that announces it, the record of a selection,
# the record of a playback that started again behind its calibration, the corners the page's operator
# chooses, four real corners a page had saved on the wider view, and the four zeros that switch a board off.
PAGE = harness.SCOREBOARD_SELECTOR.search
COMMITTED = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete"
CHOSEN = [[110, 30], [310, 30], [310, 130], [110, 130]]
REAL_CORNERS = [[100, 20], [300, 20], [300, 120], [100, 120]]
ZEROS = [[0, 0]] * 4
# No proxy stands between a case and a page of its own launch.
DIRECT = urllib.request.build_opener(urllib.request.ProxyHandler({}))

# The cases a role does not play, each with why. Named by hand such a case fails with that sentence.
NOT_PLAYED = {
    "launcher": dict(view_width_own="every calibration of the launcher's saves its state: it has no game without "
                                    "one"),
}

# The stages a reframe says, and the ones it may not: everything of a solve before its projection.
REFRAME = {"projection", "canvas"}
SOLVER = [stage for stage in SOLVE if stage not in REFRAME]

# What a calibration publishes that a view edit is compared by: the two projects, the six maps, the seam, the
# panorama, the two stills and the canvas's provenance.
PROJECT, OPTIMIZED = "hm_project.pto", "autooptimiser_out.pto"
STILLS = ["left.png", "right.png"]
COORDINATES = ["mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"]
PICTURES = ["mapping_0000.tif", "mapping_0001.tif", "seam_file.png", "panorama.tif"]
PROVENANCE = "stitching_canvas_provenance"
PUBLISHED = [PROJECT, OPTIMIZED] + COORDINATES + PICTURES + STILLS + [PROVENANCE]
IDENTITY = "stitching_generation_id"

# What a failing `pano_modify` ends a reframe with: the stitching library's words for a tool's status.
TOOL_FAILED = "Command failed with exit code 1"

# What each program says where the answer is its own.
#   interrupted  the status of a launch whose reframe an interrupt stopped: the calibration cases' own answer
#                (the signal's for the launcher, 1 for the application)
#   tool_fails   the status of a launch whose `pano_modify` fails, and whether it says a failed record
#   mask_after   what the saved state says of the rink mask once a request was played on the panorama's line
#                with no mask asked: `omitted` by the launcher, `pending` by the application, as on NVIDIA
#   width        the base's line with another canvas width, on the base: the launcher calibrates again under a
#                new owner (`solves`); the application's configurator stages a request itself, under a new
#                owner, and frames the saved alignment again (`reframes`)
#   width_same   the base's own line, the maps' own width, on the base, whose settings name no width: the
#                launcher `plays`; the application's configurator compares the line's width with the game's
#                own layers', finds a view's choice changed, and frames the alignment again at the width the
#                maps already have (`reframes`)
#   width_again  that line once more: both `plays` (the configurator wrote the width into the game's settings)
#   width_choice the launcher's test line, both filters on, with another width, on a game the launcher
#                calibrated by that line: the launcher `solves`; the application `refuses` before it claims the
#                game, with a status and words (its configurator would stage no view edit, because the filters
#                are not the game's own layers', and its stitcher would make the alignment again from the
#                input under an owner it reserves)
#   width_own    the base's line with another width on a game the program calibrated itself, which saves no
#                state: nothing for the launcher, whose every calibration has one; the application makes the
#                alignment again at that width (`solves`)
#   own_corners  the base's line with another width in the graph the launch asks for, the board drawn, on a game
#                whose file holds four real corners: the launcher calibrates again in passes, which retires the
#                corners, and asks at one page (`solves`); the application `refuses` before it claims the game,
#                with a status and words: the cropper of the graph it would frame the view in is handed, at the
#                launch, the corners of the view the launch replaces
#   paused_layout what a pause of the process keeps for the scoreboard layout's editor behind a view framed again
#                in the graph the application keeps, under Program's preview, the board off, on a game whose
#                file holds no corners (view_width_kept_preview): the application's launch has the layout's
#                variable, as a desktop gives every native launch, and is paused once in its playback; its
#                cropper has no corners and keeps its own sentence, and no picture. Nothing for the launcher,
#                whose launch of that case stays as it was played, with no variable and no pause: what the
#                launcher's own runner keeps at a pause on Program's line under the variable is the window's
#                case's to hold (AmdWindowCalibrationCases.py, kept_program).
ANSWERS = {
    "launcher": dict(tool_fails=(1, True), mask_after="omitted", width=("solves",), width_same=("plays",),
                     width_unnamed=("solves",), width_again=("plays",), width_choice=("solves",), width_own=None,
                     own_corners=("solves",), paused_layout=None),
    "one": dict(tool_fails=(13, True), mask_after="pending", width=("reframes",), width_same=("reframes",),
                width_unnamed=("reframes",), width_again=("plays",),
                width_choice=("refuses", 78, "the saved maps are of another canvas width"),
                width_own=("solves",),
                own_corners=("refuses", 78, "selecting the scoreboard's corners behind a view framed again in the "
                                            "launch's own graph"),
                paused_layout="Select the four scoreboard corners first."),
}


def digest(path):
    hashed = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            hashed.update(block)
    return hashed.hexdigest()


def generation(path):
    """The generation a game's identity file names: its token. The file binds each published file by its
    place on the disk and its times beside the token, and a launch that only loads a copied game writes those
    again; so a generation is told by its token, and by the file's bytes where it holds no token."""
    for line in Path(path).read_text(errors="replace").splitlines():
        if line.startswith("token="):
            return line
    return digest(path)


def alignment(path):
    """What a reframe has to keep of an optimized project: its control points, and each image's lens (its
    size, lens type, field of view, distortion and shift; the three angles move with the view)."""
    points, lenses = [], []
    for line in Path(path).read_text(errors="replace").splitlines():
        if line.startswith("c "):
            points.append(line)
        elif line.startswith("i "):
            lenses.append(" ".join(field for field in line.split()
                                   if re.match(r"^(w|h|f|v|a|b|c|d|e|g|t)-?[\d.=]", field)))
    return points, lenses


def control_of(path):
    """What the launcher's cases published, by case: the lines its run printed (a case's result is one line of
    JSON; the launcher's hold `published`, each file's hash)."""
    control = {}
    for line in Path(path).read_text(errors="replace").splitlines():
        if not line.startswith("{"):
            continue
        try:
            found = json.loads(line)
        except ValueError:
            continue
        if found.get("role") == "launcher" and found.get("published"):
            control[found["case"]] = found["published"]
    return control


class Context(prompts.Context):
    def __init__(self, *arguments, staged=None, control=None, **named):
        super().__init__(*arguments, **named)
        self.views = ANSWERS[self.role]
        self.staged = Path(staged) if staged else None
        # What the launcher's own run of the cases published, by case, where one is named.
        self.control = control or {}


class Case(prompts.Case):
    """One case's game: one calibrated in the case, as the calibration cases' is, or one given a staged state,
    which is the base's calibration with a request, or the base itself."""

    def base_line(self, *extra, start=None, width=2048, mask_time="-00:00:01"):
        """The base's line: the launcher's own test line (AmdOnePassCalibrationTest.py, `launch`) less its two
        filters of the control points, with the count as the application reads it and the test's model cache,
        as the calibration cases' line has them. Every choice of a solve it names is the baseline's or is
        saved with the game the launcher calibrates by it; the width is a view's."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        named = ["--options=runtime.amd.model_cache.directory=" + cache] if cache else []
        return [self.context.cli, "-g", self.game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--start-time=" + (self.context.start if start is None else start), "-t=0.25",
                "--options=stitching.control_point_matcher=akaze-hamming,pipeline.hmstitcher.calibration-frame-count=1,"
                "%sstitching.rink_mask_frame_time=%s,telemetry.enabled=0,"
                "pipeline.hmplaycropper.show-scoreboard=0" % (
                    "" if width is None else "stitching.max_output_width=%d," % width, mask_time),
                "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml",
                "--options=stitching.calibration_frame_count=1", *named, *extra]

    def based(self, which="base", **line):
        """This case's game given a calibration the AMD launcher saved complete under an owner. `which` is
        `base`, by the base's line, or `base_filters`, by the launcher's own test line, both filters on. A copy
        of the staged state of that name, with its files' times, where the staged directory holds one and
        `line` asks for nothing of its own (another start, another mask's time); else calibrated here, by the
        launcher. Returns the owner."""
        staged = self.context.staged / which / "_hockeymon" if self.context.staged else None
        if staged and (staged / "config.yaml").is_file() and not line:
            shutil.copytree(staged, self.state, symlinks=True)
        else:
            program = self.context.cli if self.context.answers["state"] == "always" else self.context.launcher
            assert program, (self.name, "this case begins from a calibration the AMD launcher saved: name the "
                             "launcher with --launcher=PATH")
            args = self.line() if which == "base_filters" else self.base_line(**line)
            what = "the calibration the case begins from"
            run = self.launch([program] + args[1:])
            self.ended_well(run, what)
            self.played(run, what, answers=calibration.ANSWERS["launcher"])
        state = self.state_saved() or {}
        assert state.get("status") == "complete" and state.get("invalidation_id") and not state.get("reframe"), (
            self.name, "the game the case begins from is not a calibration saved complete under an owner", which,
            state.get("status"))
        return state["invalidation_id"]

    def stage(self, plan):
        """This case's game given the saved state the desktop staged for `plan`, with its files' times. Returns
        the request."""
        assert self.context.staged, (self.name, "this case plays a request the desktop staged: name the staged "
                                     "states' directory in HSTREAM_AMD_TEST_STAGED")
        source = self.context.staged / plan / "_hockeymon"
        assert (source / "config.yaml").is_file(), (self.name, "no staged state for the plan", plan, str(source))
        shutil.copytree(source, self.state, symlinks=True)
        request = self.request()
        state = self.state_saved() or {}
        assert request and state.get("status") == "pending" and state.get("stale_from") == "canvas", (
            self.name, "the staged state holds no pending request", plan, state.get("status"), state.get("stale_from"))
        return request

    def request(self):
        return (self.state_saved() or {}).get("reframe")

    def published(self):
        """The published files as they stand: each one's hash, and the generation the identity names."""
        found = {name: digest(self.state / name) for name in PUBLISHED if (self.state / name).is_file()}
        if (self.state / IDENTITY).is_file():
            found[IDENTITY] = generation(self.state / IDENTITY)
        return found

    def view_line(self, *extra, start=None, panorama=False):
        """The line a staged game is played by: Program into the sink that discards for a quarter of a second,
        or the panorama alone, with what the calibration cases' line names that is no choice of the
        calibration: the recording switched off, the board not drawn, the detector's file and the test's
        model cache."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        named = ["--options=runtime.amd.model_cache.directory=" + cache] if cache else []
        mode = ["--stitching-calibration-only"] if panorama else []
        return [self.context.cli, "-g", self.game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--start-time=" + (self.context.start if start is None else start), "-t=0.25",
                "--options=telemetry.enabled=0,pipeline.hmplaycropper.show-scoreboard=0",
                "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml",
                *named, *mode, *extra]

    def desk_view(self, owner, **more):
        """The environment a desktop gives the Play of a saved view edit: the completion it asks for, the
        stage that frames, the owner, and the two numbers of the saved calibration. No prompt's variable: a
        desktop sets the leveling's and the crop's for a view edit only where its review is asked."""
        env = dict(HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="canvas",
                   HSTREAM_CALIBRATION_INVALIDATION_ID=owner)
        saved = self.state_saved() or {}
        if "control_points" in saved:
            env["HM_MAX_CONTROL_POINTS"] = str(saved["control_points"])
        if "frame_count" in saved:
            env["HM_STITCH_CALIBRATION_FRAME_COUNT"] = str(saved["frame_count"])
        env.update(more)
        return env

    def unsolving(self):
        """`pto_gen` and `autooptimiser` named as a tool that says it was called and fails: a reframe runs
        neither. Returns the variables and the file such a call leaves."""
        called = self.root / "a-solver-tool-was-called"
        tool = self.root / "no-solver-tool"
        tool.parent.mkdir(parents=True, exist_ok=True)
        tool.write_text("#!/bin/sh\n: > '%s'\nexit 1\n" % called)
        tool.chmod(0o755)
        return dict(HM_PTO_GEN=str(tool), HM_AUTOOPTIMISER=str(tool)), called

    def reframed(self, run, what, before, kept, owner, mask=True, answers=None, review=False, same_view=False):
        """A launch that framed the saved alignment again and played: a reframe's stages and none of a
        solver's, each complete and once, and the mask's after them where one is made; the alignment kept (the
        control points and the lenses of the optimized project, the input project and both stills, byte for
        byte); the view made again (every map, the seam, the panorama, the provenance and the identity are
        other bytes; not asked where the view framed is the one the game had, `same_view`: the same alignment
        framed the same way can give the same bytes, and the caller holds the maps' times instead); and a
        calibration saved as complete under `owner`, with no request left. Returns the pairs."""
        self.ended_well(run, what)
        panorama = "--stitching-calibration-only" in self.line_played
        frames = self.played(run, what, tracks=not panorama, answers=answers)
        last = self.stages(run)
        # Under its review a reframe may say the leveling's own stage, as a solve does.
        said = set(last) - ({"leveling"} if review else set())
        assert said == REFRAME | ({MASK} if mask else set()), (self.name, what, "the stages of a reframe", last)
        assert set(last.values()) == {"complete"}, (self.name, what, "a stage that is not complete", last)
        self.once(run, what)
        after = self.published()
        for name in [PROJECT] + STILLS:
            assert after.get(name) == before.get(name), (self.name, what, "the reframe changed", name)
        changed = [name for name in COORDINATES + PICTURES + [PROVENANCE, IDENTITY, OPTIMIZED]
                   if name in before and after.get(name) == before[name]]
        assert same_view or not changed, (self.name, what, "the reframe did not make again", changed)
        # (A game that held no optimized project, as a stand-in's does, has nothing to compare.)
        assert kept is None or alignment(self.state / OPTIMIZED) == kept, (
            self.name, what, "the control points or the lenses changed")
        state = self.state_saved() or {}
        assert state.get("status") == "complete" and not state.get("reframe") and not state.get("stale_from"), (
            self.name, what, "the saved state after a reframe", {key: state.get(key) for key in (
                "status", "stale_from", "rink_mask_status")}, bool(state.get("reframe")))
        assert owner is None or state.get("invalidation_id") == owner, (
            self.name, what, "the owner after a reframe", state.get("invalidation_id"), owner)
        return frames

    def provenance(self):
        """The canvas's provenance as the game holds it: its `key=value` lines."""
        path = self.state / PROVENANCE
        return dict(line.partition("=")[::2] for line in path.read_text().splitlines() if "=" in line)

    def launch(self, args, steps=(), env=None):
        # The line of the case's last launch: whether it is the panorama's decides what its playback counts.
        self.line_played = list(args)
        return super().launch(args, steps, env)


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


class PageOperator:
    """Who answers the selector's page of a launch that draws its board, as steps of the launch. At each page
    that is announced the operator keeps what the game's file holds for the board's corners, looks at the
    page's draft, LEAVES THE PAGE OPEN for as long as the cases hold an answer (the context's `held`, which
    is longer than any wait a launch gives itself) while it watches the launch, and saves CHOSEN. What was
    wrong at a page is kept (`problems`), and how many pages were announced."""

    def __init__(self, case):
        self.case, self.found, self.pages, self.at_page, self.problems = case, None, 0, [], []

    def sees(self, line):
        found = PAGE(line)
        if found:
            self.found = found
        return bool(found)

    def acts(self, process):
        self.pages += 1
        self.at_page.append(harness.scoreboard_corners(self.case.config))
        code, body = ask(self.found, "/initial")
        if code != 200:
            self.problems.append("the page's draft: %d %r" % (code, body[:200]))
        try:
            status = process.wait(timeout=self.case.context.held)
        except subprocess.TimeoutExpired:
            status = None
        if status is not None:
            self.problems.append("the launch ended while its page stood open, with status %d" % status)
            return
        code, body = ask(self.found, "/save", points=CHOSEN)
        if code != 200:
            self.problems.append("the page's answer: %d %r" % (code, body[:200]))

    def steps(self):
        """For AmdCalibrationCases.play: every page a launch announces, were it more than one."""
        return [(self.sees, self.acts)] * 3


def with_outputs(case, line, sinks, panorama=False, env=None):
    """A view edit's line with other sinks than the one that discards: archives, and for a preview the
    desktop's channels of the line, no window to draw into and a device that plays nothing (the calibration
    cases' way). Returns the line and what it is launched with."""
    if "RENDER" in sinks.split(","):
        line = line + [calibration.SOUND] + (calibration.MONITORS if panorama else calibration.CHANNELS)
        env = calibration.unseen(case, env)
    return calibration.with_sinks(line, sinks), env


def under(case, run, what, frames, sinks, panorama=False):
    """What a launch with outputs left: one archive for each archive its line names, each with a picture for
    each pair the run said, and none where the line names none (a graph that is retired for a view edit opens
    none: a file too many would be its); and, under a preview, the channel shown first presented once.
    Returns the archives' names and the pictures the preview drew."""
    names = calibration.written(case, what, frames, sinks)
    shows = "RENDER" in sinks.split(",")
    return names, calibration.shown(case, run, what, "stitched" if panorama else "program") if shows else None


def play_saved(case, plan, what, panorama=False, extra_env=None, sinks=None, managed=False, start=None):
    """One staged request played by the desktop's line, by the program under test: Program's line, which makes
    the rink mask, or the panorama's alone, which makes none; into the sink that discards, or with `sinks`
    in its place; `managed`, as a managed run, which is what the desktop's Play with an export on is; from
    where every case begins, or from `start`. Returns what was found: the pairs, the canvas made, what the
    saved state says of the mask, what the launch published, and with `sinks` its archives (a managed run's as
    it published them) and the pictures its preview drew. The launch is kept as the case's `last_run`."""
    request = case.stage(plan)
    owner = request["desired_owner"]
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    unsolving, called = case.unsolving()
    env = case.desk_view(owner, **unsolving, **(extra_env or {}))
    line = case.view_line("--clean-expected-invalidation-id=" + owner, panorama=panorama, start=start)
    if sinks:
        line, env = with_outputs(case, line, sinks, panorama, env)
    run_name = None
    if managed:
        line, run_name = case.managed(line)
    run = case.launch(line, env=env)
    case.last_run, case.last_line = run, line
    frames = case.reframed(run, what, before, kept, owner, mask=not panorama)
    if managed:
        names = case.published_run(run_name, what, frames, sinks)
        shows = "RENDER" in sinks.split(",")
        drew = calibration.shown(case, run, what, "stitched" if panorama else "program") if shows else None
    else:
        names, drew = under(case, run, what, frames, sinks, panorama) if sinks else (None, None)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    made = case.provenance()
    asked = request.get("desired_view") or {}
    if asked.get("max_output_width"):
        assert int(made.get("canvas-width", "0")) <= int(asked["max_output_width"]), (
            case.name, what, "the canvas is wider than the request's limit", made.get("canvas-width"), asked)
    return dict(frames=frames, canvas="%sx%s" % (made.get("canvas-width"), made.get("canvas-height")),
                mask=(case.state_saved() or {}).get("rink_mask_status"), published=case.published(),
                archives=names, drawn=drew)


def compared(case, plan, what, same, panorama=False):
    """A staged request played by the program under test; where that is the one application, what it
    published is held to what the launcher published for the same staged state: `same` are the files the two
    have to agree on, byte for byte. The launcher's are read from its own run of the cases where that is
    named (the context's control), else a copy of the request is played by the launcher here. Every result
    says what was published, each file by the first sixteen digits of its hash, which is what a later run of
    the other program reads."""
    began = time.monotonic()
    found = play_saved(case, plan, what, panorama=panorama)
    result = dict(frames=found["frames"], canvas=found["canvas"], mask=found["mask"],
                  seconds=round(time.monotonic() - began, 1),
                  published={name: found["published"][name][:16] for name in PUBLISHED if name in found["published"]})
    if not case.context.application:
        return result
    theirs = case.context.control.get(case.name)
    by = "its own run of the cases"
    if theirs is None and case.context.launcher:
        other = Case(case.context, case.name + "_launcher")
        role = Context(case.context.launcher, False, case.context.source, case.context.start, case.context.directory,
                       case.context.snapshot, launcher=case.context.launcher, staged=case.context.staged)
        role.kept = case.context.kept
        other.context = role
        played = play_saved(other, plan, what + ", by the launcher", panorama=panorama)
        case.context.kept = role.kept
        theirs = {name: digits[:16] for name, digits in played["published"].items()}
        by = "a copy played here"
    if theirs is not None:
        missing = sorted(name for name in same if name not in theirs or name not in result["published"])
        assert not missing, (case.name, what, "a published file is not there to compare", missing)
        differ = sorted(name for name in same if result["published"][name] != theirs[name])
        assert not differ, (case.name, what, "the two programs published other bytes", differ)
        result.update(same=len(same), of=len(PUBLISHED), launcher_by=by)
    return result


def view_saved(case):
    """The desktop's Play of a saved view edit, the staged plan `width` (the width limit brought from the
    base's 2048 to 1536): the request is
    played as it was saved, into the sink that discards, with a rink mask of a selected time, so the view is
    framed again in a pass of its own, the mask is made in the next, and the game is played. Every published
    file is the launcher's byte for byte: the in-process renderer made the maps."""
    return compared(case, "width", "a saved view edit played", PUBLISHED)


def class_in_process(case):
    """A projection the in-process renderer takes (Cylindrical), with the width limit."""
    return compared(case, "in_process", "a projection rendered in process", PUBLISHED)


def class_whole(case):
    """A projection the in-process renderer takes (Cylindrical) framed again AT THE WHOLE CANVAS: the request is
    staged on a game whose maps were made under no width limit, as a desktop's game is by the baseline's
    settings, and names none. Every published file is the launcher's byte for byte."""
    return compared(case, "whole", "a projection framed again at the whole canvas", PUBLISHED)


def class_tools(case):
    """A projection the in-process renderer declines (Orthographic), which `nona` and `enblend` render: the
    two projects, the four coordinate maps, the stills and the provenance are the launcher's byte for byte;
    the two remapped pictures, the seam and the panorama are not compared, because the two tools do not
    repeat their own output."""
    return compared(case, "tools", "a projection rendered by nona and enblend",
                    [name for name in PUBLISHED if name not in PICTURES])


def class_crop(case):
    """A manual crop, four trims, with the width limit."""
    return compared(case, "crop", "a crop framed again", PUBLISHED)


def class_leveling(case):
    """A rink pitch typed, with the width limit, played on the panorama's line alone: the view is framed
    again on that line as on Program's, no stage of Program runs and no mask is made. What the saved state then
    says of the mask the reframe retired is each program's own word."""
    found = compared(case, "leveling", "a leveling framed again on the panorama's line", PUBLISHED, panorama=True)
    word = case.context.views["mask_after"]
    assert found["mask"] == word, (case.name, "the mask's state after a reframe on the panorama's line", found["mask"],
                                   word)
    return found


def stop_when(marker, by, patience=120):
    """A step that stops the launch by `by` once `marker` is there: the tool that leaves it is then held."""
    def act(process):
        def watch():
            deadline = time.monotonic() + patience
            while time.monotonic() < deadline and not marker.exists() and process.poll() is None:
                time.sleep(0.05)
            if marker.exists() and process.poll() is None:
                time.sleep(0.5)
                process.send_signal(by)
        threading.Thread(target=watch, daemon=True).start()
    return (lambda line: True, act)


def tool_named(variable, name):
    """The program a tool's variable names, else the tool on the PATH."""
    return os.environ.get(variable) or shutil.which(name) or name


def unframed(case, run, status, what, before, request, failed):
    """A launch whose reframe did not finish: its status; a failed record or none; no pair; no claim and no
    process left; every published file and the identity as they were; and the state still pending from the
    stage that frames, with its request."""
    text = text_of(run)
    assert run.code == status, (case.name, what, "the status", run.code, text[-4000:])
    assert not (case.state / "game-operation.yaml").exists(), (case.name, what, "claimed")
    assert not run.left, (case.name, what, "a process is left", run.left)
    assert "MIOpen Error" not in text, (case.name, what, "MIOpen could not keep its kernels")
    said = bool(re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M))
    assert said == failed, (case.name, what, "a failed record" if said else "no failed record", text[-4000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, what, "a pair")
    after = case.published()
    changed = sorted(name for name in set(before) | set(after) if before.get(name) != after.get(name))
    assert not changed, (case.name, what, "the launch changed what the game publishes", changed)
    state = case.state_saved() or {}
    assert state.get("status") == "pending" and state.get("stale_from") == "canvas", (
        case.name, what, "the saved state", state.get("status"), state.get("stale_from"))
    left = state.get("reframe") or {}
    for key in ("source_generation", "source_owner", "desired_owner", "desired_view", "source_image_sha256"):
        assert left.get(key) == request.get(key), (case.name, what, "the request's " + key + " changed")


def view_stop(case, sinks=None):
    """An interrupt inside a reframe, while a wrapper holds `pano_modify`: the launch ends with the program's
    own status for a stopped calibration and says no failed record; the original generation and the request
    are kept; and the next Play, with the tool itself, completes the view. With `sinks` on the line the
    stopped launch leaves no archive, and the Play that completes the view writes and shows."""
    what = "a reframe stopped by an interrupt"
    request = case.stage("width")
    owner = request["desired_owner"]
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    held = case.root / "pano-modify-is-held"
    wrapper = case.root / "held-pano-modify"
    wrapper.write_text("#!/usr/bin/env python3\nimport os, sys, time\nopen(%r, 'w').close()\ntime.sleep(20)\n"
                       "os.execvp(%r, [%r] + sys.argv[1:])\n" % (str(held), tool_named("HM_PANO_MODIFY", "pano_modify"),
                                                                  "pano_modify"))
    wrapper.chmod(0o755)
    unsolving, called = case.unsolving()
    line = case.view_line("--clean-expected-invalidation-id=" + owner)
    stopped_env = case.desk_view(owner, HM_PANO_MODIFY=str(wrapper), **unsolving)
    env = case.desk_view(owner, **unsolving)
    if sinks:
        _, stopped_env = with_outputs(case, line, sinks, env=stopped_env)
        line, env = with_outputs(case, line, sinks, env=env)
    began = time.monotonic()
    run = case.launch(line, [stop_when(held, signal.SIGINT)], stopped_env)
    assert held.exists(), (case.name, what, "pano_modify was not reached", text_of(run)[-3000:])
    unframed(case, run, case.context.answers["interrupted"], what, before, request, failed=False)
    assert not case.archives(), (case.name, what, "an archive was written", [str(path) for path in case.archives()])
    seconds = round(time.monotonic() - began, 1)
    again = case.launch(line, env=env)
    frames = case.reframed(again, "the Play after a stopped reframe", before, kept, owner)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    found = dict(frames=frames, stopped=run.code, seconds_stopped=seconds)
    if sinks:
        found["archives"], found["drawn"] = under(case, again, "the Play after a stopped reframe", frames, sinks)
    return found


def view_tool_fails(case, sinks=None):
    """A reframe whose `pano_modify` fails: the launch ends failed, with the library's words for a tool's
    status and the program's own status; no file changed and the request is kept; and the next Play, with the
    tool itself, completes the view. With `sinks` on the line the failed launch leaves no archive, and the
    Play that completes the view writes and shows."""
    what = "a reframe whose pano_modify fails"
    status, said = case.context.views["tool_fails"]
    request = case.stage("width")
    owner = request["desired_owner"]
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    failing = case.root / "failing-pano-modify"
    failing.write_text("#!/bin/sh\nexit 1\n")
    failing.chmod(0o755)
    unsolving, called = case.unsolving()
    line = case.view_line("--clean-expected-invalidation-id=" + owner)
    failing_env = case.desk_view(owner, HM_PANO_MODIFY=str(failing), **unsolving)
    env = case.desk_view(owner, **unsolving)
    if sinks:
        _, failing_env = with_outputs(case, line, sinks, env=failing_env)
        line, env = with_outputs(case, line, sinks, env=env)
    run = case.launch(line, env=failing_env)
    assert TOOL_FAILED in text_of(run), (case.name, what, "the tool's failure is not said", text_of(run)[-3000:])
    unframed(case, run, status, what, before, request, failed=said)
    assert not case.archives(), (case.name, what, "an archive was written", [str(path) for path in case.archives()])
    again = case.launch(line, env=env)
    frames = case.reframed(again, "the Play after a failed reframe", before, kept, owner)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    found = dict(frames=frames, failed=run.code)
    if sinks:
        found["archives"], found["drawn"] = under(case, again, "the Play after a failed reframe", frames, sinks)
    return found


def view_review(case, sinks=None):
    """A view edit under its review: the saved state asks for the review (`review_pending`, as the desktop
    leaves it for a view whose leveling and crop are to be looked at again), and the desktop then sets the
    leveling's and the crop's variables. The reframe asks both, once each and in that order, in the directory
    its record names; the operator's angles and crop are the view the game then holds; the alignment is kept
    as in every reframe. With `sinks` on the line both are asked in the pass that frames, which discards, and
    the launch's own graph then writes and shows."""
    what = "a view edit under its review"
    request = case.stage("width")
    owner = request["desired_owner"]
    case.mark(review_pending="true")
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    unsolving, called = case.unsolving()
    env = case.desk_view(owner, HSTREAM_RINK_LEVELING_FLOW="1", HSTREAM_PROJECTION_CROP_FLOW="1", **unsolving)
    line = case.view_line("--clean-expected-invalidation-id=" + owner)
    if sinks:
        line, env = with_outputs(case, line, sinks, env=env)
    run, operator = case.prompted(line, dict(leveling=[LEVEL], crop=[CROP]), env)
    frames = case.reframed(run, what, before, kept, owner, review=True)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    assert operator.prompts() == ["leveling", "crop"], (case.name, what, "the prompts asked", operator.prompts())
    case.nothing_left(operator, what)
    framing = case.framing()
    assert [float(value) for value in framing.get("rotation_degrees", [])] == LEVELED, (
        case.name, what, "the angles the game holds", framing.get("rotation_degrees"))
    assert [float(value) for value in framing.get("crop", [])] == CROPPED, (
        case.name, what, "the crop the game holds", framing.get("crop"))
    state = case.state_saved() or {}
    assert not state.get("review_pending"), (case.name, what, "the review is still asked for")
    found = dict(frames=frames, prompts=operator.prompts())
    if sinks:
        found["archives"], found["drawn"] = under(case, run, what, frames, sinks)
    return found


def view_forced(case):
    """A forced line of a game whose view edit is pending: `--force-reconfigure` as a command line gives it,
    with no owner. The request is cancelled first and the alignment is made again whole; the game then holds
    no request and no pending calibration, and plays. The request is one whose width limit is the maps'
    own (the plan `in_process`): a forced line at another width than the maps' is a solve at another canvas,
    which stays refused. (A forced line that names the request's own owner is no replacement: the launcher
    ends it with "A replacement calibration requires a new generation". A desktop's Restart Stage cancels the
    request itself, when it plans, and its line then meets a game without one. The game saves no frame plan:
    a solve from a saved plan is another unit's.)"""
    what = "a forced line of a game whose view edit is pending"
    request = case.stage("in_process")
    owner = request["desired_owner"]
    assert "calibration_frame_selection" not in (case.saved().get("stitching") or {}), (
        case.name, what, "the staged game saves a frame plan")
    maps = case.maps()
    began = time.monotonic()
    run = case.launch(case.view_line("--force-reconfigure"))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved(run, what)
    assert not case.request(), (case.name, what, "the request is still there")
    assert case.maps() != maps, (case.name, what, "the maps were not made again")
    # What the saved state then says is each program's own, as after every forced calibration (the calibration
    # cases' `forced`): it is said, and held to be no pending calibration and no view's.
    state = case.state_saved() or {}
    assert state.get("status") in (None, "complete") and not state.get("stale_from"), (
        case.name, what, "the saved state", state.get("status"), state.get("stale_from"))
    made = case.provenance()
    return dict(frames=frames, canvas="%sx%s" % (made.get("canvas-width"), made.get("canvas-height")),
                state=state.get("status"),
                owner=("none" if not state.get("invalidation_id") else
                       "the request's" if state["invalidation_id"] == owner else "another"),
                seconds=round(time.monotonic() - began, 1))


def observed(case, run):
    """What a launch made of its game's calibration, by its records: `solves` where a stage of a solver is
    said, `reframes` where the canvas's or the projection's is and none of a solver's, `masks` where the mask's
    alone is, `plays` where no stage is said and the game was played, `refuses` where nothing was made and the
    status is not zero."""
    said = set(case.stages(run))
    if said & set(SOLVER):
        return "solves"
    if said & REFRAME:
        return "reframes"
    if MASK in said:
        return "masks"
    if re.search(r"^HSTREAM_AMD_COMPLETE frames=", text_of(run), re.M):
        return "plays"
    return "refuses" if run.code else "nothing"


def launch_at(case, what, line, key, width, same_view=None, env=None, steps=(), panorama=False, commanded=False):
    """One launch of `line`, whose width limit is `width` (0: it names none), on this case's game, which holds a
    calibration. `same_view` says that a reframe frames the view the game had (its maps are then the same bytes,
    written again); where it is not given, that is so where the line's width is the saved record's. What the
    launch made of it is read from its records and said first (a line `=== observed`), whatever it is; then it
    is held to the rules of what it made; and to the table's answer for `key` last. The launch's run is kept
    as the case's `last_run`. `steps` are the launch's, for a case that stands beside it. `panorama` says that
    the line is the panorama's, which makes no rink mask and tracks nobody. `commanded` says that the launch is
    sent commands: it is made by the pause cases' runner, with its input open, `steps` are that runner's, and
    what it sent and read is kept as the case's `last_sent`. Returns what was found."""
    answer_ = case.context.views[key]
    owner, maps = case.owner(), case.maps()
    before, listing = case.published(), case.listing()
    kept = alignment(case.state / OPTIMIZED) if (case.state / OPTIMIZED).is_file() else None
    width_before = case.provenance().get("max-output-width") if (case.state / PROVENANCE).is_file() else None
    began = time.monotonic()
    if commanded:
        started = time.time()
        sent = calibration.commands().play(line, case.environment(env), steps, case.context.patience)
        run = calibration.Run(sent.code, [text for _, text in sent.log], sent.left)
        # Each line behind the time it was read, as a launch of the prompts' cases keeps them.
        case.times = ["%.6f %s" % (started + at, text) for at, text in sent.log]
        case.keep(run)
        case.line_played, case.last_sent = list(line), sent
    else:
        run = case.launch(line, steps, env)
    case.last_run = run
    did = observed(case, run)
    state = case.state_saved() or {}
    found = dict(case=case.name, what=what, did=did, status=run.code, seconds=round(time.monotonic() - began, 1),
                 stages=case.stages(run), owner=("none" if not state.get("invalidation_id") else
                                                 "kept" if state.get("invalidation_id") == owner else "new"),
                 state=state.get("status"), stale_from=state.get("stale_from"), request=bool(state.get("reframe")),
                 mask=state.get("rink_mask_status"),
                 width=(case.provenance().get("max-output-width") if (case.state / PROVENANCE).is_file() else None),
                 canvas=(case.provenance().get("canvas-width") if (case.state / PROVENANCE).is_file() else None),
                 own_width=(case.saved().get("stitching") or {}).get("max_output_width"))
    print("=== observed: " + json.dumps(found), flush=True)
    frames = 0
    if did == "refuses":
        assert answer_[0] == "refuses", (case.name, what, "the launch is refused; the table says " + answer_[0],
                                         run.code, text_of(run)[-3000:])
        calibration.unplayed(case, run, answer_[1], answer_[2], listing, what)
    elif did == "reframes":
        # The view framed is the one the game had where the line's width is the maps' own: the maps are then
        # held to be written again by their times, and not by their bytes.
        frames = case.reframed(run, what, before, kept, None, mask=not panorama,
                               same_view=str(width) == width_before if same_view is None else same_view)
        untouched = [name for (name, was), (_, now) in zip(maps, case.maps()) if was == now]
        assert not untouched, (case.name, what, "the maps were not written again", untouched)
        assert state.get("invalidation_id") and state.get("invalidation_id") != owner, (
            case.name, what, "the owner of a view the configurator staged", owner, state.get("invalidation_id"))
        assert found["width"] == str(width), (case.name, what, "the width the maps are of", found["width"])
    elif did == "solves":
        case.ended_well(run, what)
        frames = case.played(run, what, tracks=not panorama)
        case.solved(run, what, mask=not panorama)
        assert case.maps() != maps, (case.name, what, "the maps were not made again")
        assert bool(state.get("invalidation_id")) == bool(owner) and (not owner or state["invalidation_id"] != owner), (
            case.name, what, "the owner after the calibration", owner, state.get("invalidation_id"))
        assert found["width"] == str(width), (case.name, what, "the width the maps are of", found["width"])
    elif did == "plays":
        case.ended_well(run, what)
        text = text_of(run)
        assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record", text[-3000:])
        frames = int(re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+)", text, re.M)[1])
        assert frames > 0, (case.name, what, "the game was not played", text[-3000:])
        changed = sorted(name for name, digits in case.published().items() if before.get(name) != digits)
        assert not changed and case.owner() == owner, (case.name, what, "a playback changed the calibration", changed)
    else:
        raise AssertionError((case.name, what, "the launch made neither a calibration nor a playback", did, run.code,
                              text_of(run)[-3000:]))
    assert did == answer_[0], (case.name, what, "the launch %s; the table says %s" % (did, answer_[0]), found)
    return dict(did=did, frames=frames, canvas=found["canvas"], seconds=found["seconds"])


def view_width(case):
    """A view's choice a layer changed: the base's line with another canvas width, on the base, with a rink
    mask of a selected time, so whatever the launch makes it makes in passes of their own."""
    case.based()
    found = launch_at(case, "another canvas width by the line", case.base_line(width=1536), "width", 1536)
    return dict(frames=found["frames"], width=found["did"], canvas=found["canvas"], seconds=found["seconds"])


def view_width_same(case):
    """The base's own line on the base: the width the maps were made at, which the game's own settings do not
    name. And that line once more."""
    case.based()
    first = launch_at(case, "the base's own line, the maps' own width", case.base_line(), "width_same", 2048)
    again = launch_at(case, "that line once more", case.base_line(), "width_again", 2048)
    return dict(frames=first["frames"] + again["frames"], same=first["did"], again=again["did"],
                canvas=first["canvas"], seconds=first["seconds"], seconds_again=again["seconds"])


def view_width_unnamed(case):
    """The base's line without its width, on the base: no layer names a width and neither does the line, so the
    view is the layers' own; the saved maps' record names the limit they were made under, which narrowed them
    (the whole canvas is several times as wide). The launcher finds that the maps do not fit a launch without a
    limit and makes the alignment again from its input, at the whole canvas. The application's configurator
    compares the record's number with the launch's and frames the saved alignment again to the whole canvas:
    the alignment and its control points kept."""
    case.based()
    found = launch_at(case, "the base's line without its width, over maps a limit narrowed",
                      case.base_line(width=None), "width_unnamed", 0)
    return dict(frames=found["frames"], unnamed=found["did"], canvas=found["canvas"], seconds=found["seconds"])


def view_width_kept(case):
    """Another width where the launch begins at the recording's start with a mask of the first frame: what the
    application makes it makes in the graph the launch asks for, which it then keeps; a reframe there sizes
    its canvas while the graph stands. Into the sink that discards. The game is calibrated in the case, by
    the launcher, at that start and with that mask."""
    case.based(start="0", mask_time="auto")
    what = "another canvas width by the line, in the graph that goes on playing"
    line = case.base_line(start="0", mask_time="auto", width=1536)
    found = launch_at(case, what, line, "width", 1536)
    text = text_of(case.last_run)
    limit = against_the_limit(case, what, line, text, found["frames"])
    # The application says in its restart's own record what became of the graph that calibrated: `kept` where
    # it goes on playing in it, `rebuild` where it made the graph again. The launcher, which calibrates in
    # passes, says no such record.
    said = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    wanted = ["kept"] if case.context.answers["kept_count"] == "more" else []
    assert said == wanted, (case.name, what, "the restart's own record of its graph", said, wanted)
    return dict(frames=found["frames"], limit=limit, graph=(said[0] if said else "passes"), width=found["did"],
                canvas=found["canvas"], seconds=found["seconds"])


def against_the_limit(case, what, line, text, frames):
    """The pairs a launch said against its line's limit (`-t=`), held to the role's word (`kept_count` of the
    calibration's cases, whose `kept_four` holds the same of a solve): the limit's pairs for a program that
    plays in a graph it made for the playback, more for one that keeps the graph it calibrated in and says
    its pairs from the stitcher's first output on. So a graph the application made again counts as the
    limit and fails here. Returns the limit, in pairs."""
    records = [int(at) for at in re.findall(r"^HSTREAM_AMD_FRAME sequence=\d+ time-ns=(\d+)", text, re.M)]
    steps = sorted({later - earlier for earlier, later in zip(records, records[1:])})
    assert steps and steps[0] > 0 and steps[-1] - steps[0] <= 1, (
        case.name, what, "a period between two records", steps)
    seconds = [word[3:] for word in line if word.startswith("-t=")]
    assert len(seconds) == 1, (case.name, what, "the line names its limit once", line)
    limit = math.ceil(Fraction(seconds[0]) * 10**9 / steps[0])
    word = case.context.answers["kept_count"]
    assert {"the limit": frames == limit, "more": frames > limit}[word], (
        case.name, what, "the pairs against the line's limit", frames, limit, word)
    return limit


def view_width_stop(case):
    """An interrupt inside what the base's line with another width makes, while a wrapper holds `pano_modify`;
    then the same line again. By the application the first launch leaves the request its configurator staged:
    the game pending from the stage that frames under a new owner, the width in its own settings, every
    published file as it was. The same line names the width that request asks for, so it is the request's own
    line: the request is played, the saved alignment framed again, the calibration complete under the
    request's owner. By the launcher, which makes the alignment again for another width, the stop ends the
    launch as a stopped calibration ends, and the same line calibrates."""
    case.based()
    what = "another canvas width by the line, stopped inside it"
    owner, maps = case.owner(), case.maps()
    before = case.published()
    kept = alignment(case.state / OPTIMIZED) if (case.state / OPTIMIZED).is_file() else None
    # What the line makes of the base is the role's answer for `width`.
    frames_again = case.context.views["width"][0] == "reframes"
    held = case.root / "pano-modify-is-held"
    wrapper = case.root / "held-pano-modify"
    wrapper.write_text("#!/usr/bin/env python3\nimport os, sys, time\nopen(%r, 'w').close()\ntime.sleep(20)\n"
                       "os.execvp(%r, [%r] + sys.argv[1:])\n" % (str(held), tool_named("HM_PANO_MODIFY", "pano_modify"),
                                                                  "pano_modify"))
    wrapper.chmod(0o755)
    # A reframe runs neither `pto_gen` nor `autooptimiser`; the launcher's calibration runs both.
    unsolving, called = case.unsolving() if frames_again else ({}, None)
    line = case.base_line(width=1536)
    began = time.monotonic()
    run = case.launch(line, [stop_when(held, signal.SIGINT)], dict(unsolving, HM_PANO_MODIFY=str(wrapper)))
    seconds = round(time.monotonic() - began, 1)
    text = text_of(run)
    assert held.exists(), (case.name, what, "pano_modify was not reached", text[-3000:])
    assert run.code == case.context.answers["interrupted"], (case.name, what, "the status", run.code, text[-4000:])
    assert not (case.state / "game-operation.yaml").exists(), (case.name, what, "claimed")
    assert not run.left, (case.name, what, "a process is left", run.left)
    assert "MIOpen Error" not in text, (case.name, what, "MIOpen could not keep its kernels")
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (
        case.name, what, "a failed record", text[-4000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, what, "a pair")
    state = case.state_saved() or {}
    if frames_again:
        # What the configurator staged, and nothing of the view made: the original generation stands.
        after = case.published()
        changed = sorted(name for name in set(before) | set(after) if before.get(name) != after.get(name))
        assert not changed, (case.name, what, "the launch changed what the game publishes", changed)
        request = state.get("reframe") or {}
        assert state.get("status") == "pending" and state.get("stale_from") == "canvas" and request, (
            case.name, what, "the saved state", state.get("status"), state.get("stale_from"), bool(request))
        staged = request.get("desired_owner")
        assert staged and staged != owner and state.get("invalidation_id") == staged, (
            case.name, what, "the owner of the request the configurator staged", owner, staged,
            state.get("invalidation_id"))
        asked = (request.get("desired_view") or {}).get("max_output_width")
        own = (case.saved().get("stitching") or {}).get("max_output_width")
        assert asked == 1536 and own == 1536, (
            case.name, what, "the width the request asks for and the game's own", asked, own)
    # The same line again, with the tool itself.
    again = case.launch(line, env=dict(unsolving))
    what = "the same line after the stop"
    if frames_again:
        frames = case.reframed(again, what, before, kept, staged)
        assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    else:
        case.ended_well(again, what)
        frames = case.played(again, what)
        case.solved(again, what)
        assert case.maps() != maps, (case.name, what, "the maps were not made again")
    made = case.provenance().get("max-output-width")
    assert made == "1536", (case.name, what, "the width the maps are of", made)
    return dict(frames=frames, stopped=run.code, seconds_stopped=seconds,
                again=("reframes" if frames_again else "solves"), canvas=case.provenance().get("canvas-width"))


def view_width_choice(case):
    """Another width by a line whose choices of the solve are not the game's own layers': the launcher's own
    test line, both filters on, on a game the launcher calibrated by that line (which wrote no filter into
    the game's settings, both on being what a game's file reads by itself; the layers below the line then
    give the baseline's, both off)."""
    case.based("base_filters")
    found = launch_at(case, "another canvas width by a line whose filters are not the game's own",
                      case.line(width=1536), "width_choice", 1536)
    return dict(frames=found["frames"], choice=found["did"], canvas=found["canvas"], seconds=found["seconds"])


def view_width_own(case):
    """Another width on a game the program calibrated itself, which saves no state: the configurator stages
    nothing for a game without one, the maps are not the launch's, and the alignment is made again at the new
    width."""
    what = "the calibration the case begins from"
    first = case.launch(case.base_line())
    case.ended_well(first, what)
    case.played(first, what)
    case.solved(first, what)
    assert case.state_saved() is None, (case.name, what, "the program saved a state for its own solve")
    found = launch_at(case, "another canvas width on a game with no saved state", case.base_line(width=1536),
                      "width_own", 1536)
    return dict(frames=found["frames"], own=found["did"], canvas=found["canvas"], seconds=found["seconds"])


def drawn(line):
    """A line of these cases with THE BOARD DRAWN, which every other line switches off."""
    hidden = ",pipeline.hmplaycropper.show-scoreboard=0"
    assert sum(word.count(hidden) for word in line) == 1, ("a line of the cases switches the board off once", line)
    return [word.replace(hidden, "") for word in line]


def asked_once(case, what, operator, run):
    """What a launch that made a new view and then asked for its board's corners is held to. One page, announced
    behind the record of the playback's restart. At the page the game's file holds no corners: the view's
    publication retired the ones it held, the four zeros among them. The page stood open for as long as the
    operator held its answer, which is longer than any wait the launch gives itself, and NO PAIR CAME AHEAD OF
    THE ANSWER: the launch's one committed record, which is the answer, stands behind the page and ahead of
    the first pair. The graph that plays stands at its first picture meanwhile, in a graph the application
    keeps as in one it makes again: the source's wait for its pairs does not run while the selection is
    pending, and the selection's watch holds that first picture as owed. The corners the game then holds are
    the ones chosen. Returns the page's place among the launch's lines."""
    name, lines = case.name, run.log
    assert not operator.problems, (name, what, "what the page's operator found", operator.problems,
                                   text_of(run)[-3000:])
    announced = [index for index, text in enumerate(lines) if PAGE(text)]
    assert len(announced) == 1 and operator.pages == 1, (
        name, what, "the pages announced", len(announced), operator.pages, text_of(run)[-3000:])
    restarted = [index for index, text in enumerate(lines) if text.startswith(RESTARTED)]
    assert restarted and restarted[0] < announced[0], (
        name, what, "the restart was not acknowledged before the operator was asked", restarted, announced)
    assert operator.at_page == [None], (
        name, what, "the corners the game's file held at the page", operator.at_page)
    committed = [index for index, text in enumerate(lines) if text.startswith(COMMITTED)]
    assert len(committed) == 1 and committed[0] > announced[0], (
        name, what, "the committed record, once and behind the page", committed, announced)
    pairs = [index for index, text in enumerate(lines) if text.startswith("HSTREAM_AMD_FRAME ")]
    assert pairs and pairs[0] > committed[0], (
        name, what, "a pair came ahead of the page's answer", pairs[:3], announced, committed)
    corners = harness.scoreboard_corners(case.config)
    assert corners == CHOSEN, (name, what, "the corners saved", corners)
    return dict(line=announced[0], held=case.context.held, pairs_before_answer=0)


def own_board(case, what, corners, start, graph):
    """Another canvas width by the line with a rink mask of the first frame and THE BOARD DRAWN, on a game the
    launcher calibrated at `start` with such a mask, whose file then holds `corners` for its board (nothing:
    the null a calibration leaves there). The view is framed in the graph the launch asks for, which the
    application keeps from the recording's beginning and makes again from a later start: `graph` is its own
    record's word for that. The launcher calibrates again in passes, whatever the corners.

    Where the file holds no four real points, both programs make the view and ask at one page (`asked_once`).
    Where it holds four, each program's answer is its own (the table's `own_corners`): the launcher's solve
    retires them and asks; the application refuses the launch before it takes the game, which is left as it
    was, its corners with it. Returns what was found."""
    case.based(start=start, mask_time="auto")
    assert harness.scoreboard_corners(case.config) is None, (
        case.name, what, "the corners a calibration leaves", harness.scoreboard_corners(case.config))
    if corners is not None:
        # By that key's lines alone: the rest of the game's file keeps its bytes.
        harness.write_scoreboard_corners(case.config, corners)
        assert harness.scoreboard_corners(case.config) == corners and case.owner(), (
            case.name, what, "the corners given the game", harness.scoreboard_corners(case.config))
    real = corners is not None and corners != ZEROS
    line = drawn(case.base_line(start=start, mask_time="auto", width=1536))
    operator = PageOperator(case)
    found = launch_at(case, what, line, "own_corners" if real else "width", 1536, steps=operator.steps())
    run, text = case.last_run, text_of(case.last_run)
    told = dict(did=found["did"], frames=found["frames"], canvas=found["canvas"], seconds=found["seconds"])
    if found["did"] == "refuses":
        # Nothing of the launch stood at a page, and the game's corners are the ones it held.
        assert operator.pages == 0 and not PAGE(text), (case.name, what, "a refused launch announced a page")
        assert harness.scoreboard_corners(case.config) == corners, (
            case.name, what, "the corners of a game whose launch was refused", harness.scoreboard_corners(case.config))
        return told
    told["page"] = asked_once(case, what, operator, run)
    # The application says in its restart's own record what became of the graph it framed the view in. The
    # launcher, which calibrates in passes, says no such record.
    said = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    wanted = [graph] if found["did"] == "reframes" else []
    assert said == wanted, (case.name, what, "the restart's own record of its graph", said, wanted)
    # The pairs against the line's limit: more in a graph the application keeps, whose records begin with the
    # last pair its stitcher took for the view; the limit's in a graph made for the playback, the one the
    # application makes again among them.
    if said == ["rebuild"]:
        records = [int(at) for at in re.findall(r"^HSTREAM_AMD_FRAME sequence=\d+ time-ns=(\d+)", text, re.M)]
        period = min(later - earlier for earlier, later in zip(records, records[1:]))
        seconds = [word[3:] for word in line if word.startswith("-t=")]
        told["limit"] = math.ceil(Fraction(seconds[0]) * 10**9 / period)
        assert len(seconds) == 1 and found["frames"] == told["limit"], (
            case.name, what, "the pairs against the line's limit", found["frames"], told["limit"])
    else:
        told["limit"] = against_the_limit(case, what, line, text, found["frames"])
    return dict(told, graph=(said[0] if said else "passes"))


def own_boards(case, what, corners):
    """`own_board` in both graphs: from the recording's beginning on this case's game, and from the cases' own
    start, which lies behind it, on a second game."""
    kept = own_board(case, what + ", from the recording's beginning", corners, "0", "kept")
    other = Case(case.context, case.name + "_again")
    try:
        again = own_board(other, what + ", from a later start", corners, case.context.start, "rebuild")
    finally:
        calibration.keep_game(other)
    return dict(frames=kept["frames"] + again["frames"], kept=kept, again=again)


def page_in_passes(case, what, sinks):
    """Another canvas width by the line with THE BOARD DRAWN, on the base, whose rink mask is of a selected
    time: the view is framed in a pass of its own by the application and the alignment made again in passes by
    the launcher, and the graph that plays, which is handed no corners, asks at one page (`asked_once`). With
    `sinks`, those stand on the line in the place of the sink that discards: the graph that plays writes and
    shows, behind the page's answer. Returns what was found."""
    case.based()
    assert harness.scoreboard_corners(case.config) is None, (
        case.name, what, "the corners a calibration leaves", harness.scoreboard_corners(case.config))
    line, env = drawn(case.base_line(width=1536)), None
    if sinks:
        line, env = with_outputs(case, line, sinks)
    operator = PageOperator(case)
    found = launch_at(case, what, line, "width", 1536, env=env, steps=operator.steps())
    run, text = case.last_run, text_of(case.last_run)
    told = dict(did=found["did"], frames=found["frames"], canvas=found["canvas"], seconds=found["seconds"],
                page=asked_once(case, what, operator, run))
    # Passes are no graph the application kept or made again: it says no such record.
    said = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    assert not said, (case.name, what, "the view was framed in the graph the line asks for", said)
    if sinks:
        names, drew = under(case, run, what, found["frames"], sinks)
        told.update(archives=names, drawn=drew)
        # Under a preview the channel's first picture is shown behind the page's answer.
        ready = [index for index, entry in enumerate(run.log)
                 if entry.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in entry]
        committed = next(index for index, entry in enumerate(run.log) if entry.startswith(COMMITTED))
        assert all(index > committed for index in ready), (
            case.name, what, "a first picture was shown before the page was answered", ready, committed)
    return told


def view_page_outputs(case):
    """The selector's page behind a view framed again IN PASSES, on three sets of sinks, each a launch with no
    manifest on a game of its own: into the sink that discards, into the role's archives alone, and under a
    preview alone. The base's line with another canvas width and the board drawn, on the base, whose rink mask
    is of a selected time. The page is left open and answered, no pair comes ahead of its answer, an archive
    then holds a picture for each pair the run said, and the preview's channel says its first picture once."""
    what = "a view framed in passes before a board that asks"
    found = dict(discards=page_in_passes(case, what + ", into the sink that discards", None))
    for name, sinks in (("archives", case.context.answers["archives"]), ("preview", "RENDER")):
        other = Case(case.context, case.name + "_" + name)
        try:
            found[name] = page_in_passes(other, what + ", " + (
                "into archives alone" if name == "archives" else "under a preview"), sinks)
        finally:
            calibration.keep_game(other)
    return dict(found, frames=sum(found[name]["frames"] for name in ("discards", "archives", "preview")))


def view_own_page(case):
    """A view framed in the graph the launch asks for, before a board whose corners are nobody's: the base's
    line with another width, a rink mask of the first frame and the board drawn, on a game whose file holds
    no corners. By the application the view is framed in that graph, which it keeps from the recording's
    beginning and makes again from a later start; by the launcher the alignment is made again in passes. The
    cropper of the graph that plays has no corners and asks at its first picture: one page, which the case
    leaves open for longer than a launch gives any wait of its own, and no pair comes ahead of its answer."""
    return own_boards(case, "a view framed in the launch's own graph, the board's corners nobody's", None)


def view_own_zeros(case):
    """`view_own_page` on a game whose file holds the four zeros, which switch a board off: the launch's
    settings hold no four real points, so the cropper of the graph the view is framed in is handed none, and
    the view's publication retires the zeros with the output they stood for. The page comes as it does for
    corners that are nobody's."""
    return own_boards(case, "a view framed in the launch's own graph, the four zeros in the game's file", ZEROS)


def view_own_corners(case):
    """`view_own_page` on a game whose file holds FOUR REAL CORNERS, which is each program's own (the table's
    `own_corners`). The launcher calibrates again in passes: the solve retires the corners, the graph that
    plays is handed none and asks at one page. The application would frame the view in the graph the launch
    asks for, whose cropper is handed the launch's corners when that graph is made and keeps them: it would
    ask nobody and draw the board at corners of the view the launch replaces. So the application refuses the
    launch before it takes the game, in both graphs, and the game is left as it was."""
    return own_boards(case, "a view framed in the launch's own graph, four real corners in the game's file",
                      REAL_CORNERS)


def saved_under(case, what, sinks, panorama=False):
    """The saved request of the width played by the desktop's line with `sinks` on it."""
    began = time.monotonic()
    found = play_saved(case, "width", what, panorama=panorama, sinks=sinks)
    return dict(frames=found["frames"], canvas=found["canvas"], mask=found["mask"], archives=found["archives"],
                drawn=found["drawn"], seconds=round(time.monotonic() - began, 1))


def view_saved_outputs(case):
    """The desktop's Play of a saved view edit with the role's archives on its line and under the desktop's
    preview, with a rink mask of a selected time: the view is framed again and the mask made in two passes
    into nothing, and the launch's own graph, the third, writes and shows. One file for each archive, with a
    picture for each pair the run said; the preview draws into no window and its sound goes to a device that
    plays nothing."""
    return saved_under(case, "a saved view edit played into archives and under a preview",
                       case.context.answers["archives"] + ",RENDER")


def view_saved_managed(case):
    """The desktop's Play of a saved view edit with an export on, which is a managed run: the staged request
    of the width played by the desktop's line under a manifest, with the role's archives and the desktop's
    preview on it. The view is framed again and the mask made in two passes into nothing; the launch's own
    graph writes and shows, and the run publishes one file for each archive under one number."""
    began = time.monotonic()
    what = "a saved view edit played in a managed run"
    found = play_saved(case, "width", what, sinks=case.context.answers["archives"] + ",RENDER", managed=True)
    return dict(frames=found["frames"], canvas=found["canvas"], mask=found["mask"], published=found["archives"],
                drawn=found["drawn"], seconds=round(time.monotonic() - began, 1))


def view_saved_archive(case):
    """The same into the role's archives alone."""
    return saved_under(case, "a saved view edit played into archives", case.context.answers["archives"])


def view_saved_preview(case):
    """The same under the preview alone: no file is written."""
    return saved_under(case, "a saved view edit played under a preview", "RENDER")


def view_monitor(case):
    """The desktop's Play of the stitched panorama of a game whose view edit is saved, under its window: the
    panorama's line makes no mask, so the view is framed in the line's own graph, which the application makes
    again for the playback (the launch begins after the recording's start); the stitched monitor shows the
    playback, into no window here, and no file is written."""
    return saved_under(case, "a saved view edit on the panorama's line under the stitched monitor", "RENDER",
                       panorama=True)


def kept_there(case, what, line, text, frames):
    """What a launch from the recording's start that made its calibration in the graph its line asks for is held
    to for that graph: the application says in its restart's own record that it kept the graph, and plays on in
    it, so its pairs run past the line's limit; the launcher, which calibrates in passes, says no such record
    and says the limit's pairs. Returns the limit, in pairs."""
    limit = against_the_limit(case, what, line, text, frames)
    said = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    wanted = ["kept"] if case.context.answers["kept_count"] == "more" else []
    assert said == wanted, (case.name, what, "the restart's own record of its graph", said, wanted)
    return limit


def view_monitor_kept(case):
    """`view_monitor` from the recording's start: the desktop's Play of the stitched panorama of a game whose
    view edit is saved, under its window, as the window writes it with its Playback start as shipped. The
    panorama's line makes no mask, so the view is framed in the line's own graph; from the recording's start,
    not paced, the application keeps that graph and goes on playing in it, with the stitched monitor on it,
    whose first picture has the size of the canvas the view was framed to. The launcher frames in a pass of its
    own and plays. No file is written."""
    began = time.monotonic()
    what = "a saved view edit on the panorama's line under the stitched monitor, in the graph that goes on playing"
    found = play_saved(case, "width", what, panorama=True, sinks="RENDER", start="0")
    limit = kept_there(case, what, case.last_line, text_of(case.last_run), found["frames"])
    return dict(frames=found["frames"], limit=limit, canvas=found["canvas"], mask=found["mask"],
                archives=found["archives"], drawn=found["drawn"], seconds=round(time.monotonic() - began, 1))


def view_width_monitor_kept(case):
    """Another canvas width by the panorama's line, from the recording's start, under the stitched monitor. The
    application's configurator stages the view edit itself and its stitcher frames the saved alignment again in
    the graph the line asks for, which the application keeps and goes on playing in, with the monitor on it;
    the launcher makes the alignment again in passes of its own and plays. The monitor's first picture has the
    size of the canvas at the new width. No file is written."""
    case.based(start="0")
    what = "another canvas width by the panorama's line, in the graph that goes on playing, under the monitor"
    line, env = with_outputs(case, case.base_line("--stitching-calibration-only", start="0", width=1536), "RENDER",
                             panorama=True)
    found = launch_at(case, what, line, "width", 1536, env=env, panorama=True)
    names, drew = under(case, case.last_run, what, found["frames"], "RENDER", panorama=True)
    limit = kept_there(case, what, line, text_of(case.last_run), found["frames"])
    return dict(frames=found["frames"], limit=limit, width=found["did"], canvas=found["canvas"], archives=names,
                drawn=drew, seconds=found["seconds"])


def view_width_kept_preview(case):
    """`view_width_kept` under Program's preview: another canvas width by Program's line with a rink mask of the
    first frame, from the recording's start. The application frames the saved alignment again and makes the
    mask in the graph the line asks for, which it keeps and goes on playing in, with Program's preview on it;
    the launcher solves in passes of its own and plays. Program is shown once. No file is written.

    The application's launch has the scoreboard layout's variable at a directory of the case's own, as every
    launch of the application's has in these cases and as a desktop gives every native launch
    (AmdPromptCases.py, Case.launch), and this one is paused once, behind Program's first picture, as a
    desktop pauses it: the command, the acknowledgment, the process stopped for a while, and the resume; the
    run then plays to its end, which is its line's limit of two seconds, so that the pause falls well inside
    the playback. The game's file holds no corners (the base's board is off and nobody chose any), so the
    cropper of the kept graph was handed none: the pause keeps a description with the cropper's sentence, and
    no picture. (Over four real corners the launch is refused before the game is claimed: the cropper would
    keep the picture inside the corners of the view the launch replaces. CalibrationLaunch.h,
    CornersOfTheViewReplaced.) Held of it beside the rest: the pause and its resume acknowledged, each once;
    no pair said between the acknowledgment and the request of the resume; the pause the description names;
    and the directory empty behind the run. The launcher's launch is as it was, a quarter of a second with no
    variable and no pause (the table's `paused_layout`)."""
    case.based(start="0", mask_time="auto")
    what = "another canvas width by the line, in the graph that goes on playing, under Program's preview"
    line, env = with_outputs(case, case.base_line(start="0", mask_time="auto", width=1536), "RENDER")
    sentence = case.context.views["paused_layout"]
    if sentence is None:
        found = launch_at(case, what, line, "width", 1536, env=env)
    else:
        base, pace = calibration.commands(), case.context.pace
        # The directory every launch of the application's is given, which is its user's alone.
        kept = case.layout_frames()
        line = ["-t=2" if word.startswith("-t=") else word for word in line]
        assert line.count("-t=2") == 1, (case.name, what, "the line names its limit once", line)
        seen = {}

        def keeps(process, found):
            seen["kept"] = calibration.kept_picture(kept)
            for path in kept.iterdir():
                path.unlink()
            return base.stand_still(pace.still)(process, found)

        def acknowledged(text):
            # A pause the program says has failed is acknowledged by no line: the wait for one ends here.
            assert not text.startswith("runtime process pause failed"), (
                case.name, what, "the pause failed", text.strip())
            return text == base.prepared(1)

        steps = [("HSTREAM_PREVIEW channel=program status=ready ", "@process-pause 1"), (acknowledged, keeps),
                 (base.After(pace.quiet), "@process-resume 1"), (base.resumed(1), None)]
        found = launch_at(case, what, line, "width", 1536, env=dict(env, **{calibration.LAYOUT_FRAMES: str(kept)}),
                          steps=steps, commanded=True)
        sent, text = case.last_sent, text_of(case.last_run)
        assert len(sent.taken) == len(steps), (case.name, what, "the run stopped answering at step", len(sent.taken),
                                               text[-3000:])
        assert "runtime process pause failed" not in text, (case.name, what, "the pause failed", text[-2000:])
        told = [entry for entry in case.last_run.log if entry.startswith("HSTREAM_PROCESS_PAUSE ")]
        assert told == [base.prepared(1), base.resumed(1)], (case.name, what, "the acknowledgments", told)
        paused = [entry for _, entry in sent.log[sent.taken[1][1]:sent.taken[2][1]]
                  if entry.startswith("HSTREAM_AMD_FRAME ")]
        assert not paused, (case.name, what, "a pair was said while the process was paused", paused[:2])
        files, described, size = seen["kept"]
        assert files == ["frame.json"] and size is None and (described or {}).get("error") == sentence, (
            case.name, what, "what the pause kept of a game without corners: the cropper's sentence and no picture",
            files, described, size)
        # A description names the pause it was kept at, by the number its command gave.
        assert described.get("generation") == "1", (
            case.name, what, "the pause the kept description names", described.get("generation"))
        assert not sorted(kept.iterdir()), (case.name, what, "the launch kept more behind its pause",
                                           sorted(path.name for path in kept.iterdir()))
    names, drew = under(case, case.last_run, what, found["frames"], "RENDER")
    limit = kept_there(case, what, line, text_of(case.last_run), found["frames"])
    return dict(frames=found["frames"], limit=limit, width=found["did"], canvas=found["canvas"], archives=names,
                drawn=drew, seconds=found["seconds"], kept=sentence)


def view_width_outputs(case):
    """Another canvas width by the line with a rink mask of the first frame, on a launch that begins after the
    recording's start, with the role's archives and a preview on its line. The application frames the saved
    alignment again in the launch's own graph, retires that graph with every output closed and makes it
    again for the playback; the launcher solves in passes of their own. Each writes one file for each archive,
    with the playback's pairs, and shows Program once."""
    case.based(mask_time="auto")
    what = "another canvas width by the line, in a graph that is made again, under outputs"
    sinks = case.context.answers["archives"] + ",RENDER"
    line, env = with_outputs(case, case.base_line(mask_time="auto", width=1536), sinks)
    found = launch_at(case, what, line, "width", 1536, env=env)
    names, drew = under(case, case.last_run, what, found["frames"], sinks)
    return dict(frames=found["frames"], width=found["did"], canvas=found["canvas"], archives=names, drawn=drew,
                seconds=found["seconds"])


def view_stop_outputs(case):
    """An interrupt inside a reframe on a line with the role's archives and a preview: no archive is left, the
    original generation and the request are kept, and the next Play writes and shows."""
    return view_stop(case, case.context.answers["archives"] + ",RENDER")


def view_tool_fails_outputs(case):
    """A reframe whose `pano_modify` fails on a line with the role's archives and a preview: the same."""
    return view_tool_fails(case, case.context.answers["archives"] + ",RENDER")


def view_review_outputs(case):
    """A view edit under its review on a line with the role's archives and a preview: the leveling and the crop
    are asked in the pass that frames, and the launch's own graph then writes and shows."""
    return view_review(case, case.context.answers["archives"] + ",RENDER")


def view_width_managed(case):
    """The desktop's Play with an export on is a managed run: the window makes a run and its manifest whenever
    an archive is enabled (and for the telemetry alone where it records and no export is on, which no case of
    the view edit's is). Another canvas width by the line on the base, under a manifest, with the role's
    archives and a preview on the line: the application frames the saved alignment again in two passes into
    nothing and the launcher solves in passes of its own; the launch's own graph then writes and shows, and
    the run publishes. Its receipt says complete, its working directory is gone, and the game holds one file
    for each archive, with a picture for each pair the run said."""
    return width_managed(case, "another canvas width by the line, in a managed run",
                         case.context.answers["archives"] + ",RENDER")


def view_width_managed_archives(case):
    """The same into the role's archives alone, which is the desktop's Play with an export on and no preview:
    no channel is shown, and the run publishes one file for each archive. A pass that prepares has one sink that
    discards, whatever the line's sinks are, and an archive's own sink stands in the launch's last graph alone."""
    return width_managed(case, "another canvas width by the line, in a managed run into archives alone",
                         case.context.answers["archives"])


def width_managed(case, what, sinks):
    """Another canvas width by the line on the base, as a managed run with `sinks` on the line. Returns what
    was found: the pairs, what the launch did, the canvas, what the run published and, under a preview, the
    pictures the channel drew."""
    case.based()
    line, env = with_outputs(case, case.base_line(width=1536), sinks)
    command, managed = case.managed(line)
    found = launch_at(case, what, command, "width", 1536, env=env)
    published = case.published_run(managed, what, found["frames"], sinks)
    shows = "RENDER" in sinks.split(",")
    drew = calibration.shown(case, case.last_run, what, "program") if shows else None
    return dict(frames=found["frames"], width=found["did"], canvas=found["canvas"], published=published,
                drawn=drew, seconds=found["seconds"])


def view_own_managed(case):
    """The same in the launch's own graph: another canvas width by the line with a rink mask of the first
    frame, on a launch that begins after the recording's start, as a managed run. The application frames the
    saved alignment again in the graph the line asks for, retires it with every output closed and makes it
    again for the playback, which the run publishes; the launcher solves in passes of its own."""
    return own_managed(case, "another canvas width by the line, in a graph that is made again, in a managed run")


def view_own_managed_recording(case):
    """That managed run with the telemetry on, as the desktop's export has it wherever its recording's box is
    on, which the baseline's settings make its first state. The graph the application frames in is Program's
    own, with a play tracker that opens the run's database: the application stops that play tracker when it
    retires the graph and retires what it opened, and the graph it makes again records the playback. The
    launcher solves in passes, which track nothing. Either publishes its archives and one database under one
    number: one run in it, complete, with a sample for each pair the run said, the first at the first pair."""
    return own_managed(case, "another canvas width by the line, in a graph that is made again, in a managed run "
                       "that records", records=True)


def own_managed(case, what, records=False):
    """Another canvas width by the line with a rink mask of the first frame, on a launch that begins after the
    recording's start, as a managed run with the role's archives and a preview on the line; with `records` the
    line has the telemetry on. Returns what was found."""
    case.based(mask_time="auto")
    sinks = case.context.answers["archives"] + ",RENDER"
    recording = ["--options=telemetry.enabled=1", "--options=hstream_ui.job.capture_telemetry=true"] if records else []
    line, env = with_outputs(case, case.base_line(*recording, mask_time="auto", width=1536), sinks)
    command, managed = case.managed(line)
    found = launch_at(case, what, command, "width", 1536, env=env)
    published = case.published_run(managed, what, found["frames"], sinks)
    database = case.published_database(managed, what, case.last_run, found["frames"]) if records else None
    drew = calibration.shown(case, case.last_run, what, "program")
    told = dict(frames=found["frames"], width=found["did"], canvas=found["canvas"], published=published,
                drawn=drew, seconds=found["seconds"])
    return dict(told, database=database) if records else told


def make_base(context, directory, whole=False):
    """The game every staged request begins from: the calibration cases' game, calibrated by the AMD launcher
    under an owner by the base's line, its saved state copied to `directory`/_hockeymon with its files' times.
    With `whole` the line names no width limit: the maps are of the whole canvas. Returns what was made."""
    case = Case(context, "base")
    # The base's line is the launcher's test line without its two filters of the control points: the launcher
    # saves the calibration's claim with the filters its line named and does not write them into the game's
    # settings, and the desktop then reads the baseline's, which has both off: Save refuses to stage a view
    # edit of a calibration whose claim is not what the game's settings give ("Stitching backend choices were
    # superseded for this calibration generation: filtering expected ..., reserved ..."). Every other choice
    # of that line is the baseline's or is saved with the game.
    program = context.cli if context.answers["state"] == "always" else context.launcher
    assert program, ("the base is calibrated by the AMD launcher: name it with --launcher=PATH",)
    run = case.launch([program] + case.base_line(width=None if whole else 2048)[1:])
    case.ended_well(run, "the base's calibration")
    case.played(run, "the base's calibration", answers=calibration.ANSWERS["launcher"])
    state = case.state_saved() or {}
    assert state.get("status") == "complete" and state.get("invalidation_id"), (
        "the base is not a calibration saved complete under an owner", state.get("status"))
    place = Path(directory)
    place.mkdir(parents=True, exist_ok=True)
    shutil.copytree(case.state, place / "_hockeymon", symlinks=True)
    return dict(base=str(place), owner=state["invalidation_id"], maps=sorted(case.published()))


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("no such case", name)
    assert name not in NOT_PLAYED.get(context.role, {}), (
        name, "not played by this program: " + NOT_PLAYED.get(context.role, {}).get(name, ""))
    case = Case(context, name)
    began = time.monotonic()
    try:
        found = globals()[name](case)
    finally:
        calibration.keep_game(case)
    found.update(case=name, role=context.role, seconds_in_all=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    finalizer = next((a.split("=", 1)[1] for a in arguments if a.startswith("--finalizer=")), None)
    base = next((a.split("=", 1)[1] for a in arguments if a.startswith("--base=")), None)
    whole = next((a.split("=", 1)[1] for a in arguments if a.startswith("--base-whole=")), None)
    arguments = [a for a in arguments
                 if a != "--one" and not a.startswith(("--launcher=", "--finalizer=", "--base=", "--base-whole="))]
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    role = "one" if application else "launcher"
    names = arguments[2:] or [name for name in CASES if name not in NOT_PLAYED.get(role, {})]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    control = os.environ.get("HSTREAM_AMD_TEST_CONTROL")
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-view-edit-cases-") as scratch:
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot,
                          launcher=str(Path(launcher).resolve()) if launcher else None,
                          finalizer=str(Path(finalizer).resolve()) if finalizer else None,
                          staged=os.environ.get("HSTREAM_AMD_TEST_STAGED"),
                          control=control_of(control) if control else None)
        if base or whole:
            print(json.dumps(make_base(context, base or whole, whole=bool(whole))), flush=True)
            return 0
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
