"""Run the desktop's telemetry selections through the ROCm CLI and native publication.

    AmdManagedTelemetryTest.py CLI FINALIZER [--one]

CLI is the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one application
(`hstream-cli-one`). What both programs are held to alike is written once; where the answer is the launcher's
own, the test names what each program says (ANSWERS).
"""

from contextlib import contextmanager, nullcontext
import fcntl
import json
import os
from pathlib import Path
import pty
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
import uuid

import yaml

from AmdProgramLifecycleTest import clean_environment, telemetry_run, verify_clip, video_stream

# What each program says where the answer is the launcher's own.
#   legacy_frames    a desktop's launch that switches its recording off: the launcher plays it with its default
#                    runner, whose record of a pair carries its detections and tracks; the application has one
#                    graph, and says in one line that the launch records nothing
#   restores_screen  a termination while the progress screen is up: the launcher takes the signal and puts the
#                    terminal back; the application has no handler for it in a playing stage and dies by it
#   claim_left       a termination once the game is claimed: the launcher releases its claim; the application's
#                    is left in the game, where the next launch is refused by it until it is reviewed or removed
#   aborted          what a terminated run's database says of its run: the launcher marks it failed; the
#                    application's is as its writer left it
#   render           whether the program plays the run under a window's sink: both do, the one application
#                    since it plays a managed run under its preview
#   manifest_lock    a managed run's admission: the launcher takes its run's manifest's lock once it has claimed
#                    the game, to mark what the run must produce; the application reads the manifest before it
#                    claims and takes that lock only where it registers an output
SWITCHED_OFF = "AMD session: this launch records no telemetry, as its own settings say"
ANSWERS = {
    "launcher": dict(legacy_frames=True, restores_screen=True, claim_left=False, aborted="failed", render=True,
                     manifest_lock=True),
    "one": dict(legacy_frames=False, restores_screen=False, claim_left=True, aborted="incomplete", render=True,
                manifest_lock=False),
}
answers = ANSWERS["launcher"]


def saved_capture(root, case):
    db_dir = root / (case + "-saved-telemetry")
    overlay = root / (case + "-saved.yaml")
    overlay.write_text(yaml.safe_dump({
        "hstream_ui": {"job": {"capture_telemetry": True}},
        "pipeline": {"ds-playtracker": {"private-properties": {"telemetry-db-dir": str(db_dir)}}},
    }))
    return overlay, db_dir


def unchecked_unmanaged(cli, application, game, start, root, desktop):
    # Both launchers can guard the child's lifetime. The desktop also sends its overlay selection.
    case = "play-unchecked" if desktop else "guarded-direct"
    overlay, db_dir = saved_capture(root, case)
    env = clean_environment()
    env.update(HM_GAME_DIR=str(game.parent), HSTREAM_UI_PARENT_PID=str(os.getpid()))
    if desktop:
        env["HSTREAM_UI_PREVIEW_OVERLAYS"] = ""
    run = subprocess.run([cli, "-g", game.name, "-c", application, "--enable-sources=URI-MULTIPLE",
                          "--enable-sinks=FAKE", "--start-time=" + start, "-t=0.251",
                          "--settings-overlay", str(overlay), "--options=hstream_ui.job.capture_telemetry=false",
                          "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=" + game.name],
                         env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, timeout=300)
    assert run.returncode == 0, (case, run.stdout[-4000:])
    lines = run.stdout.splitlines()
    frames = [line for line in lines if line.startswith("HSTREAM_AMD_FRAME ")]
    announced = [Path(line.partition("manifest=")[2].strip()) for line in lines
                 if line.startswith("HSTREAM_TELEMETRY manifest=")]
    assert frames and not (game / "_hockeymon" / "game-operation.yaml").exists(), (case, run.stdout[-4000:])
    said = [line for line in lines if line.startswith(SWITCHED_OFF)]
    if desktop:
        legacy = all(" detections=" in line and " tracks=" in line for line in frames)
        assert legacy == answers["legacy_frames"], (case, "the record of a pair", frames[:1])
        assert len(said) == (0 if answers["legacy_frames"] else 1), (case, "what the launch says of its recording", said)
        assert not db_dir.exists() and not announced, (case, announced)
    else:
        assert not said, (case, "a launch that records says it does not", said)
        assert len(announced) == 1 and announced[0].parent == db_dir, (case, announced)
        result, samples, *_ = telemetry_run(announced[0])
        assert result == (game.name, 1, "end-of-stream", len(frames)) and len(samples) == len(frames), (case, result)
    print(json.dumps(dict(case=case, frames=len(frames), recorded=bool(announced))), flush=True)


@contextmanager
def hold_lock(path):
    with os.fdopen(os.open(path, os.O_CREAT | os.O_RDWR, 0o600), "r+b") as locked:
        fcntl.flock(locked, fcntl.LOCK_EX)
        yield locked


def has_open_lock(pid, lock):
    for descriptor in Path(f"/proc/{pid}/fd").glob("*"):
        try:
            if descriptor.samefile(lock):
                return True
        except FileNotFoundError:
            pass  # A different descriptor closed while its directory was being scanned.
    return False


def child_with_open_lock(job, lock):
    # The finalizer forks the CLI. Its open descriptor pins the exact admission step while we hold the lock.
    children = Path(f"/proc/{job.pid}/task/{job.pid}/children")
    deadline = time.monotonic() + 90
    while job.poll() is None and time.monotonic() < deadline:
        for pid in children.read_text().split():
            if has_open_lock(pid, lock):
                return int(pid)
        time.sleep(.02)
    raise AssertionError(("CLI did not reach lock", str(lock), job.poll()))


def abort_before_claim(cli, application, game, screen):
    # Keep the admission lock held through process exit. A signal must end this wait without needing the lock.
    state = game / "_hockeymon"
    lock = state / ".game-operation.lock"
    owner = state / "game-operation.yaml"
    case = "cancel-before-claim-pty" if screen else "cancel-before-claim"
    args = [cli, "-g", game.name, "-c", application, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"]
    if screen:
        args += ["--progress-ui", "--progress-ui-refresh-ms=100"]
    env = clean_environment()
    env.update(HM_GAME_DIR=str(game.parent), TERM="xterm")
    master, slave = pty.openpty()
    with os.fdopen(master, "rb", buffering=0) as terminal, os.fdopen(slave, "r+b", buffering=0) as console:
        fcntl.ioctl(console, termios.TIOCSWINSZ, struct.pack("HHHH", 50, 140, 0, 0))
        with hold_lock(lock), subprocess.Popen(args, env=env, stdin=console, stdout=console, stderr=console) as job:
            sent, output = False, bytearray()
            deadline = time.monotonic() + 90
            try:
                while job.poll() is None and time.monotonic() < deadline:
                    if select.select([terminal], [], [], .02)[0]:
                        output.extend(os.read(master, 65536))
                    if not sent and has_open_lock(job.pid, lock):
                        assert not owner.exists(), (case, "already claimed the game")
                        job.terminate()
                        sent = True
                        deadline = time.monotonic() + 5
                assert sent, (case, "did not reach game admission", output[-1000:])
                assert job.poll() in (-signal.SIGTERM, 128 + signal.SIGTERM), (case, job.returncode, output[-1000:])
                assert not owner.exists(), (case, "claim left")
                while select.select([terminal], [], [], 0)[0]:
                    output.extend(os.read(master, 65536))
            finally:
                if job.poll() is None:
                    job.kill()
                    job.wait(timeout=5)
    if screen:
        _, entered, drawn = output.partition(b"\x1b[?1049h")
        assert entered, (case, "the screen never took the terminal", output[-1000:])
        restored = b"\x1b[?1049l" in drawn and b"\x1b[?25h" in drawn
        assert restored == answers["restores_screen"], (case, "the terminal after a termination", output[-1000:])
    print(json.dumps(dict(case=case, exit=job.returncode, claim_left=False)), flush=True)


def abort_during_admission(job, game_lock, game, work):
    child = child_with_open_lock(job, game / "_hockeymon" / ".game-operation.lock")
    owner = game / "_hockeymon" / "game-operation.yaml"
    if answers["manifest_lock"]:
        manifest_lock = work / ".manifest.lock"
        with hold_lock(manifest_lock):
            fcntl.flock(game_lock, fcntl.LOCK_UN)
            assert child_with_open_lock(job, manifest_lock) == child
            claim = yaml.safe_load(owner.read_text())
            assert claim["process_id"] == child, claim
            os.kill(child, signal.SIGTERM)
        return
    # No lock stands between the claim and the run here: the program is terminated as soon as its claim does.
    fcntl.flock(game_lock, fcntl.LOCK_UN)
    claim, deadline = None, time.monotonic() + 90
    while job.poll() is None and time.monotonic() < deadline:
        try:
            claim = yaml.safe_load(owner.read_text())
        except (OSError, yaml.YAMLError):
            claim = None
        if isinstance(claim, dict) and "process_id" in claim:
            break
        time.sleep(.005)
    assert isinstance(claim, dict) and claim.get("process_id") == child, ("the claim of the run's program", claim)
    os.kill(child, signal.SIGTERM)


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
    gate = hold_lock(game / "_hockeymon" / ".game-operation.lock") if control == "abort-startup" else nullcontext()
    with gate as game_lock, subprocess.Popen(
            args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as job:
        try:
            acted = False
            if control == "abort-startup":
                abort_during_admission(job, game_lock, game, work)
                acted = True
            elif control:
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
        except AssertionError:
            if job.poll() is not None:
                print(job.communicate(timeout=5)[0][-4000:], file=sys.stderr)
            if log.exists():
                print(log.read_text(errors="replace")[-4000:], file=sys.stderr)
            raise
        finally:
            if game_lock is not None:
                game_lock.close()
            if job.poll() is None:
                job.terminate()
                try:
                    job.wait(timeout=120)
                except subprocess.TimeoutExpired:
                    job.kill()
                    job.wait(timeout=30)
    diagnostic = log.read_text(errors="replace")[-4000:] if log.exists() else output[-4000:]
    assert not control or acted, (case, "no action before exit", job.returncode, diagnostic)
    claim = game / "_hockeymon" / "game-operation.yaml"
    terminated = control in ("abort", "abort-startup")
    assert claim.exists() == (terminated and answers["claim_left"]), (case, "the game's claim", claim.exists())
    # A claim a terminated run left is what the next launch would be refused by: the test takes it away.
    claim.unlink(missing_ok=True)
    if control in ("abort", "abort-startup"):
        manifest = yaml.safe_load((work / "run.yaml").read_text())
        assert job.returncode == 143 and manifest["state"] == "failed", (case, job.returncode, diagnostic)
        assert set(game.iterdir()) == before, (case, "published after abort")
        databases = [Path(line.partition("manifest=")[2].strip()) for line in log.read_text().splitlines()
                     if line.startswith("HSTREAM_TELEMETRY manifest=")]
        if control == "abort-startup":
            assert not databases and not manifest.get("outputs"), (case, databases, manifest.get("outputs"))
            assert manifest["runner_exit"] == 143 and not manifest["runner_succeeded"], (case, manifest)
        else:
            assert len(databases) == 1, (case, databases)
            (db_game, complete, outcome, _), *_ = telemetry_run(databases[0])
            assert (db_game, complete, outcome) == (game.name, 0, answers["aborted"]), (
                case, db_game, complete, outcome)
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
        # The launcher's stored configuration names the files its launch read; the application's is the
        # configurator's, which holds the documents it read.
        if answers["legacy_frames"]:
            named = config["launch"]["configuration-files"]["application"]
            assert Path(named).resolve() == Path(application).resolve(), case
        else:
            assert "configuration-files" not in config["launch"] and "input-documents" in config, case
        assert config["resolved"]["hstream_ui"]["job"]["capture_telemetry"] is True, case
    if encoding:
        if frames is None:
            frames = int(video_stream(artifacts["program"])["nb_frames"])
        assert frames > 0 and verify_clip(artifacts["program"], frames, remuxed=True)["codec_name"] == "hevc", case
        assert json.loads(artifacts["sidecar"].read_text())["game_id"] == game.name, case
    print(json.dumps(dict(case=case, frames=frames, artifacts=sorted(artifacts))), flush=True)


if __name__ == "__main__":
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    answers = ANSWERS["one" if "--one" in sys.argv[3:] else "launcher"]
    cli, finalizer = map(os.path.abspath, sys.argv[1:3])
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
        for screen in (False, True):
            abort_before_claim(cli, application, game, screen)
        for case, sink, checked, control in (
            ("cancel-during-admission", "FAKE", True, "abort-startup"),
            ("telemetry-only", "FAKE", True, None), ("render-stop", "RENDER", True, "stop"),
            ("archive-checked", "ENCODE_FILE", True, None), ("archive-aborted", "ENCODE_FILE", True, "abort"),
            ("archive-unchecked", "ENCODE_FILE", False, None),
        ):
            if sink == "RENDER" and not answers["render"]:
                print(json.dumps(dict(case=case, played=False, why="a window's sink is the preview's")), flush=True)
                continue
            run_managed(cli, finalizer, application, game, start, root, case, sink, checked, control)
        for desktop in (True, False):
            unchecked_unmanaged(cli, application, game, start, root, desktop)
