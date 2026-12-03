"""Opt-in real-camera AMD Stop/abort and queued-seek qualification.

Requires HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a
saved, unrotated calibrated game with at least two seconds remaining, plus
ffprobe/ffmpeg. Video readback here is solely an offline output verifier.
"""

from decimal import Decimal
import hashlib
import json
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import tempfile
import threading
import time


def verify_clip(path, frames):
    probe = subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(path)],
        text=True, timeout=20,
    )
    streams = json.loads(probe)["streams"]
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    audio = next(stream for stream in streams if stream["codec_type"] == "audio")
    assert int(video["nb_frames"]) == frames, (video, frames)
    assert float(video["start_time"]) == float(audio["start_time"]) == 0, streams
    assert abs(float(video["duration"]) - float(audio["duration"])) < (
        1 / int(audio["sample_rate"]) + 0.000001
    ), streams
    subprocess.run(
        ["ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-f", "null", "-"],
        stdout=subprocess.DEVNULL, check=True, timeout=30,
    )
    return video
    return video["codec_name"]


def run_case(cli, game, start, directory, case, streaming=False):
    path = directory / (case + ".mp4")
    seek = case in ("queued_end_seek", "clip_source_eos")
    review = case in ("review_sigint", "review_sigterm")
    clip = case.startswith("clip_")
    boundary = case in ("clip_boundary", "clip_settings_overlay")
    review_directory = None
    original_mask = None
    sinks = "FAKE" if seek or review else "ENCODE_FILE"
    archives = {}
    if case == "archive_codecs":
        sinks += ",ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE"
        archives = {"program": (path, "hevc"), "program-4k": (directory / "4k.mp4", "hevc"),
                    "program-mobile": (directory / "mobile.mp4", "h264")}
    args = [
        cli, "-g", game, "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=" + sinks,
        "--start-time=" + start,
        "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
        "--options=video_out.output_video_path=" + str(path),
    ]
    if archives:
        args.extend(["-t=0.251", "--options=pipeline.sink6.output-file=" + str(archives["program-4k"][0]),
                     "--options=pipeline.sink7.output-file=" + str(archives["program-mobile"][0])])
    if streaming:
        args.append("--options=telemetry.enabled=false")
        if case == "archive_controls":
            args.append("-t=.6")
        elif not clip and case != "limit_one":
            args.append("-t=20")
    if clip:
        # Start is the synchronized source time, including when supplied by the game.
        endpoint = Decimal(start) + (Decimal("0.251") if boundary or case == "clip_drain_abort" else 86400)
        args.append("--clip-end-time=" + str(endpoint))
        if case == "clip_boundary":
            args.remove("--start-time=" + start)
            args.extend(["--options=playback.start_seconds=" + start, "-t=0.251"])
    if case == "clip_settings_overlay":
        args.remove("--start-time=" + start)
        args.remove("--options=video_out.output_video_path=" + str(path))
        path = directory / "program,clip=overlay.mp4"
        overlay = directory / "settings,run=1.yaml"
        overlay.write_text(json.dumps({"video_out": {"output_video_path": str(path)},
                                       "playback": {"start_seconds": float(start)}}))
        args.extend(["--settings-overlay", str(overlay), "-t=0.251"])
    if case == "limit_one":
        args.append("-t=0.001")
    env = os.environ.copy()
    for name in ["HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID"]:
        env.pop(name, None)
    if review:
        env["HSTREAM_RINK_MASK_PAINT_FLOW"] = "1"
    process = subprocess.Popen(
        args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True, bufsize=1,
    )
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()

    def send(command):
        process.stdin.write(command + "\n")
        process.stdin.flush()

    frames = 0
    frame_times = []
    clip_result = []
    acted = False
    pause_acknowledged = False
    seek_ok = False
    started = time.monotonic()
    log = []
    try:
        if seek:
            send("@seek-relative 9223372036854775807 1")
        elif case in ("queued_quit", "clip_queued_quit"):
            send("@quit")
        while time.monotonic() - started < 150:
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                break
            log.append(line)
            seek_ok |= "HSTREAM_SEEK status=ok generation=1" in line
            if review and line.startswith("HSTREAM_RINK_MASK_PAINT status=ready directory-hex="):
                review_directory = Path(os.fsdecode(bytes.fromhex(line.split("directory-hex=")[1].strip())))
                assert (review_directory / "paint-preview.png").is_file()
                assert (review_directory.parent / "game-operation.yaml").is_file()
                original_mask = hashlib.sha256((review_directory.parent / "rink_mask_0.png").read_bytes()).digest()
                process.send_signal(signal.SIGINT if case == "review_sigint" else signal.SIGTERM)
                acted = True
            if line.startswith("HSTREAM_CLIP_RESULT "):
                clip_result.append(line.strip().split("reason=", 1)[1])
            if line.startswith("HSTREAM_AMD_FRAME "):
                frames += 1
                if clip:
                    frame_times.append(int(next(word[8:] for word in line.split() if word.startswith("time-ns="))))
                if case == "clip_drain_abort" and not acted and frame_times[-1] >= int(endpoint * 10**9):
                    acted = True
                    process.terminate()
                if case != "clip_drain_abort" and not acted and frames >= (1 if case in ("quit_one", "archive_controls") else 20):
                    acted = True
                    if case == "archive_controls":
                        for command in ["@seek 0 1", "@reset-progress-rate 2", "@set-preview-active program 3",
                                        "@set-preview-overlays 4 1 0 0", "@process-pause 5"]:
                            send(command)
                    elif case == "quit_one":
                        send("@quit")
                    elif case in ("desktop_quit", "clip_interrupted"):
                        send("q")
                    elif case == "sigint":
                        process.send_signal(signal.SIGINT)
                    elif case == "sigterm":
                        process.terminate()
                    elif case == "abort_then_stop":
                        os.kill(process.pid, signal.SIGSTOP)
                        os.waitpid(process.pid, os.WUNTRACED)
                        process.terminate()
                        process.send_signal(signal.SIGINT)
                        os.kill(process.pid, signal.SIGCONT)
                    elif case.startswith("paused_"):
                        send("@process-pause 9")
            if "HSTREAM_PROCESS_PAUSE status=prepared generation=9" in line:
                pause_acknowledged = True
                if case == "paused_quit":
                    send("@quit")
                elif case == "paused_desktop_quit":
                    os.kill(process.pid, signal.SIGSTOP)
                    os.waitpid(process.pid, os.WUNTRACED)
                    os.kill(process.pid, signal.SIGCONT)
                    send("q")
                elif case == "paused_eof":
                    process.stdin.close()
                elif case == "paused_sigint":
                    os.kill(process.pid, signal.SIGSTOP)
                    os.waitpid(process.pid, os.WUNTRACED)
                    os.kill(process.pid, signal.SIGCONT)
                    process.send_signal(signal.SIGINT)
        code = process.wait(timeout=5)
        expected = {"clip_drain_abort": 143, "sigterm": 143, "abort_then_stop": 143, "paused_eof": 1, "queued_quit": 130, "clip_queued_quit": 130}.get(case, 0)
        if review:
            expected = 130 if case == "review_sigint" else 143
        assert code == expected, (case, code, expected)
        if not archives and not boundary and case not in ("queued_quit", "queued_end_seek", "limit_one", "clip_source_eos", "clip_queued_quit"):
            assert acted, (case, "control request was never sent")
        if review:
            assert frames == 0 and review_directory and not review_directory.exists()
            assert not (review_directory.parent / ".rink-mask-paint-current").exists()
            assert not (review_directory.parent / "game-operation.yaml").exists()
            assert hashlib.sha256((review_directory.parent / "rink_mask_0.png").read_bytes()).digest() == original_mask
        if case.startswith("paused_"):
            assert pause_acknowledged, (case, "pause was never acknowledged")
        if clip:
            reason = "end-boundary" if boundary else "source-eos" if seek else "interrupted"
            assert clip_result == [reason], (case, clip_result)
            if boundary:
                boundary_ns = int(endpoint * 10**9)
                assert len(frame_times) >= 2 and frame_times[-2] < boundary_ns <= frame_times[-1], frame_times
        published = code == 0 and not seek
        assert path.exists() == published, (case, "publication")
        if case == "archive_controls":
            for ack in ["HSTREAM_SEEK status=failed generation=1 reason=local-render-required",
                        "HSTREAM_PROGRESS status=reset generation=2", "HSTREAM_PREVIEW channel=program status=unavailable generation=3",
                        "HSTREAM_PREVIEW_OVERLAYS status=failed generation=4", "HSTREAM_PROCESS_PAUSE status=failed generation=5"]:
                assert any(ack in line for line in log), (case, ack)
            assert any(line.startswith("HSTREAM_PROGRESS processed_ns=") and "generation=2" in line for line in log)
        if streaming:
            game_root = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos")))
            assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists()
            completed = [line for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
            assert bool(completed) == published, (case, completed)
            if published:
                assert ("frames=" + str(frames) + " ") in completed[0], completed
        if published:
            assert frames > 0, (case, "no completed frames")
            if case == "limit_one":
                assert frames == 1, (case, frames)
            if archives:
                announced = []
                for line in log:
                    if line.startswith("HSTREAM_OUTPUT type=archive "):
                        fields, _, filename = line.rstrip("\n").partition(" path=")
                        record = dict(word.split("=", 1) for word in fields.split()[1:])
                        announced.append((record["kind"], Path(filename), record["codec"]))
                expected = []
                for kind, (filename, codec) in archives.items():
                    observed = verify_clip(filename, frames)
                    assert observed == codec, (kind, observed, codec)
                    expected.append((kind, filename, observed))
                assert sorted(announced) == sorted(expected), (announced, expected)
            else:
                video = verify_clip(path, frames)
            if case == "archive_controls":
                numerator, denominator = map(int, video["avg_frame_rate"].split("/"))
                # The command sequence must leave the requested 0.6 s intact at this source rate.
                assert 0.6 - 1e-6 <= float(video["duration"]) <= 0.6 + denominator / numerator + 1e-6, video
        if case in ("queued_quit", "queued_end_seek", "clip_queued_quit", "clip_source_eos"):
            assert frames == 0, (case, "consumed a frame", frames)
        if seek:
            assert seek_ok, "Startup seek was not applied"
        print(json.dumps(dict(case=case, exit=code, frames=frames, published=published)), flush=True)
    except BaseException:
        print("".join(log), file=sys.stderr)
        raise
    finally:
        if process.poll() is None:
            os.kill(process.pid, signal.SIGCONT)
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        reader.join(timeout=2)
        process.stdout.close()
        if not process.stdin.closed:
            process.stdin.close()


if __name__ == "__main__":
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-program-lifecycle-") as directory:
        # Pass review_sigint and review_sigterm for a disposable, unreviewed saved mask.
        streaming = "--streaming" in sys.argv[2:]
        requested = [arg for arg in sys.argv[2:] if arg != "--streaming"]
        if streaming and not requested:
            requested = ["limit_one", "clip_boundary", "clip_settings_overlay", "clip_interrupted", "sigterm", "clip_queued_quit", "archive_controls", "clip_drain_abort"]
        for case in requested or [
            "queued_end_seek", "limit_one", "quit_one", "desktop_quit", "sigint", "paused_quit", "paused_desktop_quit",
            "clip_boundary", "clip_settings_overlay", "clip_interrupted", "clip_source_eos", "clip_queued_quit",
            "paused_sigint", "sigterm", "abort_then_stop", "paused_eof", "queued_quit", "archive_codecs",
        ]:
            run_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
