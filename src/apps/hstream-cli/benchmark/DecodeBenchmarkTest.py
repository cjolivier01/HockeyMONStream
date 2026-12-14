#!/usr/bin/env python3
"""Exercise real CLI hardware decode, chapter boundaries, independent camera EOS and timed runs."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

RESULT = re.compile(r"^Camera (\w+): (\d+) frames in ([\d.]+) s, ([\d.]+) FPS$", re.M)
PROGRESS = re.compile(r"^Camera (\w+): decoded (\d+) frames, ([\d.]+) FPS( \(warmup\))?$", re.M)


def check_timed_runs(cli, root, env):
    """--seconds ends every camera by the clock and --warmup leaves the start of the run out of the result."""
    # Enough video that no decoder reaches its end within a few seconds: as many chapters of one
    # file as a camera's two-digit chapter number allows. A desktop GPU decodes 13,000 of these
    # frames a second per camera.
    subprocess.run([
        "gst-launch-1.0", "-q", "videotestsrc", "num-buffers=3000", "!",
        "video/x-raw,format=I420,width=320,height=240,framerate=30/1", "!", "openh264enc", "!", "h264parse", "!",
        "mp4mux", "!", "filesink", f"location={root / 'long.mp4'}",
    ], check=True, timeout=300)
    game = root / "timed"
    for camera in (1, 2):
        (game / f"cam{camera}").mkdir(parents=True)
        for part in range(1, 100):
            (game / f"cam{camera}" / f"GX{part:02}{camera:04}.MP4").symlink_to(root / "long.mp4")
    available = 99 * 3000

    def run(*options):
        began = time.monotonic()
        result = subprocess.run([cli, "--benchmark-decode", game.name, *options], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=120)
        return result, time.monotonic() - began

    # Six seconds, of which the first three do not count.
    result, elapsed = run("--seconds=6", "--warmup=3")
    assert result.returncode == 0, result.stdout
    assert "Timing: 6 s per camera, the first 3 s not counted (warmup)\n" in result.stdout, result.stdout
    assert 5.5 < elapsed < 30, (elapsed, result.stdout)
    results = {name: (int(frames), float(seconds), float(rate)) for name, frames, seconds, rate
               in RESULT.findall(result.stdout)}
    assert results.keys() == {"cam1", "cam2"}, result.stdout
    progress = {}
    for name, frames, rate, warming in PROGRESS.findall(result.stdout):
        progress.setdefault((name, bool(warming)), []).append(int(frames))
    for name, (frames, seconds, rate) in results.items():
        # The window is the three seconds after the warmup, as each end was really observed.
        assert 2.6 < seconds < 3.6, result.stdout
        assert 0 < frames < available, f"The generated chapters are too short for this decoder\n{result.stdout}"
        assert abs(frames / seconds - rate) <= 0.006 * rate + 0.01, result.stdout
        # Two seconds in, the record counts the run so far and says it is warmup. Two seconds after
        # the warmup the count has started again from its end: it holds those two seconds of frames,
        # where a count of the whole run would hold three seconds more than the warmup record did.
        warming, counted = progress.get((name, True)), progress.get((name, False))
        assert warming and counted, result.stdout
        assert counted[0] < warming[-1] + 2.5 * rate, result.stdout
        assert counted[0] < frames, result.stdout
    total = re.search(r"^Total: 2 cameras, (\d+) frames in ([\d.]+) s$", result.stdout, re.M)
    assert total and int(total[1]) == sum(frames for frames, _, _ in results.values()), result.stdout
    assert float(total[2]) == max(seconds for _, seconds, _ in results.values()), result.stdout
    headline = re.search(r"^Simultaneous decode: ([\d.]+) FPS \(slowest camera: (\w+)\)$", result.stdout, re.M)
    assert headline and float(headline[1]) == results[headline[2]][2] == min(r for _, _, r in results.values())

    # A timed run without a warmup counts from the shared start and has no warmup records.
    result, elapsed = run("--seconds=2")
    assert result.returncode == 0 and "Timing: 2 s per camera\n" in result.stdout, result.stdout
    assert "(warmup)" not in result.stdout and 1.8 < elapsed < 30, (elapsed, result.stdout)
    for name, frames, seconds, rate in RESULT.findall(result.stdout):
        assert 1.9 < float(seconds) < 2.6 and 0 < int(frames) < available, result.stdout

    # A warmup also applies to complete playlists and to a frame count: about six seconds of
    # video at the rate just measured, of which the first two do not count.
    chapters = min(99, max(1, round(min(rate for _, _, rate in results.values()) * 6 / 3000)))
    sized = root / "sized"
    for camera in (1, 2):
        (sized / f"cam{camera}").mkdir(parents=True)
        for part in range(1, chapters + 1):
            (sized / f"cam{camera}" / f"GX{part:02}{camera:04}.MP4").symlink_to(root / "long.mp4")
    for options, timing in (((), "complete playlists"), ((f"--frames={chapters * 3000}",),
                                                         f"{chapters * 3000} frames per camera")):
        result = subprocess.run([cli, "--benchmark-decode", sized.name, *options, "--warmup=2"], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
        assert result.returncode == 0, result.stdout
        assert f"Timing: {timing}, the first 2 s not counted (warmup)\n" in result.stdout, result.stdout
        counted = {name: int(frames) for name, frames, _, _ in RESULT.findall(result.stdout)}
        assert counted.keys() == {"cam1", "cam2"}, result.stdout
        assert all(0 < frames < chapters * 3000 for frames in counted.values()), result.stdout

    def refused(*options):
        result = subprocess.run([cli, "--benchmark-decode", "n2", *options], env=env, capture_output=True,
                                text=True, timeout=120)
        assert result.returncode == 1 and "Total:" not in result.stdout, result
        return result.stderr

    # A camera whose video ends inside the warmup has nothing to report, and the run says which.
    # The cameras of n2 have 30 and 19 frames: they are done long before, and the run ends with them.
    for options in (("--warmup=30",), ("--seconds=60", "--warmup=30"), ("--frames=15", "--warmup=30")):
        errors = refused(*options)
        assert re.search(r"Decode benchmark: Camera cam[12]: nothing decoded after the 30 s warmup\n", errors), errors
    # A time limit past the end of the video is no limit: the playlists are decoded whole.
    result = subprocess.run([cli, "--benchmark-decode", "n2", "--seconds=30"], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, timeout=120)
    assert result.returncode == 0 and "Timing: 30 s per camera\n" in result.stdout, result.stdout
    assert {name: int(frames) for name, frames, _, _ in RESULT.findall(result.stdout)} == {"cam1": 30, "cam2": 19}

    usage = "Decode benchmark: Usage: hstream-cli --benchmark-decode GAME_ID [--frames=N | --seconds=N] [--warmup=N]\n"
    for options, expected in [
        (["--seconds=0"], "Decode benchmark: --seconds requires a positive integer\n"),
        (["--warmup=-1"], "Decode benchmark: --warmup requires a whole number of seconds\n"),
        (["--frames=0"], "Decode benchmark: --frames requires a positive integer per camera\n"),
        (["--frames=5", "--seconds=5"], "Decode benchmark: Use --frames or --seconds, not both\n"),
        (["--seconds=3", "--warmup=3"], "Decode benchmark: --warmup must be shorter than --seconds\n"),
        (["--seconds=3", "--seconds=4"], usage),
        (["--minutes=1"], usage),
    ]:
        errors = refused(*options)
        assert errors.endswith(expected), errors


def check_amd_stitching_bounds(cli, configs, root, env):
    state = root / "n2/_hockeymon"
    state.mkdir()
    (state / "config.yaml").write_text(
        "game:\n  videos: {left: [cam1/GX010001.MP4], right: [cam2/GX010002.MP4]}\n"
        "  stitching: {frame_offsets: {left: 0, right: 0}}\n")
    cmd = [cli, "--benchmark-stitching", "--game-id=n2", "--enable-sinks=FAKE",
           "--options=stitching.enabled=false"]
    for start, options, expected in [
        ("0", ["--time-limit=0.1"], 3),
        ("0.01", ["--time-limit=0.05"], 2),
        ("0", ["--clip-end-time=0.1"], 4),
        ("0", ["--clip-end-time=0.1", "--time-limit=0.1", "-c", str(configs / "ds_hockey_app_config.yaml")], 4),
    ]:
        run = subprocess.run(cmd + [f"--start-time={start}"] + options, env=env, capture_output=True,
                             text=True, timeout=60)
        assert run.returncode == 0, run.stderr
        assert f"HSTREAM_STITCH_BENCHMARK_COMPLETE frames={expected}\n" in run.stdout, run.stdout
    for options, expected in [
        (["--clip-end-time=0.2", "--time-limit=0.1"], "--time-limit ends before --clip-end-time"),
        (["--time-limit=0.1", "-c", str(root / "missing.yaml")], "missing.yaml"),
    ]:
        run = subprocess.run(cmd + options, env=env, capture_output=True, text=True, timeout=60)
        assert run.returncode and expected in run.stderr, run


def main(cli, configs):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        env = dict(os.environ, HM_CONFIG_ROOT=str(configs), HM_GAME_DIR=str(root),
                   HSTREAM_USER_CONFIG_SNAPSHOT=str(root / "user.yaml"))
        (root / "user.yaml").write_text("schema: 1\nsource_path: ''\nvalues: {}\n")
        for frames in (11, 19):
            subprocess.run([
                "gst-launch-1.0", "-q", "mp4mux", "name=mux", "!", "filesink", f"location={root / f'{frames}.mp4'}",
                "videotestsrc", f"num-buffers={frames}", "!", "video/x-raw,format=I420,width=320,height=240,framerate=30/1",
                "!", "openh264enc", "!", "h264parse", "!", "queue", "!", "mux.video_0",
                "audiotestsrc", "num-buffers=48", "!", "audio/x-raw,rate=48000,channels=1", "!", "voaacenc",
                "!", "queue", "!", "mux.audio_0",
            ], check=True, timeout=30)
        for count in (1, 2, 3, 4):
            game = root / f"n{count}"
            expected = {}
            for camera in range(1, count + 1):
                folder = game / f"cam{camera}"
                folder.mkdir(parents=True)
                chapters = [11, 19] if camera % 2 else [19]
                expected[folder.name] = sum(chapters)
                for part, frames in enumerate(chapters, 1):
                    (folder / f"GX{part:02}{camera:04}.MP4").symlink_to(root / f"{frames}.mp4")
            for limit in (None, 15):
                args = [cli, "--benchmark-decode", game.name] + ([f"--frames={limit}"] if limit else [])
                run = subprocess.run(args, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, timeout=60)
                counts = {name: int(frames) for name, frames in re.findall(r"^Camera (\w+): (\d+) frames in ", run.stdout, re.M)}
                want = {name: min(limit or frames, frames) for name, frames in expected.items()}
                assert run.returncode == 0 and counts == want, run.stdout
                assert f"{sum(want.values())} frames in " in run.stdout.split("Total: ")[-1], run.stdout
                rates = {name: float(rate) for name, rate in
                         re.findall(r"^Camera (\w+): \d+ frames in [\d.]+ s, ([\d.]+) FPS$", run.stdout, re.M)}
                headline = re.search(r"^Simultaneous decode: ([\d.]+) FPS \(slowest camera: (\w+)\)$", run.stdout, re.M)
                assert rates.keys() == want.keys() and headline, run.stdout
                assert float(headline[1]) == rates[headline[2]] == min(rates.values()), run.stdout
            assert not (game / "_hockeymon").exists()
        game = root / "roles"
        state = game / "_hockeymon"
        for roles in (["center"], ["left", "center", "right"]):
            config = "hstream_ui:\n  video_roles:\n"
            for role in roles:
                chapter = Path("_hockeymon/hstream-ui") / role / "camera.mp4"
                (game / chapter).parent.mkdir(parents=True, exist_ok=True)
                if not (game / chapter).exists():
                    (game / chapter).symlink_to(root / "11.mp4")
                config += f"    {role}: [{chapter}]\n"
            (state / "config.yaml").write_text(config)
            run = subprocess.run([cli, "--benchmark-decode", game.name], env=env, capture_output=True,
                                 text=True, timeout=60)
            assert run.returncode == 0, run.stderr
            assert f"Total: {len(roles)} cameras, {11 * len(roles)} frames" in run.stdout, run.stdout
            assert (state / "config.yaml").read_text() == config
        check_timed_runs(cli, root, env)
        if subprocess.check_output([cli, "--benchmark-backend"], env=env, text=True).strip() == "amd":
            check_amd_stitching_bounds(cli, configs, root, env)
        # The second chapter fails after a healthy chapter has already been counted.
        bad = root / "n4/cam1/GX020001.MP4"
        bad.unlink()
        bad.write_text("damaged chapter")
        run = subprocess.run([cli, "--benchmark-decode", "n4"], env=env, capture_output=True, text=True, timeout=60)
        assert run.returncode and "Total:" not in run.stdout and bad.name in run.stderr, run


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve().parent)
