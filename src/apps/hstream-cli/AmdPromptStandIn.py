#!/usr/bin/env python3
"""A program that calibrates under its operator's prompts as far as the prompts' cases read one
(AmdPromptCases.py): no GPU, no recording, no tool.

It is the calibration's stand-in (AmdCalibrationStandIn.py) with what a prompt adds. Where a variable of its
environment says 1 it asks: the leveling and then the crop between a solve's projection and its canvas, and the
review of the ice mask where a mask is made. Each prompt is a record that names a directory, and a wait there,
with no deadline, for the answer's file; what the answer says is written into the game. Told one fault, it does
that one thing wrong: the cases' own test (AmdPromptCaseTest.py) holds each case to refusing the fault named
beside it. One word it can be told is no fault: with `fixed_notation` it writes the numbers of an answer's
record in fixed notation with seventeen decimals, which is what a program's standard output has been seen to
write behind a detector that was compiled earlier in the process. The numbers are the same, and a case reads
them as numbers.

The two roles differ as the cases' table says (AmdPromptCases.ANSWERS). The launcher reserves an owner for
every calibration, reviews a saved mask that is not marked before it plays Program, and takes an interrupt and
a termination alike: its status is the signal's, and it leaves nothing. The application refuses, before it
takes the game, a calibration under a prompt's variable that has no owner; makes a saved mask that is not
marked again, under the review; ends an interrupted calibration with a status of its own; and has no handler
for a termination: it dies by the signal with the game taken and its prompt's directory where it stood.
Either refuses a game that another program has taken, before it writes anything. A line that plays is asked
nothing, whatever the variables say. A game whose project is newer than its maps is refused by the launcher's
Program; the application's start-up does not see it, and its configurator calibrates it behind the claim,
under the saved owner or, for a game that has none, as far as the first prompt a solve may not ask.

A solve removes what the calibration before it had, and its crop is not asked where the game holds the
geometry of that solve as reviewed: the same frames and the same angles.

PROMPT_STAND_IN is JSON, the calibration's stand-in's own words: `application` (true: the one application's
role), `fault` (a name or null), `pace` (seconds between two records), `answers` (the role's row of the
calibration's cases' table), and `holds` (a directory of marks, or nothing: where a case holds the game's
settings for its edit, the mark `coming` is there before the launch and the mark `held` once the hold is
taken; the application's playback then reads the game again only when the hold is taken, however busy the
host is, and at once where no hold is coming).
"""

import json
import os
from pathlib import Path
import shutil
import signal
import sqlite3
import subprocess
import sys
import time
import uuid

import yaml

import AmdCalibrationStandIn as base
from AmdCalibrationStandIn import ALIGNMENT, MASK, Stopped, say

VARIABLES = dict(leveling="HSTREAM_RINK_LEVELING_FLOW", crop="HSTREAM_PROJECTION_CROP_FLOW",
                 paint="HSTREAM_RINK_MASK_PAINT_FLOW")
RECORD = dict(leveling="HSTREAM_RINK_LEVELING", crop="HSTREAM_PROJECTION_CROP", paint="HSTREAM_RINK_MASK_PAINT")
RESPONSE = dict(leveling=".rink-leveling-response", crop=".projection-crop-response",
                paint=".rink-mask-paint-response")
REVIEW = ".rink-mask-paint-current"


def number(value):
    """A number as a program prints one back: every digit it needs and no more."""
    return "%.17g" % float(value)


class Launch(base.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        if self.fault == "channel_silent":
            # A faulty program's channel never says its first picture.
            self.first_picture = lambda: None
        # A variable asks where its value is exactly 1.
        self.asks = {prompt: os.environ.get(variable) == "1" for prompt, variable in VARIABLES.items()}
        if self.fault == "interrupt_status":
            self.answers = dict(self.answers, interrupted=7)
        self.terminated = False
        self.reviews = False
        self.planned = None
        self.solving = self.masking = False
        self.painted = None
        self.directories = []
        # The launcher takes a termination as it takes an interrupt; the application has no handler for one,
        # and dies by it wherever it stands. The fault gives each program the other's answer.
        if self.application == (self.fault == "terminate_other"):
            signal.signal(signal.SIGTERM, self.terminate)

    def terminate(self, *_):
        self.terminated = True

    def wait(self):
        if self.terminated:
            raise Stopped(128 + signal.SIGTERM)
        super().wait()
        if self.terminated:
            raise Stopped(128 + signal.SIGTERM)

    def written(self, value, fault):
        """A number as the program writes it into the record of a prompt's answer: every digit it needs and
        no more, or, in fixed notation (`fixed_notation`, which is no fault: a detector that was compiled
        earlier in the process leaves its standard output so), with seventeen decimals. Under `fault` the
        program writes another number than it was answered."""
        value = float(value) + (0.001 if self.fault == fault else 0.0)
        return "%.17f" % value if self.fault == "fixed_notation" else number(value)

    # The prompts.
    def directory(self, name):
        path = self.state / name
        path.mkdir(parents=True, exist_ok=True)
        self.directories.append(path)
        return path

    def clear(self, path):
        """A prompt's directory goes when the work that asked is over, however it ended."""
        if self.fault in ("directory_left", "stop_leaves_directory", "prompt_deadline_keeps_directory") or (
                not path.exists()):
            return
        for entry in sorted(path.rglob("*"), reverse=True):
            entry.unlink() if entry.is_file() or entry.is_symlink() else entry.rmdir()
        path.rmdir()

    def ask(self, prompt, directory):
        """One prompt: its record, and the wait for its answer's file, with no deadline. Returns the answer."""
        response = directory / RESPONSE[prompt]
        response.unlink(missing_ok=True)
        if self.fault == "claim_released_while_asked":
            self.claim.unlink(missing_ok=True)
        if self.fault == "prompt_directory_gone":
            # The directory goes before the record that names it: whenever the operator answers, its answer
            # finds no directory. The launch then ends by itself, as one that gave its prompt up does, and
            # late enough that the operator's hold has ended and its answer has been written by then.
            self.clear(directory)
        say("%s status=ready directory-hex=%s" % (RECORD[prompt], os.fsencode(str(directory)).hex()))
        began = time.monotonic()
        if self.fault == "prompt_looks_late":
            # It does not look for its answer at first, and gives its prompt up where it then finds none: an
            # operator that held its answer for a moment only has answered by then, and is taken.
            time.sleep(1.0)
            if not response.exists():
                say("HSTREAM_CALIBRATION stage=calibration status=failed message=Timed out waiting for final stereo "
                    "pair (0/60)")
                raise Stopped(13)
        while not response.exists():
            self.wait()
            if self.fault in ("prompt_deadline", "prompt_deadline_keeps_directory") and time.monotonic() - began > 0.1:
                say("HSTREAM_CALIBRATION stage=calibration status=failed message=Timed out waiting for final stereo "
                    "pair (0/60)")
                raise Stopped(13)
            if self.fault == "prompt_directory_gone" and time.monotonic() - began > 5.0:
                raise Stopped(13)
        return response.read_text()

    def geometry(self, saved):
        """What a crop is reviewed for: the frames a solve is made from and the angles its rays are turned by."""
        framing = (saved.get("stitching") or {}).get("projection_framing") or {}
        return "%s at %s" % (framing.get("rotation_degrees", [0.0, 0.0, 0.0]), self.solved_reference())

    def solve_prompts(self, saved):
        """Between a solve's projection and its canvas: the leveling, then the crop."""
        if not (self.asks["leveling"] or self.asks["crop"]):
            return
        staging = self.directory(".hugin-staging")
        try:
            if self.fault != "no_project":
                (staging / "autooptimiser_out.pto").write_text("p f0 v195\ni\ni\n")
            framing = saved.setdefault("stitching", {}).setdefault("projection_framing", {})
            if self.asks["leveling"] and self.fault != "leveling_unasked":
                if self.fault != "leveling_stage_missing":
                    super().record("leveling", "started", "Waiting for optional rink leveling")
                for _ in range(2 if self.fault == "asks_twice" else 1):
                    words = self.ask("leveling", staging).split()
                if words == ["skip"]:
                    say("HSTREAM_RINK_LEVELING status=skipped")
                else:
                    assert words[0] == "use" and len(words) == 4, words
                    angles = [float(word) for word in words[1:]]
                    framing["rotation_degrees"] = angles
                    say("HSTREAM_RINK_LEVELING status=selected yaw=%s pitch=%s roll=%s" % tuple(
                        self.written(angle, "record_other_angle") for angle in angles))
                if self.fault != "leveling_stage_missing":
                    super().record("leveling", "complete", "done")
            if self.fault == "half_written":
                (self.state / ALIGNMENT[1]).write_text("half a calibration\n")
            reviewed = (saved.get("hstream_ui") or {}).get("projection_crop_geometry") == self.geometry(saved)
            if self.asks["crop"] and self.fault != "crop_unasked" and (not reviewed or self.fault == "crop_always"):
                words = self.ask("crop", staging).split()
                assert words[0] == "use" and len(words) == 6 and words[1] in ("0", "1"), words
                if self.fault != "crop_ignored":
                    framing["auto_crop"] = words[1] == "1"
                    framing["crop"] = [float(word) for word in words[2:]]
                say("HSTREAM_PROJECTION_CROP status=selected auto=%s %s" % (
                    words[1], " ".join(self.written(word, "record_other_edge") for word in words[2:])))
        finally:
            self.clear(staging)

    def paint(self, saved, directory):
        """The review of an ice mask: the two pictures, the editor's link, the record and the wait. Returns
        whether the operator painted."""
        link = self.state / REVIEW
        try:
            (directory / "paint-source.png").write_text("the stitched picture\n")
            if self.fault != "no_preview":
                (directory / "paint-preview.png").write_text("the picture with its ice\n")
            token = directory / "review-token"
            token.write_text("")
            link.unlink(missing_ok=True)
            os.link(token, link)
            text = self.ask("paint", directory)
            strokes = text != "keep\n"
            if strokes:
                for line in text.splitlines():
                    words = line.split()
                    assert len(words) >= 3 and len(words) % 2 == 1 and int(words[0]) != 0, words
            say("HSTREAM_RINK_MASK_PAINT status=selected")
            return strokes
        finally:
            if self.fault != "link_left":
                link.unlink(missing_ok=True)
            self.clear(directory)

    def record(self, stage, status, message):
        # The prompts stand between the records of the work that asks them.
        if self.solving and (stage, status) == ("canvas", "started"):
            self.solve_prompts(self.saved_now)
        if self.masking and (stage, status) == ("rink-mask", "complete") and self.painted is None:
            self.painted = False
            if self.asks["paint"] and self.fault != "paint_unasked":
                self.painted = self.paint(self.saved_now,
                                          self.directory("hstream-field-mask-input-%s" % uuid.uuid4().hex[:6]))
        super().record(stage, status, message)

    # What a launch makes.
    def solve(self, saved, owner):
        # A solve removes what the calibration before it had, its files and its mask; and a calibration that
        # has an owner is published as pending under it before any of its work.
        for name in ALIGNMENT + [MASK]:
            (self.state / name).unlink(missing_ok=True)
        self.had_maps = False
        if owner is not None:
            pending = self.saved()
            calibration = pending.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
            calibration.update(status="pending", rink_mask_status="pending", stale_from="input",
                               artifacts_invalidated=True, invalidation_id=owner)
            self.write(pending)
        self.solving, self.saved_now = True, saved
        try:
            super().solve(saved, owner)
        finally:
            self.solving = False
        if self.fault == "answer_ignored":
            # The angles turned the solve's rays and are not in the game.
            ((saved.get("stitching") or {}).get("projection_framing") or {}).pop("rotation_degrees", None)
        if owner is not None:
            # The alignment is published before its mask is made: complete, its mask pending, and its
            # geometry reviewed.
            calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
            calibration.update(status="complete", rink_mask_status="pending", invalidation_id=owner,
                               playback_start=self.values.get("start-time", "0"))
            for key in ("stale_from", "artifacts_invalidated"):
                calibration.pop(key, None)
            saved["hstream_ui"]["projection_crop_geometry"] = self.geometry(saved)
            self.write(saved)

    def mask(self, saved):
        calibration = (saved.get("hstream_ui") or {}).get("stitching_calibration")
        if self.application and calibration and calibration.get("invalidation_id") and self.asks["paint"]:
            # The application's configurator claims the mask's stage before the mask is made.
            calibration.update(rink_mask_status="pending", artifacts_invalidated=True)
            self.write(saved)
        self.masking, self.saved_now, self.painted = True, saved, None
        if self.fault == "review_replaces_mask":
            (self.state / MASK).write_text("a mask before its review\n")
        try:
            super().mask(saved)
        finally:
            self.masking = False
        frame = saved["rink"]["mask_frame"]
        if self.asks["paint"] and self.fault not in ("paint_unasked", "unmarked"):
            frame["manually_reviewed"] = True
            if self.painted and self.fault != "strokes_lost":
                frame["painted_strokes"] = True

    def unreviewed(self, saved):
        """A saved mask that is there, that the launch would use, and that is not marked reviewed, under the
        paint's variable."""
        frame = (saved.get("rink") or {}).get("mask_frame") or {}
        return (self.asks["paint"] and self.makes_mask() and (self.state / MASK).exists() and
                not frame.get("manually_reviewed"))

    def plan(self, saved):
        what, owner = super().plan(saved)
        if what in ("refuse", "stuck"):
            return what, owner
        calibration = (saved.get("hstream_ui") or {}).get("stitching_calibration") or {}
        # A pending calibration is bound to the place its inputs were captured from: a launch that finishes
        # it from another place is refused, by either program.
        bound = calibration.get("playback_start")
        if (what == "solve" and calibration.get("status") == "pending" and bound is not None and
                "force-reconfigure" not in self.flags and float(bound) != float(self.values.get("start-time", "0"))):
            return "refuse", (1, "hstream-cli: ABORTED: Playback start differs from the reserved calibration inputs")
        if self.application:
            # A forced line of a game that had an owner is calibrated under a new one.
            if "force-reconfigure" in self.flags and calibration.get("invalidation_id"):
                owner = str(uuid.uuid4())
            # A saved mask that is not marked reviewed is not played under the paint's variable: it is made
            # again, under the review.
            if what == "play" and self.unreviewed(saved) and self.fault != "review_plays":
                what = "mask"
            # A game the start-up reads as complete and the configurator then finds stale: nothing is refused
            # before the game is taken, and the calibration behind the claim has the saved calibration's owner
            # or none. Under none a solve ends at the leveling or the crop it may not ask.
            present = all((self.state / name).exists() for name in ALIGNMENT)
            if (what == "solve" and present and self.stale() and "force-reconfigure" not in self.flags and
                    calibration.get("status") in (None, "complete") and self.named_reference() is None and
                    (self.state / MASK).exists()):
                if owner is None and (self.asks["leveling"] or self.asks["crop"]) and self.fault != "stale_asks":
                    return "stale-unowned", None
                return what, owner
            completes = os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1"
            if any(self.asks.values()) and (what != "play" or completes) and owner is None:
                if self.fault == "no_owner_opens":
                    return "unowned", None
                asking = " and ".join(variable for prompt, variable in VARIABLES.items() if self.asks[prompt])
                return "refuse", (78, "The AMD application does not yet support calibrating with a prompt and no "
                                      "owner: %s ask for it, and %s would be calibrated under no owner "
                                      "(hm::application::StartUp)" % (asking, self.game.name))
        else:
            if any(self.asks.values()) and what != "play" and not calibration and self.fault == "no_owner_refused":
                return "refuse", (78, "hstream-cli: FAILED_PRECONDITION: a prompt needs an owner")
            if what == "play" and self.unreviewed(saved):
                if self.fault == "launcher_remakes":
                    what = "mask"
                else:
                    # The launcher reviews the saved mask before it plays Program.
                    self.reviews = True
        return what, owner

    def take(self):
        if self.claim.exists() and self.fault != "claimed_plays":
            # A game another program has claimed is that program's, alive or dead: the launch ends where it
            # would take the game, and has written nothing.
            if self.fault == "claimed_writes":
                self.config.write_text(self.config.read_text() + "# seen\n")
            say("FAILED_PRECONDITION: Game is owned by pipeline %s; wait for confirmed completion or "
                "cancellation cleanup" % yaml.safe_load(self.claim.read_text()).get("owner"))
            # The application ends with the number of the status it was refused with; the launcher with one.
            sys.exit(9 if self.application else 1)
        super().take()
        if self.fault == "plays_asks" and self.planned == "play" and any(self.asks.values()):
            # A line that plays is asked nothing; a faulty program asks all the same.
            self.paint(self.saved(), self.directory("hstream-field-mask-input-%s" % uuid.uuid4().hex[:6]))
        if not self.reviews:
            return
        # The launcher's review of a saved mask, before Program: no stage of a calibration.
        saved = self.saved()
        before = self.config.read_text()
        try:
            if self.fault == "review_replaces_mask":
                (self.state / MASK).write_text("a mask before its review\n")
            if self.fault == "review_writes":
                saved["rink"]["mask_frame"]["seen"] = True
                self.write(saved)
            strokes = self.paint(saved, self.directory("hstream-field-mask-input-%s" % uuid.uuid4().hex[:6]))
            frame = saved["rink"]["mask_frame"]
            if self.fault != "unmarked":
                frame["manually_reviewed"] = True
                if strokes:
                    frame["painted_strokes"] = True
            self.write(saved)
        except Stopped as stopped:
            if self.fault == "failed_on_stop":
                say("HSTREAM_CALIBRATION stage=rink-mask status=failed message=Stopped")
            say("hstream-cli: CANCELLED: Ice mask review cancelled")
            if self.fault != "review_writes":
                self.config.write_text(before)
            self.give_back()
            sys.exit(stopped.status)

    def restart(self, saved, before):
        if not self.application:
            return super().restart(saved, before)
        # The application's playback reads the game again, its settings first and its mask behind them, once
        # the calibration is said complete; and plays what it finds. Where a case holds the settings for an
        # edit between the two, the read waits for the hold itself to be taken, not for a time: a hold that is
        # coming is marked before the launch, and marked again when it is held (or could not be taken).
        marks = self.told.get("holds")
        if marks and (Path(marks) / "coming").exists():
            deadline = time.monotonic() + 120
            while not (Path(marks) / "held").exists() and time.monotonic() < deadline:
                time.sleep(0.005)
            for mark in ("coming", "held"):
                (Path(marks) / mark).unlink(missing_ok=True)
        if self.fault == "restart_unread":
            return None
        now = self.saved()
        mask = self.state / MASK
        picture = mask.read_bytes() if mask.exists() else b""
        if self.fault == "restart_checks":
            frame = lambda document: document.get("rink", {}).get("mask_frame", {}).get("selection")
            if frame(now) != frame(saved) or picture != before:
                return "Rink mask changed before playback could restart"
        return None

    def run(self):
        saved = self.saved()
        what, owner = self.plan(saved)
        self.planned = what
        if what == "unowned":
            # As before the owner was asked: the game is taken and written, and the solve ends at its prompt.
            self.take()
            calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
            calibration.update(status="pending", stale_from="input")
            self.write(saved)
            say("HSTREAM_CALIBRATION stage=calibration status=failed message=Interactive rink leveling requires a "
                "reserved stitching calibration generation")
            self.give_back()
            return 13
        if what == "stale-unowned":
            # The configurator marks the game for its calibration, which takes its rink mask and the name of
            # the stitched output away, and the solve ends at the first prompt it may not ask: the leveling's,
            # else the crop's.
            self.take()
            if self.fault != "stale_keeps_mask":
                (self.state / MASK).unlink(missing_ok=True)
            (saved.get("rink") or {}).pop("stitched_output_generation", None)
            self.write(saved)
            say("HSTREAM_CALIBRATION stage=calibration status=failed message=FAILED_PRECONDITION: " + (
                "Interactive rink leveling requires a reserved stitching calibration generation"
                if self.asks["leveling"] else "Interactive cropping requires a reserved calibration generation"))
            say("INTERNAL: App run failed")
            self.give_back()
            return 13
        # The plan is made once: what follows is the calibration's stand-in's own run, with this plan.
        self.plan = lambda _: (what, owner)
        try:
            return super().run()
        except Stopped as stopped:
            return stopped.status


def finalize(words):
    """A finalizer as far as the cases read one (`--finalize --game-dir GAME --work-root ROOT --run-id ID --
    PROGRAM ...`): a working directory of the run's own below the root, the program under a manifest's
    variable with what it prints kept in the run's log, and, where the program ended well, every archive it
    wrote moved into the game under a published name with its sidecar beside it, the play tracker's database
    where the program recorded one, under the archives' number, a receipt in the game's state that names them
    and says complete, and the publication's lock beside the receipt; then the working directory is gone, the
    log with it, at once. The program is told to write below the run's directory, which a real program reads
    from the manifest. The game's record of the run is written before the program starts and says admitted
    until a publication replaces it. An interrupt or a termination the finalizer is sent is handed to its
    program, and a program that did not end well, or a run the finalizer was interrupted in, has nothing
    published: the run's own manifest says failed, with the status, the game's record still says admitted, and
    the working directory stands. The readings' timeline of a scoreboard, where the program kept one, is
    published under the archives' number, without a sidecar. FINALIZER_FAULT names one thing it does wrong."""
    fault = os.environ.get("FINALIZER_FAULT", "")
    game = Path(words[words.index("--game-dir") + 1])
    run = words[words.index("--run-id") + 1]
    work = Path(words[words.index("--work-root") + 1]) / game.name / "runs" / run
    command = words[words.index("--") + 1:]
    work.mkdir(parents=True)
    (work / "run.yaml").write_text("state: running\n")
    state = game / "_hockeymon"
    receipt = state / ("hstream-job-" + run + ".yaml")
    receipt.write_text(json.dumps(dict(state="admitted")) + "\n")
    say("Encoding job; log: " + str(work / "pipeline.log"))
    with open(work / "pipeline.log", "w") as log:
        program = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT,
                                   env=dict(os.environ, HSTREAM_JOB_MANIFEST=str(work / "run.yaml"),
                                            HM_OUTPUT_WORK_DIR=str(work / "output")))
        interrupted = []

        def hand_on(received, _frame):
            interrupted.append(received)
            program.send_signal(received)

        for number in (signal.SIGINT, signal.SIGTERM):
            signal.signal(number, hand_on)
        status = program.wait()
        # A run the finalizer was interrupted in ends with the signal's status, whatever its program ended with.
        # A faulty finalizer ends with its program's, or with a plain failure's.
        if interrupted and fault != "interrupt_unsaid":
            status = 1 if fault == "interrupt_plain" else 128 + interrupted[0]
    if status != 0 and fault != "publishes_failed":
        (work / "run.yaml").write_text("state: failed\nrunner_exit: %d\n" % status)
        # A faulty finalizer writes the failure into the game's record of the run, which only a publication
        # replaces, or takes the run's working directory away.
        if fault == "failure_recorded":
            receipt.write_text(json.dumps(dict(state="failed")) + "\n")
        if fault == "failed_work_removed":
            shutil.rmtree(work)
        return status
    artifacts = []
    for path in sorted(work.rglob("*")):
        if path.suffix.lower() in (".mp4", ".mkv") and path.is_file() and fault != "publishes_nothing":
            kind = "stitched" if path.name.startswith("stitched") else "program"
            # A publication makes each archive an MP4, whatever its program wrote it as.
            # One number for every archive of a run. A faulty finalizer gives the stitched one another.
            destination = game / ("%s-%s_output-with-audio-%d.mp4" % (
                game.name, "stitched" if kind == "stitched" else "program_8k",
                2 if fault == "two_numbers" and kind == "stitched" else 1))
            say("Preparing " + destination.name)
            shutil.move(str(path), str(destination))
            sidecar = Path(str(destination) + ".hstream-archive.json")
            sidecar.write_text("{}\n")
            artifacts += [dict(kind=kind, destination=str(destination)),
                          dict(kind="sidecar", video_kind=kind, destination=str(sidecar))]
    # The play tracker's database, where the program recorded one: published once, under the archives'
    # number. A run for the telemetry alone publishes it and nothing else. A faulty finalizer publishes none,
    # or a second copy under the next number.
    for path in sorted(work.rglob("*.db")):
        if fault == "telemetry_unpublished":
            continue
        for number in (1, 2) if fault == "telemetry_twice" else (1,):
            database = game / ("%s_telemetry-%d.db" % (game.name, number))
            say("Preparing " + database.name)
            shutil.copyfile(str(path), str(database))
            artifacts.append(dict(kind="telemetry", destination=str(database)))
    # The readings' timeline of the scoreboard, where the program kept one: published once, under the
    # archives' number. A faulty finalizer publishes none, or publishes it under the next number.
    for path in sorted(work.rglob("*_scoreboard.jsonl")):
        if fault == "timeline_unpublished":
            continue
        timeline = game / ("%s_scoreboard-%d.jsonl" % (game.name, 2 if fault == "timeline_other_number" else 1))
        say("Preparing " + timeline.name)
        shutil.copyfile(str(path), str(timeline))
        artifacts.append(dict(kind="scoreboard", destination=str(timeline)))
    if fault == "game_debris":
        (game / ".hstream-publication-staging").write_text("")
    (state / ".hm-output-publication.lock").write_text("")
    if fault != "work_left":
        shutil.rmtree(work)
    receipt.write_text(json.dumps(dict(state="running" if fault == "receipt_open" else "complete",
                                       artifacts=artifacts)) + "\n")
    return status


def said_drawn(launch):
    """What the application's preview says at a run's end where the line has a render sink and none of the
    desktop's channels: the pictures Program's preview, or the stitched monitor, drew into no window. (Under
    the desktop's channels the calibration's stand-in says it.) A faulty program says none."""
    if (launch.application and "RENDER" in launch.sinks() and not launch.shown_first()
            and os.environ.get("HSTREAM_AMD_PREVIEW_OFFSCREEN") == "1" and launch.fault != "preview_undrawn"):
        channel = "stitched" if "stitching-calibration-only" in launch.flags else "program"
        say("HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%d cleared=0" % (channel, base.PAIRS))


def recorded(launch):
    """The play tracker's database of a managed run that records (a manifest, the telemetry's switch on, a
    line that tracks): below the run's output directory, where the finalizer finds it. One run, complete at
    the stream's end, with a sample for each pair the launch said, at that pair's time from the first. A graph
    the application retires for its calibration has a play tracker of its own, which opened the database
    first; the application stops it and retires what it opened. A faulty program leaves that graph's run in the
    database, closes its run as failed, leaves a sample out, or begins its samples a pair late."""
    if (not os.environ.get("HSTREAM_JOB_MANIFEST") or launch.options.get("telemetry.enabled") != "1"
            or "stitching-calibration-only" in launch.flags):
        return
    output = Path(os.environ["HM_OUTPUT_WORK_DIR"]) / launch.game.name
    output.mkdir(parents=True, exist_ok=True)
    pairs = base.PAIRS - 1 if launch.fault == "telemetry_short" else base.PAIRS
    late = 1 if launch.fault == "telemetry_late" else 0
    connection = sqlite3.connect(str(output / (launch.game.name + "_telemetry.db")))
    try:
        connection.executescript(
            "CREATE TABLE runs(game_id TEXT, completed INTEGER, outcome TEXT, sample_count INTEGER);"
            "CREATE TABLE frames(sample_id INTEGER PRIMARY KEY, pts_ns INTEGER);"
            "CREATE TABLE tracks(sample_id INTEGER);"
            "CREATE TABLE cameras(sample_id INTEGER, role TEXT);"
            "CREATE TABLE config_events(kind TEXT, artifact_contents TEXT);")
        if launch.fault == "telemetry_retired_run":
            connection.execute("INSERT INTO runs VALUES (?, 0, 'failed', 0)", (launch.game.name,))
        failed = launch.fault == "telemetry_failed"
        connection.execute("INSERT INTO runs VALUES (?, ?, ?, ?)",
                           (launch.game.name, 0 if failed else 1, "failed" if failed else "end-of-stream", pairs))
        for pair in range(pairs):
            connection.execute("INSERT INTO frames VALUES (?, ?)", (pair + 1, (pair + late) * 16683333))
            connection.execute("INSERT INTO tracks VALUES (?)", (pair + 1,))
            connection.execute("INSERT INTO cameras VALUES (?, 'program')", (pair + 1,))
        connection.execute("INSERT INTO config_events VALUES ('run-configuration', 'schema: stand-in')")
        connection.commit()
    finally:
        connection.close()


def kept_frame(launch):
    """The scoreboard layout's directory, which the desktop names on every launch of the native runner
    (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR): a launch keeps a frame there only at a pause of the process, which
    no case of these asks for. A faulty program keeps one."""
    frames = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
    if frames and launch.fault == "layout_frame_kept":
        Path(frames, "frame.png").write_bytes(b"a frame")


def main():
    if sys.argv[1:2] == ["--finalize"]:
        return finalize(sys.argv[2:])
    told = json.loads(os.environ["PROMPT_STAND_IN"])
    launch = Launch(sys.argv[1:], told)
    status = launch.run()
    if status == 0:
        said_drawn(launch)
        recorded(launch)
    kept_frame(launch)
    return status


if __name__ == "__main__":
    sys.exit(main())
