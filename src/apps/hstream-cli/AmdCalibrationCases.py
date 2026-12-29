#!/usr/bin/env python3
"""The calibration's cases, for the AMD launcher and for the one application.

    AmdCalibrationCases.py CLI SNAPSHOT [--one] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT is the user configuration every launch is given
(HSTREAM_USER_CONFIG_SNAPSHOT), as the launcher's own calibration test is given one. The cases are that test's
(AmdOnePassCalibrationTest.py), as functions of a program and its role, each on a game of its own so that a
case can be played alone: a private recording that holds the two cameras and nothing else, made of links.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game whose saved settings list the two cameras'
recordings (only that list is read), HSTREAM_AMD_TEST_START_SECONDS, Hugin's tools, the rink model, ffmpeg and
PyYAML. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.
Without a case's name every case is played, and the test fails at its end with the cases that failed.

amd_calibration_case_test plays every case against a stand-in program (AmdCalibrationStandIn.py): no GPU.
"""

from collections import namedtuple
import json
import os
from pathlib import Path
import queue
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback

import yaml

from AmdOnePassCalibrationTest import check_db_restart_edit, launch, request_owner_stop, set_saved_scalar
from AmdProgramLifecycleTest import clean_environment

CASES = ["fresh", "pending", "stale", "missing_file", "mask_only", "retimed", "stopped", "owner_stopped",
         "restart", "kept", "restart_edit", "forced", "reference", "owner", "with_mask", "desk_pending"]

# The stages of a solve and of a rink mask, by the names the stitcher's records give them.
SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
MASK = "rink-mask"

# What each program says where the answer is the launcher's own.
#   stale          a game whose project file is newer than the maps made from it: what the program does
#                  (`refuses` with a status and words, or `calibrates`)
#   pending_owner  whether a calibration left pending keeps its owner when a launch finishes it
#   restart        the records of a calibration's end and of the playback that follows it, in their order: the
#                  launcher says that its playback starts and that it has restarted; the application says the
#                  second alone, as NVIDIA's does
#   restart_edit   who holds a game that is edited while its playback restarts: the launcher's own check of
#                  its four edits (AmdOnePassCalibrationTest.check_db_restart_edit), which holds the launcher's
#                  records and the words of its three refusals. What the application says of those edits is its
#                  own lines' to say, and no launch of it has played them: nothing stands here until one has.
ANSWERS = {
    "launcher": dict(stale=("refuses", 1, "Program requires compatible saved stitching artifacts"),
                     pending_owner="kept",
                     restart=[("calibration", "complete"), ("playback-restart", "started"),
                              ("playback-restart", "complete")],
                     restart_edit=check_db_restart_edit),
    "one": dict(stale=("calibrates",), pending_owner="kept",
                restart=[("calibration", "complete"), ("playback-restart", "complete")],
                restart_edit=None),
}

# What a launch says where it is given another owner than the pending calibration's: the stitching library's
# words, which both programs' reservations end with.
SUPERSEDED = "Stitching invalidation was superseded"

Run = namedtuple("Run", "code log left")


def text_of(run):
    return "".join(run.log)


def play(args, env, steps=(), patience=900):
    """One launch, read to its end. `steps` are (when, act) pairs, each taken once, in the order given: `when`
    is a text a line begins with, or a function of a line that returns something true for it; `act` is called
    with the process. Returns the exit code, every line, and the processes the launch left behind: it is
    started in a session of its own, and whatever still runs in that session when it has ended is one. A run
    that outlives `patience` seconds is killed, and that fails."""
    process = subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1, start_new_session=True)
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

    def __init__(self, cli, application, source, start, directory, snapshot, patience=900):
        self.cli, self.application = cli, application
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.source, self.start, self.directory = Path(source), start, Path(directory)
        self.snapshot, self.patience = snapshot, patience
        self.cameras = yaml.safe_load((self.source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
        self.kept = 0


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
        mask of a selected time, on this case's game."""
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        named = ["--options=runtime.amd.model_cache.directory=" + cache] if cache else []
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

    def generation(self):
        return (self.state / "stitching_generation_id").read_bytes()

    def mark(self, **values):
        """Writes values of the saved calibration's state, each as text, every other byte of the settings as
        it was."""
        text = self.config.read_text()
        for key, value in values.items():
            text = set_saved_scalar(text, ["hstream_ui", "stitching_calibration", key], value)
        self.config.write_text(text)

    def calibrated(self):
        """This case's game calibrated by the program under test, with the launcher's own test line: where a
        case begins from a saved calibration. Returns that launch's text."""
        run = self.launch(self.line())
        self.ended_well(run, "the calibration the case begins from")
        self.played(run, "the calibration the case begins from")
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

    def played(self, run, what, tracks=True):
        """A launch that calibrated and then played: the records of a calibration's end and of the playback
        that follows, in their order and each once, as the program says them; no pair before the calibration is
        complete; pairs, as many records as the last one counts; and a calibration that is saved as complete.
        Returns the pairs."""
        text = text_of(run)
        records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
        assert records == self.context.answers["restart"], (self.name, what, "the restart's records", records)
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
        assert summary, (self.name, what, "the last record", text[-3000:])
        counted, observed = int(summary[1]), int(summary[2])
        assert (observed > 0) == tracks, (self.name, what, "the track observations", observed)
        # A graph that prepares the calibration says no pair: the first one is the playback's.
        first = text.find("HSTREAM_AMD_FRAME ")
        complete = text.index("HSTREAM_CALIBRATION stage=calibration status=complete")
        assert first > complete, (self.name, what, "a pair was reported before the calibration was complete")
        frames = len(re.findall(r"^HSTREAM_AMD_FRAME ", text, re.M))
        assert frames == counted > 0, (self.name, what, "the pairs", frames, counted)
        assert self.calibration()["status"] == "complete", (self.name, what, "the saved state", self.calibration())
        return frames

    def stages(self, run):
        """The stages a launch's records name, in the order they first appear, with each one's last status."""
        last = {}
        for name, status in re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text_of(run), re.M):
            if name not in ("calibration", "playback-restart"):
                last[name] = status
        return last

    def solved(self, run, what, mask=True):
        """The launch made the alignment: every stage of a solve, each ended complete, in their order; and the
        mask's stage after them where one is made."""
        last = self.stages(run)
        expected = SOLVE + ([MASK] if mask else [])
        assert list(last) == expected and set(last.values()) == {"complete"}, (self.name, what, "the stages", last)

    def masked(self, run, what):
        """The launch made the rink mask alone."""
        last = self.stages(run)
        assert last == {MASK: "complete"}, (self.name, what, "the stages of a mask alone", last)


def fresh(case):
    """A game that holds the two cameras and nothing else is calibrated and played."""
    run = case.launch(case.line())
    case.ended_well(run, "a new game")
    frames = case.played(run, "a new game")
    case.solved(run, "a new game")
    saved = case.saved()
    calibration = saved["hstream_ui"]["stitching_calibration"]
    assert calibration["rink_mask_status"] == "complete" and calibration["invalidation_id"], (case.name, calibration)
    frame = saved["rink"]["mask_frame"]
    assert frame["selection"] == "-00:00:01" and len(frame["sources"]) == 2, (case.name, "the mask's frame", frame)
    assert case.generation(), (case.name, "the generation's identity")
    assert not any(path.suffix.lower() == ".mp4" and not path.is_symlink() for path in case.root.rglob("*")), (
        case.name, "an archive was written")
    return dict(frames=frames, owner=calibration["invalidation_id"])


def pending(case):
    """A calibration that was left pending from its first stage, its files still there, as a desktop leaves one
    it has published and not cleaned yet: the launch removes that generation's files and makes it again."""
    case.calibrated()
    owner, generation = case.calibration()["invalidation_id"], case.generation()
    case.mark(status="pending", rink_mask_status="pending", stale_from="input", artifacts_invalidated="false")
    run = case.launch(case.line())
    case.ended_well(run, "a pending game")
    frames = case.played(run, "a pending game")
    case.solved(run, "a pending game")
    calibration = case.calibration()
    assert calibration["rink_mask_status"] == "complete", (case.name, calibration)
    assert case.generation() != generation, (case.name, "the maps were not made again")
    kept = calibration["invalidation_id"] == owner
    assert kept == (case.context.answers["pending_owner"] == "kept"), (
        case.name, "the owner", owner, calibration["invalidation_id"])
    return dict(frames=frames, owner_kept=kept)


def stale(case):
    """A game whose project file is newer than the maps made from it."""
    case.calibrated()
    named, generation = case.calibration()["invalidation_id"], case.generation()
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
        assert case.generation() == generation and case.calibration()["invalidation_id"] == named, (
            case.name, "the calibration was replaced")
        return dict(frames=0, answer=answer[0])
    # The application: its configurator finds the game stale, and the application calibrates it.
    case.ended_well(run, "a stale game")
    frames = case.played(run, "a stale game")
    case.solved(run, "a stale game")
    assert case.generation() != generation, (case.name, "the maps were not made again")
    return dict(frames=frames, answer=answer[0])


def missing_file(case):
    """A game whose saved state says complete and whose alignment lacks a file is calibrated again."""
    case.calibrated()
    generation = case.generation()
    (case.state / "seam_file.png").unlink()
    run = case.launch(case.line())
    case.ended_well(run, "a missing file")
    frames = case.played(run, "a missing file")
    case.solved(run, "a missing file")
    assert (case.state / "seam_file.png").exists(), (case.name, "the seam is still missing")
    assert case.generation() != generation, (case.name, "the maps were not made again")
    return dict(frames=frames)


def mask_only(case):
    """The desktop keeps a valid alignment when only the rink mask is stale: the mask alone is made."""
    case.calibrated()
    owner, generation = case.calibration()["invalidation_id"], case.generation()
    case.mark(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated="true")
    run = case.launch(case.line())
    case.ended_well(run, "a pending mask")
    frames = case.played(run, "a pending mask")
    case.masked(run, "a pending mask")
    calibration = case.calibration()
    assert calibration["rink_mask_status"] == "complete" and calibration["invalidation_id"] == owner, (
        case.name, calibration)
    assert case.generation() == generation, (case.name, "the launch replaced the maps")
    return dict(frames=frames)


def retimed(case):
    """An ordinary Play that changes only the frame the mask is made from keeps the solved alignment."""
    case.calibrated()
    owner, generation = case.calibration()["invalidation_id"], case.generation()
    run = case.launch(case.line("--options=stitching.rink_mask_frame_time=-2"))
    case.ended_well(run, "a mask of another time")
    frames = case.played(run, "a mask of another time")
    case.masked(run, "a mask of another time")
    saved = case.saved()
    assert saved["rink"]["mask_frame"]["selection"] == "-00:00:02", (case.name, saved["rink"]["mask_frame"])
    assert saved["hstream_ui"]["stitching_calibration"]["invalidation_id"] == owner, (case.name, "the owner")
    assert case.generation() == generation, (case.name, "the launch replaced the maps")
    return dict(frames=frames)


def stopped_at_first_record(case, by_owner):
    """A calibration that is stopped has not failed: no failed record, which a desktop would show as a
    failure, and the signal's status, or 1 where the stop was the owner's and no signal came."""
    def stop(process):
        if by_owner:
            request_owner_stop(case.game)
        else:
            process.send_signal(signal.SIGINT)

    run = case.launch(case.line(), [("HSTREAM_CALIBRATION stage=", stop)])
    text = text_of(run)
    assert "HSTREAM_CALIBRATION stage=" in text, (case.name, "the launch ended before a record", text[-4000:])
    case.ended(run, 1 if by_owner else 128 + signal.SIGINT, "a stopped calibration")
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
    assert saved["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", (case.name, "the mask")
    return dict(frames=frames)


def kept(case):
    """That pass where the launch begins at the recording's start and its reference is the start: the
    application keeps the graph that calibrated and plays on it."""
    run = case.launch(case.line("--options=stitching.rink_mask_frame_time=auto", start="0"))
    case.ended_well(run, "a first-frame mask at the start")
    frames = case.played(run, "a first-frame mask at the start")
    case.solved(run, "a first-frame mask at the start")
    return dict(frames=frames)


def restart_edit(case):
    """What a playback's restart accepts of a game that is edited while it restarts: a camera, the mask's
    selection, the mask's picture, and nothing."""
    check = case.context.answers["restart_edit"]
    assert check, (case.name, "not played by this program yet: its answers to the four edits are not written")
    case.calibrated()
    before = case.config.read_text()
    check(case.context.cli, case.game, case.context.start, case.environment())
    assert case.config.read_text() == before, (case.name, "the settings were not put back")
    return dict(edits=4)


def forced(case):
    """`--force-reconfigure` calibrates whatever the game holds: a new owner and new maps."""
    case.calibrated()
    owner, generation = case.calibration()["invalidation_id"], case.generation()
    run = case.launch(case.line("--force-reconfigure"))
    case.ended_well(run, "a forced calibration")
    frames = case.played(run, "a forced calibration")
    case.solved(run, "a forced calibration")
    assert case.calibration()["invalidation_id"] != owner, (case.name, "the owner was kept")
    assert case.generation() != generation, (case.name, "the maps were not made again")
    return dict(frames=frames)


def reference(case):
    """`--stitch-frame-time` names the solve's reference frame over the settings' own."""
    run = case.launch(case.line("--options=stitching.stitch_frame_time=00:00:30", "--stitch-frame-time=00:00:00"))
    case.ended_well(run, "a reference by the line")
    frames = case.played(run, "a reference by the line")
    case.solved(run, "a reference by the line")
    calibration = case.calibration()
    assert calibration["backend_generation"]["stitch_frame_time"] == "00:00:00", (
        case.name, "the reference", calibration["backend_generation"])
    return dict(frames=frames)


def owner(case):
    """`--clean-expected-invalidation-id` names the owner a pending calibration has to have."""
    case.calibrated()
    named, generation = case.calibration()["invalidation_id"], case.generation()
    case.mark(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated="true")
    before = case.config.read_text()
    refused = case.launch(case.line("--clean-expected-invalidation-id=another-owner"))
    text = text_of(refused)
    assert refused.code != 0 and not (case.state / "game-operation.yaml").exists() and not refused.left, (
        case.name, "another owner", refused.code, text[-3000:])
    assert SUPERSEDED in text, (case.name, "another owner's refusal", text[-3000:])
    assert "HSTREAM_AMD_FRAME " not in text, (case.name, "a launch of another owner played")
    assert case.config.read_text() == before and case.generation() == generation, (
        case.name, "a launch of another owner changed the game")
    run = case.launch(case.line("--clean-expected-invalidation-id=" + named))
    case.ended_well(run, "the pending calibration's owner")
    frames = case.played(run, "the pending calibration's owner")
    case.masked(run, "the pending calibration's owner")
    assert case.calibration()["invalidation_id"] == named and case.generation() == generation, (
        case.name, "the owner or the maps changed")
    return dict(frames=frames)


def with_mask(case):
    """The stitched panorama alone, with its rink mask: a new game is calibrated and its panorama played, and
    no stage of Program runs."""
    run = case.launch(case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask"))
    case.ended_well(run, "the panorama with its mask")
    frames = case.played(run, "the panorama with its mask", tracks=False)
    case.solved(run, "the panorama with its mask")
    assert case.calibration()["rink_mask_status"] == "complete", (case.name, case.calibration())
    return dict(frames=frames)


def desk_pending(case):
    """A launch as the desktop makes one for a calibration it left pending: the two variables it sets."""
    case.calibrated()
    named, generation = case.calibration()["invalidation_id"], case.generation()
    case.mark(status="pending", rink_mask_status="pending", stale_from="input", artifacts_invalidated="false")
    run = case.launch(case.line(), env=dict(HSTREAM_CALIBRATION_PENDING="1",
                                             HSTREAM_CALIBRATION_INVALIDATION_ID=named))
    case.ended_well(run, "the desktop's pending calibration")
    frames = case.played(run, "the desktop's pending calibration")
    case.solved(run, "the desktop's pending calibration")
    assert case.calibration()["invalidation_id"] == named, (case.name, "the desktop's owner was replaced")
    assert case.generation() != generation, (case.name, "the maps were not made again")
    return dict(frames=frames)


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("no such case", name)
    case = Case(context, name)
    began = time.monotonic()
    found = globals()[name](case)
    found.update(case=name, role=context.role, seconds=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    arguments = [argument for argument in arguments if argument != "--one"]
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    names = arguments[2:] or CASES
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-calibration-cases-") as scratch:
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot)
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
