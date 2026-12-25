#!/usr/bin/env python3
"""Run Program on a private copy of a game for a stretch of its recording and keep its scoreboard readings.

Program's own reader on the GPU is the last check of a layout: the stitched picture as the run makes
it, the reader's kernel and its filter. The run never touches the game: this script makes a copy under
--work (symbolic links to the recordings, a copy of _hockeymon/ with its timestamps) and launches
hstream-cli on the copy, into no output, with the layout file and the readings switched on.

    program_window.py ~/Videos/GAME --work /tmp/layout-work --layout /abs/draft.json --start 972 --seconds 120

Writes --work/runs/TAG/cli.log (everything the run printed), readings.jsonl (its
HSTREAM_SCOREBOARD_READING records, for check_readings.py) and run.json. Written for the NVIDIA
application's command line; needs a GPU and a built hstream-cli.
"""

import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[4]
RECORD = "HSTREAM_SCOREBOARD_READING "
# Parts of a game's private state that belong to the owner's own runs and that a copy must not carry.
NOT_COPIED = shutil.ignore_patterns(
    "game-operation.yaml", "hstream-runtime", "workflows", "stitching-experiments", "hstream-job-*.yaml"
)
VIDEO = (".mp4", ".mov", ".mkv")


def private_copy(game, work):
    """The copy of the game the run uses, made on first use."""
    copy = work / "games" / game.name
    if copy.exists():
        return copy
    if not (game / "_hockeymon/config.yaml").is_file():
        raise ValueError(f"{game}/_hockeymon/config.yaml is missing: not a game Program has opened")
    copy.mkdir(parents=True)
    for entry in sorted(game.iterdir()):
        # Recordings are linked, never copied: a camera's chapters run to tens of gigabytes. A
        # symbolic link leaves the owner's file as it is; a hard link would change its ctime.
        if entry.is_file() and entry.suffix.lower() in VIDEO and "output" not in entry.name:
            (copy / entry.name).symlink_to(entry.resolve())
    shutil.copytree(game / "_hockeymon", copy / "_hockeymon", copy_function=shutil.copy2, ignore=NOT_COPIED)
    return copy


def run(args):
    game = args.game.resolve(strict=True)
    work = args.work.resolve()
    if work == game or game in work.parents or work in game.parents:
        raise ValueError("--work must be a directory of its own, outside the game and not above it")
    layout = args.layout
    if "/" in layout or layout.endswith(".json"):
        layout = str(Path(layout).resolve(strict=True))
        if "," in layout or "=" in layout:
            raise ValueError("the layout's path may hold no comma or equals sign: --options splits on them")
    cli = args.cli or REPOSITORY / "bazel-bin/src/apps/hstream-cli/hstream-cli"
    if not cli.is_file():
        raise ValueError(f"{cli} is missing: build //src/apps/hstream-cli:hstream-cli, or pass --cli")
    copy = private_copy(game, work)
    claim = copy / "_hockeymon/game-operation.yaml"
    if claim.exists():
        raise ValueError(
            f"{claim} exists: a run on this copy is in progress or was killed. Check for one, then move the file away."
        )

    out = work / "runs" / (args.tag or f"t{args.start:06d}")
    if out.exists():
        raise ValueError(f"{out} exists: give another --tag")
    out.mkdir(parents=True)
    for name in ("xdg/state", "runtime-cache"):
        (work / name).mkdir(parents=True, exist_ok=True)
    env = dict(
        os.environ,
        HM_GAME_DIR=str(copy.parent),
        XDG_STATE_HOME=str(work / "xdg/state"),
        HSTREAM_RUNTIME_CACHE_DIR=str(work / "runtime-cache"),
        # No selector: a copy without saved corners ends with a message instead of waiting for someone.
        HM_NO_SCOREBOARD="1",
    )
    for name in ("LD_LIBRARY_PATH", "DISPLAY", "WAYLAND_DISPLAY", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"):
        env.pop(name, None)
    start = args.start
    command = [
        str(cli),
        "--output-label=",
        "-g",
        game.name,
        "--enable-sources=URI-MULTIPLE",
        "--enable-sinks=FAKE",
        f"--time-limit={args.seconds}",
        "--start-time=%02d:%02d:%02d" % (start // 3600, start // 60 % 60, start % 60),
        "--options=playback.realtime=false",
        "--options=pipeline.hmaudio.enable=1",
        "--options=telemetry.reuse.mode=off",
        "--options=hstream_ui.job.capture_telemetry=false",
        "--options=pipeline.tracker.reid-enable=false",
        "--options=team.enabled=false",
        *(f"--options=pipeline.player-analytics.{part}.enable=false" for part in ("pose", "jersey", "action", "team")),
        f"--options=rink.scoreboard.readings.layout={layout}",
        f"--options=rink.scoreboard.readings.per_second={args.per_second}",
        "--options=rink.scoreboard.readings.log=true",
        *(f"--options={option}" for option in args.option),
    ]
    began = time.monotonic()
    readings, notes = 0, []
    with (out / "cli.log").open("w") as log, (out / "readings.jsonl").open("w") as records:
        process = subprocess.Popen(
            command,
            env=env,
            cwd=str(REPOSITORY),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            bufsize=1,
        )
        signal.signal(signal.SIGALRM, lambda *_: process.send_signal(signal.SIGINT))
        signal.alarm(args.wall_limit)
        for line in process.stdout:
            log.write(line)
            at = line.find(RECORD)
            if at >= 0:
                records.write(line[at + len(RECORD) :])
                readings += 1
            elif "Scoreboard readings " in line or "scoreboard corners" in line or "scoreboard layout" in line.lower():
                notes.append(line.strip())
        status = process.wait()
        signal.alarm(0)
    wall = round(time.monotonic() - began, 1)
    (out / "run.json").write_text(
        json.dumps(
            {
                "game": str(game),
                "copy": str(copy),
                "start": start,
                "seconds": args.seconds,
                "layout": layout,
                "command": command,
                "exit": status,
                "wall_seconds": wall,
                "readings": readings,
            },
            indent=1,
        )
        + "\n"
    )
    print(f"exit {status} after {wall} s; {readings} readings in {out}/readings.jsonl; log in {out}/cli.log")
    for note in notes[:8]:
        print(f"  {note}")
    if claim.exists():
        print(f"  the run left {claim}: no run is using the copy now, so move that file away before the next one")
    if status or not readings:
        tail = (out / "cli.log").read_text(errors="replace").splitlines()[-12:]
        print("  last lines of the log:\n    " + "\n    ".join(tail))
        return 1
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", type=Path, help="the game's directory; it is only read")
    parser.add_argument(
        "--work", type=Path, required=True, help="directory on local disk for the private copy and the runs"
    )
    parser.add_argument("--layout", required=True, help="layout JSON file, or an installed layout's identifier")
    parser.add_argument("--start", type=int, required=True, help="where to start, whole seconds into the recording")
    parser.add_argument("--seconds", type=int, required=True, help="how much of the recording to play")
    parser.add_argument(
        "--per-second", type=int, default=10, help="readings published a second (default 10; the shipped default is 1)"
    )
    parser.add_argument("--tag", help="name of this run's directory under --work/runs (default: t and the start)")
    parser.add_argument("--cli", type=Path, help="the hstream-cli to run (default: this checkout's bazel-bin)")
    parser.add_argument(
        "--option", action="append", default=[], metavar="KEY=VALUE", help="another --options setting for the run"
    )
    parser.add_argument(
        "--wall-limit", type=int, default=3600, help="seconds after which the run is interrupted (default 3600)"
    )
    args = parser.parse_args()
    try:
        sys.exit(run(args))
    except (OSError, ValueError) as exc:
        parser.exit(1, f"program_window: {exc}\n")


if __name__ == "__main__":
    main()
