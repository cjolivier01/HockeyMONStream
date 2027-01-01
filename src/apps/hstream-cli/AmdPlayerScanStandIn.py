#!/usr/bin/env python3
"""A stand-in for a program that calibrates a baseline and scans it for player frames: no GPU, no recording.

It is told what to be in PLAYER_SCAN_STAND_IN, as JSON: whether it plays in the AMD launcher's role or in the
one application's, how long an observation takes, and one fault or none. It reads the command line a scan's
case launches a program with (AmdPlayerScanCases.py) and the user configuration the cases give every launch
(HSTREAM_USER_CONFIG_SNAPSHOT), and does with the game under HM_GAME_DIR what the program of its role does.

Either role. A baseline calibrated under settings that turn the stitched output saves its output as of that
rotation, and a scan at that rotation reports the angle as the settings resolve it. A scan claims its game
and gives it back, reads the baseline's saved calibration, says the
compiled detector's key once for each graph it builds and the stitcher's class, and, for a scan that starts
at a reference and wraps, that it wraps, once. Its report is a text made from the game, the line and the
launch's settings alone, so two launches of one line give the same bytes, by either role; it is written
beside itself and renamed. A replay the settings select and another calibration's run in the environment
change nothing. An interrupt while it scans ends it with no report and the cancellation's line.

The launcher's role: ordinary Play of a game that has no saved calibration calibrates it, with its rink
mask. A scan's line that names no interval samples at the settings' own; one that names no count takes the
settings' calibration frame count, and refuses a count no scan selects by its arguments. A launch of another
canvas than the baseline's, and one whose settings turn the model cache off, are refused behind the game's
claim, each in its sentence, with status 1; a cancelled scan ends with the signal's status.

The application's role: its start-up refuses, before the game is claimed and with nothing written, a line
that leaves out one of the scan's two numbers (no line: `starting a launch: ...`), a launch of another
canvas, one of another rotation than the saved output's and one without the model cache, each in one line
of the start-up's with status 78. A scan saves the
game's settings again as the document it read, in a spelling of its own, and with them, where the game has
none, that its cameras' optics are not frozen. A cancelled scan ends with status 1.
It calibrates nothing: Play of a game without a calibration is refused.

A fault makes it do one thing wrong: amd_player_scan_case_test names, beside each, the case that has to
refuse it.
"""

import hashlib
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import time

import yaml

NOT_YET = "The AMD application does not yet support "
START_UP = " (hm::application::StartUp)"
NEEDS_CALIBRATION = "Player frame scanning requires a completed baseline calibration"
NEEDS_CACHE = ("A player scan identifies its detector by the compiled model's cache key: "
               "enable runtime.amd.model_cache")
ARGUMENTS = "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300"
CANCELLED = "Player frame scan cancelled before completion"
# The files of a calibration, as far as a case looks at them.
ARTIFACTS = ("hm_project.pto", "autooptimiser_out.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png",
             "panorama.tif", "stitching_canvas_provenance", "rink_mask_0.png", "s.png")


def say(line):
    sys.stdout.write(line + "\n")
    sys.stdout.flush()


def digest(*parts):
    return hashlib.sha256("\n".join(str(part) for part in parts).encode()).hexdigest()


def put(settings, key, value):
    """Sets a dotted key of a settings document."""
    node = settings
    names = key.split(".")
    for name in names[:-1]:
        node = node.setdefault(name, {})
    node[names[-1]] = value


def get(settings, key, default=None):
    node = settings
    for name in key.split("."):
        if not isinstance(node, dict) or name not in node:
            return default
        node = node[name]
    return node


def main():
    told = json.loads(os.environ["PLAYER_SCAN_STAND_IN"])
    application, fault, pace = told["application"], told.get("fault"), told.get("pace", 0.01)

    # The command line.
    arguments = sys.argv[1:]
    game = arguments[arguments.index("-g") + 1]
    named, start, seconds, report, interval, count, reference, playback = {}, None, None, None, None, None, None, None
    for word in arguments:
        if word.startswith("--options="):
            for setting in word[len("--options="):].split(","):
                key, _, value = setting.partition("=")
                named[key] = yaml.safe_load(value)
        elif word.startswith("--start-time="):
            start = float(word.split("=", 1)[1])
        elif word.startswith("-t="):
            seconds = float(word[3:])
        elif word.startswith("--stitching-player-scan-output="):
            report = Path(word.split("=", 1)[1])
        elif word.startswith("--stitching-player-scan-interval-ms="):
            interval = int(word.split("=", 1)[1])
        elif word.startswith("--stitching-player-scan-frame-count="):
            count = int(word.split("=", 1)[1])
        elif word.startswith("--stitching-player-scan-reference="):
            reference = word.split("=", 1)[1]
        elif word.startswith("--stitching-player-scan-playback-start="):
            playback = word.split("=", 1)[1]

    # The launch's settings: the user configuration, and what the line's options name over it.
    settings = yaml.safe_load(Path(os.environ["HSTREAM_USER_CONFIG_SNAPSHOT"]).read_text())["values"]
    for key, value in named.items():
        put(settings, key, value)
    canvas = get(settings, "stitching.max_output_width")
    cache = get(settings, "runtime.amd.model_cache.enable", True)
    # The launch's rotation of the stitched output, as its settings resolve it.
    rotation = float(get(settings, "stitching.post_stitch_rotate_degrees", 0) or 0)

    root = Path(os.environ["HM_GAME_DIR"]) / game
    state = root / "_hockeymon"
    config = state / "config.yaml"
    claim = state / "game-operation.yaml"
    saved = yaml.safe_load(config.read_text()) if config.exists() else None
    calibration = get(saved or {}, "hstream_ui.stitching_calibration") or {}
    calibrated = calibration.get("status") == "complete" and calibration.get("rink_mask_status") == "complete"

    def refused_by_the_start_up(words, status=78):
        sys.stderr.write(NOT_YET + words + START_UP + "\n")
        if fault == "refusal_touches_the_game" and config.exists():
            os.utime(config)
        return status

    def ended(status):
        if fault != "leaves_claim":
            claim.unlink(missing_ok=True)
        return status

    # Ordinary Play: the launcher calibrates a game that has no calibration. The application calibrates none.
    if report is None:
        if application:
            return refused_by_the_start_up("calibrating: the saved stitching calibration of %s is not complete" % game)
        state.mkdir(parents=True, exist_ok=True)
        claim.write_text("claimed\n")
        if not calibrated:
            chapters = sorted(path.name for path in root.iterdir() if path.is_symlink())
            owner = digest("owner", game)[:32]
            for stage in ("input", "features", "matching", "optimizer", "projection", "canvas", "rink-mask"):
                say("HSTREAM_CALIBRATION stage=%s status=complete" % stage)
            for name in ARTIFACTS:
                (state / name).write_text("%s of a canvas of %s\n" % (name, canvas))
            (state / "stitching_generation_id").write_text(digest("generation", game, canvas) + "\n")
            (state / "manifest.json").write_text("{}\n")
            config.write_text(yaml.safe_dump({
                "game": {"videos": {"left": chapters[:1], "right": chapters[1:]}},
                # The saved output is of the launch's rotation, and the record of it says so.
                "rink": {"stitched_output_generation": digest("output", game, canvas, rotation)},
                "stitching": {"generated_field_mask_post_stitch_rotate_degrees": rotation},
                "hstream_ui": {"stitching_calibration": {
                    "status": "complete", "rink_mask_status": "complete", "invalidation_id": owner,
                    "backend_generation": {"invalidation_id": owner, "control_point_selection": "quality-coverage",
                                           "max_output_width": canvas}}}}))
            say("HSTREAM_CALIBRATION stage=calibration status=complete")
        say("HSTREAM_AMD_COMPLETE frames=15 track-observations=0")
        return ended(0)

    # A scan. The numbers its line leaves out.
    if application and fault != "scans_a_line_without_a_number" and (interval is None or count is None):
        return refused_by_the_start_up("starting a launch: " + " ".join(arguments))
    if interval is None:
        interval = 500 if application else get(settings, "hstream_ui.stitching_experiments.scan_interval_ms", 500)
    if count is None:
        count = 4 if application else get(settings, "stitching.calibration_frame_count", 4)
    another_canvas = not calibrated or get(calibration, "backend_generation.max_output_width") != canvas
    # A launch of another rotation than the saved output's would turn that output, which makes the rink mask
    # again: Play calibrates first, as for another canvas.
    saved_rotation = float(get(saved or {}, "stitching.generated_field_mask_post_stitch_rotate_degrees", 0) or 0)
    if saved_rotation != rotation and fault != "scans_another_rotation":
        another_canvas = True
    if application and rotation != 0 and fault == "refuses_a_turned_output":
        return refused_by_the_start_up(
            "a player scan of a turned stitched output, which the one application does not scan yet: AMD Program "
            "currently requires unrotated saved output geometry")
    if another_canvas and fault == "calibrates_for_a_scan":
        # The baseline made again for the launch's canvas, and scanned.
        (state / "stitching_generation_id").write_text(digest("generation", game, canvas) + "\n")
        another_canvas = False
    if application:
        if another_canvas:
            return refused_by_the_start_up(
                "calibrating: the application would calibrate %s before it scans (%s)" % (game, NEEDS_CALIBRATION))
        if not cache and fault != "scans_without_the_cache":
            return refused_by_the_start_up("a player scan the AMD launcher refuses: " + NEEDS_CACHE)
    claim.write_text("claimed\n")
    if not application:
        if not 2 <= count <= 16 or not 1 <= seconds <= 300 or seconds != int(seconds):
            sys.stderr.write("hstream-cli: INVALID_ARGUMENT: " + ARGUMENTS + "\n")
            return ended(1)
        if another_canvas:
            sys.stderr.write("hstream-cli: INVALID_ARGUMENT: " + NEEDS_CALIBRATION + "\n")
            return ended(1)
        if not cache and fault != "scans_without_the_cache":
            sys.stderr.write("hstream-cli: FAILED_PRECONDITION: " + NEEDS_CACHE + "\n")
            return ended(1)
    if fault == "reads_the_calibrations_environment" and os.environ.get("HSTREAM_CALIBRATION_INVALIDATION_ID"):
        sys.stderr.write("hstream-cli: ABORTED: Field mask calibration was superseded\n")
        return ended(1)

    # The scan: one graph a pass, the detector's key said for each.
    key = digest("program", cache)[:40]
    chapters = sorted(str(path.resolve()) for path in root.iterdir() if path.is_symlink())
    observations = int(seconds * 1000) // interval
    if fault == "one_observation_short":
        observations -= 1
    wrapped = reference is not None
    interrupted = []
    signal.signal(signal.SIGINT, lambda number, frame: interrupted.append(number))

    def cancelled():
        if fault == "report_when_cancelled":
            report.write_text("observation_count: 0\n")
        sys.stderr.write(("" if application else "hstream-cli: ") + "CANCELLED: " + CANCELLED + "\n")
        if fault == "cancelled_with_status_0":
            return ended(0)
        return ended(1 if application else 128 + signal.SIGINT)

    passes = 2 if wrapped else 1
    for number in range(passes):
        say("MIGraphX cache hit: " + (digest("another program")[:40] if fault == "two_programs" and number == 0
                                      and not wrapped else key))
        if fault == "two_programs" and not wrapped:
            say("MIGraphX cache hit: " + key)
        say("HSTREAM_STITCHER class=CudaStitchPano cameras=2")
        if fault == "calibrates_in_a_scan" and number == 0:
            say("HSTREAM_CALIBRATION stage=rink-mask status=started")
        for _ in range(observations // passes):
            time.sleep(pace)
            if interrupted:
                return cancelled()
        if wrapped and number == 0 and fault != "does_not_wrap":
            say("HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=%d" % (
                sum(float(part) * 60**index for index, part in enumerate(reversed(playback.split(":")))) * 10**9))
            if fault == "wraps_twice":
                say("HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=0")

    # The application's configurator saves the document it read, in its own spelling, and whether the
    # cameras' optics are frozen, where the game does not say.
    if application:
        written = dict(saved)
        written["stitching"] = dict(saved.get("stitching") or {})
        written["stitching"].setdefault("auto_input_lens_frozen", False)
        if fault == "freezes_the_optics":
            written["stitching"]["auto_input_lens_frozen"] = True
        config.write_text(yaml.safe_dump(written, default_flow_style=True))
    if fault == "changes_the_settings":
        changed = dict(saved)
        changed["rink"] = dict(saved.get("rink") or {}, scanned=True)
        config.write_text(yaml.safe_dump(changed))

    # The report: made from the game, the line and the launch's settings alone.
    replays = get(settings, "telemetry.reuse.mode", "off") != "off" and fault == "replays_for_a_scan"
    runtime = hashlib.sha256(("player-detector-runtime-migraphx-v1:program:" + (
        digest("another program")[:40] if fault == "says_another_program" else key)).encode()).hexdigest()
    model = digest("model", get(settings, "pipeline.primary-gie.config-file"), "replayed" if replays else "detected")
    if fault == "another_detector_when_wrapped" and wrapped:
        model = digest("another model")
    context = {
        "baseline_generation": (state / "stitching_generation_id").read_text().strip(),
        "output_generation": get(saved, "rink.stitched_output_generation"),
        "detector_model_identity": model,
        "detector_runtime_identity": runtime,
        "detector_identity": digest(model, runtime),
        "rink_mask_sha256": digest((state / "rink_mask_0.png").read_text()),
        "rink_mask_revision": get(saved, "rink.stitched_output_generation") + ":",
        "fieldmask_settings": "raise=0.25;lower=0.125;strict=1",
        # The angle the launch's settings resolve, as the launcher's scan says it; the stitcher's float is
        # another number where the float does not hold the angle.
        "output_rotation_degrees": "%f" % (struct.unpack("f", struct.pack("f", rotation))[0]
                                             if fault == "says_the_stitchers_float" and application else rotation),
        "source_context": digest("sources", *chapters),
    }
    if fault == "another_mask_setting_by_the_application" and application:
        context["fieldmask_settings"] = "raise=0.5;lower=0.125;strict=1"
    if wrapped:
        context.update(scan_clock="wrapped-elapsed-v1", scan_reference_ns="-2000000000",
                       decode_anchor_ns=str(int(digest("anchor", reference)[:8], 16)))
    else:
        context["decode_anchor_ns"] = str(round(start * 10**9))
    if fault == "another_report_each_launch":
        context["launch"] = str(time.time_ns())
    cameras = list(chapters)
    if fault == "selects_a_file_the_game_does_not_link":
        cameras[-1] += ".other"
    elif fault == "selects_one_camera_twice":
        cameras[-1] = cameras[0]
    selected = [{"timeline_pts_ns": index * interval * 10**6,
                 "cameras": [{"path": chapter, "source_pts_ns": index * interval * 10**6} for chapter in cameras]}
                for index in range(count)]
    document = {
        "observation_count": observations,
        "unavailable_reason": "",
        "plan": {
            "settings": {"frame_count": count, "duration_ns": int(seconds * 10**9), "interval_ns": interval * 10**6},
            "context": context,
            "selected": selected,
        },
    }
    beside = report.with_name(report.name + ".tmp-%d" % os.getpid())
    beside.write_text(yaml.safe_dump(document))
    if fault == "leaves_a_file_beside_the_report":
        report.write_bytes(beside.read_bytes())
    else:
        beside.rename(report)
    say("HSTREAM_PLAYER_FRAME_SCAN observations=%d selected=%d report=%s" % (observations, len(selected), report))
    if fault == "leaves_a_process":
        # A helper that outlives the launch for a few seconds, in the launch's own session.
        subprocess.Popen([sys.executable, "-c", "import time; time.sleep(4)"], stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return ended(0)


if __name__ == "__main__":
    sys.exit(main())
