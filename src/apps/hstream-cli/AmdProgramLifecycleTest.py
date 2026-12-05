"""Opt-in real-camera AMD Stop/abort and queued-seek qualification.

Requires HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a
saved, unrotated calibrated game with at least two seconds remaining, plus
ffprobe/ffmpeg. Video readback here is solely an offline output verifier.
"""

from decimal import Decimal
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import tempfile
import threading
import time


def clean_environment():
    """The caller's environment without what would make a run a desktop's or a managed job's."""
    env = os.environ.copy()
    for name in ["HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID"]:
        env.pop(name, None)
    return env


def verify_clip(path, frames, audio=True):
    probe = subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(path)],
        text=True, timeout=20,
    )
    streams = json.loads(probe)["streams"]
    video = next(stream for stream in streams if stream["codec_type"] == "video")
    assert int(video["nb_frames"]) == frames, (video, frames)
    if audio:
        audio = next(stream for stream in streams if stream["codec_type"] == "audio")
        assert float(video["start_time"]) == float(audio["start_time"]) == 0, streams
        assert abs(float(video["duration"]) - float(audio["duration"])) < (
            1 / int(audio["sample_rate"]) + 0.000001
        ), streams
    else:
        assert [stream["codec_type"] for stream in streams] == ["video"] and float(video["start_time"]) == 0, streams
    subprocess.run(
        ["ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-f", "null", "-"],
        stdout=subprocess.DEVNULL, check=True, timeout=30,
    )
    return video


class PictureMismatch(AssertionError):
    """Why an archive is not a copy of another: its reason is one of the four checks of `same_picture`."""

    def __init__(self, reason, detail):
        super().__init__((reason, detail))
        self.reason = reason
        self.detail = detail


def presentation_times(path):
    """The presentation time in seconds of each video frame, in order."""
    times = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "frame=pts_time", "-of", "csv=p=0",
         str(path)], text=True, timeout=60)
    return sorted(float(line.split(",")[0]) for line in times.splitlines() if line.strip())


def frame_psnr(copy, original, size, count, copy_frames="", original_frames=""):
    """PSNR in dB of `count` frames of copy, each against the frame of original at the same place, at `size`.

    Both streams are compared as 8-bit 4:2:0. The filter pairs frames by time, so both are first put on one time
    base and numbered there: two containers' rounding of the same timestamps then cannot shift a pair.
    """
    place = ",settb=1/25,setpts=N"
    stats = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(copy), "-i", str(original), "-lavfi",
         "[1:v]scale=%s:flags=area,format=yuv420p%s%s[original];[0:v]format=yuv420p%s%s[copy];"
         "[copy][original]psnr=stats_file=-:shortest=1" % (
             size.replace("x", ":"), original_frames, place, copy_frames, place),
         "-f", "null", "-"],
        stdout=subprocess.PIPE, text=True, check=True, timeout=180).stdout
    scores = [float(word[9:]) for line in stats.splitlines() for word in line.split() if word.startswith("psnr_avg:")]
    if len(scores) != count:
        raise PictureMismatch("frame count", (str(copy), "compared", len(scores), "expected", count))
    return scores


def same_picture(copy, original, frames, minimum=30.0):
    """Each frame of an archive copy shows the same frame of the original at the same time, at the copy's size.

    Four checks, each with its own reason in `PictureMismatch`. Both files have `frames` frames. Each frame is
    presented when the original's is. Each measures at least `minimum` against its own original frame: a wrong
    picture measures far under it. And each matches its own original better than the frame before it and the
    frame after it, which a neighbouring frame of the right passage would not.
    """
    size = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height",
         "-of", "csv=p=0:s=x", str(copy)], text=True, timeout=20).strip()
    assert frames >= 3, (str(copy), frames)
    shown, expected = presentation_times(copy), presentation_times(original)
    if len(shown) != frames or len(expected) != frames:
        raise PictureMismatch("frame count", (str(copy), len(shown), str(original), len(expected), frames))
    late = [i for i in range(frames) if abs(shown[i] - expected[i]) > 0.0005]
    if late:
        raise PictureMismatch("presentation time", (str(copy), late, shown, expected))
    own = frame_psnr(copy, original, size, frames)
    if min(own) < minimum:
        raise PictureMismatch("under the floor", (str(copy), size, own))
    first_dropped = ",trim=start_frame=1"
    last_dropped = ",trim=end_frame=%d" % (frames - 1)
    # before[i] pairs the copy's frame i + 1 with the original's frame i; after[i] pairs frame i with frame i + 1.
    before = frame_psnr(copy, original, size, frames - 1, copy_frames=first_dropped, original_frames=last_dropped)
    after = frame_psnr(copy, original, size, frames - 1, copy_frames=last_dropped, original_frames=first_dropped)
    displaced = sorted({i + 1 for i in range(frames - 1) if own[i + 1] <= before[i]} |
                       {i for i in range(frames - 1) if own[i] <= after[i]})
    if displaced:
        raise PictureMismatch("neighbour", (str(copy), displaced, own, before, after))
    return own


def recording_rate(game):
    """The slower frame rate among the game's recordings: the clock its stereo pairs run on."""
    root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    rates = []
    for path in sorted(list(root.glob("*")) + list(root.glob("*/*"))):
        if path.is_file() and path.suffix.lower() in (".mp4", ".mov", ".mkv") and "_hockeymon" not in path.parts:
            rate = subprocess.check_output(
                ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=r_frame_rate",
                 "-of", "csv=p=0", str(path)], text=True, timeout=30).strip().split(",")[0]
            numerator, denominator = rate.split("/")
            rates.append(Fraction(int(numerator), int(denominator)))
    assert rates, ("no recording found under", str(root))
    return min(rates)


def video_stream(path):
    probe = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_streams", "-of", "json", str(path)],
        text=True, timeout=20)
    return json.loads(probe)["streams"][0]


def region_psnr(first, second, region):
    """The least PSNR in dB, over the frames, between one region of two archives of the same size."""
    width, height, left, top = region
    crop = "crop=%d:%d:%d:%d,settb=1/25,setpts=N" % (width, height, left, top)
    stats = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(first), "-i", str(second), "-lavfi",
         "[0:v]%s[first];[1:v]%s[second];[first][second]psnr=stats_file=-:shortest=1" % (crop, crop),
         "-f", "null", "-"],
        stdout=subprocess.PIPE, text=True, check=True, timeout=120).stdout
    frames = [float(word[9:]) for line in stats.splitlines() for word in line.split() if word.startswith("psnr_avg:")]
    assert len(frames) == int(video_stream(first)["nb_frames"]) == int(video_stream(second)["nb_frames"]), (
        str(first), str(second), region, len(frames))
    return min(frames)


def region_colour(archive, region):
    """Mean red, green and blue of one region of an archive's first frame."""
    width, height, left, top = region
    pixels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(archive), "-frames:v", "1", "-vf",
         "crop=%d:%d:%d:%d" % (width, height, left, top), "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
        stdout=subprocess.PIPE, check=True, timeout=60).stdout
    assert len(pixels) == width * height * 3, (str(archive), len(pixels))
    return tuple(sum(pixels[channel::3]) / (width * height) for channel in range(3))


def run_clip(cli, game, start, path, extra, refused=None):
    """One short archive from a run that ends by itself, or a run refused with a message. Returns what it printed."""
    completed = subprocess.run(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
         "-t=0.1", "--options=telemetry.enabled=false",
         "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
         "--options=video_out.output_video_path=" + str(path)] + extra,
        env=clean_environment(), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, timeout=300)
    if refused:
        assert completed.returncode == 1 and refused in completed.stdout and not path.exists(), (
            str(path), completed.returncode, completed.stdout[-2000:])
    else:
        assert completed.returncode == 0 and path.exists(), (str(path), completed.returncode, completed.stdout[-2000:])
    return completed.stdout


def scoreboard_case(cli, game, start, directory, case):
    """The scoreboard is drawn where its settings place it, and nowhere else."""
    plain = directory / (case + "-off.mp4")
    run_clip(cli, game, start, plain, [])
    video = video_stream(plain)
    output_width, output_height = int(video["width"]), int(video["height"])
    # The baseline places a tenth of the width at the upper left. Both pictures here are twice as wide as high.
    board = (output_width // 10, output_width // 20, 0, 0)
    settings = directory / (case + ".yaml")
    marked = directory / (case + "-on.mp4")
    if case == "scoreboard_saved":
        # Saved corners in the stitched panorama.
        corners = {"perspective_polygon": [[100, 100], [700, 100], [700, 400], [100, 400]]}
        settings.write_text(json.dumps({"rink": {"scoreboard": corners}}))
        # Corners saved for another stitched output are refused, and nothing is written.
        stale = directory / (case + "-stale.yaml")
        stale.write_text(json.dumps({"rink": {"stitched_output_generation": "another output", "scoreboard": corners}}))
        run_clip(cli, game, start, directory / (case + "-stale.mp4"), ["--settings-overlay", str(stale)],
                 refused="belongs to another stitched output")
    else:
        # A recording of its own, in one colour, so that the place it lands in can be measured. The game is
        # `start` seconds in, and the offset brings the recording's first second there.
        recording = directory / "scoreboard-camera.mp4"
        subprocess.run(
            ["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=0xE01080:s=640x320:r=30:d=4",
             "-c:v", "libx264", "-pix_fmt", "yuv420p", str(recording)], check=True, timeout=60)
        offset = Decimal(start) - 1
        assert offset >= 0, "The scoreboard camera case needs a start of at least one second"
        whole, fraction = divmod(offset, 1)
        stamp = "-%02d:%02d:%02d.%04d" % (whole // 3600, whole % 3600 // 60, whole % 60, int(fraction * 10000))
        settings.write_text(json.dumps({"rink": {"scoreboard": {"camera": {
            "enabled": True, "files": [str(recording)], "source_dimensions": [640, 320],
            "polygon": [[0, 0], [639, 0], [639, 319], [0, 319]], "start_offset": stamp}}}}))
    run_clip(cli, game, start, marked, ["--settings-overlay", str(settings)])
    frames = int(video_stream(marked)["nb_frames"])
    assert frames == int(video["nb_frames"]) and frames > 0, (case, frames, video["nb_frames"])
    # Inside the board the two runs show different pictures. Beside it and below it they show the same one.
    inside = region_psnr(marked, plain, board)
    beside = region_psnr(marked, plain, (output_width // 2, output_height, output_width // 2, 0))
    below = region_psnr(marked, plain, (output_width // 2, output_height // 2, 0, output_height // 2))
    assert inside < 25 and beside > 33 and below > 33, (case, inside, beside, below)
    colour = None
    if case == "scoreboard_camera":
        # Away from the board's edges the picture is the recording's one colour.
        colour = region_colour(marked, (board[0] - 32, board[1] - 32, 16, 16))
        assert abs(colour[0] - 0xE0) < 24 and abs(colour[1] - 0x10) < 24 and abs(colour[2] - 0x80) < 24, colour
    print(json.dumps(dict(case=case, frames=frames, inside_db=round(inside, 1), beside_db=round(beside, 1),
                          below_db=round(below, 1), colour=colour and [round(value) for value in colour])), flush=True)


def recording_end(cli, game, start):
    """The synchronized end of the recording, from an unbounded run's first progress record."""
    process = subprocess.Popen(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
         "--options=telemetry.enabled=false",
         "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"],
        env=clean_environment(), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, bufsize=1,
    )
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()
    # The run has 150 s to report. Once it is asked to end it has 120 s, which covers the two phases in which
    # it retires its descendants and then the release of its claim, before it is killed. Every wait here is
    # bounded: a descendant that keeps the pipe open cannot hold the reader past the process's own end.
    total, asked, began = None, None, time.monotonic()
    while True:
        now = time.monotonic()
        if asked is None and (total is not None or now - began > 150):
            process.terminate()
            asked = now
        if asked is not None and now - asked > 120:
            process.kill()
            break
        try:
            line = lines.get(timeout=0.2)
        except queue.Empty:
            if process.poll() is not None:
                break
            continue
        if line is None:
            break
        if total is None and line.startswith("HSTREAM_PROGRESS processed_ns="):
            total = int(next(word[9:] for word in line.split() if word.startswith("total_ns=")))
    code = process.wait(timeout=30)
    assert total is not None and code == 143, ("recording end", total, code)
    return Decimal(start) + Decimal(total) / 10**9


def run_case(cli, game, start, directory, case, streaming=False):
    path = directory / (case + ".mp4")
    seek = case in ("queued_end_seek", "clip_source_eos")
    review = case in ("review_sigint", "review_sigterm")
    clip = case.startswith("clip_")
    boundary = case in ("clip_boundary", "clip_settings_overlay")
    # These end by themselves: a bounded run that writes nothing, an unbounded one at the source's end, and a
    # bounded archive of a game played without its recorded audio.
    discard = case == "discard"
    source_eos = case == "source_eos"
    video_only = case == "video_only"
    review_directory = None
    original_mask = None
    sinks = "FAKE" if seek or review or discard else "ENCODE_FILE"
    limit = Decimal("0.251")
    source_end = None
    if source_eos:
        source_end = recording_end(cli, game, start)
        start = str(source_end - Decimal("0.4"))
    archives = {}
    if case in ("archive_codecs", "archives_abort"):
        sinks += ",ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE"
        archives = {"program": (path, "hevc"), "program-4k": (directory / (case + "-4k.mp4"), "hevc"),
                    "program-mobile": (directory / (case + "-mobile.mp4"), "h264")}
    args = [
        cli, "-g", game, "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=" + sinks,
        "--start-time=" + start,
        "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
        "--options=video_out.output_video_path=" + str(path),
    ]
    if archives:
        args.extend(["-t=0.251" if case == "archive_codecs" else "-t=20",
                     "--options=pipeline.sink6.output-file=" + str(archives["program-4k"][0]),
                     "--options=pipeline.sink7.output-file=" + str(archives["program-mobile"][0])])
    if discard or video_only:
        args.append("-t=" + str(limit))
    if video_only:
        args.append("--options=pipeline.hmaudio.enable=0")
    if streaming:
        # The switch is spelled both ways, as the launchers and the reference run spell it.
        args.append("--options=telemetry.enabled=" + ("0" if discard else "false"))
        if case == "archive_controls":
            args.append("-t=.6")
        elif not clip and not archives and case not in ("limit_one", "discard", "source_eos", "video_only"):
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
    env = clean_environment()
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
                    elif case in ("sigterm", "archives_abort"):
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
        expected = {"clip_drain_abort": 143, "sigterm": 143, "archives_abort": 143, "abort_then_stop": 143, "paused_eof": 1, "queued_quit": 130, "clip_queued_quit": 130}.get(case, 0)
        if review:
            expected = 130 if case == "review_sigint" else 143
        assert code == expected, (case, code, expected)
        if case != "archive_codecs" and not boundary and case not in ("queued_quit", "queued_end_seek", "limit_one", "clip_source_eos", "clip_queued_quit", "discard", "source_eos", "video_only"):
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
        published = code == 0 and not seek and not discard
        assert path.exists() == published, (case, "publication")
        for kind, (filename, _) in archives.items():
            assert filename.exists() == published, (case, kind, "publication")
        # What the run said it would write, and at which size, whether or not it went on to publish it.
        announced, kinds, sizes = [], {}, {}
        for line in log:
            if line.startswith("HSTREAM_OUTPUT type=archive "):
                fields, _, filename = line.rstrip("\n").partition(" path=")
                record = dict(word.split("=", 1) for word in fields.split()[1:])
                announced.append((record["kind"], Path(filename), record["codec"]))
                kinds[record["sink"]] = record["kind"]
            elif line.startswith("HSTREAM_AMD_ARCHIVE "):
                record = dict(word.split("=", 1) for word in line.split()[1:])
                sizes[kinds[record["sink"]]] = (int(record["width"]), int(record["height"]))
        if archives:
            assert sorted(announced) == sorted((kind, filename, codec) for kind, (filename, codec) in archives.items()), (
                case, announced)
        if discard or source_eos or video_only or case == "archive_codecs":
            # The run ended where it was asked to, not merely with some frames. The clock is the recording's
            # own, read from its files: each pair is one period after the one before it.
            rate = recording_rate(game)
            assert frame_times, (case, "no frames")
            for index, moment in enumerate(frame_times):
                assert abs(moment - (frame_times[0] + Fraction(index * 10**9) / rate)) <= 1000, (
                    case, index, moment, frame_times[0], rate)
            if source_eos:
                # As many pairs as end by the recording's end, counted from the first. A count that falls
                # within a thousandth of a period of a whole number may be either neighbour.
                fit = (Fraction(source_end) * 10**9 - frame_times[0]) * rate / 10**9
                assert math.floor(fit - Fraction(1, 1000)) <= frames <= math.floor(fit + Fraction(1, 1000)), (
                    case, frames, float(fit))
            else:
                # The last pair is the first whose end completes the limit.
                assert frames == math.ceil(Fraction(limit) * rate), (case, frames, limit, rate)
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
            assert bool(completed) == (code == 0), (case, completed)
            if completed:
                assert frames > 0 and ("frames=" + str(frames) + " ") in completed[0], (case, frames, completed)
        if published:
            assert frames > 0, (case, "no completed frames")
            if case == "limit_one":
                assert frames == 1, (case, frames)
            if archives:
                for kind, (filename, codec) in archives.items():
                    observed = verify_clip(filename, frames)
                    assert observed["codec_name"] == codec, (kind, observed["codec_name"], codec)
                    # Each file has the size the run announced for it.
                    assert (int(observed["width"]), int(observed["height"])) == sizes[kind], (kind, observed, sizes)
                    # A copy shows Program's picture, frame for frame, whichever codec, size and bitrate it has.
                    if filename != path:
                        same_picture(filename, path, frames)
                # This launch overrides no size. Program's archive is then the cropper's picture, and each copy
                # is that picture's shape fitted inside the shipped bound of its kind.
                width, height = sizes["program"]
                for kind, (most_wide, most_high) in (("program-4k", (3840, 2160)), ("program-mobile", (1920, 1080))):
                    scale = min(Fraction(1), Fraction(most_wide, width), Fraction(most_high, height))
                    assert sizes[kind] == (int(width * scale) & ~1, int(height * scale) & ~1), (kind, sizes)
            else:
                video = verify_clip(path, frames, audio=not video_only)
                assert (int(video["width"]), int(video["height"])) == sizes["program"], (case, video, sizes)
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
            requested = ["limit_one", "clip_boundary", "clip_settings_overlay", "clip_interrupted", "sigterm", "clip_queued_quit", "archive_controls", "clip_drain_abort",
                         "archive_codecs", "archives_abort", "discard", "source_eos", "video_only",
                         "scoreboard_saved", "scoreboard_camera"]
        for case in requested or [
            "queued_end_seek", "limit_one", "quit_one", "desktop_quit", "sigint", "paused_quit", "paused_desktop_quit",
            "clip_boundary", "clip_settings_overlay", "clip_interrupted", "clip_source_eos", "clip_queued_quit",
            "paused_sigint", "sigterm", "abort_then_stop", "paused_eof", "queued_quit", "archive_codecs",
        ]:
            if case.startswith("scoreboard_"):
                scoreboard_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            else:
                run_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
