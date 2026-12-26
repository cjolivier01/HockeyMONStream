#!/usr/bin/env python3
"""Cut the scoreboard out of a game's two camera recordings at sampled times, without a GPU.

For a calibrated game with saved scoreboard corners. Each board comes from hstream-web-job's
scoreboard-layout-frame operation, the layout editor's own source with playback stopped: the
recordings at one time, through the saved calibration maps, inside the saved corners. It decodes in
software, a few boards at a time, about one board a second on a desktop. The game's directory is
only read: a copy of its calibration files is staged under the output directory while it runs, and
the recordings stay where they are.

These boards are for surveying a whole recording: what the board shows, and when. Each part of
the board comes from one camera. Program reads the stitched picture, which blends the two cameras
where they overlap, and there the two can stand several pixels apart (Dublin Iceland: 5 to 7).
Before measuring a layout on these boards, compare them with boards of program_window.py --boards
(compare_boards.py).

Writes what sample_boards.py writes: boards/, contact sheets, max.png, mean.png, min.png, grid.png.

A sample can fail while the others succeed: on a busy machine the job gives up on a frame it cannot
decode in time ("Camera preview timed out"). Each time that gave no board is tried once more at the
end, alone, and the times that still gave none are listed in the last lines and in samples.json.
The first sample is tried alone before the rest, and the run stops when it and the two times after
it all fail: that is a game the job cannot read, or a machine too busy to decode one frame. A survey
that fails, or is told to end, stops its jobs and leaves nothing in --out.

    game_boards.py ~/Videos/GAME --out /tmp/GAME-survey --every 60
    game_boards.py ~/Videos/GAME --out /tmp/GAME-penalty --start 2750 --end 3090 --every 5.13
    game_boards.py ~/Videos/GAME --out /tmp/GAME-same --like /tmp/GAME-work/runs/TAG/boards
"""

import argparse
import concurrent.futures
import fnmatch
import json
import math
import os
import queue
import re
import shutil
import signal
import subprocess
import sys
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True

try:
    import cv2
    import yaml
except ImportError as exc:
    raise SystemExit(f"game_boards needs OpenCV and PyYAML in this python3: {exc}") from exc

from sample_boards import duration, write_summary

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
LIKE = re.compile(r"t(\d+\.\d+)\.png$")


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
    if args.out.is_symlink():
        # A link is not removed with what it names: a failed survey would leave its files there.
        raise ValueError(f"{args.out} is a symbolic link: name the directory itself")
    out = args.out.resolve()
    if out == game or game in out.parents or out in game.parents:
        raise ValueError("--out must be a directory of its own, outside the game and not above it")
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

    if args.like:
        named = sorted(
            float(found.group(1)) for found in (LIKE.search(path.name) for path in args.like.glob("*.png")) if found
        )
        if not named:
            raise ValueError(f"{args.like} holds no board named tSECONDS.png")
        times = [named[round(i * (len(named) - 1) / 11)] for i in range(12)] if len(named) > 12 else named
    elif args.times:
        times = [float(t) for t in args.times.split(",")]
    else:
        end = args.end if args.end is not None else sum(duration(Path(item["path"])) for item in groups["left"])
        times = [args.start + i * args.every for i in range(max(0, math.floor((end - args.start) / args.every)) + 1)]
    program = web_job(args.web_job)
    workers = max(1, min(args.jobs, len(times)))
    print(f"{len(times)} boards with {program}, {workers} at a time", flush=True)

    # One staged copy of the calibration files, and hard links to it for the other workers: each
    # worker's job root is its own, because the job writes its results and locks there.
    names = [
        entry.name
        for entry in state.iterdir()
        if entry.is_file() and any(fnmatch.fnmatch(entry.name, pattern) for pattern in STAGED + tuple(args.also))
    ]
    if not any(fnmatch.fnmatch(name, "mapping_*.tif") for name in names):
        raise ValueError(f"{state} holds no calibration maps (mapping_*.tif): calibrate the game first")
    existed = args.out.exists()
    (args.out / "boards").mkdir(parents=True)
    roots = [(args.out / f"job-{index}").resolve() for index in range(workers)]
    jobs = set()

    def ended(number, _frame):
        raise KeyboardInterrupt(f"signal {number}")

    # Told to end (a timeout's SIGTERM, a closed terminal), the survey still ends its jobs and
    # removes what it staged.
    handlers = {number: signal.signal(number, ended) for number in (signal.SIGTERM, signal.SIGHUP)}
    whole = False
    try:
        found, missed = sample_all(args, state, names, roots, program, times, board, groups, jobs)
        saved = [
            (f"{seconds:.1f} s", cv2.imread(str(args.out / "boards" / name), cv2.IMREAD_COLOR))
            for seconds, name in found
        ]
        samples = [{"file": f"boards/{name}", "seconds": seconds, "game": str(game)} for seconds, name in found]
        write_summary(args.out, saved, samples, missed=[seconds for seconds, _ in missed])
        whole = True
    finally:
        for number, handler in handlers.items():
            signal.signal(number, handler)
        if whole and not args.keep_job:
            # The staged copy is a gigabyte: it goes when the sampling ends.
            for root in roots:
                shutil.rmtree(root, ignore_errors=True)
        elif not whole and not args.keep_job:
            # A survey that failed or was told to end leaves nothing, the staged copy least of
            # all: the same command can be given again.
            shutil.rmtree(args.out, ignore_errors=True)
            if existed:
                args.out.mkdir(exist_ok=True)
    if missed:
        listed = ",".join(f"{seconds:g}" for seconds, _ in missed)
        print(f"{len(missed)} of {len(times)} times gave no board, also when tried again alone: --times {listed}")
        print(f"  the job said, of the first: {missed[0][1]}")


def sample_all(args, state, names, roots, program, times, board, groups, jobs):
    """The boards of the times, as (seconds, file name), and the times that gave none with the job's
    complaint."""
    for index, root in enumerate(roots):
        (root / "game/_hockeymon").mkdir(parents=True)
        for name in names:
            if index and name != "config.yaml":
                os.link(roots[0] / "game/_hockeymon" / name, root / "game/_hockeymon" / name)
            else:
                shutil.copy2(state / name, root / "game/_hockeymon" / name)

    def sample(root, index, seconds):
        """One request in one worker's job root. Returns the board's file name, or the job's complaint."""
        for name in OUTPUTS:
            (root / name).unlink(missing_ok=True)
        request = {
            "schema": 1,
            "run_id": f"layout-frame-{index:05d}",
            "operation": "scoreboard-layout-frame",
            "root": str(root),
            "game_dir": "game",
            "payload": {
                "flip_horizontal": bool(board.get("flip_horizontal", False)),
                "flip_vertical": bool(board.get("flip_vertical", False)),
                "playback_start_ns": str(round(seconds * 1e9)),
            },
            "authorized_media": [item["path"] for role in ("left", "right") for item in groups[role]],
            "runtime": {"program_media": groups},
        }
        (root / "request.json").write_text(json.dumps(request, indent=1))
        command = [str(program), "--request", str(root / "request.json")]
        job = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        jobs.add(job)
        try:
            said, complained = job.communicate()
        except BaseException:
            # Told to end while this job ran: it is not left running, nor writing into its root.
            job.kill()
            job.wait()
            raise
        finally:
            jobs.discard(job)
        produced = root / OUTPUTS[0]
        if job.returncode or not produced.is_file():
            result = root / "operation-result.json"
            detail = result.read_text().strip() if result.is_file() else (complained or said).strip()
            return None, f"exit {job.returncode}: {detail[-600:]}"
        data = json.loads((root / "operation-data.json").read_text())
        if data.get("source") != "playback-start":
            return None, f"the frame came from {data.get('source')}, not from the time asked for"
        name = f"t{seconds:09.2f}.png"
        shutil.move(str(produced), args.out / "boards" / name)
        return name, None

    free = queue.Queue()
    for root in roots:
        free.put(root)

    def work(item):
        index, seconds = item
        root = free.get()
        try:
            return seconds, *sample(root, index, seconds)
        finally:
            free.put(root)

    found, missed, count = [], [], 0

    def took(seconds, name, complaint):
        nonlocal count
        count += 1
        if name is None:
            missed.append((seconds, complaint))
            print(f"no board at {seconds:.1f} s ({complaint})", file=sys.stderr, flush=True)
        else:
            found.append((seconds, name))
            print(f"{name}  ({count} of {len(times)})", flush=True)

    # The first times alone, one after the other, until one gives a board: a game the job cannot
    # read fails them all the same way, and then nothing else is tried.
    items = list(enumerate(times))
    while items and not found:
        took(*work(items.pop(0)))
        if len(missed) == 3 or (not items and not found):
            busy = all("DEADLINE_EXCEEDED" in complaint for _, complaint in missed)
            raise ValueError(
                f"the first {len(missed)} requests failed, each alone; nothing was sampled"
                + (
                    ": the job timed out on each, as it does on a busy machine. Try again when it is quiet"
                    if busy
                    else ""
                )
            )
    pool = concurrent.futures.ThreadPoolExecutor(len(roots))
    try:
        for result in pool.map(work, items):
            took(*result)
    finally:
        # Told to end in the middle: the times still waiting are not sampled, the jobs that run are
        # stopped, and their threads are done before anything is removed.
        pool.shutdown(wait=False, cancel_futures=True)
        for job in list(jobs):
            job.terminate()
        pool.shutdown(wait=True)
    # What failed is tried once more, alone: a busy machine times a frame out, a quiet one does not.
    again, missed[:] = list(missed), []
    for seconds, _ in again:
        count -= 1
        took(*work((times.index(seconds), seconds)))
    found.sort()
    return found, missed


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
        "--like", type=Path, metavar="BOARDS", help="sample at the times of up to twelve boards of this directory"
    )
    parser.add_argument("--jobs", type=int, default=4, help="boards decoded at a time (default 4)")
    parser.add_argument("--keep-job", action="store_true", help="keep the staged copy of the calibration files")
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
    except KeyboardInterrupt as exc:
        kept = "the staged copy kept, as asked" if args.keep_job else "the staged copy removed"
        parser.exit(130, f"game_boards: ended ({exc}); its jobs were stopped and {kept}\n")
    except (OSError, ValueError, yaml.YAMLError, cv2.error) as exc:
        parser.exit(1, f"game_boards: {exc}\n")


if __name__ == "__main__":
    main()
