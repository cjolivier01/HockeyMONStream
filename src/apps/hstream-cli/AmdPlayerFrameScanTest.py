"""The player frame scan of Stitching Experiments, run by the AMD command line on a private recording."""
from pathlib import Path
import hashlib
import os
import re
import signal
import subprocess
import sys
import tempfile
import time

import yaml

from AmdProgramLifecycleTest import clean_environment

# What the baseline is calibrated with. A scan is given the same, so that it reads that calibration.
OPTIONS = ("--options=stitching.control_point_matcher=akaze-hamming,stitching.control_point_filtering.epipolar_ransac=true,"
           "stitching.control_point_filtering.homography_consistency=true,pipeline.hmstitcher.calibration-frame-count=1,"
           "stitching.max_output_width=2048,stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,"
           "pipeline.hmplaycropper.show-scoreboard=0,pipeline.hmaudio.enable=0",
           "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml")
INTERVAL_MS, FRAMES, SECONDS = 500, 2, 4
RECORD = re.compile(r"^HSTREAM_PLAYER_FRAME_SCAN observations=(\d+) selected=(\d+) report=(.+)$", re.M)
# The compiled detector program a launch loaded or built, by its key in the model cache.
PROGRAM = re.compile(r"^MIGraphX cache (?:hit|miss): ([0-9a-f]+)$", re.M)
CANCELLED = "Player frame scan cancelled before completion"


def command(cli, game, *extra):
    return [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", *OPTIONS, *extra]


def launch(cli, game, env, *extra, succeeds=True):
    result = subprocess.run(command(cli, game, *extra), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, env=env, timeout=900)
    if (result.returncode == 0) != succeeds:
        raise AssertionError((result.returncode, result.stdout[-6000:]))
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after CLI exit"
    return result.stdout


def scan_arguments(report, *where, seconds=SECONDS, interval_ms=INTERVAL_MS):
    """A scan's options. With no interval the launch names none, and the configuration's is used."""
    interval = (f"--stitching-player-scan-interval-ms={interval_ms}",) if interval_ms else ()
    return (f"--stitching-player-scan-output={report}", *interval, f"--stitching-player-scan-frame-count={FRAMES}",
            f"-t={seconds}", *where)


def state(game):
    """The baseline a scan reads: its saved configuration and generation, and its artifacts by name and size."""
    root = game / "_hockeymon"
    artifacts = {path.name: path.stat().st_size for path in root.iterdir()
                 if path.is_file() and not path.name.startswith(".") and path.name != "manifest.json"}
    return artifacts, (root / "config.yaml").read_bytes(), (root / "stitching_generation_id").read_bytes()


def reports(directory):
    return sorted(path.name for path in directory.iterdir())


def scan(cli, game, env, report, *where, seconds=SECONDS, interval_ms=INTERVAL_MS, sampled_ms=INTERVAL_MS):
    """One scan that must succeed, change nothing in the game and leave its report and nothing beside it.

    `sampled_ms` is the interval the scan must have sampled at, whether the launch named it or not."""
    before = state(game)
    report.unlink(missing_ok=True)
    log = launch(cli, game, env, *scan_arguments(report, *where, seconds=seconds, interval_ms=interval_ms))
    records = RECORD.findall(log)
    assert len(records) == 1, log[-4000:]
    observations, selected, path = records[0]
    assert Path(path) == report and reports(report.parent) == [report.name], (path, reports(report.parent))
    assert int(observations) == seconds * 1000 // sampled_ms and int(selected) == FRAMES, records
    assert state(game) == before, "A scan changed the game it read"
    saved = yaml.safe_load(report.read_text())
    plan = saved["plan"]
    assert saved["observation_count"] == int(observations) and not saved["unavailable_reason"], saved
    assert plan["settings"]["frame_count"] == FRAMES and plan["settings"]["interval_ns"] == sampled_ms * 10**6
    assert plan["settings"]["duration_ns"] == seconds * 10**9, plan["settings"]
    assert len(plan["selected"]) == FRAMES and plan["selected"][0]["timeline_pts_ns"] == 0, plan["selected"]
    chapters = {path.name for path in game.iterdir() if path.is_symlink()}
    for chosen in plan["selected"]:
        cameras = chosen["cameras"]
        assert len(cameras) == 2 and {Path(camera["path"]).name for camera in cameras} == chapters, cameras
    context = plan["context"]
    for name in ("detector_identity", "detector_model_identity", "detector_runtime_identity", "rink_mask_sha256"):
        assert re.fullmatch(r"[0-9a-f]{64}", context[name]), (name, context[name])
    assert re.fullmatch(r"raise=[-0-9.e]+;lower=[-0-9.e]+;strict=1", context["fieldmask_settings"]), context
    # The runtime identity is of the program this launch ran, which its model cache named when it loaded it: once
    # for each graph a scan builds, and the same one each time.
    programs = set(PROGRAM.findall(log))
    assert len(programs) == 1, (programs, log[-4000:])
    ran = hashlib.sha256(("player-detector-runtime-migraphx-v1:program:" + programs.pop()).encode()).hexdigest()
    assert context["detector_runtime_identity"] == ran, (context["detector_runtime_identity"], ran)
    return log, saved


def refused(cli, game, env, report, reason, *extra):
    before = state(game)
    log = launch(cli, game, env, *scan_arguments(report, *extra), succeeds=False)
    assert reason in log and not RECORD.search(log), log[-4000:]
    assert not reports(report.parent) and state(game) == before, "A refused scan left something behind"


def cancel(cli, game, env, report):
    """An interrupt while the scan's graph reads the recording: no report, whole or partial, and no claim."""
    before = state(game)
    process = subprocess.Popen(command(cli, game, *scan_arguments(report, "--start-time=0", seconds=300)),
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               env=env)
    lines = []
    try:
        for line in process.stdout:
            lines.append(line)
            # The stitcher names itself once it has loaded the saved maps for the scan's graph.
            if line.startswith("HSTREAM_STITCHER class="):
                break
        else:
            raise AssertionError("".join(lines)[-4000:])
        time.sleep(2)
        assert process.poll() is None, "The scan ended before it could be interrupted"
        process.send_signal(signal.SIGINT)
        rest, _ = process.communicate(timeout=120)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
    log = "".join(lines) + rest
    # 128 and the signal: the status of a run that was interrupted, as for a cancelled calibration.
    assert process.returncode == 128 + signal.SIGINT, (process.returncode, log[-4000:])
    assert CANCELLED in log and not RECORD.search(log), log[-4000:]
    assert not reports(report.parent), "A cancelled scan left a report"
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after a cancelled scan"
    assert state(game) == before, "A cancelled scan changed the game it read"


def main():
    cli, snapshot = (str(Path(arg).resolve()) for arg in sys.argv[1:])
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    cameras = yaml.safe_load((source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
    with tempfile.TemporaryDirectory(prefix="amd-player-frame-scan-") as tmp:
        root = Path(tmp)
        game = root / "baseline"
        for side in ("left", "right"):
            for chapter in cameras[side]:
                path = source / chapter
                destination = game / (path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        env = clean_environment()
        # The launches keep their diagnostics sessions with the test's own files, not in the account's.
        env.update(HM_GAME_DIR=str(root), HM_OUTPUT_WORK_DIR=str(root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=snapshot, XDG_STATE_HOME=str(root / "state"))
        out = root / "reports"
        out.mkdir()
        report = out / "scan.yaml"
        config = game / "_hockeymon/config.yaml"

        # The baseline: ordinary Play calibrates the two cameras and prepares the rink mask.
        launch(cli, game, env, "--start-time=" + start, "-t=0.25")
        calibration = yaml.safe_load(config.read_text())["hstream_ui"]["stitching_calibration"]
        assert calibration["status"] == calibration["rink_mask_status"] == "complete", calibration

        # From a place in the recording, as a command line asks for it.
        at = "--start-time=" + start
        log, plain = scan(cli, game, env, report, at)
        assert "HSTREAM_PLAYER_SCAN status=wrapping" not in log and "HSTREAM_CALIBRATION" not in log, log[-4000:]
        context = plain["plan"]["context"]
        assert "scan_clock" not in context and int(context["decode_anchor_ns"]) == round(float(start) * 10**9), context

        # A second launch reads the same frames with the same compiled detector: the same report, byte for byte.
        first = report.read_bytes()
        scan(cli, game, env, report, at)
        assert report.read_bytes() == first, "Two scans of one baseline differ"

        # Historical telemetry would replace the detector. A scan reads the detector whatever the launch says.
        scan(cli, game, env, report, at, "--options=telemetry.reuse.mode=detections")
        assert report.read_bytes() == first, "A scan under telemetry reuse differs"

        # A scan belongs to no calibration run. A shell that still exports another calibration's run would
        # otherwise have the rink filter refuse this baseline's own mask as superseded.
        stale = dict(env, HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="features",
                     HSTREAM_CALIBRATION_INVALIDATION_ID="another-calibration-run")
        scan(cli, game, stale, report, at)
        assert report.read_bytes() == first, "A scan under another calibration's environment differs"

        # The interval a launch does not name is the configuration's: here one second, so half the samples.
        scan(cli, game, env, report, at, "--options=hstream_ui.stitching_experiments.scan_interval_ms=1000",
             interval_ms=None, sampled_ms=1000)

        # The desktop's form: the search starts at a reference near the recording's end and goes on from Playback
        # start, in a second pass of the same process.
        log, wrapped = scan(cli, game, env, report, "--stitching-player-scan-reference=-00:00:02",
                            "--stitching-player-scan-playback-start=" + time.strftime("%H:%M:%S", time.gmtime(float(start))))
        passes = re.findall(r"^HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=(\d+)$", log, re.M)
        assert passes == [str(int(float(start)) * 10**9)], passes
        context = wrapped["plan"]["context"]
        assert context["scan_clock"] == "wrapped-elapsed-v1", context
        for name in ("detector_identity", "detector_model_identity", "detector_runtime_identity", "rink_mask_sha256",
                     "fieldmask_settings", "baseline_generation", "output_generation"):
            assert context[name] == plain["plan"]["context"][name], name
        report.unlink()

        # A number the launch does not name is the configuration's, and this baseline's calibration frame count
        # is one: no count a scan can select, so the launch is refused instead of scanning for some other.
        before = state(game)
        log = launch(cli, game, env, f"--stitching-player-scan-output={report}", f"-t={SECONDS}", at, succeeds=False)
        assert "Invalid player scan arguments" in log and not RECORD.search(log), log[-4000:]
        assert not reports(out) and state(game) == before, "A refused scan left something behind"

        # The detector is identified by its compiled program, which the model cache names.
        refused(cli, game, env, report, "enable runtime.amd.model_cache", at,
                "--options=runtime.amd.model_cache.enable=false")
        cancel(cli, game, env, report)

        # A launch that ordinary Play would calibrate first, here for another canvas limit, is not scanned, and
        # the baseline is not calibrated again either.
        refused(cli, game, env, report, "Player frame scanning requires a completed baseline calibration", at,
                "--options=stitching.max_output_width=1536")


if __name__ == "__main__":
    main()
