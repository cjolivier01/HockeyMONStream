"""Run the desktop's telemetry selections through the ROCm CLI and native publication."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import uuid

import yaml

from AmdProgramLifecycleTest import clean_environment, telemetry_run, verify_clip, video_stream


def saved_capture(root, case):
    db_dir = root / (case + "-saved-telemetry")
    overlay = root / (case + "-saved.yaml")
    overlay.write_text(yaml.safe_dump({
        "hstream_ui": {"job": {"capture_telemetry": True}},
        "pipeline": {"ds-playtracker": {"private-properties": {"telemetry-db-dir": str(db_dir)}}},
    }))
    return overlay, db_dir


def unchecked_play(cli, application, game, start, root):
    # With neither capture nor video output selected, the desktop launches without a publication manifest.
    overlay, db_dir = saved_capture(root, "play-unchecked")
    env = clean_environment()
    env.update(HM_GAME_DIR=str(game.parent), HSTREAM_UI_PARENT_PID=str(os.getpid()))
    run = subprocess.run([cli, "-g", game.name, "-c", application, "--enable-sources=URI-MULTIPLE",
                          "--enable-sinks=FAKE", "--start-time=" + start, "-t=0.251",
                          "--settings-overlay", str(overlay), "--options=hstream_ui.job.capture_telemetry=false"],
                         env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, timeout=300)
    assert run.returncode == 0, run.stdout[-4000:]
    frames = [line for line in run.stdout.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")]
    assert frames and all(" detections=" in line and " tracks=" in line for line in frames), "expected legacy frames"
    assert not db_dir.exists() and "HSTREAM_TELEMETRY manifest=" not in run.stdout, run.stdout[-4000:]
    assert not (game / "_hockeymon" / "game-operation.yaml").exists()
    print(json.dumps(dict(case="play-unchecked", frames=len(frames), recorded=False)), flush=True)


def run_managed(cli, finalizer, application, game, start, root, case, sink, checked, control=None):
    run_id = case + "-" + uuid.uuid4().hex
    work_root = root / case
    work = work_root / game.name / "runs" / run_id
    encoding = sink == "ENCODE_FILE"
    args = [finalizer, "--game-dir", str(game), "--work-root", str(work_root), "--run-id", run_id]
    if not encoding:
        args.append("--telemetry-only")
    args += ["--", cli, "-g", game.name, "-c", application, "--enable-sources=URI-MULTIPLE",
             "--enable-sinks=" + sink, "--start-time=" + start, "-t=20" if control else "-t=0.251",
             "--options=hstream_ui.job.capture_telemetry=" + str(checked).lower(),
             "--options=pipeline.hmaudio.enable=1"]
    if case == "archive-unchecked":
        overlay, saved_db_dir = saved_capture(root, case)
        args += ["--settings-overlay", str(overlay)]
    if checked:
        private = "--options=pipeline.ds-playtracker.private-properties."
        args += [private + "telemetry-db-dir=" + str(work_root / game.name),
                 private + "telemetry-game-id=" + game.name]
    env = clean_environment()
    env["HM_GAME_DIR"] = str(game.parent)
    if sink == "RENDER":
        env["HSTREAM_AMD_PREVIEW_OFFSCREEN"] = "1"
        devices = root / "alsa.conf"
        devices.write_text("</usr/share/alsa/alsa.conf>\npcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
        env["ALSA_CONFIG_PATH"] = str(devices)
        args += ["--ui-preview-windows=program:1001", "--ui-preview-active=program",
                 "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"]

    before = set(game.iterdir())
    log = work / "pipeline.log"
    with subprocess.Popen(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True) as job:
        try:
            acted = False
            if control:
                deadline = time.monotonic() + 240
                while job.poll() is None and time.monotonic() < deadline:
                    if log.exists() and "\nHSTREAM_AMD_FRAME sequence=2 " in log.read_text(errors="replace"):
                        if control == "stop":
                            job.stdin.write("q\n")
                            job.stdin.flush()
                        else:
                            job.terminate()
                        acted = True
                        break
                    time.sleep(.05)
            output, _ = job.communicate(timeout=300)
        finally:
            if job.poll() is None:
                job.terminate()
                try:
                    job.wait(timeout=120)
                except subprocess.TimeoutExpired:
                    job.kill()
                    job.wait(timeout=30)
    diagnostic = log.read_text(errors="replace")[-4000:] if log.exists() else output[-4000:]
    assert not control or acted, (case, "no action before exit", job.returncode, diagnostic)
    assert not (game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    if control == "abort":
        manifest = yaml.safe_load((work / "run.yaml").read_text())
        assert job.returncode == 143 and manifest["state"] == "failed", (case, job.returncode, diagnostic)
        assert set(game.iterdir()) == before, (case, "published after abort")
        databases = [Path(line.partition("manifest=")[2].strip()) for line in log.read_text().splitlines()
                     if line.startswith("HSTREAM_TELEMETRY manifest=")]
        assert len(databases) == 1, (case, databases)
        (db_game, complete, outcome, _), *_ = telemetry_run(databases[0])
        assert (db_game, complete, outcome) == (game.name, 0, "failed"), (case, db_game, complete, outcome)
        print(json.dumps(dict(case=case, exit=job.returncode, published=False)), flush=True)
        return

    assert job.returncode == 0, (case, job.returncode, diagnostic)
    receipt = yaml.safe_load((game / "_hockeymon" / ("hstream-job-" + run_id + ".yaml")).read_text())
    assert receipt["state"] == "complete" and not work.exists(), (case, receipt["state"], str(work))
    assert receipt["telemetry_required"] == checked and receipt["telemetry_only"] == (not encoding), case
    if case == "archive-unchecked":
        assert not saved_db_dir.exists(), (case, "wrote the saved recording directory despite the live opt-out")
    artifacts = {item["kind"]: Path(item["destination"]) for item in receipt["artifacts"]}
    wanted = ({"telemetry"} if checked else set()) | ({"program", "sidecar"} if encoding else set())
    assert set(artifacts) == wanted and len(artifacts) == len(receipt["artifacts"]), (case, artifacts)
    assert set(artifacts.values()) == set(game.iterdir()) - before, (case, artifacts)
    frames = None
    if checked:
        (recorded_game, complete, outcome, frames), pts, _, cameras, configurations = telemetry_run(artifacts["telemetry"])
        assert (recorded_game, complete, outcome) == (game.name, 1, "end-of-stream"), (case, recorded_game, complete, outcome)
        assert len(pts) == frames > 0 and pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), (case, pts)
        assert 0 < cameras <= frames, (case, frames, cameras)
        assert len(configurations) == 1, (case, len(configurations))
        config = yaml.safe_load(configurations[0])
        assert Path(config["launch"]["configuration-files"]["application"]).resolve() == Path(application).resolve(), case
        assert config["resolved"]["hstream_ui"]["job"]["capture_telemetry"] is True, case
    if encoding:
        if frames is None:
            frames = int(video_stream(artifacts["program"])["nb_frames"])
        assert frames > 0 and verify_clip(artifacts["program"], frames, remuxed=True)["codec_name"] == "hevc", case
        assert json.loads(artifacts["sidecar"].read_text())["game_id"] == game.name, case
    print(json.dumps(dict(case=case, frames=frames, artifacts=sorted(artifacts))), flush=True)


if __name__ == "__main__":
    cli, finalizer = map(os.path.abspath, sys.argv[1:])
    # Exercise the same application YAML delivered with the CLI, under its normal config root.
    application = str((Path(os.environ.get("HM_CONFIG_ROOT", "configs")) / "ds_hockey_app_config.yaml").absolute())
    name = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    original = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / name
    with tempfile.TemporaryDirectory(prefix="amd-managed-telemetry-") as tmp:
        root = Path(tmp)
        game = root / "games" / name
        game.mkdir(parents=True)
        # Each case publishes into a disposable recording with the same camera paths and saved calibration.
        state = original / "_hockeymon"
        shutil.copytree(state, game / state.name, symlinks=True)
        # Published outputs belong to the original recording. Its inventory drops absent files on refresh.
        inventory = state / "manifest.json"
        published = {item["path"] for item in json.loads(inventory.read_text())["files"]
                     if item["role"] == "published"} if inventory.exists() else set()
        for entry in original.iterdir():
            if entry != state and entry.name not in published:
                (game / entry.name).symlink_to(entry.resolve())
        for case, sink, checked, control in (
            ("telemetry-only", "FAKE", True, None), ("render-stop", "RENDER", True, "stop"),
            ("archive-checked", "ENCODE_FILE", True, None), ("archive-aborted", "ENCODE_FILE", True, "abort"),
            ("archive-unchecked", "ENCODE_FILE", False, None),
        ):
            run_managed(cli, finalizer, application, game, start, root, case, sink, checked, control)
        unchecked_play(cli, application, game, start, root)
