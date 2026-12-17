"""Run ordinary AMD Play on a private recording containing only the two cameras."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import fcntl
import os
import re
import signal
import subprocess
import sys
import tempfile

import yaml

from AmdProgramLifecycleTest import clean_environment, telemetry_run


def run(cli, game, start, env, *extra, succeeds=True, width=2048):
    command = [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
               "--start-time=" + start, "-t=0.25",
               "--options=stitching.control_point_matcher=akaze-hamming,stitching.control_point_filtering.epipolar_ransac=true,"
               "stitching.control_point_filtering.homography_consistency=true,pipeline.hmstitcher.calibration-frame-count=1,"
               f"stitching.max_output_width={width},stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,"
               "pipeline.hmplaycropper.show-scoreboard=0",
               "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml", *extra]
    result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, env=env, timeout=900)
    if (result.returncode == 0) != succeeds:
        raise AssertionError((result.returncode, result.stdout[-6000:]))
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after CLI exit"
    return result.stdout


def check_restart(log):
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", log, re.M)
    assert records == [("calibration", "complete"), ("playback-restart", "started"), ("playback-restart", "complete")], records
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", log, re.M)
    assert summary and int(summary[1]) > 0, log[-4000:]
    return int(summary[2])


def check_db_restart_edit(cli, game, start, env):
    # The Program restart opens its detector YAML after it has reloaded the saved
    # cameras for Program. A Linux write lease stops that open until the edit
    # has landed, without relying on stdout timing or modifying the worker.
    configs = Path(env.get("HM_CONFIG_ROOT") or "configs")
    with tempfile.NamedTemporaryFile(suffix=".yaml", dir="/tmp") as detector, ThreadPoolExecutor(1) as pool:
        detector.write((configs / "config_infer_yolov8_hockey.yaml").read_bytes())
        detector.flush()
        config = game / "_hockeymon/config.yaml"
        original = config.read_bytes()
        reviewed = yaml.safe_load(original)
        reviewed["rink"]["mask_frame"]["manually_reviewed"] = True
        config.write_text(yaml.safe_dump(reviewed, sort_keys=False))
        previous = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGIO})
        try:
            fcntl.fcntl(detector, fcntl.F_SETLEASE, fcntl.F_WRLCK)
            try:
                rejected = pool.submit(
                    run, cli, game, start, dict(env, HSTREAM_CALIBRATION_PENDING="1", HSTREAM_RINK_MASK_PAINT_FLOW="1"),
                    "--stitch-frame-time=00:00:00",
                    "--options=telemetry.enabled=1,"
                    f"pipeline.ds-playtracker.private-properties.telemetry-db-dir={game.parent / 'edited-telemetry'},"
                    f"pipeline.ds-playtracker.private-properties.telemetry-game-id={game.name},"
                    f"pipeline.primary-gie.config-file={detector.name}", succeeds=False)
                assert signal.sigtimedwait({signal.SIGIO}, 120), "Restart did not open its detector config"
                edited = yaml.safe_load(config.read_bytes())
                edited["game"]["stitching"]["frame_offsets"]["left"] += 1
                # A saved-only mask review would inspect this replacement and fail on its changed time.
                # The restart must leave it alone and report the camera edit at the map load.
                edited["rink"]["mask_frame"].update(manually_reviewed=False, selection="auto")
                replacement = config.with_suffix(".edit")
                replacement.write_text(yaml.safe_dump(edited, sort_keys=False))
                replacement.replace(config)
            finally:
                fcntl.fcntl(detector, fcntl.F_SETLEASE, fcntl.F_UNLCK)
            log = rejected.result()
        finally:
            config.write_bytes(original)
            signal.pthread_sigmask(signal.SIG_SETMASK, previous)
    assert "Camera sources changed during calibration" in log and "stage=playback-restart status=failed" in log, log[-4000:]
    assert "HSTREAM_AMD_FRAME " not in log and "HSTREAM_TELEMETRY manifest=" not in log, log[-4000:]


def main():
    cli, snapshot = (str(Path(arg).resolve()) for arg in sys.argv[1:])
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    cameras = yaml.safe_load((source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
    with tempfile.TemporaryDirectory(prefix="amd-one-pass-calibration-") as tmp:
        root = Path(tmp)
        game = root / "fresh-game"
        for side in ("left", "right"):
            for chapter in cameras[side]:
                path = source / chapter
                destination = game / (path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        env = clean_environment()
        env.update(HM_GAME_DIR=str(root), HM_OUTPUT_WORK_DIR=str(root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=snapshot)
        state = game / "_hockeymon"
        config = state / "config.yaml"
        rejected = run(cli, game, start, env, "--options=pipeline.hmstitcher.post-stitch-rotate-degrees=17", succeeds=False)
        assert "rotat" in rejected.lower() and not config.exists(), rejected[-4000:]
        database_dir = root / "telemetry"
        log = run(cli, game, start, env, "--options=stitching.stitch_frame_time=00:00:30",
                  "--stitch-frame-time=00:00:00", "--options=telemetry.enabled=1,"
                  f"pipeline.ds-playtracker.private-properties.telemetry-db-dir={database_dir},"
                  f"pipeline.ds-playtracker.private-properties.telemetry-game-id={game.name}")
        tracks = check_restart(log)
        manifests = re.findall(r"^HSTREAM_TELEMETRY manifest=(.+)$", log, re.M)
        assert len(manifests) == 1 and Path(manifests[0]).parent == database_dir, manifests
        recorded, times, observations, _, _ = telemetry_run(manifests[0])
        frames = len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M))
        assert recorded == (game.name, 1, "end-of-stream", frames) and len(times) == frames > 0, recorded
        assert observations == tracks > 0, (observations, tracks)
        assert not any(p.suffix.lower() == ".mp4" and not p.is_symlink() for p in root.rglob("*")), "Unexpected archive"
        saved = yaml.safe_load(config.read_text())
        calibration = saved["hstream_ui"]["stitching_calibration"]
        assert calibration["status"] == calibration["rink_mask_status"] == "complete", calibration
        assert calibration["backend_generation"]["stitch_frame_time"] == "00:00:00"
        assert len(saved["rink"]["mask_frame"]["sources"]) == 2
        generation = (state / "stitching_generation_id").read_bytes()
        owner = calibration["invalidation_id"]

        check_db_restart_edit(cli, game, start, env)

        # An ordinary Play changing only the sampled mask frame keeps the solved alignment.
        retimed = run(cli, game, start, env, "--options=stitching.rink_mask_frame_time=-2")
        assert check_restart(retimed) > 0
        saved = yaml.safe_load(config.read_text())
        calibration = saved["hstream_ui"]["stitching_calibration"]
        assert saved["rink"]["mask_frame"]["selection"] == "-00:00:02"
        assert calibration["invalidation_id"] == owner and (state / "stitching_generation_id").read_bytes() == generation

        # Changing only the effective canvas limit invalidates the maps at ordinary Play entry.
        resized = run(cli, game, start, env, "--options=stitching.rink_mask_frame_time=-2", width=1536)
        check_restart(resized)
        saved = yaml.safe_load(config.read_text())
        calibration = saved["hstream_ui"]["stitching_calibration"]
        assert calibration["invalidation_id"] != owner
        assert (state / "stitching_generation_id").read_bytes() != generation
        provenance = (state / "stitching_canvas_provenance").read_text()
        assert "max-output-width=1536" in provenance.splitlines()
        width = int(re.search(r"^canvas-width=(\d+)$", provenance, re.M)[1])
        assert 0 < width <= 1536
        owner = calibration["invalidation_id"]
        generation = (state / "stitching_generation_id").read_bytes()

        # The desktop can retain valid alignment when only the rink mask is stale.
        calibration.update(status="pending", rink_mask_status="pending", stale_from="rink-mask", artifacts_invalidated=True)
        config.write_text(yaml.safe_dump(saved, sort_keys=False))
        # Disabling the window must also skip its EGL setup on a GLX desktop.
        stale = run(cli, game, start, env, "--stitching-calibration-only", "--clean-expected-invalidation-id=" + owner,
                    "--options=game.stitching.frame_offsets.left=17.5", succeeds=False, width=1536)
        assert "saved camera synchronization" in stale and (state / "stitching_generation_id").read_bytes() == generation
        after_refusal = yaml.safe_load(config.read_text())
        assert after_refusal["game"]["stitching"]["frame_offsets"] == saved["game"]["stitching"]["frame_offsets"]
        # A cached alignment can play while the mask model store is unavailable.
        configs = Path(env.get("HM_CONFIG_ROOT") or "configs")
        application = yaml.safe_load((configs / "ds_hockey_app_config.yaml").read_text())
        model = next(asset for asset in application["pretrained-assets"] if asset["name"] == "ice-rink-mask2former-swin-s")
        model["path"] = "../pretrained/rink.onnx"
        (root / "pretrained").write_text("unavailable")
        app = root / "configs/offline.yaml"
        app.parent.mkdir()
        app.write_text(yaml.safe_dump(application, sort_keys=False))
        preview = run(cli, game, start, dict(env, GST_GL_PLATFORM="glx"), "-c", str(app), "--stitching-calibration-only",
                      "--enable-sinks=RENDER", "--show-scaled=0", "--clean-expected-invalidation-id=" + owner, width=1536)
        assert check_restart(preview) == 0, "Calibration-only playback ran analytics"
        assert "HSTREAM_AMD_STITCHED_PREVIEW" not in preview
        final = yaml.safe_load(config.read_text())["hstream_ui"]["stitching_calibration"]
        assert final["invalidation_id"] == owner and final["status"] == "complete" and final["rink_mask_status"] == "omitted"
        assert (state / "stitching_generation_id").read_bytes() == generation, "Cached playback replaced the maps"


if __name__ == "__main__":
    main()
