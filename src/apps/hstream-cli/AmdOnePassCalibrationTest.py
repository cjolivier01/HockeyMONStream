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
import threading

import yaml

from AmdProgramLifecycleTest import (SCOREBOARD_SELECTOR, clean_environment, dialogue, scoreboard_corners, selector,
                                     telemetry_run, write_scoreboard_corners)


def launch(cli, game, start, *extra, width=2048, scoreboard="0"):
    return [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
            "--start-time=" + start, "-t=0.25",
            "--options=stitching.control_point_matcher=akaze-hamming,stitching.control_point_filtering.epipolar_ransac=true,"
            "stitching.control_point_filtering.homography_consistency=true,pipeline.hmstitcher.calibration-frame-count=1,"
            f"stitching.max_output_width={width},stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,"
            "pipeline.hmplaycropper.show-scoreboard=" + scoreboard,
            "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml", *extra]


def run(cli, game, start, env, *extra, succeeds=True, width=2048, scoreboard="0"):
    command = launch(cli, game, start, *extra, width=width, scoreboard=scoreboard)
    result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, env=env, timeout=900)
    if (result.returncode == 0) != succeeds:
        raise AssertionError((result.returncode, result.stdout[-6000:]))
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after CLI exit"
    return result.stdout


def request_owner_stop(game):
    # What the ownership dialog's Stop records with the game's owner: the same owner, asked to stop, one
    # revision on. No signal follows it; the calibration reads the record.
    record = game / "_hockeymon/game-operation.yaml"
    owner = yaml.safe_load(record.read_text())
    owner.update(cancel_requested=True, revision=owner["revision"] + 1)
    pending = record.with_name(".game-operation-test-stop")
    pending.write_text(yaml.safe_dump(owner, sort_keys=False))
    pending.replace(record)


def check_stopped_calibration(cli, game, start, env, by_owner=False):
    # The desktop's Stop calibration is SIGINT. A calibration stopped that way, or by a stop recorded with
    # the game's owner, has not failed: the launch prints no failed record, which the desktop would show as a
    # failure, and ends with the signal's status, or with 1 where no signal came.
    command = [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
               "--start-time=" + start, "-t=0.25",
               "--options=stitching.control_point_matcher=akaze-hamming,pipeline.hmstitcher.calibration-frame-count=1,"
               "stitching.max_output_width=2048,stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,"
               "pipeline.hmplaycropper.show-scoreboard=0",
               "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml"]
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, env=env)
    watchdog = threading.Timer(600, process.kill)
    watchdog.start()
    lines, stopped = [], False
    try:
        for line in process.stdout:
            lines.append(line)
            if not stopped and line.startswith("HSTREAM_CALIBRATION stage="):
                if by_owner:
                    request_owner_stop(game)
                else:
                    process.send_signal(signal.SIGINT)
                stopped = True
        code = process.wait()
    finally:
        watchdog.cancel()
    log = "".join(lines)
    assert stopped, "The launch ended before its calibration printed a record: " + log[-4000:]
    assert code == (1 if by_owner else 128 + signal.SIGINT), (code, log[-4000:])
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", log, re.M), log[-4000:]
    assert "CANCELLED" in log, log[-4000:]
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after a stopped calibration"


def check_restart(log):
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", log, re.M)
    assert records == [("calibration", "complete"), ("playback-restart", "started"), ("playback-restart", "complete")], records
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", log, re.M)
    assert summary and int(summary[1]) > 0, log[-4000:]
    return int(summary[2])


def set_saved_scalar(text, path, value):
    # The camera receipt includes YAML scalar spellings. Preserve every byte outside this edit.
    node = yaml.compose(text)
    for name in path[:-1]:
        node = next(child for key, child in node.value if key.value == name)
    for key, child in node.value:
        if key.value == path[-1]:
            return text[:child.start_mark.index] + value + text[child.end_mark.index:]
    assert not node.flow_style and node.value
    first = node.value[0][0].start_mark
    entry = f"{path[-1]}: {value}\n" + " " * first.column
    return text[:first.index] + entry + text[first.index:]


def check_db_restart_edit(cli, game, start, env):
    # The detector open occurs after calibration selects its inputs. Hold that open
    # while replacing one input, then check what the real Program reader accepts.
    configs = Path(env.get("HM_CONFIG_ROOT") or "configs")
    config = game / "_hockeymon/config.yaml"
    mask = game / "_hockeymon/rink_mask_0.png"
    original_config, original_png = config.read_text(), mask.read_bytes()
    reviewed_key = ("rink", "mask_frame", "manually_reviewed")
    reviewed = set_saved_scalar(original_config, reviewed_key, "true")
    with tempfile.NamedTemporaryFile(suffix=".yaml", dir="/tmp") as detector, ThreadPoolExecutor(1) as pool:
        detector.write((configs / "config_infer_yolov8_hockey.yaml").read_bytes())
        detector.flush()
        previous = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGIO})
        try:
            for edit in ("camera", "selection", "png", "unchanged"):
                config.write_text(reviewed)
                if edit == "unchanged":
                    mask.write_bytes(original_png)
                telemetry_dir = game.parent / ("restart-telemetry-" + edit)
                fcntl.fcntl(detector, fcntl.F_SETLEASE, fcntl.F_WRLCK)
                try:
                    playback = pool.submit(
                        run, cli, game, start,
                        dict(env, HSTREAM_CALIBRATION_PENDING="1", HSTREAM_RINK_MASK_PAINT_FLOW="1"),
                        "--stitch-frame-time=00:00:00", "--options=telemetry.enabled=1,"
                        f"pipeline.ds-playtracker.private-properties.telemetry-db-dir={telemetry_dir},"
                        f"pipeline.ds-playtracker.private-properties.telemetry-game-id={game.name},"
                        f"pipeline.primary-gie.config-file={detector.name}", succeeds=edit == "unchanged")
                    assert signal.sigtimedwait({signal.SIGIO}, 120), "Restart did not open its detector config"
                    if edit in ("camera", "selection"):
                        text = config.read_text()
                        if edit == "camera":
                            # Opening review again would inspect the unreviewed replacement before the camera check.
                            offset = yaml.safe_load(text)["game"]["stitching"]["frame_offsets"]["left"]
                            text = set_saved_scalar(text, ("game", "stitching", "frame_offsets", "left"), str(offset + 1))
                            text = set_saved_scalar(text, reviewed_key, "false")
                        else:
                            # The replacement agrees with its own saved setting and the same Hugin maps.
                            text = set_saved_scalar(text, ("stitching", "rink_mask_frame_time"), "auto")
                        text = set_saved_scalar(text, ("rink", "mask_frame", "selection"), "auto")
                        replacement = config.with_suffix(".edit")
                        replacement.write_text(text)
                        replacement.replace(config)
                    elif edit == "png":
                        replacement = mask.with_name("edited-mask.png")
                        subprocess.run(["ffmpeg", "-v", "error", "-i", str(mask), "-vf", "negate",
                                        "-pix_fmt", "gray", "-frames:v", "1", str(replacement)], check=True)
                        assert replacement.read_bytes() != original_png
                        replacement.replace(mask)
                finally:
                    fcntl.fcntl(detector, fcntl.F_SETLEASE, fcntl.F_UNLCK)
                log = playback.result()
                if edit == "unchanged":
                    assert check_restart(log) > 0 and "HSTREAM_TELEMETRY manifest=" in log, log[-4000:]
                else:
                    reason = ("Camera sources changed during calibration" if edit == "camera" else
                              "Rink mask changed before playback could restart")
                    assert reason in log and "stage=playback-restart status=failed" in log, log[-4000:]
                    assert "HSTREAM_AMD_FRAME " not in log and "HSTREAM_TELEMETRY manifest=" not in log, log[-4000:]
                    assert not list(telemetry_dir.glob("*.db")), f"{edit} restart created a telemetry database"
        finally:
            config.write_text(original_config)
            mask.write_bytes(original_png)
            signal.pthread_sigmask(signal.SIG_SETMASK, previous)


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
        # Each stopped calibration has a game of its own, so that the checks after them start from two cameras.
        for name, by_owner in (("stopped-game", False), ("owner-stopped-game", True)):
            stopped_game = root / name
            for path in game.rglob("*"):
                if path.is_symlink():
                    (stopped_game / path.relative_to(game)).parent.mkdir(parents=True, exist_ok=True)
                    (stopped_game / path.relative_to(game)).symlink_to(path.resolve(strict=True))
            check_stopped_calibration(cli, stopped_game, start, env, by_owner)
        state = game / "_hockeymon"
        config = state / "config.yaml"
        # A launch that is refused creates nothing. A rotation is refused where the stitcher would not be given it.
        rejected = run(cli, game, start, env,
                       "--options=pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=17", succeeds=False)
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

        # An ordinary Play changing only the sampled mask frame keeps the solved alignment. This one draws
        # the scoreboard, which nobody has chosen corners for: it plays on the shared graph, whose cropper is
        # the one that asks, at the first picture of the Program that follows the calibration. The restart is
        # acknowledged when the selector opens, as the desktop closes its calibration dialog on that
        # acknowledgement: the first pair is the operator's to release, and the operator here answers only
        # once the acknowledgement is in.
        unattended = dict(env, HM_NO_SCOREBOARD="1")
        shared_graph = "HSTREAM_HIGH_BIT_DEPTH mode=forced-on "
        zeros = [[0, 0]] * 4
        chosen = [[100, 20], [300, 20], [300, 120], [100, 120]]
        assert scoreboard_corners(config) is None, scoreboard_corners(config)
        acknowledged = []

        def page(line):
            if line.startswith("HSTREAM_CALIBRATION stage=playback-restart status=complete "):
                acknowledged.append(line)
            return SCOREBOARD_SELECTOR.search(line)

        def operator(found):
            assert acknowledged, "The restart was not acknowledged before the operator answered the selector"
            code, body = selector(found, "/save", points=chosen)
            assert code == 200, (code, body[:200])

        attended = {name: value for name, value in env.items()
                    if name not in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH")}
        code, lines, taken = dialogue(
            launch(cli, game, start, "--options=stitching.rink_mask_frame_time=-2", scoreboard="1"), attended,
            [(page, operator)], limit=900)
        retimed = "".join(lines)
        assert code == 0 and taken == 1, (code, taken, retimed[-6000:])
        assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after CLI exit"
        assert check_restart(retimed) > 0
        assert shared_graph in retimed and scoreboard_corners(config) == chosen, (
            scoreboard_corners(config), retimed[-3000:])
        saved = yaml.safe_load(config.read_text())
        calibration = saved["hstream_ui"]["stitching_calibration"]
        assert saved["rink"]["mask_frame"]["selection"] == "-00:00:02"
        assert calibration["invalidation_id"] == owner and (state / "stitching_generation_id").read_bytes() == generation

        # Changing only the effective canvas limit invalidates the maps at ordinary Play entry. The launch
        # has corners saved for the output it replaces, and calibration retires them: the Program that follows
        # has none, and takes the runner that can ask for them although the launch did not start on it.
        write_scoreboard_corners(config, [[10, 10], [200, 10], [200, 100], [10, 100]])
        resized = run(cli, game, start, unattended, "--options=stitching.rink_mask_frame_time=-2", width=1536,
                      scoreboard="1")
        check_restart(resized)
        assert shared_graph in resized and scoreboard_corners(config) == zeros, (
            scoreboard_corners(config), resized[-3000:])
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

        # That mask-only state again, launched at another rotation than the output the game still names. The
        # calibration is pending, so it is this launch's to finish, and its passes replace that output. The
        # launch drops it first and records the mask it is about to make: the mask of a selected time is then
        # published over no completed output, and neither kind of mask is left beside the old one's record.
        # The alignment and its owner stay.
        for angle, mask_time in ((3, "-00:00:01"), (5, "auto")):
            saved_text = config.read_text()
            named = yaml.safe_load(saved_text)["rink"]["stitched_output_generation"]
            assert "\npost-stitch-rotate-degrees:%d\n" % angle not in named, named
            for key, value in (("status", "pending"), ("rink_mask_status", "pending"), ("stale_from", "rink-mask"),
                               ("artifacts_invalidated", "true")):
                saved_text = set_saved_scalar(saved_text, ["hstream_ui", "stitching_calibration", key], value)
            config.write_text(saved_text)
            turned = run(cli, game, start, env, "--stitch-rotate-degrees=%d" % angle,
                         "--options=stitching.rink_mask_frame_time=" + mask_time, width=1536)
            assert "rotated by %d degrees and the game's rink mask was made for" % angle in turned, turned[-4000:]
            assert check_restart(turned) > 0, "A pending mask's game did not play at another rotation"
            now = yaml.safe_load(config.read_text())
            assert "\npost-stitch-rotate-degrees:%d\n" % angle in now["rink"]["stitched_output_generation"], now["rink"]
            assert now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == angle, now["stitching"]
            calibration = now["hstream_ui"]["stitching_calibration"]
            assert calibration["invalidation_id"] == owner, calibration
            assert calibration["status"] == calibration["rink_mask_status"] == "complete", calibration
            assert (state / "stitching_generation_id").read_bytes() == generation, "The launch replaced the maps"


if __name__ == "__main__":
    main()
