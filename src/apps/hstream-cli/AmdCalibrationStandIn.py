#!/usr/bin/env python3
"""A program that calibrates and plays as far as the calibration's cases read one (AmdCalibrationCases.py):
no GPU, no recording, no tool.

It takes a launch's command line and environment, reads the game's saved state, decides what the launch has
to make as each of the two programs decides it (CALIBRATION_STAND_IN says which role it plays: the AMD
launcher's, or the one application's), says the records of that, writes into the game what a calibration
leaves there, and plays a quarter of a second of pairs. Told one fault, it does that one thing wrong: the
cases' own test (AmdCalibrationCaseTest.py) holds each case to refusing the fault named beside it.

CALIBRATION_STAND_IN is JSON: `application` (true: the one application's role), `fault` (a name or null),
`pace` (seconds between two records), `answers` (the role's row of the cases' table).
"""

import json
import os
from pathlib import Path
import signal
import sys
import time
import uuid

import yaml

SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
ALIGNMENT = ["hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png",
             "stitching_canvas_provenance"]
PAIRS = 15


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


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
            raise Stopped(0 if self.fault == "stop_status" else 128 + signal.SIGINT)
        if self.claim.exists() and yaml.safe_load(self.claim.read_text()).get("cancel_requested"):
            raise Stopped(1)

    def record(self, stage, status, message):
        say("HSTREAM_CALIBRATION stage=%s status=%s message=%s" % (stage, status, message))
        self.wait()

    # What a launch makes.
    def solve(self, saved, owner):
        stages = [stage for stage in SOLVE if not (self.fault == "missing_stage" and stage == "projection")]
        for stage in stages:
            self.record(stage, "started", "working")
            if stage == "optimizer":
                self.record(stage, "started", "working again")
            self.record(stage, "complete", "done")
        width = self.options.get("stitching.max_output_width", "0")
        for name in ALIGNMENT:
            if not (self.fault == "seam_missing" and name == "seam_file.png" and self.had_maps):
                (self.state / name).write_text("%s of %s\n" % (name, owner))
        (self.state / "stitching_canvas_provenance").write_text(
            "version=2\nmax-output-width=%s\ncanvas-width=%s\n" % (width, width))
        if self.fault != "maps_kept" or not self.had_maps:
            (self.state / "stitching_generation_id").write_text(uuid.uuid4().hex)
        calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
        calibration["invalidation_id"] = owner
        calibration["backend_generation"] = dict(
            stitch_frame_time="00:00:30" if self.fault == "reference_ignored" else self.reference())
        saved.setdefault("game", {})["videos"] = dict(left=["left.mp4"], right=["right.mp4"])
        saved["game"].setdefault("stitching", {})["frame_offsets"] = dict(left=1.25, right=0)
        saved.setdefault("stitching", {})["stitch_frame_time"] = self.reference()

    def mask(self, saved):
        if self.fault == "mask_solves":
            self.record("canvas", "started", "working")
            self.record("canvas", "complete", "done")
        self.record("rink-mask", "started", "working")
        self.record("rink-mask", "complete", "done")
        (self.state / "rink_mask_0.png").write_text("a mask of %s\n" % self.mask_time())
        if self.fault == "mask_replaces_maps":
            (self.state / "stitching_generation_id").write_text(uuid.uuid4().hex)
        selection = "-00:00:01" if self.fault == "retime_ignored" else self.mask_time()
        saved.setdefault("rink", {})["mask_frame"] = dict(selection=selection, sources=["left", "right"])

    def stale(self):
        """The project file is newer than the identity of the maps made from it."""
        project, identity = self.state / "hm_project.pto", self.state / "stitching_generation_id"
        return project.exists() and identity.exists() and project.stat().st_mtime_ns > identity.stat().st_mtime_ns

    def plan(self, saved):
        """What the launch makes: (`solve`, owner), (`mask`, owner), (`play`, owner) or (`refuse`, words)."""
        calibration = saved.get("hstream_ui", {}).get("stitching_calibration", {})
        owner, expected = calibration.get("invalidation_id"), self.expected_owner()
        status = calibration.get("status")
        if not status:
            return "solve", str(uuid.uuid4())
        if expected and expected != owner and self.fault != "wrong_owner_plays":
            return "refuse", "ABORTED: Stitching invalidation was superseded"
        if "force-reconfigure" in self.flags:
            return "solve", owner if self.fault == "forced_keeps" else str(uuid.uuid4())
        present = all((self.state / name).exists() for name in ALIGNMENT)
        if status == "pending":
            if calibration.get("stale_from") == "rink-mask" and present:
                return "mask", str(uuid.uuid4()) if self.fault == "owner_replaced" else owner
            kept = self.answers["pending_owner"] == "kept"
            return "solve", owner if kept else str(uuid.uuid4())
        if not present:
            return "solve", str(uuid.uuid4())
        if self.stale():
            answer = self.answers["stale"]
            if self.fault == "stale_other":
                answer = ["calibrates"] if answer[0] == "refuses" else [
                    "refuses", 1, "Program requires compatible saved stitching artifacts"]
            if answer[0] == "refuses":
                return "refuse", "FAILED_PRECONDITION: " + answer[2]
            return "solve", str(uuid.uuid4())
        frame = saved.get("rink", {}).get("mask_frame", {})
        if self.makes_mask() and (calibration.get("rink_mask_status") != "complete" or
                                  frame.get("selection") != self.mask_time()):
            return "mask", owner
        return "play", owner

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
        mask = self.state / "rink_mask_0.png"
        if self.fault == "edit_unseen":
            return None
        if offsets(now) != offsets(saved):
            return "Camera sources changed during calibration"
        if frame(now) != frame(saved) or (mask.exists() and mask.read_bytes() != before):
            return "Rink mask changed before playback could restart"
        return None

    def run(self):
        saved = self.saved()
        what, owner = self.plan(saved)
        if what == "refuse":
            if self.fault == "wrong_owner_writes":
                saved["hstream_ui"]["stitching_calibration"]["status"] = "complete"
                self.write(saved)
            say("hstream-cli: " + owner)
            return 1
        if self.fault == "miopen_error":
            say("MIOpen Error: unable to open database file")
        self.take()
        try:
            if self.application and self.fault == "pass_says_pairs":
                say("HSTREAM_AMD_FRAME sequence=0 time-ns=0")
            if what == "solve":
                self.solve(saved, owner)
            if what in ("solve", "mask") and (self.makes_mask() or what == "mask"):
                self.mask(saved)
            calibration = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
            if what != "play" or os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1":
                if what != "play":
                    calibration["status"] = "complete"
                    calibration["rink_mask_status"] = "complete" if self.makes_mask() else "omitted"
                    calibration["invalidation_id"] = owner
                    for key in ("stale_from", "artifacts_invalidated"):
                        calibration.pop(key, None)
                    if self.fault == "left_pending" and self.had_maps:
                        calibration["status"] = "pending"
                    self.write(saved)
                mask = self.state / "rink_mask_0.png"
                before = mask.read_bytes() if mask.exists() else b""
                self.record("calibration", "complete", "Stitching calibration complete")
                # The launcher says that its playback starts; the application does not.
                if self.application == (self.fault == "others_restart"):
                    self.record("playback-restart", "started", "Starting playback")
                changed = self.restart(saved, before)
                if changed:
                    say("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start")
                    say("hstream-cli: ABORTED: " + changed)
                    return 1
                if self.fault == "restart_twice":
                    self.record("playback-restart", "complete", "Playback restarted")
                self.record("playback-restart", "complete", "Playback restarted")
            if self.options.get("telemetry.enabled") == "1":
                say("HSTREAM_TELEMETRY manifest=" + str(self.game.parent / "telemetry.json"))
            if self.fault == "archive_written":
                (self.game.parent / "program.mp4").write_text("an archive\n")
            for pair in range(PAIRS):
                say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (pair, pair * 16683333))
            tracks = 0 if "stitching-calibration-only" in self.flags else 247
            if self.fault == "tracks_in_panorama":
                tracks = 247
            say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (
                PAIRS - 1 if self.fault == "fewer_pairs" else PAIRS, tracks))
            return 3 if self.fault == "status" else 0
        except Stopped as stopped:
            if self.fault == "failed_on_stop":
                say("HSTREAM_CALIBRATION stage=features status=failed message=Stopped")
            if self.fault != "no_cancel_word":
                say("CANCELLED: Stitching calibration cancelled")
                say("hstream-cli: CANCELLED: Stitching calibration cancelled")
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
