#!/usr/bin/env python3
"""The view edit, as cases for the AMD launcher and for the one application.

    AmdViewEditCases.py CLI SNAPSHOT [--one --launcher=LAUNCHER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT, LAUNCHER and the environment are the calibration's cases' own
(AmdCalibrationCases.py), with one variable more: HSTREAM_AMD_TEST_STAGED, a directory that holds the saved
requests the desktop staged, each as PLAN/_hockeymon.

A view is the panorama's projection, its framing and its width limit. On a completed calibration whose
mapping is Hugin's, a change of the view alone is saved as a request beside the calibration
(`hstream_ui.stitching_calibration.reframe`, the state pending from the stage `canvas`), and the next launch
frames the saved alignment again: the projection, the maps, the seam and the panorama are made again with
`pano_modify`, the control points and the lenses are kept, and neither `pto_gen` nor `autooptimiser` runs
(docs/preserve-stitching-alignment-design.md).

A request is staged by the desktop's own Save and by nothing here: the desktop's opt-in case
(SavedViewEditE2E.h) makes one edit through the Stitched controls of a copy of the reference game, offscreen
and with no play, and what Save leaves is a staged state. A case copies one into a game of its own, with its
files' times, and plays it by the desktop's line: the completion a desktop asks for, the stage, the owner by
the line and in the environment, and the two numbers the desktop holds the calibration to. Such a line names
no matcher, no filter, no count and no width: a saved request is played as it was saved. The staged plans are
the classes of the saved-view edits (docs/amd-gpu.md): `width`, `in_process` (a projection the in-process
renderer takes), `tools` (one it declines, which `nona` and `enblend` render), `crop` and `leveling`.

The canvas width by an option is the one setting of a view a calibrating line may name, and it needs no
desktop: on a game calibrated in the case, the launcher's own test line with another width.

What both programs are held to alike is written once. Where the answer is each program's own, the case names
what each says (ANSWERS): those are the differences between the two, and nothing else is. In the one
application's role a case that plays a staged request also plays a copy of it by the launcher and compares
what the two published.

amd_view_edit_case_test plays every case against a stand-in program (AmdViewEditStandIn.py): no GPU.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import sys
import tempfile
import threading
import time
import traceback

import yaml

import AmdCalibrationCases as calibration
import AmdPromptCases as prompts
from AmdCalibrationCases import MASK, SOLVE, text_of
from AmdPromptCases import CROP, CROPPED, KEEP, LEVEL, LEVELED, Operator

CASES = ["view_saved", "class_in_process", "class_tools", "class_crop", "class_leveling", "view_stop",
         "view_tool_fails", "view_review", "view_width", "view_width_kept"]

# The cases a role does not play, each with why.
NOT_PLAYED = {}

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

# What each program says where the answer is its own. READ FROM THE CODE until a launch has said it: the
# launcher's row is corrected from its control, the application's from its first launches.
#   interrupted  the status of a launch whose reframe an interrupt stopped: the calibration cases' own answer
#                (the signal's for the launcher, 1 for the application)
#   tool_fails   the status of a launch whose `pano_modify` fails, and whether it says a failed record
#   mask_after   what the saved state says of the rink mask once a request was played on the panorama's line
#                with no mask asked: `omitted` by the launcher, `pending` by the application, as on NVIDIA
#   width        another canvas width by the line on a game calibrated under an owner: the launcher
#                calibrates again under a new owner (`solves`); the application's configurator stages a
#                request itself, under a new owner, and frames the saved alignment again (`reframes`)
#   width_own    the same line on a game the program calibrated itself, which saves no state: nothing for the
#                launcher, whose every calibration has one; the application makes the alignment again at
#                that width (`solves`)
ANSWERS = {
    "launcher": dict(tool_fails=(1, True), mask_after="omitted", width=("solves",), width_own=None),
    "one": dict(tool_fails=(13, True), mask_after="pending", width=("reframes",), width_own=("solves",)),
}


def digest(path):
    hashed = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            hashed.update(block)
    return hashed.hexdigest()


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


class Context(prompts.Context):
    def __init__(self, *arguments, staged=None, **named):
        super().__init__(*arguments, **named)
        self.views = ANSWERS[self.role]
        self.staged = Path(staged) if staged else None


class Case(prompts.Case):
    """One case's game. A staged game is the reference game's saved state with a request; a game calibrated
    in the case is the calibration cases' own."""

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
        """The published files as they stand: each one's hash."""
        return {name: digest(self.state / name) for name in PUBLISHED + [IDENTITY] if (self.state / name).is_file()}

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

    def reframed(self, run, what, before, kept, owner, mask=True, answers=None, review=False):
        """A launch that framed the saved alignment again and played: a reframe's stages and none of a
        solver's, each complete and once, and the mask's after them where one is made; the alignment kept (the
        control points and the lenses of the optimized project, the input project and both stills, byte for
        byte); the view made again (every map, the seam, the panorama, the provenance and the identity are
        new); and a calibration saved as complete under `owner`, with no request left. Returns the pairs."""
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
        assert not changed, (self.name, what, "the reframe did not make again", changed)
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


def play_saved(case, plan, what, panorama=False, extra_env=None):
    """One staged request played by the desktop's line, by the program under test: Program's line, which makes
    the rink mask, or the panorama's alone, which makes none. Returns what was found: the pairs, the canvas
    made, what the saved state says of the mask, and what the launch published."""
    request = case.stage(plan)
    owner = request["desired_owner"]
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    unsolving, called = case.unsolving()
    env = case.desk_view(owner, **unsolving, **(extra_env or {}))
    run = case.launch(case.view_line("--clean-expected-invalidation-id=" + owner, panorama=panorama), env=env)
    frames = case.reframed(run, what, before, kept, owner, mask=not panorama)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    made = case.provenance()
    asked = request.get("desired_view") or {}
    if asked.get("max_output_width"):
        assert int(made.get("canvas-width", "0")) <= int(asked["max_output_width"]), (
            case.name, what, "the canvas is wider than the request's limit", made.get("canvas-width"), asked)
    return dict(frames=frames, canvas="%sx%s" % (made.get("canvas-width"), made.get("canvas-height")),
                mask=(case.state_saved() or {}).get("rink_mask_status"), published=case.published())


def compared(case, plan, what, same, panorama=False):
    """A staged request played by the program under test and, where that is the one application, a copy of
    it by the launcher: `same` are the published files the two have to agree on, byte for byte."""
    found = play_saved(case, plan, what, panorama=panorama)
    result = dict(frames=found["frames"], canvas=found["canvas"], mask=found["mask"])
    if case.context.application and case.context.launcher:
        other = Case(case.context, case.name + "_launcher")
        role = Context(case.context.launcher, False, case.context.source, case.context.start, case.context.directory,
                       case.context.snapshot, launcher=case.context.launcher, staged=case.context.staged)
        role.kept = case.context.kept
        other.context = role
        theirs = play_saved(other, plan, what + ", by the launcher", panorama=panorama)
        case.context.kept = role.kept
        differ = sorted(name for name in same if found["published"].get(name) != theirs["published"].get(name))
        assert not differ, (case.name, what, "the two programs published other bytes", differ)
        result.update(launcher_canvas=theirs["canvas"], same=len(same), of=len(PUBLISHED))
    return result


def view_saved(case):
    """The desktop's Play of a saved view edit, the width limit brought from none to 2048: the request is
    played as it was saved, into the sink that discards, with a rink mask of a selected time, so the view is
    framed again in a pass of its own, the mask is made in the next, and the game is played. Every published
    file is the launcher's byte for byte: the in-process renderer made the maps."""
    return compared(case, "width", "a saved view edit played", PUBLISHED)


def class_in_process(case):
    """A projection the in-process renderer takes (Cylindrical), with the width limit."""
    return compared(case, "in_process", "a projection rendered in process", PUBLISHED)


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


def view_stop(case):
    """An interrupt inside a reframe, while a wrapper holds `pano_modify`: the launch ends with the program's
    own status for a stopped calibration and says no failed record; the original generation and the request
    are kept; and the next Play, with the tool itself, completes the view."""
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
    began = time.monotonic()
    run = case.launch(line, [stop_when(held, signal.SIGINT)], case.desk_view(owner, HM_PANO_MODIFY=str(wrapper),
                                                                             **unsolving))
    assert held.exists(), (case.name, what, "pano_modify was not reached", text_of(run)[-3000:])
    unframed(case, run, case.context.answers["interrupted"], what, before, request, failed=False)
    seconds = round(time.monotonic() - began, 1)
    again = case.launch(line, env=case.desk_view(owner, **unsolving))
    frames = case.reframed(again, "the Play after a stopped reframe", before, kept, owner)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    return dict(frames=frames, stopped=run.code, seconds_stopped=seconds)


def view_tool_fails(case):
    """A reframe whose `pano_modify` fails: the launch ends failed, with the library's words for a tool's
    status and the program's own status; no file changed and the request is kept; and the next Play, with the
    tool itself, completes the view."""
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
    run = case.launch(line, env=case.desk_view(owner, HM_PANO_MODIFY=str(failing), **unsolving))
    assert TOOL_FAILED in text_of(run), (case.name, what, "the tool's failure is not said", text_of(run)[-3000:])
    unframed(case, run, status, what, before, request, failed=said)
    again = case.launch(line, env=case.desk_view(owner, **unsolving))
    frames = case.reframed(again, "the Play after a failed reframe", before, kept, owner)
    assert not called.exists(), (case.name, what, "pto_gen or autooptimiser was called")
    return dict(frames=frames, failed=run.code)


def view_review(case):
    """A view edit under its review: the saved state asks for the review (`review_pending`, as the desktop
    leaves it for a view whose leveling and crop are to be looked at again), and the desktop then sets the
    leveling's and the crop's variables. The reframe asks both, once each and in that order, in the directory
    its record names; the operator's angles and crop are the view the game then holds; the alignment is kept
    as in every reframe."""
    what = "a view edit under its review"
    request = case.stage("width")
    owner = request["desired_owner"]
    case.mark(review_pending="true")
    before, kept = case.published(), alignment(case.state / OPTIMIZED)
    unsolving, called = case.unsolving()
    env = case.desk_view(owner, HSTREAM_RINK_LEVELING_FLOW="1", HSTREAM_PROJECTION_CROP_FLOW="1", **unsolving)
    run, operator = case.prompted(case.view_line("--clean-expected-invalidation-id=" + owner),
                                  dict(leveling=[LEVEL], crop=[CROP]), env)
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
    return dict(frames=frames, prompts=operator.prompts())


def other_width(case, start, mask_time, what):
    """The launcher's own test line with another canvas width than the one the game was calibrated at, on a
    game calibrated in the case under an owner, and on one the program calibrated itself."""
    answers = case.context.views
    found = {}
    for kind in ("owned", "own"):
        answer_ = answers["width"] if kind == "owned" else answers["width_own"]
        if answer_ is None:
            continue
        game = case if kind == "owned" else Case(case.context, case.name + "_own")
        more = [] if mask_time is None else ["--options=stitching.rink_mask_frame_time=" + mask_time]
        # The game the case begins from: calibrated by the program under test, or by the launcher where the
        # game is to have an owner and the program saves none for a solve of its own.
        premise = game.line(*more, start=start)
        if kind == "owned" and case.context.answers["state"] != "always":
            assert case.context.launcher, (game.name, "this case begins from a calibration saved under an owner: "
                                           "name the AMD launcher with --launcher=PATH")
            premise = [case.context.launcher] + premise[1:]
        first = game.launch(premise)
        game.ended_well(first, what + ": the calibration the case begins from")
        owner, maps = game.owner(), game.maps()
        assert bool(owner) == (kind == "owned"), (game.name, what, "the premise's owner", owner)
        before = game.published()
        kept = alignment(game.state / OPTIMIZED) if (game.state / OPTIMIZED).is_file() else None
        unsolving, called = game.unsolving()
        line = game.line(*more, start=start, width=1536)
        if answer_[0] == "reframes":
            run = game.launch(line, env=unsolving)
            frames = game.reframed(run, what, before, kept, None)
            assert not called.exists(), (game.name, what, "pto_gen or autooptimiser was called")
            assert game.owner() and game.owner() != owner, (
                game.name, what, "the owner of the view", owner, game.owner())
        else:
            run = game.launch(line)
            game.ended_well(run, what)
            frames = game.played(run, what)
            game.solved(run, what)
            assert game.maps() != maps, (game.name, what, "the maps were not made again")
            assert bool(game.owner()) == (kind == "owned") and (kind == "own" or game.owner() != owner), (
                game.name, what, "the owner after the calibration", owner, game.owner())
        made = game.provenance()
        assert made.get("max-output-width") == "1536", (game.name, what, "the width the maps are of", made)
        found[kind] = dict(answer=answer_[0], frames=frames, canvas=made.get("canvas-width"))
    return dict(frames=sum(entry["frames"] for entry in found.values()),
                **{kind: entry["answer"] for kind, entry in found.items()},
                canvas={kind: entry["canvas"] for kind, entry in found.items()})


def view_width(case):
    """A view's choice a layer changed: the canvas width by an option, on a calibrated game, with a rink mask
    of a selected time, so whatever the launch makes it makes in passes of their own."""
    return other_width(case, None, None, "another canvas width by the line")


def view_width_kept(case):
    """The same where the launch begins at the recording's start with a mask of the first frame: what the
    application makes it makes in the graph the launch asks for, which it then keeps; a reframe there sizes
    its canvas while the graph stands. Into the sink that discards."""
    return other_width(case, "0", "auto", "another canvas width by the line, in the graph that goes on playing")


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
    arguments = [a for a in arguments if a != "--one" and not a.startswith("--launcher=")]
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    role = "one" if application else "launcher"
    names = arguments[2:] or [name for name in CASES if name not in NOT_PLAYED.get(role, {})]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-view-edit-cases-") as scratch:
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot,
                          launcher=str(Path(launcher).resolve()) if launcher else None,
                          staged=os.environ.get("HSTREAM_AMD_TEST_STAGED"))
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
