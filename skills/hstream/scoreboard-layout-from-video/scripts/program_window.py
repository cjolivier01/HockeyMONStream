#!/usr/bin/env python3
"""Run Program on a private copy of a game for a stretch of its recording: its readings and its boards.

Program's own reader on the GPU is what a layout is for: the stitched picture as the run makes it,
the reader's kernel and its filter. The run never touches the game. This script makes a copy under
--work (symbolic links to the recordings, a copy of _hockeymon/ with its timestamps, less the pins
of the game's published outputs) and launches hstream-cli on the copy, into no output, with the
readings switched on. The run's working output root is --work/output, not the owner's, and it keeps
no scoreboard timeline: the readings are taken from its log.

    program_window.py ~/Videos/GAME --work /tmp/GAME-work --start 972 --seconds 120 --boards
    program_window.py ~/Videos/GAME --work /tmp/GAME-work --start 972 --seconds 120 --layout /abs/draft.json

With --boards the run is paused every half second of the wall clock, plus the time a pause takes,
and the board it has is saved each time: the rectified board exactly as Program's reader samples it,
from the stitched picture, at the size the saved corners give. These are the boards to measure a
layout on. Without --layout a placeholder layout is used, so that the stitcher leaves the board
untoned as it does for a real one.

Writes --work/runs/TAG/cli.log (everything the run printed), readings.jsonl (its
HSTREAM_SCOREBOARD_READING records, for check_readings.py), run.json, and with --boards a boards/
directory with the summary pictures sample_boards.py writes. Written for the NVIDIA application's
command line; needs a GPU and a built hstream-cli. Each run leaves one small file under
~/.hstream/tensorrt/runtime-configs, where Program keeps its inference settings.

The run is ended as Stop ends it (resumed if it stands paused, then interrupted) when the wall limit
passes, when this script fails and when it is told to end, so that the copy is not left claimed. A
run that was killed outright leaves its claim in the copy: the next run removes it once it has seen
that the process is gone.
"""

import argparse
import json
import os
import queue
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True

REPOSITORY = Path(__file__).resolve().parents[4]
RECORD = "HSTREAM_SCOREBOARD_READING "
PAUSE = re.compile(r"HSTREAM_PROCESS_PAUSE status=(prepared|resumed) generation=(\d+)")
# Parts of a game's private state that belong to the owner's own runs and that a copy must not carry.
# A pin is a hard link to a published output, kept beside the state: an archive of tens of gigabytes
# that no run of this script reads.
NOT_COPIED = shutil.ignore_patterns(
    "game-operation.yaml",
    "hstream-runtime",
    "workflows",
    "stitching-experiments",
    "hstream-job-*.yaml",
    "*.hstream-pin",
)
VIDEO = (".mp4", ".mov", ".mkv")
# Seconds the run is given to say its board is ready, to answer a pause or a resume, and to end
# after its interrupt.
READY_SECONDS, ANSWER_SECONDS, STOP_SECONDS = 600.0, 30.0, 60.0
# Read by nothing: with a layout in use the stitcher leaves the board untoned, as in a real run.
PLACEHOLDER = {
    "schema": "hstream-scoreboard-layout-v1",
    "name": "placeholder",
    "size": [64, 64],
    "fields": {"period": {"number": {"digits": [[28, 24, 8, 12]]}}},
}


def settings_of(game):
    """What tells one saving of the game's settings from the next."""
    status = (game / "_hockeymon/config.yaml").stat()
    return {"config_mtime_ns": status.st_mtime_ns, "config_size": status.st_size}


def private_copy(game, work):
    """The copy of the game the run uses, made on first use and not refreshed."""
    copy = work / "games" / game.name
    # Beside the games directory, not in it: the run is given that directory as its games.
    made_from = work / f"{game.name}.copied-from.json"
    if copy.exists():
        try:
            if made_from.is_file() and json.loads(made_from.read_text()) != settings_of(game):
                print(
                    "the game's settings were saved again since this copy was made (new corners, a new "
                    "calibration?): the run uses the copy; give another --work to read the game as it is now",
                    flush=True,
                )
        except (OSError, ValueError):
            pass
        return copy
    if not (game / "_hockeymon/config.yaml").is_file():
        raise ValueError(f"{game}/_hockeymon/config.yaml is missing: not a game Program has opened")
    # Made under another name and renamed when whole: a copy that was interrupted is never taken
    # for the game, and is made again from nothing.
    partial = copy.with_name(f".{copy.name}.partial")
    if partial.exists():
        shutil.rmtree(partial)
    partial.mkdir(parents=True)
    for directory, subdirectories, files in os.walk(game):
        # Recordings are linked, never copied: a camera's chapters run to tens of gigabytes. A
        # symbolic link leaves the owner's file as it is; a hard link would change its ctime.
        # They may lie in directories of their own (cam1, cam2); the game's outputs are left out.
        subdirectories[:] = [name for name in subdirectories if name != "_hockeymon"]
        for name in sorted(files):
            if Path(name).suffix.lower() in VIDEO and "output" not in name:
                source = Path(directory) / name
                target = partial / source.relative_to(game)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.symlink_to(source.resolve())
    # A link inside the state is copied as the file it names, so that nothing in the copy leads
    # back into the game; one that names nothing is left out.
    shutil.copytree(
        game / "_hockeymon",
        partial / "_hockeymon",
        copy_function=shutil.copy2,
        ignore=NOT_COPIED,
        ignore_dangling_symlinks=True,
    )
    made_from.write_text(json.dumps(settings_of(game)) + "\n")
    partial.rename(copy)
    return copy


def release_stale_claim(claim):
    """Remove the claim a killed run left in the copy, once its process is seen to be gone. A claim
    of a process that runs, or of another host or boot, is someone's: it stays, and the run is refused."""
    stated = dict(re.findall(r"^(host|boot_id|process_id): *(\S+)", claim.read_text(errors="replace"), re.MULTILINE))
    try:
        here = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
        ours = stated.get("host") == socket.gethostname() and stated.get("boot_id") == here
        gone = ours and not Path(f"/proc/{int(stated['process_id'])}").exists()
    except (OSError, KeyError, ValueError):
        gone = False
    if not gone:
        raise ValueError(
            f"{claim} exists: a run on this copy is in progress, or one was killed on another host or before "
            "a restart. Check for one, then move the file away."
        )
    claim.unlink()
    print(f"removed the claim of process {stated['process_id']}, a run on this copy that was killed", flush=True)


class Run:
    """The launched Program: its output on a thread, and what the main thread waits for."""

    def __init__(self, process, out):
        self.process, self.out = process, out
        self.events = queue.Queue()
        self.readings, self.notes, self.last_time = 0, [], None
        # The generation of the last pause asked for whose resume the run has not acknowledged: the
        # run may stand paused in it, also when it answered too late to be heard.
        self.asked = None
        self.thread = threading.Thread(target=self.pump, daemon=True)
        self.thread.start()

    def pump(self):
        shown = time.monotonic()
        with (self.out / "cli.log").open("w") as log, (self.out / "readings.jsonl").open("w") as records:
            for line in self.process.stdout:
                log.write(line)
                at = line.find(RECORD)
                if at >= 0:
                    records.write(line[at + len(RECORD) :])
                    self.readings += 1
                    found = re.search(r'"time_ns":(\d+)', line)
                    self.last_time = int(found.group(1)) / 1e9 if found else self.last_time
                elif "HSTREAM_SCOREBOARD_LAYOUT_READY source=" in line:
                    self.events.put(("ready", line.rsplit("source=", 1)[1].strip()))
                elif PAUSE.search(line):
                    kind, generation = PAUSE.search(line).groups()
                    self.events.put((kind, int(generation)))
                elif "runtime process " in line or "runtime command" in line:
                    # "runtime process pause failed", "runtime process resume failed", "runtime command ignored".
                    self.events.put(("refused", line.strip()))
                elif "Scoreboard readings " in line or "scoreboard corners" in line or "coreboard layout" in line:
                    self.notes.append(line.strip())
                if time.monotonic() - shown >= 10 and self.last_time is not None:
                    shown = time.monotonic()
                    print(f"  ... {self.readings} readings, at {self.last_time:.0f} s of the recording", flush=True)
        self.events.put(("exit", None))

    def wait_for(self, kind, generation=None, timeout=60.0):
        """The next event of this kind, or None when the run ends, refuses, or the time is up."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                event = self.events.get(timeout=min(0.5, max(0.01, deadline - time.monotonic())))
            except queue.Empty:
                continue
            if event[0] in ("exit", "refused"):
                if event[0] == "exit":
                    self.events.put(event)
                return None
            if event[0] == kind and (generation is None or event[1] == generation):
                return event
        return None

    def send(self, text):
        try:
            self.process.stdin.write(text)
            self.process.stdin.flush()
            return True
        except (BrokenPipeError, OSError):
            return False


def collect_boards(run, frames, boards, every, deadline, saved):
    """Pause the run every so often and keep the board it publishes, until the run ends or the
    deadline passes. What was saved is added to `saved`, so that a failure keeps what came before it."""

    def left(most):
        return max(0.0, min(most, deadline - time.monotonic()))

    while True:
        ready = run.wait_for("ready", timeout=left(READY_SECONDS))
        if ready is None:
            return
        if ready[1] != "none":
            break
    generation = unanswered = 0
    while run.process.poll() is None and time.monotonic() < deadline:
        time.sleep(every)
        generation += 1
        if not run.send(f"@process-pause {generation}\n"):
            break
        run.asked = generation
        if run.wait_for("prepared", generation, timeout=left(ANSWER_SECONDS)) is None:
            if run.process.poll() is not None:
                break
            # Refused (a seek is pending, the pipeline did not quiesce) or not answered in time.
            unanswered += 1
            if unanswered == 3:
                print("  three pauses in a row were refused or not answered: no more boards from this run", flush=True)
                # A run that answers late stands paused: let it play to its end.
                run.send(f"@process-resume {generation}\n")
                break
            continue
        unanswered = 0
        try:
            frame = json.loads((frames / "frame.json").read_text())
        except (OSError, ValueError):
            frame = {"error": "no frame.json"}
        if "error" not in frame and str(frame.get("generation")) == str(generation):
            seconds = int(frame["time_ns"]) / 1e9
            name = f"t{seconds:09.2f}.png"
            if not (boards / name).exists():
                shutil.copyfile(frames / "frame.png", boards / name)
                saved.append((seconds, name, frame.get("source")))
        if not run.send(f"@process-resume {generation}\n"):
            break
        # A resume that is not acknowledged is taken up by the next pause, which the run answers
        # from the state it is in.
        if run.wait_for("resumed", generation, timeout=left(ANSWER_SECONDS)) is not None:
            run.asked = None


def stop(run):
    """End the run and return its exit status. A run that still plays is ended as Stop ends it:
    resumed if it stands paused, then interrupted, so that it gives the copy back. It is killed only
    when it does not end."""
    process, grace = run.process, STOP_SECONDS
    if process.poll() is None:
        if run.asked is not None:
            run.send(f"@process-resume {run.asked}\n")
        process.send_signal(signal.SIGINT)
        try:
            process.wait(timeout=grace)
        except subprocess.TimeoutExpired:
            print(f"  the run did not end {grace:.0f} s after its interrupt: terminated", flush=True)
            process.terminate()
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
    # A command sent to a run that had already ended is still in the pipe's buffer. Closing the pipe
    # drops it: left open, the interpreter reports the failed write when it frees the pipe.
    try:
        process.stdin.close()
    except OSError:
        pass
    return process.returncode


def run(args):
    game = args.game.resolve(strict=True)
    work = args.work.resolve()
    if work == game or game in work.parents or work in game.parents:
        raise ValueError("--work must be a directory of its own, outside the game and not above it")
    cli = args.cli or REPOSITORY / "bazel-bin/src/apps/hstream-cli/hstream-cli"
    if not cli.is_file():
        raise ValueError(f"{cli} is missing: build //src/apps/hstream-cli:hstream-cli, or pass --cli")
    if not args.layout and not args.boards:
        raise ValueError("give --layout to read the board, --boards to keep its pictures, or both")
    copy = private_copy(game, work)
    claim = copy / "_hockeymon/game-operation.yaml"
    if claim.exists():
        release_stale_claim(claim)
    out = work / "runs" / (args.tag or f"t{args.start:06d}")
    if out.exists():
        raise ValueError(f"{out} exists: give another --tag")
    out.mkdir(parents=True)
    layout = args.layout
    if not layout:
        (out / "placeholder.json").write_text(json.dumps(PLACEHOLDER) + "\n")
        layout = str(out / "placeholder.json")
    elif "/" in layout or layout.endswith(".json"):
        layout = str(Path(layout).resolve(strict=True))
    if "," in layout or "=" in layout:
        raise ValueError("the layout's path may hold no comma or equals sign: --options splits on them")

    for name in ("xdg/state", "runtime-cache", "output"):
        (work / name).mkdir(parents=True, exist_ok=True)
    env = dict(
        os.environ,
        HM_GAME_DIR=str(copy.parent),
        # Whatever a run writes as working output goes under --work: without this it is the owner's
        # output root, where a run with a layout keeps a scoreboard timeline under the game's name.
        HM_OUTPUT_WORK_DIR=str(work / "output"),
        XDG_STATE_HOME=str(work / "xdg/state"),
        HSTREAM_RUNTIME_CACHE_DIR=str(work / "runtime-cache"),
        # No selector: a copy without saved corners ends with a message instead of waiting for someone.
        HM_NO_SCOREBOARD="1",
    )
    for name in ("LD_LIBRARY_PATH", "DISPLAY", "WAYLAND_DISPLAY", "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"):
        env.pop(name, None)
    if args.boards:
        # Where a paused run publishes the board its reader has; it takes a directory of the user's alone.
        (out / "frame").mkdir(mode=0o700)
        (out / "boards").mkdir()
        env["HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"] = str(out / "frame")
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
        # The readings are taken from the log: no timeline file is kept of them.
        "--options=rink.scoreboard.readings.record=false",
        *(f"--options={option}" for option in args.option),
    ]
    began = time.monotonic()
    process = subprocess.Popen(
        command,
        env=env,
        cwd=str(REPOSITORY),
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        bufsize=1,
    )
    program = Run(process, out)
    deadline = began + args.wall_limit
    saved, limited = [], False

    def ended(number, _frame):
        raise KeyboardInterrupt(f"signal {number}")

    # Told to end (a timeout's SIGTERM, a closed terminal), the script still ends its run first.
    handlers = {number: signal.signal(number, ended) for number in (signal.SIGTERM, signal.SIGHUP)}
    try:
        if args.boards:
            collect_boards(program, out / "frame", out / "boards", args.board_every, deadline, saved)
        while process.poll() is None and time.monotonic() < deadline:
            time.sleep(0.2)
        limited = process.poll() is None
        if limited:
            print(f"  the run passed its wall limit of {args.wall_limit} s and is interrupted", flush=True)
    finally:
        # Also on a failure of this script (a full disk) and when it is told to end.
        status = stop(program)
        for number, handler in handlers.items():
            signal.signal(number, handler)
    program.thread.join(timeout=30)
    wall = round(time.monotonic() - began, 1)
    record = {
        "game": str(game),
        "copy": str(copy),
        "start": start,
        "seconds": args.seconds,
        "layout": layout,
        "command": command,
        "exit": status,
        "wall_seconds": wall,
        "readings": program.readings,
        "boards": len(saved),
    }
    (out / "run.json").write_text(json.dumps(record, indent=1) + "\n")
    print(f"exit {status} after {wall} s; {program.readings} readings in {out}/readings.jsonl; log in {out}/cli.log")
    if saved:
        import cv2

        pictures = [(f"{seconds:.1f} s", cv2.imread(str(out / "boards" / name))) for seconds, name, _ in saved]
        samples = [{"file": f"boards/{name}", "seconds": seconds, "source": source} for seconds, name, source in saved]
        from sample_boards import write_summary

        write_summary(out, pictures, samples)
    elif args.boards:
        print("  no board was saved: the run published none (look for HSTREAM_SCOREBOARD_LAYOUT_READY in the log)")
    for note in program.notes[:8]:
        print(f"  {note}")
    if claim.exists():
        print(f"  the run left its claim {claim}: the next run removes it")
    if status or limited or not (program.readings or saved):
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
    parser.add_argument("--layout", help="layout JSON file, or an installed layout's identifier")
    parser.add_argument("--boards", action="store_true", help="keep the boards the run's reader samples")
    parser.add_argument(
        "--board-every", type=float, default=0.5, metavar="SECONDS", help="seconds between boards, by the wall clock"
    )
    parser.add_argument("--start", type=int, required=True, help="where to start, whole seconds into the recording")
    parser.add_argument("--seconds", type=int, required=True, help="how much of the recording to play")
    parser.add_argument(
        "--per-second", type=int, default=10, help="readings published a second (default 10; the shipped default is 3)"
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
    if args.wall_limit < 1 or args.board_every < 0:
        parser.error("--wall-limit is at least 1 second, and --board-every is not negative")
    try:
        sys.exit(run(args))
    except KeyboardInterrupt as exc:
        parser.exit(130, f"program_window: ended ({exc}); the run was stopped first\n")
    except (OSError, ValueError) as exc:
        parser.exit(1, f"program_window: {exc}\n")


if __name__ == "__main__":
    main()
