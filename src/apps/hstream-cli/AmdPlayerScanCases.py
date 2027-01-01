#!/usr/bin/env python3
"""The player scan's cases, for the AMD launcher and for the one application.

    AmdPlayerScanCases.py CLI [--one --launcher=LAUNCHER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). The cases are the launcher's own scan test's (AmdPlayerFrameScanTest.py), as
functions of a program and its role: the player frame scan of Stitching Experiments from a place in the
recording and from a calibration reference that wraps to Playback start, what a scan leaves in the game it
reads, and what a program refuses to scan.

ONE BASELINE. Every case but one scans one game: a private recording that holds the two cameras and nothing
else, made of links, which ordinary Play of the AMD launcher calibrates once, with its rink mask. The case
`turned` scans a second such game, calibrated the same way under a user configuration that turns its
stitched output, so that its saved rink mask is of the turned output. In the one
application's role that launcher is LAUNCHER: one baseline, calibrated once by the launcher and scanned by
both programs, is what makes two programs' reports comparable. A case that needs LAUNCHER and is not given
it fails by name.

ONE LINE. A scan's line is the desktop's form, and names no setting its baseline was calibrated with but the
two the desktop puts there: the stitcher's `show`, and the control points' selection the baseline's
calibration saved. What the launcher's own test gives every line as options (the matcher, the filtering, one
frame pair, the canvas, the mask's frame, the detector) is the user configuration every launch of the cases
is given (HSTREAM_USER_CONFIG_SNAPSHOT, written here), so that a scan reads its baseline's calibration with
no option that names it. Both programs are given the same line.

What both programs are held to alike is written once. Where the answer is a program's own, the case names
what each says (ANSWERS): those are the differences between the two, and nothing else is.

In the one application's role the launcher scans beside it where a report can be compared (`plain`,
`wrapped`): the same line, into a report of its own, and the two reports are the same bytes. That holds
under one compiled detector, which the two programs have where they share the model cache
(HSTREAM_AMD_TEST_MODEL_CACHE) and MIOpen's (MIOPEN_CUSTOM_CACHE_DIR): give both.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game whose saved settings list the two cameras'
recordings (only that list is read), HSTREAM_AMD_TEST_START_SECONDS, of a place with twelve seconds of
recording behind it, Hugin's tools and the rink model for the baselines, and PyYAML. With
HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch. With
HSTREAM_AMD_TEST_KEEP, a directory, what the cases write (the baseline, the reports, the user configuration)
is made there and stays, and a baseline that is there already, complete, is scanned as it is and not
calibrated again: one baseline for the runs of a day. Without a case's name every case of the program's role
is played.

amd_player_scan_case_test plays every case against a stand-in program (AmdPlayerScanStandIn.py): no GPU.
"""

from collections import namedtuple
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time

import yaml


def lifecycle():
    """The lifecycle harness, whose helpers the cases share (AmdProgramLifecycleTest.py, beside this file)."""
    if not hasattr(lifecycle, "module"):
        spec = importlib.util.spec_from_file_location(
            "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
        lifecycle.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(lifecycle.module)
    return lifecycle.module


CASES = ["plain", "again", "replay", "stale_environment", "wrapped", "no_interval", "no_count", "cache_off",
         "cancel", "needs_calibration", "turned"]

# What the baseline is calibrated with, as the launcher's own scan test calibrates its own: the user
# configuration of every launch.
SETTINGS = {
    "stitching": {
        "control_point_matcher": "akaze-hamming",
        "control_point_filtering": {"epipolar_ransac": True, "homography_consistency": True},
        "calibration_frame_count": 1,
        "max_output_width": 2048,
        "rink_mask_frame_time": "-00:00:01",
    },
    "telemetry": {"enabled": 0},
    "pipeline": {
        "hmplaycropper": {"show-scoreboard": 0},
        "hmaudio": {"enable": 0},
        "primary-gie": {"config-file": "config_infer_yolov8_hockey.yaml"},
    },
}
# Another canvas than the baseline's: a launch that ordinary Play would calibrate first.
OTHER_CANVAS = 1536
# The rotation of the second baseline's stitched output. Its float is not the number its text names (17.3 is
# 17.299999 as a float), so a report that said the stitcher's float would say another text than one that says
# the angle the launch's settings resolve.
TURNED_DEGREES = 17.3
INTERVAL_MS, FRAMES, SECONDS = 500, 2, 4
RECORD = re.compile(r"^HSTREAM_PLAYER_FRAME_SCAN observations=(\d+) selected=(\d+) report=(.+)$", re.M)
# The compiled detector program a launch loaded or built, by its key in the model cache.
PROGRAM = re.compile(r"^MIGraphX cache (?:hit|miss): ([0-9a-f]+)$", re.M)
WRAPPING = re.compile(r"^HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=(\d+)$", re.M)
CANCELLED = "Player frame scan cancelled before completion"
NEEDS_CALIBRATION = "Player frame scanning requires a completed baseline calibration"
NEEDS_CACHE = "enable runtime.amd.model_cache"
# How the one application's start-up refuses a launch, and the status it ends such a launch with.
NOT_YET = "The AMD application does not yet support "
START_UP = " (hm::application::StartUp)"
REFUSED_LAUNCH = 78

# What each program says where the answer is its own.
#   refused       the status of a scan the program refuses: the launcher's is its failed launch's, behind the
#                 game's claim, which it gives back; the application's start-up refuses before the game is
#                 claimed, with its own status and its own words around the reason
#   untouched     whether a refused scan leaves every path of the game as it was, its times included: the
#                 application's start-up reads the game and writes nothing. The launcher claims the game and
#                 gives it back, and is held to the game's saved state
#   no_interval   a scan's line that names no interval. The launcher takes the launch's settings' own
#                 (`scans`). The application has a number of its own, so the two programs would read one line
#                 as two scans: to the application's start-up it is no line (`no line`)
#   no_count      the same for the number of pairs to select: the launcher takes the settings' calibration
#                 frame count, which for this baseline is one and no count a scan selects, and refuses the
#                 launch by its arguments (`arguments`); to the application it is no line
#   cancelled     the status of a scan that an interrupt stopped: the signal's for the launcher; the
#                 application's is its cancelled run's, as on NVIDIA
#   settings      what of the game's saved settings a scan leaves: the launcher writes none (`bytes`); the
#                 application's configurator saves the document it read, so the document is the same and its
#                 spelling may not be (`document`). And it saves one key of its own making where the game
#                 has none: it resolves the cameras' optics at every launch and saves whether they are frozen
#                 (`stitching.auto_input_lens_frozen`), which the launcher's calibration leaves out. A game
#                 without the key is read here as one that says false, which is what the configurator
#                 writes: a scan that froze them has changed the game
ANSWERS = {
    "launcher": dict(refused=1, untouched=False, no_interval="scans", no_count="arguments",
                     cancelled=128 + signal.SIGINT, settings="bytes"),
    "one": dict(refused=REFUSED_LAUNCH, untouched=True, no_interval="no line", no_count="no line", cancelled=1,
                settings="document"),
}

Run = namedtuple("Run", "code log left")


def play(args, env, patience, interrupt_at=None):
    """One launch in a session of its own: its status, what it printed, and the processes of its session that
    are left when it has ended. With `interrupt_at`, a line's beginning: an interrupt two seconds after that
    line, as the desktop's Stop sends one. A launch ends with the test that made it
    (AmdProgramLifecycleTest.py, launched_apart)."""
    process = lifecycle().launched_apart(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True, env=env)
    lines = []
    try:
        if interrupt_at is not None:
            for line in process.stdout:
                lines.append(line)
                if line.startswith(interrupt_at):
                    break
            else:
                process.wait(timeout=patience)
                return Run(process.returncode, "".join(lines), [])
            time.sleep(2)
            assert process.poll() is None, ("the launch ended before it could be interrupted", "".join(lines)[-4000:])
            process.send_signal(signal.SIGINT)
        rest, _ = process.communicate(timeout=patience)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        rest, _ = process.communicate()
        raise AssertionError(("the launch did not end", args, ("".join(lines) + rest)[-4000:]))
    # A program executes itself again when it selects its runtime, so what is left is told by the session.
    listed = subprocess.run(["ps", "-o", "pid=,stat=", "--sid", str(process.pid)], capture_output=True,
                            text=True).stdout.splitlines()
    left = [fields[0] for fields in (line.split() for line in listed) if len(fields) == 2 and "Z" not in fields[1]]
    return Run(process.returncode, "".join(lines) + rest, left)


def clean_environment():
    """The caller's environment without what would make a run a desktop's, a managed job's or a
    calibration's, or name a runner of the launcher's."""
    env = os.environ.copy()
    for name in ("HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID",
                 "HSTREAM_UI_PREVIEW_RINK_MAP", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
                 "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "HSTREAM_CALIBRATION_PENDING",
                 "HSTREAM_CALIBRATION_INVALIDATION_ID", "HSTREAM_CALIBRATION_START_STAGE",
                 "HSTREAM_AMD_PROGRAM_RUNNER", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"):
        env.pop(name, None)
    return env


class Context:
    """What the cases are played with: the program and its role, where the cameras' recordings are, the
    second a launch starts at, where to write, and the launcher beside the one application. The baseline is
    made at the first case that reads it, and the plain scan's report at the first case that compares with
    it, so a case can be played alone."""

    def __init__(self, cli, application, source, start, directory, launcher=None, patience=900, settings=None):
        self.cli, self.application, self.launcher = cli, application, launcher
        # The user configuration of every launch of this baseline, which it is calibrated with.
        self.settings = settings or SETTINGS
        self.second = None
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.source, self.start, self.directory = Path(source), start, Path(directory)
        self.patience = patience
        self.cameras = yaml.safe_load((self.source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
        self.root = self.directory / "games"
        self.game = self.root / "baseline"
        self.state = self.game / "_hockeymon"
        self.reports = self.directory / "reports"
        self.report = self.reports / "scan.yaml"
        self.snapshot = self.directory / "user-configuration.yaml"
        self.calibrated = False
        self.selection = None
        self.first = None
        self.kept = 0

    def at(self):
        return "--start-time=" + self.start

    def environment(self, more=None):
        env = clean_environment()
        # The launches keep their diagnostics sessions with the cases' own files, not in the account's.
        env.update(HM_GAME_DIR=str(self.root), HM_OUTPUT_WORK_DIR=str(self.directory / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=str(self.snapshot), XDG_STATE_HOME=str(self.directory / "state"))
        env.update(more or {})
        return env

    def line(self, program, *extra):
        """A launch of the baseline into the sink that discards, by `program`. The model cache is the one the
        test is given, by an option both programs take on every line."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        named = ["--options=runtime.amd.model_cache.directory=" + cache] if cache else []
        return [program, "-g", self.game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", *named, *extra]

    def scan_line(self, program, report, *where, seconds=SECONDS, interval_ms=INTERVAL_MS, frames=FRAMES,
                  options=()):
        """A scan's line as the desktop writes one: its two settings, the report, the two numbers where the
        line names them, the search's seconds, and where the scan starts."""
        named = ["--options=pipeline.hmstitcher.show=0",
                 "--options=stitching.control_point_selection=" + self.selection]
        named += ["--options=" + option for option in options]
        numbers = ([] if interval_ms is None else ["--stitching-player-scan-interval-ms=%d" % interval_ms]) + (
            [] if frames is None else ["--stitching-player-scan-frame-count=%d" % frames])
        return self.line(program, *named, "--stitching-player-scan-output=" + str(report), *numbers,
                         "-t=%d" % seconds, *where)

    def launch(self, args, env=None, **more):
        run = play(args, self.environment(env), self.patience, **more)
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%02d-%s.log" % (self.kept, self.role)).write_text(" ".join(args) + "\n" + run.log)
        assert not run.left, ("a launch left processes behind", run.left, run.log[-2000:])
        assert not (self.state / "game-operation.yaml").exists(), ("the game is still claimed", run.log[-2000:])
        return run

    def baseline(self):
        """The one baseline: ordinary Play of the launcher calibrates the two cameras and prepares the rink
        mask. Once."""
        if self.calibrated:
            return
        calibrates = self.launcher if self.application else self.cli
        assert calibrates, ("player scan", "the one application's cases scan a baseline the launcher calibrated: "
                            "give --launcher=LAUNCHER")
        self.reports.mkdir(parents=True, exist_ok=True)
        self.snapshot.write_text(yaml.safe_dump({"schema": 1, "source_path": "", "values": self.settings}))
        kept = (self.state / "config.yaml").exists()
        if not kept:
            for side in ("left", "right"):
                for chapter in self.cameras[side]:
                    path = self.source / chapter
                    destination = self.game / (path.relative_to(self.source) if path.is_relative_to(self.source)
                                               else path.name)
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.symlink_to(path.resolve(strict=True))
            run = self.launch(self.line(calibrates, self.at(), "-t=0.25"))
            assert run.code == 0, ("baseline", "ordinary Play calibrates the baseline", run.code, run.log[-6000:])
        saved = yaml.safe_load((self.state / "config.yaml").read_text())
        calibration = ((saved or {}).get("hstream_ui") or {}).get("stitching_calibration") or {}
        # A baseline an earlier run left (HSTREAM_AMD_TEST_KEEP) is scanned as it is, where it is complete.
        assert calibration.get("status") == calibration.get("rink_mask_status") == "complete", (
            "baseline", "the kept baseline is not a completed calibration" if kept
            else "ordinary Play left no completed calibration", calibration)
        # The control points' selection the calibration saved, as the stitching library reads a saved
        # calibration's: the game's own setting, else its claim's, else the one from before the setting.
        claim = calibration.get("backend_generation") or {}
        self.selection = ((saved.get("stitching") or {}).get("control_point_selection")
                          or (claim.get("control_point_selection")
                              if claim.get("invalidation_id") == calibration.get("invalidation_id") else None)
                          or "legacy")
        self.calibrated = True

    def turned(self):
        """A second baseline, whose stitched output is turned: the same cameras, calibrated once by the
        launcher's ordinary Play under a user configuration that names the rotation, in a directory of its
        own beside the first baseline's. Every launch of it is given that configuration, so a scan's line of
        it names no rotation, as the desktop's scan of a game that saves one names none."""
        if self.second is None:
            settings = json.loads(json.dumps(SETTINGS))
            settings["stitching"]["post_stitch_rotate_degrees"] = TURNED_DEGREES
            self.second = Context(self.cli, self.application, self.source, self.start, self.directory / "turned",
                                  launcher=self.launcher, patience=self.patience, settings=settings)
            # Its launches' logs are kept beside the first baseline's, under numbers of their own.
            self.second.kept = 50
        return self.second

    def saved_state(self):
        """The baseline a scan reads: its artifacts by name and size, its saved settings as the program's
        role holds them, and its generation."""
        artifacts = {path.name: path.stat().st_size for path in self.state.iterdir()
                     if path.is_file() and not path.name.startswith(".") and path.name != "manifest.json"}
        settings = (self.state / "config.yaml").read_bytes()
        if self.answers["settings"] == "document":
            settings = yaml.safe_load(settings)
            artifacts.pop("config.yaml")
            if isinstance(settings, dict):
                stitching = settings.setdefault("stitching", {})
                if isinstance(stitching, dict):
                    stitching.setdefault("auto_input_lens_frozen", False)
        return artifacts, settings, (self.state / "stitching_generation_id").read_bytes()

    def listing(self):
        """Every path of the game with its kind, its size, its time and, for a file, its bytes: two listings
        are equal where a launch made, removed, wrote and touched nothing."""
        entries = {}
        for path in sorted(self.game.rglob("*")):
            info = path.lstat()
            entry = [info.st_mode, info.st_size, info.st_mtime_ns]
            if path.is_file() and not path.is_symlink():
                entry.append(hashlib.sha256(path.read_bytes()).hexdigest())
            entries[str(path.relative_to(self.game))] = entry
        return entries

    def left_reports(self):
        return sorted(path.name for path in self.reports.iterdir())


def scan(context, name, *where, program=None, report=None, env=None, seconds=SECONDS, interval_ms=INTERVAL_MS,
         sampled_ms=INTERVAL_MS, options=()):
    """One scan that must succeed, change nothing in the game and leave its report and nothing beside it.
    `sampled_ms` is the interval the scan must have sampled at, whether its line named it or not."""
    context.baseline()
    report = report or context.report
    before = context.saved_state()
    report.unlink(missing_ok=True)
    run = context.launch(context.scan_line(program or context.cli, report, *where, seconds=seconds,
                                           interval_ms=interval_ms, options=options), env)
    log = run.log
    assert run.code == 0, (name, "the scan ends with status 0", run.code, log[-6000:])
    records = RECORD.findall(log)
    assert len(records) == 1, (name, "one record of the scan", records, log[-4000:])
    observations, selected, path = records[0]
    assert Path(path) == report and sorted(p.name for p in report.parent.iterdir()) == [report.name], (
        name, "the report and nothing beside it", path, sorted(p.name for p in report.parent.iterdir()))
    assert int(observations) == seconds * 1000 // sampled_ms and int(selected) == FRAMES, (
        name, "the observations and the pairs selected", records)
    assert context.saved_state() == before, (name, "a scan changed the game it read")
    assert "HSTREAM_CALIBRATION" not in log, (name, "a scan calibrates nothing", log[-4000:])
    saved = yaml.safe_load(report.read_text())
    plan = saved["plan"]
    assert saved["observation_count"] == int(observations) and not saved["unavailable_reason"], (name, saved)
    assert plan["settings"]["frame_count"] == FRAMES and plan["settings"]["interval_ns"] == sampled_ms * 10**6, (
        name, plan["settings"])
    assert plan["settings"]["duration_ns"] == seconds * 10**9, (name, plan["settings"])
    assert len(plan["selected"]) == FRAMES and plan["selected"][0]["timeline_pts_ns"] == 0, (name, plan["selected"])
    # Each selected pair is one chapter of each camera, named by the file the game's link leads to.
    linked = {str(path.resolve()): path.name for path in context.game.iterdir() if path.is_symlink()}
    sides = {Path(chapter).name: side for side in ("left", "right") for chapter in context.cameras[side]}
    for chosen in plan["selected"]:
        cameras = chosen["cameras"]
        chapters = [linked.get(camera["path"]) for camera in cameras]
        assert len(cameras) == 2 and None not in chapters and sorted(
            sides[chapter] for chapter in chapters) == ["left", "right"], (
                name, "a selected pair is a chapter of each camera", cameras)
    identities = plan["context"]
    for key in ("detector_identity", "detector_model_identity", "detector_runtime_identity", "rink_mask_sha256"):
        assert re.fullmatch(r"[0-9a-f]{64}", identities[key]), (name, key, identities[key])
    assert re.fullmatch(r"raise=[-0-9.e]+;lower=[-0-9.e]+;strict=1", identities["fieldmask_settings"]), (
        name, identities["fieldmask_settings"])
    # The runtime identity is of the program this launch ran, which its model cache named when it loaded it:
    # once for each graph a scan builds, and the same one each time.
    programs = set(PROGRAM.findall(log))
    assert len(programs) == 1, (name, "one compiled detector", sorted(programs), log[-4000:])
    ran = hashlib.sha256(("player-detector-runtime-migraphx-v1:program:" + programs.pop()).encode()).hexdigest()
    assert identities["detector_runtime_identity"] == ran, (
        name, "the runtime identity is the loaded program's", identities["detector_runtime_identity"], ran)
    return log, saved


def beside(context, name, ours, *where, **more):
    """In the one application's role: the launcher's scan of the same line into a report of its own, which
    is `ours`, the application's report, byte for byte. Nothing in the launcher's role."""
    if not context.application:
        return None
    theirs = context.directory / "reports-launcher" / "scan.yaml"
    theirs.parent.mkdir(exist_ok=True)
    scan(context, name + ", by the launcher", *where, program=context.launcher, report=theirs, **more)
    same = theirs.read_bytes() == ours
    assert same, (name, "the two programs' reports differ", first_difference(theirs.read_text(), ours.decode()))
    return same


def first_difference(theirs, ours):
    """The first line two reports differ in: its number, the launcher's and the application's."""
    theirs, ours = theirs.splitlines(), ours.splitlines()
    for index, (left, right) in enumerate(zip(theirs, ours)):
        if left != right:
            return index + 1, left, right
    return min(len(theirs), len(ours)) + 1, "the reports are of %d and %d lines" % (len(theirs), len(ours))


def first_report(context):
    """The plain scan's report, which the cases that scan the same again compare with. Scanned once."""
    if context.first is None:
        _, context.plain = scan(context, "plain", context.at())
        context.first = context.report.read_bytes()
    return context.first


def refusal(context, name, reason, *where, no_line=False, **more):
    """A scan the program refuses: its status, the reason in its words, no record, no report, the game as it
    was and given back. `no_line` is a line the one application's start-up does not read as a launch at all."""
    context.baseline()
    answers = context.answers
    before, listed = context.saved_state(), context.listing()
    context.report.unlink(missing_ok=True)
    run = context.launch(context.scan_line(context.cli, context.report, *where, **more))
    log = run.log
    assert run.code == answers["refused"], (name, "the status of a refused scan", run.code, log[-4000:])
    assert reason in log and not RECORD.search(log), (name, "the reason, and no record of a scan", reason, log[-4000:])
    if context.application:
        said = [line for line in log.splitlines() if line.startswith(NOT_YET)]
        assert len(said) == 1 and said[0].endswith(START_UP), (name, "the start-up's one refusal", said, log[-4000:])
        assert ("starting a launch: " in said[0]) == no_line, (name, "whether the line is a launch's", said[0])
    assert not context.left_reports(), (name, "a refused scan left a report", context.left_reports())
    assert context.saved_state() == before, (name, "a refused scan changed the game")
    if answers["untouched"]:
        assert context.listing() == listed, (name, "a launch the start-up refused touched the game")
    return log


def plain_case(context, name):
    """A scan from a place in the recording, as a command line asks for it: eight observations of four
    seconds at half a second, two pairs selected, the first the anchor."""
    first_report(context)
    identities = context.plain["plan"]["context"]
    assert "scan_clock" not in identities and int(identities["decode_anchor_ns"]) == round(
        float(context.start) * 10**9), (name, "the anchor is where the line starts", identities)
    same = beside(context, name, context.first, context.at())
    print(json.dumps(dict(case=name, role=context.role, observations=context.plain["observation_count"],
                          selected=len(context.plain["plan"]["selected"]), same_as_launcher=same)), flush=True)


def again_case(context, name):
    """A second launch reads the same frames with the same compiled detector: the same report, byte for
    byte."""
    first = first_report(context)
    scan(context, name, context.at())
    assert context.report.read_bytes() == first, (name, "two scans of one baseline differ")
    print(json.dumps(dict(case=name, role=context.role, same=True)), flush=True)


def replay_case(context, name):
    """Historical telemetry would replace the detector. A scan reads the detector whatever the launch's
    settings say of a replay."""
    first = first_report(context)
    scan(context, name, context.at(), options=["telemetry.reuse.mode=detections"])
    assert context.report.read_bytes() == first, (name, "a scan under telemetry reuse differs")
    print(json.dumps(dict(case=name, role=context.role, same=True)), flush=True)


def stale_environment_case(context, name):
    """A scan belongs to no calibration run. A shell that still exports another calibration's run would
    otherwise have the rink filter refuse this baseline's own mask as superseded."""
    first = first_report(context)
    stale = dict(HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="features",
                 HSTREAM_CALIBRATION_INVALIDATION_ID="another-calibration-run")
    scan(context, name, context.at(), env=stale)
    assert context.report.read_bytes() == first, (name, "a scan under another calibration's environment differs")
    print(json.dumps(dict(case=name, role=context.role, same=True)), flush=True)


def wrapped_case(context, name):
    """The desktop's form: the search starts at a reference near the recording's end and goes on from
    Playback start, in a second pass of the same process."""
    first_report(context)
    where = ("--stitching-player-scan-reference=-00:00:02",
             "--stitching-player-scan-playback-start=" + time.strftime("%H:%M:%S", time.gmtime(float(context.start))))
    log, wrapped = scan(context, name, *where)
    passes = WRAPPING.findall(log)
    assert passes == [str(int(float(context.start)) * 10**9)], (name, "one wrap, to Playback start", passes)
    identities, plain = wrapped["plan"]["context"], context.plain["plan"]["context"]
    assert identities["scan_clock"] == "wrapped-elapsed-v1", (name, identities)
    for key in ("detector_identity", "detector_model_identity", "detector_runtime_identity", "rink_mask_sha256",
                "fieldmask_settings", "baseline_generation", "output_generation"):
        assert identities[key] == plain[key], (name, "the wrapped scan's and the plain scan's", key)
    same = beside(context, name, context.report.read_bytes(), *where)
    context.report.unlink()
    print(json.dumps(dict(case=name, role=context.role, passes=2, same_as_launcher=same)), flush=True)


def no_interval_case(context, name):
    """A scan's line that names no interval. The launcher takes the launch's settings' own, here a second, so
    half the samples. To the one application it is no line: the two programs would read it as two scans."""
    option = "hstream_ui.stitching_experiments.scan_interval_ms=1000"
    if context.answers["no_interval"] == "scans":
        scan(context, name, context.at(), interval_ms=None, sampled_ms=1000, options=[option])
        context.report.unlink()
    else:
        refusal(context, name, "starting a launch: ", context.at(), no_line=True, interval_ms=None, options=[option])
    print(json.dumps(dict(case=name, role=context.role, answer=context.answers["no_interval"])), flush=True)


def no_count_case(context, name):
    """A scan's line that names no count. The launcher takes the settings' calibration frame count, which for
    this baseline is one: no count a scan can select, so the launch is refused instead of scanning for some
    other. To the one application it is no line."""
    if context.answers["no_count"] == "arguments":
        refusal(context, name, "Invalid player scan arguments", context.at(), frames=None)
    else:
        refusal(context, name, "starting a launch: ", context.at(), no_line=True, frames=None)
    print(json.dumps(dict(case=name, role=context.role, answer=context.answers["no_count"])), flush=True)


def cache_off_case(context, name):
    """The detector is identified by its compiled program, which the model cache names: a launch whose
    settings turn the cache off is not scanned."""
    refusal(context, name, NEEDS_CACHE, context.at(), options=["runtime.amd.model_cache.enable=false"])
    print(json.dumps(dict(case=name, role=context.role, status=context.answers["refused"])), flush=True)


def needs_calibration_case(context, name):
    """A launch that ordinary Play would calibrate first, here for another canvas limit, is not scanned, and
    the baseline is not calibrated again either."""
    refusal(context, name, NEEDS_CALIBRATION, context.at(),
            options=["stitching.max_output_width=%d" % OTHER_CANVAS])
    print(json.dumps(dict(case=name, role=context.role, status=context.answers["refused"])), flush=True)


def cancel_case(context, name):
    """An interrupt while the scan's graph reads the recording: no report, whole or partial, the game as it
    was and given back, and the status of the program's role."""
    context.baseline()
    before = context.saved_state()
    context.report.unlink(missing_ok=True)
    # The stitcher names itself once it has loaded the saved maps for the scan's graph.
    run = context.launch(context.scan_line(context.cli, context.report, "--start-time=0", seconds=300),
                         interrupt_at="HSTREAM_STITCHER class=")
    log = run.log
    assert "HSTREAM_STITCHER class=" in log, (name, "the scan's graph never loaded its maps", log[-4000:])
    assert run.code == context.answers["cancelled"], (name, "the status of a cancelled scan", run.code, log[-4000:])
    assert CANCELLED in log and not RECORD.search(log), (name, "the cancellation, and no record", log[-4000:])
    assert not context.left_reports(), (name, "a cancelled scan left a report", context.left_reports())
    assert context.saved_state() == before, (name, "a cancelled scan changed the game it read")
    print(json.dumps(dict(case=name, role=context.role, status=run.code)), flush=True)


def turned_case(context, name):
    """A scan of a game whose stitched output is turned: the second baseline, scanned at its own rotation. The
    report says the angle the launch's settings resolve, as the launcher's scan says it, and not the float
    the application's stitcher holds for it; in the one application's role the launcher scans beside it and
    the two reports are the same bytes. A scan of that baseline at another rotation would turn its saved
    output, which makes the rink mask again: the one application refuses it before the game is claimed, as a
    scan of a game that would be calibrated first."""
    turned = context.turned()
    _, saved = scan(turned, name, turned.at())
    said = saved["plan"]["context"]["output_rotation_degrees"]
    assert said == "%f" % TURNED_DEGREES, (
        name, "the report says the rotation the launch's settings resolve", said, "%f" % TURNED_DEGREES)
    same = beside(turned, name, turned.report.read_bytes(), turned.at())
    if context.application:
        refusal(turned, name + ", at another rotation", NEEDS_CALIBRATION, turned.at(),
                options=("stitching.post_stitch_rotate_degrees=0",))
    print(json.dumps(dict(case=name, role=context.role, rotation=said, same_as_launcher=same)), flush=True)


def play_case(context, name):
    played = {"plain": plain_case, "again": again_case, "replay": replay_case,
              "stale_environment": stale_environment_case, "wrapped": wrapped_case, "no_interval": no_interval_case,
              "no_count": no_count_case, "cache_off": cache_off_case, "cancel": cancel_case,
              "needs_calibration": needs_calibration_case, "turned": turned_case}
    if name not in played:
        raise AssertionError(("player scan", "no such case", name))
    played[name](context, name)


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    application = "--one" in rest
    launcher = next((os.path.abspath(word[len("--launcher="):]) for word in rest if word.startswith("--launcher=")),
                    None)
    cases = [word for word in rest if word != "--one" and not word.startswith("--launcher=")] or CASES
    # A test that is not given its game has launched nothing, and says so: it does not pass.
    missing = [name for name in ("HM_GAME_DIR", "HSTREAM_AMD_TEST_GAME_ID", "HSTREAM_AMD_TEST_START_SECONDS")
               if not os.environ.get(name)]
    if missing:
        print("player scan: not given " + ", ".join(missing) + ": no case was played", file=sys.stderr)
        return 2
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]

    def played_in(directory):
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], directory,
                          launcher=launcher)
        for name in cases:
            play_case(context, name)
        print(json.dumps(dict(played=len(cases), role=context.role)), flush=True)
        return 0

    kept = os.environ.get("HSTREAM_AMD_TEST_KEEP")
    if kept:
        # What the cases write is made there and stays; a baseline that is there is not calibrated again.
        os.makedirs(kept, exist_ok=True)
        return played_in(kept)
    with tempfile.TemporaryDirectory(prefix="amd-player-scan-") as directory:
        return played_in(directory)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
