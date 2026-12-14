#!/usr/bin/env python3
"""Exercise real CLI hardware decode, chapter boundaries and independent camera EOS."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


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
