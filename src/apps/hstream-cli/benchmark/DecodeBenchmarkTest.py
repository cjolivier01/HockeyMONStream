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


def clip(path, frames):
    """A video-only chapter of that many frames."""
    subprocess.run([
        "gst-launch-1.0", "-q", "videotestsrc", f"num-buffers={frames}", "!",
        "video/x-raw,format=I420,width=320,height=240,framerate=30/1", "!", "openh264enc", "!", "h264parse", "!",
        "mp4mux", "!", "filesink", f"location={path}",
    ], check=True, timeout=300)


def playlists(game, chapter, count):
    """Two cameras, each with `count` chapters of the same file."""
    for camera in (1, 2):
        (game / f"cam{camera}").mkdir(parents=True)
        for part in range(1, count + 1):
            (game / f"cam{camera}" / f"GX{part:02}{camera:04}.MP4").symlink_to(chapter)


def check_timed_runs(cli, root, env):
    """--seconds ends every camera by the clock and leaves the first quarter of the run out of the result."""
    # Enough video that no decoder reaches its end within ten seconds: as many chapters of one
    # file as a camera's two-digit chapter number allows. A desktop GPU decodes 13,000 of these
    # frames a second per camera, so a chapter lasts it a quarter of a second.
    clip(root / "long.mp4", 3000)
    playlists(root / "timed", root / "long.mp4", 99)
    available = 99 * 3000
    # One chapter that outlasts a 1.5-second run on that GPU too: the run ends inside it. It is each
    # camera's only chapter, so a decoder that got through it sooner would close its window early.
    clip(root / "steady.mp4", 30000)
    playlists(root / "steady", root / "steady.mp4", 1)
    # Three short chapters, to run to the end of.
    playlists(root / "brief", root / "long.mp4", 3)

    def run(game, *options):
        began = time.monotonic()
        result = subprocess.run([cli, "--benchmark-decode", game, *options], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=180)
        return result, time.monotonic() - began

    def counted(result):
        results = {name: (int(frames), float(seconds), float(rate)) for name, frames, seconds, rate
                   in RESULT.findall(result.stdout)}
        assert results.keys() == {"cam1", "cam2"}, result.stdout
        for frames, seconds, rate in results.values():
            assert abs(frames / seconds - rate) <= 0.006 * rate + 0.01, result.stdout
        total = re.search(r"^Total: 2 cameras, (\d+) frames in ([\d.]+) s$", result.stdout, re.M)
        assert total and int(total[1]) == sum(frames for frames, _, _ in results.values()), result.stdout
        assert float(total[2]) == max(seconds for _, seconds, _ in results.values()), result.stdout
        headline = re.search(r"^Simultaneous decode: ([\d.]+) FPS \(slowest camera: (\w+)\)$", result.stdout, re.M)
        assert headline and float(headline[1]) == results[headline[2]][2] == min(r for _, _, r in results.values())
        return results

    # Ten seconds, of which the first quarter does not count.
    result, elapsed = run("timed", "--seconds=10")
    assert result.returncode == 0, result.stdout
    timing = "Timing: 10 s per camera, the first 2.5 s not counted (warmup)\n"
    assert timing in result.stdout, result.stdout
    # The run says how it is timed before any camera reports.
    assert result.stdout.index(timing) < min(match.start() for match in PROGRESS.finditer(result.stdout)), result.stdout
    assert 9.5 < elapsed < 40, (elapsed, result.stdout)
    results = counted(result)
    progress, order = {}, {}
    for name, frames, rate, warming in PROGRESS.findall(result.stdout):
        progress.setdefault((name, bool(warming)), []).append(int(frames))
        order.setdefault(name, []).append(bool(warming))
    for name, (frames, seconds, rate) in results.items():
        # The window is the seven and a half seconds after the warmup. A wait is cut short at each
        # of its two ends, so both are seen within a few hundredths of a second of their instant.
        assert abs(seconds - 7.5) < 0.05, result.stdout
        assert 0 < frames < available, f"The generated chapters are too short for this decoder\n{result.stdout}"
        # Two seconds in, the record counts the run so far and says it is warmup. Two seconds after
        # the warmup the count has started again from its end: it holds those two seconds of frames,
        # where a count of the whole run would hold two and a half seconds more than the warmup record did.
        warming, measured = progress.get((name, True)), progress.get((name, False))
        assert warming and measured, result.stdout
        assert measured[0] < warming[-1] + 1.5 * rate, result.stdout
        assert measured[0] < frames, result.stdout
        # Every warmup record of a camera comes before its first counted one.
        assert order[name] == sorted(order[name], reverse=True), result.stdout

    # A run's length need not be a whole number of seconds, and its quarter follows it. This one ends
    # inside each camera's only chapter: the time is up when it is up, not when a chapter ends, and
    # the frames of the chapter being decoded count. Nothing ends a wait here but its own length, so
    # looks a quarter of a second apart, with no wait cut short, would count 1 s or 1.25 s, not 1.125 s.
    result, elapsed = run("steady", "--seconds=1.5")
    assert result.returncode == 0, result.stdout
    assert "Timing: 1.5 s per camera, the first 0.375 s not counted (warmup)\n" in result.stdout, result.stdout
    assert 1.4 < elapsed < 30, (elapsed, result.stdout)
    for name, (frames, seconds, rate) in counted(result).items():
        assert 0 < frames < 30000, result.stdout
        assert abs(seconds - 1.125) < 0.05, f"Or the generated chapter is too short for this decoder\n{result.stdout}"

    # A camera whose video ends after the warmup and before the run's time is up reports what it
    # decoded in between. The run is given twice the time the playlists take when decoded whole, so
    # the video ends inside its window unless this run takes less than half as long as that one or
    # nearly twice as long. Another job on the host can do that: such a pair is taken again, twice at most.
    for attempt in range(3):
        result, _ = run("brief")
        assert result.returncode == 0, result.stdout
        whole = max(seconds for _, seconds, _ in counted(result).values())
        result, elapsed = run("brief", f"--seconds={2 * whole:.3f}")
        if result.returncode == 0 and all(seconds < 1.4 * whole for _, seconds, _ in counted(result).values()):
            break
    assert result.returncode == 0, result.stdout
    assert elapsed < 2 * whole + 30, (elapsed, result.stdout)
    for name, (frames, seconds, rate) in counted(result).items():
        assert 0 < frames < 9000, result.stdout
        # Three quarters of the run would be 1.5 times `whole`. The window closed with the video, well before.
        assert seconds < 1.4 * whole, (whole, result.stdout)

    # Complete playlists and a frame count have no warmup: every frame counts, and nothing says otherwise.
    for options, frames in (((), {"cam1": 30, "cam2": 19}), (("--frames=15",), {"cam1": 15, "cam2": 15})):
        result = subprocess.run([cli, "--benchmark-decode", "n2", *options], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=120)
        assert result.returncode == 0, result.stdout
        assert "Timing:" not in result.stdout and "(warmup)" not in result.stdout, result.stdout
        assert {name: int(count) for name, count, _, _ in RESULT.findall(result.stdout)} == frames, result.stdout

    def refused(*options):
        result = subprocess.run([cli, "--benchmark-decode", "n2", *options], env=env, capture_output=True,
                                text=True, timeout=120)
        assert result.returncode == 1 and "Total:" not in result.stdout, result
        return result.stderr

    # A camera whose video ends inside the warmup has nothing to report, and the run says which.
    # The cameras of n2 have 30 and 19 frames: they are done long before, and the run ends with them.
    for seconds, warmup in (("60", "15"), ("120", "30"), ("7.5", "1.875")):
        errors = refused(f"--seconds={seconds}")
        assert re.search(rf"Decode benchmark: Camera cam[12]: nothing decoded after the {re.escape(warmup)} s warmup\n",
                         errors), errors
    # A run too short for any frame has a window that opened with nothing in it, and fails the same way.
    # Its quarter is stated in full, without an exponent.
    errors = refused("--seconds=0.0003")
    assert re.search(r"Decode benchmark: Camera cam[12]: nothing decoded after the 0\.000075 s warmup\n",
                     errors), errors

    usage = "Decode benchmark: Usage: hstream-cli --benchmark-decode GAME_ID [--frames=N | --seconds=S]\n"
    number = "Decode benchmark: --seconds requires a number of seconds above 0 and no more than 604800\n"
    for options, expected in [
        (["--seconds=0"], number),
        (["--seconds=-1"], number),
        (["--seconds=1e1"], number),
        (["--seconds=604801"], number),
        (["--frames=0"], "Decode benchmark: --frames requires a positive integer per camera\n"),
        (["--frames=5", "--seconds=5"], "Decode benchmark: Use --frames or --seconds, not both\n"),
        (["--seconds=3", "--seconds=4"], usage),
        (["--minutes=1"], usage),
        # The warmup is a quarter of the run; nobody chooses another.
        (["--warmup=1"], usage),
        (["--seconds=3", "--warmup=1"], usage),
    ]:
        errors = refused(*options)
        assert errors.endswith(expected), errors


def check_amd_stitching_bounds(cli, configs, root, env):
    state = root / "n2/_hockeymon"
    state.mkdir()
    saved = ("game:\n  videos: {left: [cam1/GX010001.MP4], right: [cam2/GX010002.MP4]}\n"
             "  stitching: {frame_offsets: {left: 0, right: 0}}\n")
    (state / "config.yaml").write_text(saved)
    cmd = [cli, "--benchmark-stitching", "--game-id=n2", "--enable-sinks=FAKE",
           "--options=stitching.enabled=false"]
    for start, options, expected in [
        ("0", ["--time-limit=0.1"], 3),
        ("0.01", ["--time-limit=0.05"], 2),
        # A clip end is a length from the start, and holds as many pairs as a time limit of that length.
        ("0", ["--clip-end-time=0.1"], 3),
        ("0", ["--clip-end-time=0.1", "--time-limit=0.1", "-c", str(configs / "ds_hockey_app_config.yaml")], 3),
        ("0.01", ["--clip-end-time=0.06"], 2),
        # Three frame periods from a start the time parser cuts a nanosecond short: 0.03 is 29,999,999 ns cut at
        # the nanosecond and 30,000,000 ns read to the nearest one. A length comes from the nearest readings, so
        # the clip is three pairs and not four, and a limit of the clip's own length covers it.
        ("0.03", ["--clip-end-time=0.13"], 3),
        ("0.03", ["--clip-end-time=0.13", "--time-limit=0.1"], 3),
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
    # The same clip from the saved Playback start, with no --start-time. The desktop saves the start as a double
    # and its YAML writer puts seventeen digits, so 0.03 is saved as 0.029999999999999999.
    (state / "config.yaml").write_text(saved + "playback: {start_seconds: %.17g}\n" % float("0.03"))
    run = subprocess.run(cmd + ["--clip-end-time=0.13"], env=env, capture_output=True, text=True, timeout=60)
    assert run.returncode == 0, run.stderr
    assert "HSTREAM_STITCH_BENCHMARK_COMPLETE frames=3\n" in run.stdout, run.stdout


def check_records_are_logged(cli, env):
    """The one application built for AMD keeps the benchmark's records in the launch's diagnostics.

    Its start-up finishes the benchmark under diagnostics of its own, with a handler that puts what the
    benchmark says through g_print into the log, under `stdout`, and then on the standard output, as the AMD
    launcher's main does for its launches. The log's writer is a thread no producer waits for: a record that
    meets it at its queue is dropped and counted, and the process gives it a tenth of a second at its exit.
    A log that says it dropped records, or that the writer did not finish, is not held to its records.
    One line says which it was, so that a run's log shows whether the comparison was made.
    """
    run = subprocess.run([cli, "--benchmark-decode", "n2"], env=env, capture_output=True, text=True, timeout=60)
    assert run.returncode == 0 and "Simultaneous decode: " in run.stdout, run
    place = re.search(r"^HStream diagnostics: (.+)$", run.stderr, re.M)
    assert place, run.stderr
    session = Path(place[1])
    events = (session / "events.log").read_text()
    crumbs = session / "breadcrumbs.log"
    finished = crumbs.is_file() and any(
        record.split(" ", 3)[2:3] == ["process-exit"] for record in crumbs.read_text().splitlines())
    if "diagnostics dropped-records=" in events or not finished:
        print("the launch's diagnostics: not held to the benchmark's lines, the log %s" % (
            "says it dropped records" if "diagnostics dropped-records=" in events else "was cut at the exit"),
            flush=True)
        return
    # A record is a time, a thread, a category and a message, in which the end of a line is a space.
    records = [line.split(" ", 3) for line in events.splitlines()]
    logged = [record[3].rstrip() for record in records if len(record) == 4 and record[2] == "stdout"]
    assert logged == run.stdout.splitlines(), (logged, run.stdout)
    print("the launch's diagnostics: the log holds the benchmark's %d lines" % len(logged), flush=True)


def main(cli, configs, one=False):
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
        different = 0  # Runs whose cameras took different times: only those tell a longest time from a shortest.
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
                # The total's time is the longest camera's, and the cameras here do not take the same time.
                times = [float(seconds) for _, _, seconds, _ in RESULT.findall(run.stdout)]
                total = re.search(r"^Total: \d+ cameras, \d+ frames in ([\d.]+) s$", run.stdout, re.M)
                assert total and float(total[1]) == max(times), run.stdout
                different += len(set(times)) > 1
                rates = {name: float(rate) for name, rate in
                         re.findall(r"^Camera (\w+): \d+ frames in [\d.]+ s, ([\d.]+) FPS$", run.stdout, re.M)}
                headline = re.search(r"^Simultaneous decode: ([\d.]+) FPS \(slowest camera: (\w+)\)$", run.stdout, re.M)
                assert rates.keys() == want.keys() and headline, run.stdout
                assert float(headline[1]) == rates[headline[2]] == min(rates.values()), run.stdout
            assert not (game / "_hockeymon").exists()
        assert different, "No run had cameras with different times: the total's time was never told from the shortest"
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
        if one:
            check_records_are_logged(cli, env)
        # The AMD launcher's stitching benchmark. The one application built for AMD (`one`) has no such
        # option: its stitching benchmark is its stitched playback.
        if not one and subprocess.check_output([cli, "--benchmark-backend"], env=env, text=True).strip() == "amd":
            check_amd_stitching_bounds(cli, configs, root, env)
        # The second chapter fails after a healthy chapter has already been counted.
        bad = root / "n4/cam1/GX020001.MP4"
        bad.unlink()
        bad.write_text("damaged chapter")
        run = subprocess.run([cli, "--benchmark-decode", "n4"], env=env, capture_output=True, text=True, timeout=60)
        assert run.returncode and "Total:" not in run.stdout and bad.name in run.stderr, run


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve().parent, one=sys.argv[3:] == ["one"])
