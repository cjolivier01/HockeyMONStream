#!/usr/bin/env python3
"""Cut the scoreboard out of a game's two camera recordings at sampled times, as Program places it.

For a calibrated game with saved scoreboard corners. Each board comes from hstream-web-job's
scoreboard-layout-frame operation, the layout editor's own source with playback stopped: both
cameras' recordings at one time of the recording, through the saved calibration maps, inside the
saved corners. It decodes in software and needs no GPU. The game's directory is only read: a private
copy of its calibration files is staged under the output directory, and the recordings stay where
they are.

The geometry is the one Program's reader samples. The pixels are one camera's, untoned: where the two
cameras overlap on the board, Program blends them and this picture does not.

Writes what sample_boards.py writes: boards/, contact sheets, max.png, mean.png, min.png, grid.png.

    game_boards.py ~/Videos/GAME --out /tmp/boards-1 --every 60
    game_boards.py ~/Videos/GAME --out /tmp/boards-2 --times 372,1072,3000.5
"""

import argparse
import fnmatch
import json
import math
import os
import shutil
import subprocess
import sys
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True

try:
    import cv2
    import yaml
    from sample_boards import duration, write_summary
except ImportError as exc:
    raise SystemExit(f"game_boards needs NumPy, OpenCV, PyAV and PyYAML in this python3: {exc}") from exc

REPOSITORY = Path(__file__).resolve().parents[4]
# What the operation reads of a game's private state: its settings and the stitching generation.
# The retained rink-mask input is left out on purpose: with it the frame is always that one input.
STAGED = (
    "config.yaml",
    "*.pto",
    "seam_file.png",
    "stitching_canvas_provenance",
    "stitching_generation_id",
    "mapping_*.tif",
)
OUTPUTS = ("scoreboard-layout-frame.png", "operation-data.json", "operation-result.json")


def web_job(named):
    if named:
        return named
    found = shutil.which("hstream-web-job")
    built = REPOSITORY / "bazel-bin/src/apps/hstream-ui/hstream-web-job"
    if found:
        return Path(found)
    if built.is_file():
        return built
    raise ValueError(
        "no hstream-web-job on PATH or in this checkout's bazel-bin: install the package, or build "
        "//src/apps/hstream-ui:hstream-web-job and pass --web-job"
    )


def media(path):
    # The job opens each recording without following a symbolic link, and checks it is this file.
    status = os.stat(path)
    identity = {name: str(getattr(status, "st_" + name)) for name in ("dev", "ino", "size", "mtime_ns", "ctime_ns")}
    return {"path": str(path), "identity": identity}


def run(args):
    game = args.game.resolve(strict=True)
    state = game / "_hockeymon"
    if not (state / "config.yaml").is_file():
        raise ValueError(f"{state}/config.yaml is missing: the game has no saved settings")
    if args.out.exists() and any(args.out.iterdir()):
        raise ValueError(f"{args.out} exists and is not empty: name a new directory")
    config = yaml.safe_load((state / "config.yaml").read_text())
    videos = (config.get("game") or {}).get("videos") or {}
    if not videos.get("left") or not videos.get("right"):
        raise ValueError("the game's settings name no left and right recordings (game.videos): open it in Program once")
    board = (config.get("rink") or {}).get("scoreboard") or {}
    if not board.get("perspective_polygon"):
        raise ValueError(
            "the game has no saved scoreboard corners (rink.scoreboard.perspective_polygon): "
            "select the board in Program"
        )
    groups = {role: [media((game / name).resolve(strict=True)) for name in videos[role]] for role in ("left", "right")}

    job = (args.out / "job").resolve()
    staged = job / "game/_hockeymon"
    staged.mkdir(parents=True)
    (args.out / "boards").mkdir()
    names = [
        entry.name
        for entry in state.iterdir()
        if entry.is_file() and any(fnmatch.fnmatch(entry.name, pattern) for pattern in STAGED + tuple(args.also))
    ]
    if not any(fnmatch.fnmatch(name, "mapping_*.tif") for name in names):
        raise ValueError(f"{state} holds no calibration maps (mapping_*.tif): calibrate the game first")
    for name in names:
        shutil.copy2(state / name, staged / name)

    if args.times:
        times = [float(t) for t in args.times.split(",")]
    else:
        end = args.end if args.end is not None else sum(duration(Path(item["path"])) for item in groups["left"])
        times = [args.start + i * args.every for i in range(max(0, math.floor((end - args.start) / args.every)) + 1)]
    program = web_job(args.web_job)

    saved, samples = [], []
    for index, seconds in enumerate(times):
        for name in OUTPUTS:
            (job / name).unlink(missing_ok=True)
        request = {
            "schema": 1,
            "run_id": f"layout-frame-{index:05d}",
            "operation": "scoreboard-layout-frame",
            "root": str(job),
            "game_dir": "game",
            "payload": {
                "flip_horizontal": bool(board.get("flip_horizontal", False)),
                "flip_vertical": bool(board.get("flip_vertical", False)),
                "playback_start_ns": str(round(seconds * 1e9)),
            },
            "authorized_media": [item["path"] for role in ("left", "right") for item in groups[role]],
            "runtime": {"program_media": groups},
        }
        (job / "request.json").write_text(json.dumps(request, indent=1))
        done = subprocess.run([str(program), "--request", str(job / "request.json")], capture_output=True, text=True)
        produced = job / OUTPUTS[0]
        if done.returncode or not produced.is_file():
            result = job / "operation-result.json"
            detail = result.read_text().strip() if result.is_file() else (done.stderr or done.stdout).strip()
            print(f"no board at {seconds:.1f} s (exit {done.returncode}): {detail[-600:]}", file=sys.stderr)
            if not saved:
                raise ValueError("the first request failed; nothing was sampled")
            continue
        data = json.loads((job / "operation-data.json").read_text())
        if data.get("source") != "playback-start":
            raise ValueError(f"the frame came from {data.get('source')}, not from the time asked for")
        name = f"t{seconds:09.2f}.png"
        shutil.move(str(produced), args.out / "boards" / name)
        saved.append((f"{seconds:.1f} s", cv2.imread(str(args.out / "boards" / name), cv2.IMREAD_COLOR)))
        samples.append({"file": f"boards/{name}", "seconds": seconds, "game": str(game)})
        print(name, flush=True)
    write_summary(args.out, saved, samples)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", type=Path, help="the game's directory: its recordings and _hockeymon/")
    parser.add_argument(
        "--out", type=Path, required=True, help="new directory, on local disk, for the boards and the staged copy"
    )
    parser.add_argument("--every", type=float, default=60.0, help="seconds between samples (default 60)")
    parser.add_argument("--start", type=float, default=0.0, help="first sample, seconds into the recording")
    parser.add_argument(
        "--end", type=float, help="last time to sample (default: the end of the left camera's recordings)"
    )
    parser.add_argument("--times", help="comma-separated seconds into the recording to sample instead of --every")
    parser.add_argument(
        "--web-job", type=Path, help="the hstream-web-job to run (default: PATH, then this checkout's bazel-bin)"
    )
    parser.add_argument(
        "--also",
        action="append",
        default=[],
        metavar="PATTERN",
        help="another file of _hockeymon/ to stage, if the job names one it misses",
    )
    args = parser.parse_args()
    if args.every <= 0:
        parser.error("--every must be positive")
    try:
        run(args)
    except (OSError, ValueError, yaml.YAMLError, cv2.error) as exc:
        parser.exit(1, f"game_boards: {exc}\n")


if __name__ == "__main__":
    main()
