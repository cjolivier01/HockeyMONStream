#!/usr/bin/env python3
"""Record a scripted session of hstream-cli, and compare two sessions in a normal form.

docs/session-comparison.md says what a session is, what the normal form keeps and what it cannot see.

    scripts/session_comparison.py record --session scripts/sessions/keys.yaml --cli CLI \\
        --state GAME/_hockeymon --chapters GAME/GX*.MP4 --work SCRATCH --out RECORDINGS --runs 10
    scripts/session_comparison.py compare RECORDINGS
    scripts/session_comparison.py compare BASE-RECORDINGS HEAD-RECORDINGS
    scripts/session_comparison.py normal RECORDINGS/keys/1

`record` starts CLI on a private copy of a saved game, feeds it the session's steps and keeps everything it
printed. The copy is SCRATCH/games/session: links to the chapters and the state directory restored from
--state before every run, so each run opens the same game. The application gets private settings, state,
cache, runtime and temporary directories under SCRATCH, the repository's empty user configuration and a
sound device that plays nothing. Its environment is built from nothing: `HOME`, `PATH`, `USER`, `LOGNAME`,
`LANG` and `LC_ALL` of the caller's, what the recorder sets, and what the session sets. A session that
asks for the desktop's protocol is given the recorder's process number as `HSTREAM_UI_PARENT_PID`, and one
that asks for preview windows gets X11 windows the recorder makes on the caller's display and never maps.

`compare` reads recordings, one directory or two, and compares every recording of a session with that
session's first, in the normal form: the records the table keeps, in order within a lane, with the fields
the table calls measured or per-run replaced by `*`; what each step of the session came to; how the
application ended; and what it did to the game's state and its output directory. It exits 0 when every
session's recordings are equal, 1 when two differ and says where, and 2 when a recording cannot be read
or holds a record the table does not classify.

Offline tooling. Nothing here enters playback or calibration.
"""

import argparse
import ctypes
import ctypes.util
import datetime
import difflib
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import stat
import subprocess
import sys
import threading
import time

import yaml

HERE = Path(__file__).absolute().parent
TABLE = HERE / "session_normal_form.yaml"
USER_CONFIGURATION = HERE / "reference_run_user_config.yaml"
SILENT_SOUND = HERE / "sessions" / "silent-sound.conf"
RECORDING = "recording.json"
OUTPUT = "output.log"
TIMELINE = "timeline.log"
MARKER = ".session-comparison-work"
GAME = "session"
# What the application's environment takes from the caller's. Everything else is the recorder's or the session's.
INHERITED = ("HOME", "PATH", "USER", "LOGNAME", "LANG", "LC_ALL")
# A session with preview windows also needs the caller's display.
DISPLAY = ("DISPLAY", "XAUTHORITY")
SIGNALS = {"INT": signal.SIGINT, "TERM": signal.SIGTERM, "STOP": signal.SIGSTOP, "CONT": signal.SIGCONT}
RECORD = re.compile(r"^(HSTREAM_[A-Z0-9_]+)(?:[ \t](.*))?$")
MAIN = "main"


class Refused(Exception):
    """The tool was asked for something it does not do; the message says what."""


def digest(path):
    value = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def only(mapping, allowed, where):
    unknown = sorted(set(mapping) - set(allowed))
    if unknown:
        raise Refused(f"{where}: unknown key {', '.join(unknown)}")


# --- A session ------------------------------------------------------------------------------------------------------

STEP_KINDS = ("wait", "send", "signal", "idle", "remove", "close", "exit")


def load_session(path):
    """A session file as a dictionary: `name`, `sha256`, `description`, `launch` and `steps`."""
    path = Path(path)
    document = yaml.safe_load(path.read_text())
    if not isinstance(document, dict):
        raise Refused(f"{path}: a session is a mapping")
    only(document, ("description", "launch", "steps", "lines"), str(path))
    launch = document.get("launch")
    if not isinstance(launch, dict):
        raise Refused(f"{path}: a session has a launch")
    only(launch, ("desktop", "windows", "arguments", "environment", "port"), f"{path}: launch")
    arguments = launch.get("arguments")
    if not isinstance(arguments, list) or not all(isinstance(argument, str) for argument in arguments):
        raise Refused(f"{path}: launch.arguments is a list of strings")
    environment = launch.get("environment") or {}
    if not isinstance(environment, dict) or not all(isinstance(value, str) for value in environment.values()):
        raise Refused(f"{path}: launch.environment maps names to strings")
    windows = launch.get("windows") or []
    if not isinstance(windows, list) or not all(re.fullmatch(r"[a-z0-9]+", str(name)) for name in windows):
        raise Refused(f"{path}: launch.windows is a list of channel names")
    steps = document.get("steps")
    if not isinstance(steps, list) or not steps:
        raise Refused(f"{path}: a session has steps")
    read = []
    for number, step in enumerate(steps, 1):
        where = f"{path}: step {number}"
        if not isinstance(step, dict):
            raise Refused(f"{where}: a step is a mapping")
        kinds = [kind for kind in STEP_KINDS if kind in step]
        if len(kinds) != 1:
            raise Refused(f"{where}: a step is one of {', '.join(STEP_KINDS)}")
        kind = kinds[0]
        only(step, (kind, "within") if kind == "wait" else (kind,), where)
        value = step[kind]
        if kind == "wait":
            if not isinstance(value, str) or not isinstance(step.get("within"), (int, float)) or step["within"] <= 0:
                raise Refused(f"{where}: a wait is a pattern and a deadline in seconds, `within`")
            try:
                re.compile(value)
            except re.error as error:
                raise Refused(f"{where}: {error}") from None
            read.append({"kind": kind, "pattern": value, "within": float(step["within"])})
        elif kind == "send":
            if not isinstance(value, str) or not value:
                raise Refused(f"{where}: send takes the text to write")
            read.append({"kind": kind, "text": value})
        elif kind == "signal":
            if value not in SIGNALS:
                raise Refused(f"{where}: signal is one of {', '.join(SIGNALS)}")
            read.append({"kind": kind, "signal": value})
        elif kind == "idle":
            if not isinstance(value, (int, float)) or not 0 < value <= 60:
                raise Refused(f"{where}: idle takes seconds, at most 60")
            read.append({"kind": kind, "seconds": float(value)})
        elif kind == "remove":
            if not isinstance(value, str) or "/" in value or value in ("", ".", ".."):
                raise Refused(f"{where}: remove takes the name of a chapter in the game")
            read.append({"kind": kind, "name": value})
        elif kind == "close":
            if value != "stdin":
                raise Refused(f"{where}: close takes stdin")
            read.append({"kind": kind})
        else:
            if not isinstance(value, (int, float)) or value <= 0:
                raise Refused(f"{where}: exit takes the seconds the application has to end in")
            read.append({"kind": kind, "within": float(value)})
    if read[-1]["kind"] != "exit" or any(step["kind"] == "exit" for step in read[:-1]):
        raise Refused(f"{path}: a session ends with its one exit step")
    lines = document.get("lines") or []
    if not isinstance(lines, list):
        raise Refused(f"{path}: lines is a list of line rules")
    # Read as the table reads its own, so that a rule that cannot be used is refused here.
    Table({"lines": lines}, str(path))
    return {
        "name": path.stem,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "description": " ".join(str(document.get("description", "")).split()),
        "desktop": bool(launch.get("desktop")),
        "windows": [str(name) for name in windows],
        "port": bool(launch.get("port")),
        "arguments": arguments,
        "environment": environment,
        "steps": read,
        "lines": lines,
    }


def shown(step):
    """A step as the normal form and the reports name it: the session's own text, the same in every run."""
    kind = step["kind"]
    if kind == "wait":
        return f"wait /{step['pattern']}/ within {step['within']:g} s"
    if kind == "send":
        return "send " + json.dumps(step["text"])
    if kind == "signal":
        return "signal " + step["signal"]
    if kind == "idle":
        return f"idle {step['seconds']:g} s"
    if kind == "remove":
        return "remove " + step["name"]
    if kind == "close":
        return "close stdin"
    return f"exit within {step['within']:g} s"


# --- The recorder ---------------------------------------------------------------------------------------------------


def restore(source, destination):
    """Makes `destination` hold what `source` holds, leaving in place every file that was not changed.

    A file is unchanged when its size and its modification time are the source's: a copy keeps both, and
    whatever writes a file again changes the time. Files stay where they are so that a run does not pay for
    a gigabyte of copying; the state a run finds is the same either way.
    """
    source, destination = Path(source), Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    wanted = set()
    for directory, names, files in os.walk(source):
        relative = Path(directory).relative_to(source)
        (destination / relative).mkdir(exist_ok=True)
        wanted.add(relative)
        for name in files:
            origin = Path(directory) / name
            if origin.is_symlink() or not origin.is_file():
                raise Refused(f"the state holds something that is not an ordinary file: {origin}")
            wanted.add(relative / name)
            copy = destination / relative / name
            before = origin.stat()
            if copy.is_symlink() or copy.is_dir():
                remove(copy)
            if copy.exists():
                now = copy.stat()
                if now.st_size == before.st_size and now.st_mtime_ns == before.st_mtime_ns:
                    continue
                copy.unlink()
            shutil.copy2(origin, copy)
        for name in names:
            if (Path(directory) / name).is_symlink():
                raise Refused(f"the state holds a link: {Path(directory) / name}")
    for directory, names, files in os.walk(destination, topdown=False):
        relative = Path(directory).relative_to(destination)
        for name in files + names:
            if relative / name not in wanted:
                remove(Path(directory) / name)


def remove(path):
    if path.is_symlink() or not path.is_dir():
        path.unlink()
    else:
        shutil.rmtree(path)


def tree(root):
    """Every entry under `root` with what tells one version of it from another.

    A file is [kind, size, time]. A directory is its kind alone: its time moves with every file a run puts in it
    and takes out again, which is no change of the game.
    """
    found = {}
    root = Path(root)
    if not root.is_dir():
        return found
    for directory, names, files in os.walk(root):
        relative = Path(directory).relative_to(root)
        for name in names:
            path = Path(directory) / name
            found[(relative / name).as_posix()] = ["link"] if path.is_symlink() else ["directory"]
        for name in files:
            path = Path(directory) / name
            if path.is_symlink():
                found[(relative / name).as_posix()] = ["link"]
                continue
            status = path.lstat()
            kind = "file" if stat.S_ISREG(status.st_mode) else "other"
            found[(relative / name).as_posix()] = [kind, status.st_size, status.st_mtime_ns]
    return found


def changes(before, after):
    """What a run did to a tree: sorted `removed NAME`, `added NAME` and `changed NAME` lines."""
    lines = []
    for name in sorted(before.keys() | after.keys()):
        if name not in after:
            lines.append("removed " + name)
        elif name not in before:
            lines.append("added " + name)
        elif before[name] != after[name]:
            lines.append("changed " + name)
    return lines


class Windows:
    """X11 windows for the desktop's preview channels: made on the caller's display and never mapped."""

    def __init__(self, names):
        self.ids = {}
        self._display = None
        if not names:
            return
        library = ctypes.util.find_library("X11")
        if not library:
            raise Refused("a session with preview windows needs libX11")
        x11 = ctypes.CDLL(library)
        x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x11.XOpenDisplay.restype = ctypes.c_void_p
        x11.XDefaultScreen.argtypes = [ctypes.c_void_p]
        x11.XRootWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x11.XRootWindow.restype = ctypes.c_ulong
        x11.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                            ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong,
                                            ctypes.c_ulong]
        x11.XCreateSimpleWindow.restype = ctypes.c_ulong
        x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x11.XDestroyWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        display = x11.XOpenDisplay(None)
        if not display:
            raise Refused("a session with preview windows needs an X11 display: set DISPLAY, and XAUTHORITY "
                          "where the display asks for it")
        self._x11, self._display = x11, display
        root = x11.XRootWindow(display, x11.XDefaultScreen(display))
        for name in names:
            self.ids[name] = x11.XCreateSimpleWindow(display, root, 0, 0, 1280, 720, 0, 0, 0)
        x11.XSync(display, 0)

    def argument(self):
        return ",".join(f"{name}:{number}" for name, number in self.ids.items())

    def close(self):
        if self._display:
            for number in self.ids.values():
                self._x11.XDestroyWindow(self._display, number)
            self._x11.XCloseDisplay(self._display)
            self._display = None


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class Output:
    """The application's output as it arrives: every byte to a file, every line to whoever waits for one."""

    def __init__(self, descriptor, directory):
        self._descriptor = descriptor
        self._raw = open(directory / OUTPUT, "wb")
        self._timeline = open(directory / TIMELINE, "w", encoding="utf-8", errors="replace")
        self._lines = []
        self._changed = threading.Condition()
        self._ended = False
        self._thread = threading.Thread(target=self._read, daemon=True)
        self._thread.start()

    def _keep(self, line):
        text = line.decode("utf-8", "replace")
        with self._changed:
            self._lines.append(text)
            self._timeline.write(f"{time.time():.6f} << {text}\n")
            self._changed.notify_all()

    def _read(self):
        pending = b""
        while True:
            try:
                block = os.read(self._descriptor, 65536)
            except OSError:
                block = b""
            if not block:
                break
            self._raw.write(block)
            self._raw.flush()
            pending += block
            *whole, pending = pending.split(b"\n")
            for line in whole:
                self._keep(line)
        if pending:
            self._keep(pending)
        with self._changed:
            self._ended = True
            self._changed.notify_all()

    def note(self, text):
        """A line of the recorder's own in the timeline: what it did and when."""
        with self._changed:
            self._timeline.write(f"{time.time():.6f} >> {text}\n")
            self._timeline.flush()

    def find(self, pattern, start, deadline, alive):
        """The index of the first line at or after `start` that `pattern` is found in.

        Returns (index, None), or (None, "timed out") at the deadline, or (None, "ended") once the application
        has ended and what it wrote has been read.
        """
        expression = re.compile(pattern)
        at = start
        gone = None
        with self._changed:
            while True:
                while at < len(self._lines):
                    if expression.search(self._lines[at]):
                        return at, None
                    at += 1
                if self._ended:
                    return None, "ended"
                now = time.monotonic()
                if now >= deadline:
                    return None, "timed out"
                # The pipe stays open while anything the application started holds it. An application that has
                # ended has written its last line: a second is enough to read what the pipe still held.
                if not alive():
                    gone = gone or now
                    if now - gone >= 1.0:
                        return None, "ended"
                self._changed.wait(min(deadline - now, 0.1))

    def finish(self, seconds):
        self._thread.join(seconds)
        with self._changed:
            self._timeline.flush()
        return not self._thread.is_alive()

    def close(self):
        self._raw.close()
        self._timeline.close()


def group_processes(group):
    """The processes of a process group that are still there."""
    found = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            fields = Path("/proc", entry, "stat").read_text().rsplit(")", 1)[1].split()
        except (OSError, IndexError):
            continue
        if fields[0] != "Z" and int(fields[2]) == group:
            found.append(int(entry))
    return found


def end_group(group, grace):
    """Asks what is left of a process group to end, and kills it after `grace` seconds."""
    for number, wait in ((signal.SIGINT, grace), (signal.SIGKILL, 5.0)):
        if not group_processes(group):
            return
        try:
            # A group the session left stopped has to run to take the interrupt.
            os.killpg(group, signal.SIGCONT)
            os.killpg(group, number)
        except ProcessLookupError:
            return
        deadline = time.monotonic() + wait
        while time.monotonic() < deadline and group_processes(group):
            time.sleep(0.05)


def record_once(session, cli, work, directory, state, chapters, tensorrt_cache=None, grace=20.0):
    """One recording of `session` into `directory`. Returns its recording.json as a dictionary."""
    directory = Path(directory)
    directory.mkdir(parents=True)
    work = Path(work)
    game = work / "games" / GAME
    run = work / "run"
    if run.exists():
        shutil.rmtree(run)
    roots = {
        "game": game,
        "output": run / "output",
        "config": run / "config",
        "cache": run / "cache",
        "state": run / "state",
        "runtime": run / "runtime",
        "tmp": run / "tmp",
        "runtime-cache": work / "runtime-cache",
        "tensorrt": Path(tensorrt_cache) if tensorrt_cache else work / "tensorrt",
    }
    for name, path in roots.items():
        if name != "game":
            path.mkdir(parents=True, exist_ok=True)
    roots["runtime"].chmod(0o700)
    # The game is made again for every run: its links, and its state as the fixture holds it.
    game.mkdir(parents=True, exist_ok=True)
    for entry in game.iterdir():
        if entry.name != "_hockeymon":
            remove(entry)
    for chapter in chapters:
        (game / Path(chapter).name).symlink_to(Path(chapter).resolve(strict=True))
    restore(state, game / "_hockeymon")
    before = tree(game / "_hockeymon")
    environment = {name: os.environ[name] for name in INHERITED if name in os.environ}
    environment.update({
        "TMPDIR": str(roots["tmp"]),
        "XDG_CONFIG_HOME": str(roots["config"]),
        "XDG_CACHE_HOME": str(roots["cache"]),
        "XDG_STATE_HOME": str(roots["state"]),
        "XDG_RUNTIME_DIR": str(roots["runtime"]),
        "HM_GAME_DIR": str(game.parent),
        "HM_OUTPUT_WORK_DIR": str(roots["output"]),
        "HSTREAM_USER_CONFIG_SNAPSHOT": str(USER_CONFIGURATION),
        "HSTREAM_RUNTIME_CACHE_DIR": str(roots["runtime-cache"]),
        "HSTREAM_TENSORRT_CACHE_DIR": str(roots["tensorrt"]),
        # A selector that opens must not start a browser on the host.
        "HSTREAM_SCOREBOARD_BROWSER": "/bin/true",
        "ALSA_CONFIG_PATH": str(SILENT_SOUND),
    })
    windows = Windows(session["windows"])
    try:
        if session["windows"]:
            environment.update({name: os.environ[name] for name in DISPLAY if name in os.environ})
        if session["desktop"]:
            environment["HSTREAM_UI_PARENT_PID"] = str(os.getpid())
        values = {
            "game": GAME,
            "windows": windows.argument(),
            "port": str(free_port()) if session["port"] else "",
        }

        def filled(text):
            return re.sub(r"\{(game|windows|port)\}", lambda match: values[match.group(1)], text)

        environment.update({name: filled(value) for name, value in session["environment"].items()})
        arguments = [str(cli)] + [filled(argument) for argument in session["arguments"]]
        started = datetime.datetime.now(datetime.timezone.utc)
        process = subprocess.Popen(arguments, cwd=work, env=environment, stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
        output = Output(process.stdout.fileno(), directory)
        killed = False
        try:
            output.note("start " + json.dumps(arguments))
            outcomes = []
            cursor = 0
            aborted = None
            begin = time.monotonic()
            for number, step in enumerate(session["steps"], 1):
                entry = {"step": shown(step)}
                outcomes.append(entry)
                if aborted:
                    entry["outcome"] = "not reached"
                    continue
                kind = step["kind"]
                if kind == "wait":
                    index, failure = output.find(step["pattern"], cursor, time.monotonic() + step["within"],
                                                 lambda: process.poll() is None)
                    if failure:
                        entry["outcome"] = "timed out" if failure == "timed out" else "the application ended first"
                        aborted = entry["outcome"]
                    else:
                        entry["outcome"] = "matched"
                        entry["line"] = index + 1
                        cursor = index + 1
                elif kind == "send":
                    try:
                        os.write(process.stdin.fileno(), filled(step["text"]).encode())
                        entry["outcome"] = "sent"
                    except OSError:
                        entry["outcome"] = "the application had closed its input"
                        aborted = entry["outcome"]
                elif kind == "signal":
                    try:
                        os.killpg(process.pid, SIGNALS[step["signal"]])
                        entry["outcome"] = "sent"
                    except ProcessLookupError:
                        entry["outcome"] = "the application had ended"
                        aborted = entry["outcome"]
                elif kind == "idle":
                    time.sleep(step["seconds"])
                    entry["outcome"] = "done"
                elif kind == "remove":
                    target = game / step["name"]
                    if not target.is_symlink():
                        raise Refused(f"remove names something that is not one of the game's links: {step['name']}")
                    target.unlink()
                    entry["outcome"] = "done"
                elif kind == "close":
                    process.stdin.close()
                    entry["outcome"] = "done"
                else:
                    try:
                        process.wait(step["within"])
                        entry["outcome"] = "ended"
                    except subprocess.TimeoutExpired:
                        entry["outcome"] = "timed out"
                        aborted = entry["outcome"]
                entry["seconds"] = round(time.monotonic() - begin, 3)
                output.note(f"step {number} {entry['step']}: {entry['outcome']}")
            if aborted == "the application ended first":
                # Its output has closed, so it is ending, and its status follows at once. Asked for before it is
                # there, a crash would be recorded as an application the recorder stopped.
                try:
                    process.wait(2.0)
                except subprocess.TimeoutExpired:
                    pass
            if process.poll() is None:
                # A session that did not run to its end leaves an application to stop.
                killed = True
                output.note("the session did not end the application: interrupt, then kill")
        finally:
            # Whatever happened, the recorder included, nothing the application started is left running.
            end_group(process.pid, grace)
            if process.poll() is None:
                # It left its process group, or the group could not be read: the application itself still ends.
                process.kill()
            status = process.wait()
            finished = output.finish(10.0)
            output.note(f"ended status={status} stopped={int(killed)} output-complete={int(finished)}")
            output.close()
            if not process.stdin.closed:
                process.stdin.close()
            process.stdout.close()
    finally:
        windows.close()
    # An application that dies of a signal the recorder does not send died by itself, whenever that was: one
    # that is writing its core when the recorder comes to stop it still ends by the signal that began it.
    if killed and not (status < 0 and -status not in (signal.SIGINT, signal.SIGKILL)):
        end = "stopped by the recorder"
    elif status < 0:
        end = "signal " + signal.Signals(-status).name
    else:
        end = f"status {status}"
    recording = {
        "format": 1,
        "session": {key: session[key] for key in ("name", "sha256", "description")},
        "lines": session["lines"],
        "host": socket.gethostname().split(".")[0],
        "started": started.strftime("%Y-%m-%dT%H:%M:%SZ"),
        "cli": {"path": str(cli), "sha256": digest(cli)},
        "arguments": arguments,
        "environment": environment,
        "roots": {name: str(path) for name, path in roots.items()} | {"work": str(work), "home": os.environ.get("HOME", "")},
        "per_run": {name: values[name] for name in ("windows", "port") if values[name]},
        "window_ids": {name: str(number) for name, number in windows.ids.items()},
        "process": process.pid,
        "steps": outcomes,
        "end": end,
        "game": changes(before, tree(game / "_hockeymon")),
        "output": sorted(tree(roots["output"])),
    }
    (directory / RECORDING).write_text(json.dumps(recording, indent=2) + "\n")
    return recording


def prepare_work(work):
    """A work directory is one this tool made: it holds the games the recorder writes into."""
    work = Path(work)
    if work.exists():
        if not (work / MARKER).is_file() and any(work.iterdir()):
            raise Refused(f"{work} is not empty and was not made by this tool")
    work.mkdir(parents=True, exist_ok=True)
    (work / MARKER).write_text("scripts/session_comparison.py keeps its private game and directories here.\n")
    return work.resolve()


def complete(recording):
    """Whether a recording's session ran to its end: every step done, and the application ended by itself."""
    return recording["end"] != "stopped by the recorder" and not any(
        step["outcome"] in ("timed out", "not reached", "the application ended first",
                            "the application had closed its input", "the application had ended")
        for step in recording["steps"])


# --- The normal form ------------------------------------------------------------------------------------------------

RULE_KEYS = ("when", "keep", "measured", "per_run", "replace", "json", "graph", "lane", "why")


class Table:
    """The table: which records and plain lines are kept, what is taken out of each, and which lane it is in."""

    def __init__(self, document, where="the table"):
        if not isinstance(document, dict):
            raise Refused(f"{where} is a mapping")
        only(document, ("records", "lines", "per_run_names"), where)
        self.records = {}
        for name, entry in (document.get("records") or {}).items():
            if not RECORD.fullmatch(name):
                raise Refused(f"{where}: {name} is not a record's name")
            rules = entry if isinstance(entry, list) else [entry]
            self.records[name] = [self._rule(rule, f"{where}: {name}", name) for rule in rules]
            if any("when" not in rule for rule in self.records[name][:-1]):
                raise Refused(f"{where}: {name}: only the last rule may go without `when`")
        self.lines = []
        for number, entry in enumerate(document.get("lines") or [], 1):
            self.lines.append(self._line(entry, f"{where}: line rule {number}"))
        self.names = []
        for number, entry in enumerate(document.get("per_run_names") or [], 1):
            self.names.append(self._substitution(entry, f"{where}: per_run_names {number}"))

    @staticmethod
    def _substitution(entry, where):
        if not isinstance(entry, dict):
            raise Refused(f"{where} is a mapping")
        only(entry, ("pattern", "with", "why"), where)
        if not isinstance(entry.get("pattern"), str) or not isinstance(entry.get("with"), str) or not entry.get("why"):
            raise Refused(f"{where} has a pattern, what it is replaced with, and why")
        return {"pattern": re.compile(entry["pattern"]), "with": entry["with"], "id": where.split(": ", 1)[1]}

    def _rule(self, rule, where, name):
        if not isinstance(rule, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(rule, RULE_KEYS, where)
        if not isinstance(rule.get("keep"), bool):
            raise Refused(f"{where}: a rule says `keep: true` or `keep: false`")
        read = {"keep": rule["keep"], "lane": rule.get("lane", MAIN), "name": name}
        if "when" in rule:
            read["when"] = re.compile(rule["when"])
        for kind in ("measured", "per_run"):
            fields = rule.get(kind, [])
            if not isinstance(fields, list) or not all(isinstance(field, str) for field in fields):
                raise Refused(f"{where}: {kind} is a list of field names")
            read[kind] = fields
        read["replace"] = [self._substitution(entry, f"{where}: replace {number}")
                           for number, entry in enumerate(rule.get("replace") or [], 1)]
        read["json"] = bool(rule.get("json"))
        read["graph"] = bool(rule.get("graph"))
        if read["graph"] and not read["json"]:
            raise Refused(f"{where}: a graph is a JSON record")
        needs_reason = not rule["keep"] or read["measured"] or read["per_run"] or read["lane"] != MAIN or read["graph"]
        if needs_reason and not rule.get("why"):
            raise Refused(f"{where}: a rule that drops, takes a field out or names a lane says why")
        if not rule["keep"] and (read["measured"] or read["per_run"] or read["replace"] or read["json"] or "lane" in rule):
            raise Refused(f"{where}: a dropped record has nothing else to say")
        read["id"] = name + (f" when {rule['when']}" if "when" in rule else "")
        return read

    def _line(self, entry, where):
        if not isinstance(entry, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(entry, ("match", "as", "measured", "per_run", "replace", "lane", "why"), where)
        if not isinstance(entry.get("match"), str) or not entry.get("why"):
            raise Refused(f"{where}: a line rule has a pattern, `match`, and says why the line is kept")
        return {
            "match": re.compile(entry["match"]),
            "as": entry.get("as"),
            "lane": entry.get("lane", MAIN),
            "measured": entry.get("measured", []),
            "per_run": entry.get("per_run", []),
            "replace": [self._substitution(item, f"{where}: replace {number}")
                        for number, item in enumerate(entry.get("replace") or [], 1)],
            "keep": True,
            "json": False,
            "graph": False,
            "id": "line " + entry["match"],
        }

    def with_lines(self, entries, where):
        """This table with a session's own line rules ahead of its own."""
        copy = Table.__new__(Table)
        copy.records, copy.names = self.records, self.names
        copy.lines = [self._line(entry, f"{where}: line rule {number}")
                      for number, entry in enumerate(entries, 1)] + self.lines
        return copy


def load_table(path=TABLE):
    return Table(yaml.safe_load(Path(path).read_text()), str(path))


def without_values(text, fields):
    """`text` with the value of each named `field=value` replaced by `*`. The field stays."""
    for field in fields:
        text = re.sub(rf"(?<![^ \t]){re.escape(field)}=[^ \t]*", f"{field}=*", text)
    return text


def without_members(value, paths):
    """A JSON value with the members the dotted `paths` name replaced by "*". `*` in a path is any member."""
    for path in paths:
        _star(value, path.split("."))
    return value


def _star(value, names):
    name, rest = names[0], names[1:]
    if isinstance(value, list):
        for member in value:
            _star(member, names)
    elif isinstance(value, dict):
        for key in list(value) if name == "*" else [name] if name in value else []:
            if rest:
                _star(value[key], rest)
            else:
                value[key] = "*"


def graph_lines(head, value):
    """The pipeline inspector's graph as lines: the answer without its graph, each element, each link.

    Elements and links are in one order whatever order the answer listed them in. An element is named by its
    place in the pipeline. Inside a camera's `uridecodebin`, an element that GStreamer named for its factory and
    a counter reads `factory#`: GStreamer plugs those in on the cameras' threads, which share the counter.
    """
    nodes = {node.get("id"): node for node in value["nodes"] if isinstance(node, dict)}

    def name(node):
        text, factory = str(node.get("name", "")), str(node.get("factory", ""))
        above = nodes.get(node.get("parentId"))
        while above is not None:
            if above.get("factory") == "uridecodebin":
                return factory + "#" if factory and re.fullmatch(re.escape(factory) + r"\d+", text) else text
            above = nodes.get(above.get("parentId"))
        return text

    def place(identifier):
        node, names = nodes.get(identifier), []
        if node is None:
            return str(identifier)
        while node is not None and len(names) < 64:
            names.append(name(node))
            node = nodes.get(node.get("parentId"))
        return "/".join(reversed(names))

    def shown(member):
        return member if isinstance(member, str) else json.dumps(member)

    edges = [edge for edge in value.get("edges", []) if isinstance(edge, dict)]
    rest = {key: member for key, member in value.items() if key not in ("nodes", "edges")}
    rest.update(elements=len(nodes), links=len(edges))
    elements = sorted(
        "  element " + place(identifier) + "".join(
            f" {key}={shown(node[key])}" for key in sorted(node) if key not in ("id", "path", "parentId", "name"))
        for identifier, node in nodes.items())
    links = sorted(f"  link {place(edge.get('source'))}:{edge.get('sourcePad')} -> "
                   f"{place(edge.get('sink'))}:{edge.get('sinkPad')}" for edge in edges)
    return [head + " " + json.dumps(rest, sort_keys=True, separators=(",", ":"))] + elements + links


class NormalForm:
    """What is compared of one recording: sections of lines. `sources` has each line's place in the output."""

    def __init__(self):
        self.sections = {}
        self.sources = {}
        self.unclassified = []
        self.used = set()

    def add(self, section, text, source=None):
        self.sections.setdefault(section, []).append(text)
        self.sources.setdefault(section, []).append(source)

    def text(self):
        lines = []
        for section, members in self.sections.items():
            lines.append(section)
            lines.extend("  " + member for member in members)
        return "\n".join(lines) + "\n"

    def identity(self):
        return hashlib.sha256(self.text().encode()).hexdigest()


def normal_form(recording, output, table):
    """The normal form of a recording: its recording.json as a dictionary and its output as text."""
    table = table.with_lines(recording.get("lines") or [], f"session {recording['session']['name']}")
    form = NormalForm()
    form.add("session", f"{recording['session']['name']} {recording['session']['sha256']}")
    for number, step in enumerate(recording["steps"], 1):
        form.add("steps", f"{number} {step['step']}: {step['outcome']}", step.get("line"))
    form.add("end", recording["end"])
    # The longest directory first, so that a directory inside another keeps its own name.
    roots = sorted(((path, name) for name, path in recording.get("roots", {}).items() if path),
                   key=lambda item: -len(item[0]))
    values = sorted(((value, name) for name, value in recording.get("per_run", {}).items() if value),
                    key=lambda item: -len(item[0]))
    values += sorted(((value, "window " + name) for name, value in recording.get("window_ids", {}).items()),
                     key=lambda item: -len(item[0]))

    def placed(text):
        for path, name in roots:
            text = text.replace(path, "{" + name + "}")
        return text

    def named(text):
        for value, name in values:
            text = re.sub(rf"(?<![0-9A-Za-z]){re.escape(value)}(?![0-9A-Za-z])", "{" + name + "}", text)
        return text

    lanes = {}

    def keep(rule, text, number, fields):
        form.used.add(rule["id"])
        for kind in ("measured", "per_run"):
            for field in rule[kind]:
                form.used.add(f"{rule['id']} {kind} {field}")
        if rule["json"]:
            head, _, body = text.partition(" ")
            try:
                value = without_members(json.loads(body), rule["measured"] + rule["per_run"])
            except ValueError:
                texts = [head + " (not JSON) " + body]
            else:
                if rule["graph"] and isinstance(value, dict) and isinstance(value.get("nodes"), list):
                    texts = graph_lines(head, value)
                else:
                    texts = [head + " " + json.dumps(value, sort_keys=True, separators=(",", ":"))]
        else:
            texts = [without_values(text, rule["measured"] + rule["per_run"])]
        lane = re.sub(r"\{(\w[\w-]*)\}", lambda match: fields.get(match.group(1), "?"), rule["lane"])
        for text in texts:
            text = named(placed(text))
            for entry in rule["replace"]:
                text, count = entry["pattern"].subn(entry["with"], text)
                if count:
                    form.used.add(rule["id"] + " " + entry["id"])
            lanes.setdefault(lane, []).append((text, number))

    for number, line in enumerate(output.split("\n"), 1):
        match = RECORD.match(line)
        if match:
            name = match.group(1)
            fields = dict(re.findall(r"(?<![^ \t])([A-Za-z_][\w-]*)=([^ \t]*)", match.group(2) or ""))
            rules = table.records.get(name)
            if rules is None:
                if name not in form.unclassified:
                    form.unclassified.append(name)
                lanes.setdefault(MAIN, []).append((named(placed(line)), number))
                continue
            for rule in rules:
                if "when" not in rule or rule["when"].search(line):
                    if rule["keep"]:
                        keep(rule, line, number, fields)
                    else:
                        form.used.add(rule["id"])
                    break
            else:
                if name not in form.unclassified:
                    form.unclassified.append(name)
                lanes.setdefault(MAIN, []).append((named(placed(line)), number))
            continue
        for rule in table.lines:
            found = rule["match"].search(line)
            if found:
                text = found.expand(rule["as"]) if rule["as"] is not None else line
                keep(rule, text, number, found.groupdict())
                break
    for lane in [MAIN] + sorted(name for name in lanes if name != MAIN):
        for text, number in lanes.get(lane, []):
            form.add("lane " + lane, text, number)

    def file_name(name):
        for entry in table.names:
            name, count = entry["pattern"].subn(entry["with"], name)
            if count:
                form.used.add(entry["id"])
        return name

    for line in sorted({kind + " " + file_name(name) for kind, _, name in
                        (entry.partition(" ") for entry in recording.get("game", []))}):
        form.add("game", line)
    for name in sorted({file_name(name) for name in recording.get("output", [])}):
        form.add("output", name)
    return form


def read_recording(directory):
    directory = Path(directory)
    try:
        recording = json.loads((directory / RECORDING).read_text())
        output = (directory / OUTPUT).read_bytes().decode("utf-8", "replace")
    except (OSError, ValueError) as error:
        raise Refused(f"{directory} is not a recording: {error}") from None
    if recording.get("format") != 1:
        raise Refused(f"{directory} is a recording of another format")
    return recording, output


def recordings_under(directory):
    """The recordings a directory is or holds, in the order of their names."""
    directory = Path(directory)
    if (directory / RECORDING).is_file():
        return [directory]

    def order(path):
        return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", str(path))]

    return sorted((path.parent for path in directory.rglob(RECORDING)), key=order)


# --- The comparison -------------------------------------------------------------------------------------------------


def differences(first, second, names=("base", "head"), limit=6):
    """Where two normal forms differ, as lines for a reader; empty when they are equal.

    Of each section that differs: the line before a difference, then what only one side has. Two neighbours
    that changed places are told as that, which is one difference and not two. A section's list is cut after
    `limit` differences, and what one side alone has at one place after `limit` lines. Where one side's session
    was cut short, the steps say where, the main lane shows its first difference, and the other sections,
    which differ from there on as they must, are only named.
    """
    blocks = []
    cut_short = False
    for section in list(first.sections) + [name for name in second.sections if name not in first.sections]:
        ours, theirs = first.sections.get(section, []), second.sections.get(section, [])
        if ours == theirs:
            continue
        ours_at, theirs_at = first.sources.get(section, []), second.sources.get(section, [])

        def place(sources, index):
            return f" ({OUTPUT} line {sources[index]})" if index < len(sources) and sources[index] else ""

        lines = []
        blocks.append((section, lines))
        steps = [(mine.rpartition(": "), yours.rpartition(": ")) for mine, yours in zip(ours, theirs)]
        if section == "steps" and len(ours) == len(theirs) and all(mine[0] == yours[0] for mine, yours in steps):
            # One session on both sides: a step is told once, with what it came to on each, and the steps that
            # were not reached after it are counted.
            lines.append("steps:")
            unreached = 0
            for mine, yours in steps:
                if mine[2] == yours[2]:
                    continue
                if "not reached" in (mine[2], yours[2]):
                    unreached += 1
                else:
                    lines.append(f"  {mine[0]}: {mine[2]} in {names[0]}, {yours[2]} in {names[1]}")
            if unreached:
                cut_short = True
                lines.append(f"  and {unreached} of the steps after it not reached on one side")
            continue
        if len(ours) == len(theirs) == 1:
            lines.append(f"{section}: {ours[0]} in {names[0]}, {theirs[0]} in {names[1]}")
            continue
        lines.append(f"{section}: {len(ours)} in {names[0]}, {len(theirs)} in {names[1]}")
        # (kind, where in ours, its end, where in theirs, its end), with a pair that changed places as one entry.
        found = []
        start = 0
        while True:
            at = next((index for index in range(start, min(len(ours), len(theirs))) if ours[index] != theirs[index]),
                      None)
            if at is None or len(ours[at:at + 2]) < 2 or ours[at:at + 2] != theirs[at:at + 2][::-1]:
                break
            found.append(("swapped", at, at + 2, at, at + 2))
            start = at + 2
        matcher = difflib.SequenceMatcher(None, ours[start:], theirs[start:], autojunk=False)
        found += [(kind, a + start, b + start, c + start, d + start)
                  for kind, a, b, c, d in matcher.get_opcodes() if kind != "equal"]
        for told, (kind, a, b, c, d) in enumerate(found):
            if told == (1 if cut_short else limit):
                lines.append("  and more")
                break
            lines.append(f"  after: {ours[a - 1]}" if a else "  at the start")
            if kind == "swapped":
                lines.append("    these two come in the other order:")
                lines.append(f"    {names[0]}: {ours[a]}{place(ours_at, a)}")
                lines.append(f"    {names[0]}: {ours[a + 1]}{place(ours_at, a + 1)}")
                continue
            for name, members, sources, begin, end in ((names[0], ours, ours_at, a, b), (names[1], theirs, theirs_at, c, d)):
                for index in range(begin, min(end, begin + limit)):
                    lines.append(f"    only {name}: {members[index]}{place(sources, index)}")
                if end - begin > limit:
                    lines.append(f"    and {end - begin - limit} more only {name}")
    if cut_short:
        told = [lines for section, lines in blocks if section in ("steps", "end", "lane " + MAIN)]
        others = [section for section, _ in blocks if section not in ("steps", "end", "lane " + MAIN)]
        if others:
            told.append([f"and from there on: {', '.join(others)}"])
        return [line for lines in told for line in lines]
    return [line for _, lines in blocks for line in lines]


def compare(directories, table, write=print):
    """Compares every recording under the directories with its session's first. Returns the exit status."""
    labels = ["base", "head"] if len(directories) == 2 else ["first", "other"]
    sessions = {}
    for label, directory in zip(labels, directories):
        found = recordings_under(directory)
        if not found:
            raise Refused(f"{directory} holds no recording")
        for path in found:
            recording, output = read_recording(path)
            form = normal_form(recording, output, table)
            sessions.setdefault(recording["session"]["name"], []).append((label, path, recording, form))
    status = 0
    for name, members in sessions.items():
        unclassified = sorted({record for member in members for record in member[3].unclassified})
        if unclassified:
            status = 2
            write(f"session {name}: the table does not classify {', '.join(unclassified)}")
        incomplete = [str(path) for _, path, recording, _ in members if not complete(recording)]
        _, reference_path, reference, reference_form = members[0]
        unequal = [(label, path, form) for label, path, _, form in members[1:]
                   if form.identity() != reference_form.identity()]
        counts = ", ".join(f"{sum(1 for member in members if member[0] == label)} {label}"
                           for label in labels if any(member[0] == label for member in members))
        if len(directories) == 2 and len({member[0] for member in members}) == 1:
            status = max(status, 1)
            write(f"session {name}: recorded on one side only ({counts})")
            continue
        if not unequal:
            note = f"; {len(incomplete)} did not run to the session's end" if incomplete else ""
            write(f"session {name}: {len(members)} recordings equal ({counts}){note}")
            continue
        status = max(status, 1)
        write(f"session {name}: {len(unequal)} of {len(members)} recordings differ from {reference_path} ({counts})")
        seen = set()
        for label, path, form in unequal:
            if form.identity() in seen:
                write(f"  {path}: as the one before")
                continue
            seen.add(form.identity())
            write(f"  {path}:")
            for line in differences(reference_form, form, (members[0][0], label if label != members[0][0] else "other")):
                write("    " + line)
    return status


# --- The command line -----------------------------------------------------------------------------------------------


def stop_on_signals():
    """A recorder that is told to end ends its application first: the signal becomes an exception."""
    def stopped(number, _frame):
        raise KeyboardInterrupt(signal.Signals(number).name)

    for number in (signal.SIGTERM, signal.SIGHUP):
        if signal.getsignal(number) is not signal.SIG_IGN:
            signal.signal(number, stopped)


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    record = commands.add_parser("record", help="record a session")
    record.add_argument("--session", required=True, type=Path, action="append", help="a session file; may be repeated")
    record.add_argument("--cli", required=True, type=Path, help="the hstream-cli to record")
    record.add_argument("--state", required=True, type=Path, help="the saved game's _hockeymon directory")
    record.add_argument("--chapters", required=True, type=Path, nargs="+", help="the saved game's camera chapters")
    record.add_argument("--work", required=True, type=Path, help="a directory for the private game and directories")
    record.add_argument("--out", required=True, type=Path, help="where the recordings go: OUT/SESSION/N")
    record.add_argument("--runs", type=int, default=1, help="recordings of each session (default 1)")
    record.add_argument("--tensorrt-cache", type=Path, help="a TensorRT engine cache to use and add to")
    record.add_argument("--grace-seconds", type=float, default=20.0,
                        help="what an application that has to be stopped is given after its interrupt")
    for name in ("normal", "compare"):
        command = commands.add_parser(name, help="print a recording's normal form" if name == "normal"
                                      else "compare the recordings under one directory or two")
        command.add_argument("recordings", type=Path, nargs=1 if name == "normal" else "+")
        command.add_argument("--table", type=Path, default=TABLE)
    args = parser.parse_args(arguments)
    try:
        if args.command == "record":
            if args.runs < 1:
                raise Refused("--runs is at least 1")
            sessions = [load_session(path) for path in args.session]
            cli = args.cli.resolve(strict=True)
            state = args.state.resolve(strict=True)
            if (state / "game-operation.yaml").exists():
                raise Refused(f"{state} is claimed by a run")
            work = prepare_work(args.work)
            stop_on_signals()
            status = 0
            for session in sessions:
                for _ in range(args.runs):
                    taken = [int(path.name) for path in (args.out / session["name"]).glob("*") if path.name.isdigit()]
                    directory = args.out / session["name"] / str(max(taken, default=0) + 1)
                    recording = record_once(session, cli, work, directory, state, args.chapters,
                                            args.tensorrt_cache, args.grace_seconds)
                    ran = complete(recording)
                    status = status if ran else 3
                    print(f"{directory}: {recording['end']}" + ("" if ran else "; the session did not run to its end"),
                          flush=True)
            return status
        table = load_table(args.table)
        if args.command == "normal":
            recording, output = read_recording(args.recordings[0])
            form = normal_form(recording, output, table)
            sys.stdout.write(form.text())
            if form.unclassified:
                print("the table does not classify " + ", ".join(form.unclassified), file=sys.stderr)
                return 2
            return 0
        if len(args.recordings) > 2:
            raise Refused("compare takes one directory of recordings or two")
        return compare(args.recordings, table)
    except Refused as refusal:
        print(f"session_comparison: {refusal}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
