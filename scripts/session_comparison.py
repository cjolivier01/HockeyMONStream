#!/usr/bin/env python3
"""Record a scripted session of hstream-cli, and compare two sessions in a normal form.

docs/session-comparison.md says what a session is, what the normal form keeps and what it cannot see.

    scripts/session_comparison.py record --session scripts/sessions/keys.yaml --cli CLI \\
        --state GAME/_hockeymon --chapters GAME/GX*.MP4 --work SCRATCH --out RECORDINGS --runs 10
    scripts/session_comparison.py compare RECORDINGS
    scripts/session_comparison.py compare BASE-RECORDINGS HEAD-RECORDINGS
    scripts/session_comparison.py normal RECORDINGS/keys/1
    scripts/session_comparison.py keep RECORDINGS/keys/1 scripts/session_comparison_testdata/recordings/NAME/keys/1

`record` starts CLI on a private copy of a saved game, feeds it the session's steps and keeps everything it
printed. The copy is SCRATCH/games/session: links to the chapters and the state directory restored from
--state before every run, so each run opens the same game. The application gets private settings, state,
cache, runtime and temporary directories under SCRATCH, the repository's empty user configuration and a
sound device that plays nothing. Its environment is built from nothing: `HOME`, `PATH`, `USER`, `LOGNAME`,
`LANG` and `LC_ALL` of the caller's, what the recorder sets, and the three launch preferences a session may
set. A session that asks for the desktop's protocol is given the recorder's process number as
`HSTREAM_UI_PARENT_PID`, and one that asks for preview windows gets X11 windows the recorder makes on the
caller's display and never maps. When a session ends, the recorder ends the application's process group and
what the application left in a session of its own.

`compare` reads recordings, one directory or two, and compares every recording of a session with that
session's first, in the normal form: the records the table keeps, in their order, with the fields the table
takes out replaced by `*`; what each step of the session came to; how the application ended; and what it
did to the game's state and its output directory. A recording that did not run to its session's end is named
and set aside, and is never equal to anything. It exits 0 when every session's recordings are equal, 1 when
two differ and says where, 3 when a recording was set aside, and 2 when a recording cannot be read or holds
a record the table does not classify.

`keep` copies a recording for the repository, which is public, with what names its machine and its person
replaced: the account and its home, the host, the directories of the run and the GPU's identifier.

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
import pwd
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
# What a session may set in the application's environment: the launch preferences the desktop exports to its
# runner. Where the game, the output, the settings, the caches and the home are is the recorder's to say, so
# a session that names anything else is refused before anything starts.
SESSION_ENVIRONMENT = ("HSTREAM_RENDER_AUDIO_MUTED", "HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_UI_PREVIEW_RINK_MAP")
SIGNALS = {"INT": signal.SIGINT, "TERM": signal.SIGTERM, "STOP": signal.SIGSTOP, "CONT": signal.SIGCONT}
RECORD = re.compile(r"^(HSTREAM_[A-Z0-9_]+)(?:[ \t](.*))?$")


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
    for name in environment:
        if name not in SESSION_ENVIRONMENT:
            raise Refused(f"{path}: launch.environment sets {name}: a session may set only "
                          f"{', '.join(SESSION_ENVIRONMENT)}, and the rest of the environment is the recorder's")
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


def adopt_orphans():
    """Makes this process the one the kernel hands orphans to.

    A helper the application starts in a session or a group of its own is not in the application's process
    group. When its parent ends, such a process goes to the nearest ancestor that asked for orphans, as
    `common/ProcessGuard` does for the desktop's runner: here, the recorder. Returns whether the kernel agreed.
    """
    PR_SET_CHILD_SUBREAPER = 36
    try:
        return ctypes.CDLL(None, use_errno=True).prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0
    except (OSError, AttributeError):
        return False


def children():
    """The processes whose parent is this one, zombies included: {process: state}."""
    found = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            fields = Path("/proc", entry, "stat").read_text().rsplit(")", 1)[1].split()
        except (OSError, IndexError):
            continue
        if int(fields[1]) == os.getpid():
            found[int(entry)] = fields[0]
    return found


def end_orphans(known, grace):
    """Ends and reaps every process the kernel handed to this one since `known` was taken.

    Each is interrupted, and killed after `grace` seconds. What an orphan leaves behind when it ends comes here
    in turn, so this goes on until nothing is left. Returns how many processes it had to end.
    """
    asked = set()
    began = time.monotonic()
    while True:
        left = {process: state for process, state in children().items() if process not in known}
        waited = time.monotonic() - began
        if not left or waited > grace + 10.0:
            return len(asked)
        for process, state in left.items():
            try:
                if state == "Z":
                    os.waitpid(process, os.WNOHANG)
                elif process not in asked:
                    asked.add(process)
                    # One that was left stopped has to run to take the interrupt.
                    os.kill(process, signal.SIGCONT)
                    os.kill(process, signal.SIGINT)
                elif waited >= grace:
                    os.kill(process, signal.SIGKILL)
            except (ProcessLookupError, ChildProcessError):
                pass
        time.sleep(0.05)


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


def as_the_desktop_starts_it():
    """Runs in the application's process before the application: an interrupt and a quit are not ignored.

    A shell without job control starts a background command with both ignored, and what is ignored stays
    ignored across an exec. The desktop starts its runner with neither, so a recorder that was started that
    way does not hand the application another start than the desktop's.
    """
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    signal.signal(signal.SIGQUIT, signal.SIG_DFL)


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
    adopt_orphans()
    known = set(children())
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
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True,
                                   preexec_fn=as_the_desktop_starts_it)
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
            # What it started in a session or a group of its own is the recorder's child now.
            orphans = end_orphans(known | {process.pid}, min(grace, 5.0))
            finished = output.finish(10.0)
            output.note(f"ended status={status} stopped={int(killed)} orphans-ended={orphans} "
                        f"output-complete={int(finished)}")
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
    """Whether a recording's session ran to its end: every step done, and the application ended by itself.

    An application that a signal ended did not end by itself, unless the session sent that signal.
    """
    end = recording["end"]
    sent = {"signal SIG" + step["step"].split()[1] for step in recording["steps"] if step["step"].startswith("signal ")}
    return end != "stopped by the recorder" and not (end.startswith("signal ") and end not in sent) and not any(
        step["outcome"] in ("timed out", "not reached", "the application ended first",
                            "the application had closed its input", "the application had ended")
        for step in recording["steps"])


# --- The normal form ------------------------------------------------------------------------------------------------

RULE_KEYS = ("when", "sessions", "found_by_a_wait", "keep", "measured", "counted", "json", "graph",
             "lane", "from", "until", "past", "why")
LINE_KEYS = ("match", "as", "lane", "from", "until", "past", "why")
RECORDS = "records"
# A line that begins as a record does and is not one: a name in another case, punctuation glued to it, or
# blanks, a carriage return or an escape sequence before it. Such a line is no record the table can name.
RECORD_LIKE = re.compile(r"^(?:\s|\x1b\[[0-9;?]*[ -/]*[@-~])*((?i:HSTREAM_)[A-Za-z0-9_]*)")


class Table:
    """The table: which records and plain lines are kept, what is taken out of each, and which lane it is in."""

    def __init__(self, document, where="the table"):
        if not isinstance(document, dict):
            raise Refused(f"{where} is a mapping")
        only(document, ("records", "lines"), where)
        self.records = {}
        for name, entry in (document.get("records") or {}).items():
            if not RECORD.fullmatch(name):
                raise Refused(f"{where}: {name} is not a record's name")
            rules = entry if isinstance(entry, list) else [entry]
            self.records[name] = [self._rule(rule, f"{where}: {name}", name) for rule in rules]
            if any(not rule["conditional"] for rule in self.records[name][:-1]):
                raise Refused(f"{where}: {name}: only the last rule may go without a condition")
        self.lines = []
        for number, entry in enumerate(document.get("lines") or [], 1):
            self.lines.append(self._line(entry, f"{where}: line rule {number}"))

    @staticmethod
    def _bounds(rule, read, where):
        """A rule's lane, and the records of the others that a record of the lane stays between."""
        read["lane"] = rule.get("lane")
        bounds = [key for key in ("from", "until", "past") if key in rule]
        if read["lane"] is None:
            if bounds:
                raise Refused(f"{where}: `{bounds[0]}` is a lane's bound, and the rule names no lane")
            return
        if not isinstance(read["lane"], str) or not read["lane"]:
            raise Refused(f"{where}: a lane has a name")
        if ("until" in rule) == ("past" in rule):
            raise Refused(f"{where}: a lane says the record it comes before, `until`, or the one it may follow, `past`")
        for key in ("from", "until", "past"):
            if key in rule and not isinstance(rule[key], str):
                raise Refused(f"{where}: `{key}` is a pattern")
            read[key] = re.compile(rule[key]) if key in rule else None

    def _rule(self, rule, where, name):
        if not isinstance(rule, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(rule, RULE_KEYS, where)
        if not isinstance(rule.get("keep"), bool):
            raise Refused(f"{where}: a rule says `keep: true` or `keep: false`")
        read = {"keep": rule["keep"], "name": name, "as": None}
        if "when" in rule:
            read["when"] = re.compile(rule["when"])
        read["sessions"] = rule.get("sessions")
        if read["sessions"] is not None and (not isinstance(read["sessions"], list) or not read["sessions"]
                                             or not all(isinstance(session, str) for session in read["sessions"])):
            raise Refused(f"{where}: sessions is a list of session names")
        if not isinstance(rule.get("found_by_a_wait", True), bool) or rule.get("found_by_a_wait") is False:
            raise Refused(f"{where}: found_by_a_wait is true or absent")
        read["found_by_a_wait"] = bool(rule.get("found_by_a_wait"))
        read["conditional"] = "when" in rule or read["sessions"] is not None or read["found_by_a_wait"]
        for kind in ("measured", "counted"):
            fields = rule.get(kind, [])
            if not isinstance(fields, list) or not all(isinstance(field, str) for field in fields):
                raise Refused(f"{where}: {kind} is a list of field names")
            read[kind] = fields
        read["json"] = bool(rule.get("json"))
        read["graph"] = bool(rule.get("graph"))
        if read["graph"] and not read["json"]:
            raise Refused(f"{where}: a graph is a JSON record")
        if read["json"] and (read["measured"] or read["counted"]):
            raise Refused(f"{where}: a JSON record is compared by value, with nothing taken out")
        self._bounds(rule, read, where)
        needs_reason = (not rule["keep"] or read["measured"] or read["counted"] or read["lane"] is not None
                        or read["graph"] or read["sessions"] is not None or read["found_by_a_wait"])
        if needs_reason and not rule.get("why"):
            raise Refused(f"{where}: a rule that drops, takes a field out, names a lane or holds for some "
                          "sessions only says why")
        if not rule["keep"] and (read["measured"] or read["counted"] or read["json"] or read["lane"] is not None):
            raise Refused(f"{where}: a dropped record has nothing else to say")
        read["id"] = (name + (f" when {rule['when']}" if "when" in rule else "")
                      + (f" in {' '.join(read['sessions'])}" if read["sessions"] is not None else "")
                      + (" found by a wait" if read["found_by_a_wait"] else ""))
        return read

    def _line(self, entry, where):
        if not isinstance(entry, dict):
            raise Refused(f"{where}: a rule is a mapping")
        only(entry, LINE_KEYS, where)
        if not isinstance(entry.get("match"), str) or not entry.get("why"):
            raise Refused(f"{where}: a line rule has a pattern, `match`, and says why the line is kept")
        read = {"match": re.compile(entry["match"]), "as": entry.get("as"), "measured": [], "counted": [],
                "keep": True, "json": False, "graph": False, "id": "line " + entry["match"]}
        self._bounds(entry, read, where)
        return read

    def with_lines(self, entries, where):
        """This table with a session's own line rules ahead of its own."""
        copy = Table.__new__(Table)
        copy.records = self.records
        copy.lines = [self._line(entry, f"{where}: line rule {number}")
                      for number, entry in enumerate(entries, 1)] + self.lines
        return copy

    def lanes(self):
        """The rules that name a lane, in the table's order."""
        rules = [rule for rules in self.records.values() for rule in rules] + self.lines
        return [rule for rule in rules if rule["lane"] is not None]


def load_table(path=TABLE):
    return Table(yaml.safe_load(Path(path).read_text()), str(path))


def without_values(text, fields):
    """`text` with the value of each named `field=value` replaced by `*`. The field stays."""
    for field in fields:
        text = re.sub(rf"(?<![^ \t]){re.escape(field)}=[^ \t]*", f"{field}=*", text)
    return text


def without_counts(text, fields):
    """`text` with each named count that is above nothing replaced by `*`. A count of nothing stays as it is."""

    def counted(match):
        try:
            done = float(match.group(2)) > 0
        except ValueError:
            done = False
        return match.group(1) + ("*" if done else match.group(2))

    for field in fields:
        text = re.sub(rf"((?<![^ \t]){re.escape(field)}=)([^ \t]*)", counted, text)
    return text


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


def in_order(entries, lanes):
    """The kept entries in the order they are compared in.

    An entry is (rule, lane, texts, line). One without a lane stays where it came. One with a lane may come
    anywhere inside its bounds: after the last record that matches the rule's `from`, where the rule has one,
    and before the next one that matches its `until`, or before or right after the next one that matches its
    `past`. It is put at that end of its bounds, behind the other lanes' entries by the lane's name, and with
    its own lane's in the order they came. One that comes outside its bounds stays where it came, as does
    one whose bounds never end.
    """
    placed = []
    windows = {rule["id"]: {"open": rule["from"] is None, "held": []} for rule in lanes}
    arrived = 0
    for entry in entries:
        rule = entry[0]
        if rule is not None and rule["lane"] is not None:
            window = windows[rule["id"]]
            if window["open"]:
                arrived += 1
                window["held"].append((entry[1], arrived, len(placed), entry))
            else:
                placed.append(entry)
            continue
        text = entry[2][0]
        behind = []
        for lane in lanes:
            window = windows[lane["id"]]
            if (lane["until"] or lane["past"]).search(text):
                held = [item[3] for item in sorted(window["held"], key=lambda item: item[:2])]
                (placed if lane["until"] else behind).extend(held)
                window["held"] = []
                window["open"] = lane["from"] is None
            if lane["from"] is not None and lane["from"].search(text):
                window["open"] = True
        placed.append(entry)
        placed.extend(behind)
    # What is still held has bounds that did not end: it goes back where it came.
    left = sorted((item for window in windows.values() for item in window["held"]), key=lambda item: (item[2], item[1]))
    for _, _, position, entry in reversed(left):
        placed.insert(position, entry)
    return placed


def normal_form(recording, output, table):
    """The normal form of a recording: its recording.json as a dictionary and its output as text."""
    session = recording["session"]["name"]
    table = table.with_lines(recording.get("lines") or [], f"session {session}")
    form = NormalForm()
    form.add("session", f"{session} {recording['session']['sha256']}")
    waited = set()
    for number, step in enumerate(recording["steps"], 1):
        form.add("steps", f"{number} {step['step']}: {step['outcome']}", step.get("line"))
        if step.get("line"):
            waited.add(step["line"])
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

    entries = []

    def keep(rule, text, number, fields):
        form.used.add(rule["id"])
        for kind in ("measured", "counted"):
            for field in rule[kind]:
                form.used.add(f"{rule['id']} {kind} {field}")
        if rule["json"]:
            head, _, body = text.partition(" ")
            try:
                value = json.loads(body)
            except ValueError:
                texts = [head + " (not JSON) " + body]
            else:
                if rule["graph"] and isinstance(value, dict) and isinstance(value.get("nodes"), list):
                    texts = graph_lines(head, value)
                else:
                    texts = [head + " " + json.dumps(value, sort_keys=True, separators=(",", ":"))]
        else:
            texts = [without_counts(without_values(text, rule["measured"]), rule["counted"])]
        lane = rule["lane"]
        if lane is not None:
            lane = re.sub(r"\{(\w[\w-]*)\}", lambda match: fields.get(match.group(1), "?"), lane)
        entries.append((rule, lane, [named(placed(text)) for text in texts], number))

    def unclassified(name, line, number):
        if name not in form.unclassified:
            form.unclassified.append(name)
        entries.append((None, None, [named(placed(line))], number))

    def applies(rule, line, number):
        return (("when" not in rule or rule["when"].search(line))
                and (rule["sessions"] is None or session in rule["sessions"])
                and (not rule["found_by_a_wait"] or number in waited))

    # A carriage return begins a line as a line end does: what follows it on a terminal is at the line's start.
    lines = [(number, part) for number, line in enumerate(output.split("\n"), 1) for part in line.split("\r")]
    for number, line in lines:
        match = RECORD.match(line)
        if match:
            name = match.group(1)
            fields = dict(re.findall(r"(?<![^ \t])([A-Za-z_][\w-]*)=([^ \t]*)", match.group(2) or ""))
            rule = next((rule for rule in table.records.get(name, []) if applies(rule, line, number)), None)
            if rule is None:
                unclassified(name, line, number)
            elif rule["keep"]:
                keep(rule, line, number, fields)
            else:
                form.used.add(rule["id"])
            continue
        like = RECORD_LIKE.match(line)
        if like:
            unclassified(like.group(1), line, number)
            continue
        for rule in table.lines:
            found = rule["match"].search(line)
            if found:
                text = found.expand(rule["as"]) if rule["as"] is not None else line
                keep(rule, text, number, found.groupdict())
                break
    for _, _, texts, number in in_order(entries, table.lanes()):
        for text in texts:
            form.add(RECORDS, text, number)
    # What a run did to the game and what it wrote are names, as they are: a name made from a hash of what the
    # application resolved is a result of the run.
    for line in recording.get("game", []):
        form.add("game", line)
    for name in recording.get("output", []):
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
    was cut short, the steps say where, the records show their first difference, and the other sections,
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
        told = [lines for section, lines in blocks if section in ("steps", "end", RECORDS)]
        others = [section for section, _ in blocks if section not in ("steps", "end", RECORDS)]
        if others:
            told.append([f"and from there on: {', '.join(others)}"])
        return [line for lines in told for line in lines]
    return [line for _, lines in blocks for line in lines]


def stopped_at(recording):
    """How a recording that did not run to its session's end ended, in a line: its end and the step it stopped at."""
    failed = next((f"step {number} {step['step']}: {step['outcome']}" for number, step in enumerate(recording["steps"], 1)
                   if step["outcome"] not in ("matched", "sent", "done", "ended")), None)
    return recording["end"] + (f"; {failed}" if failed else "")


def worse(status, other):
    """The exit status that says more: unreadable or unclassified, then set aside, then different, then equal."""
    order = (0, 1, 3, 2)
    return max(status, other, key=order.index)


def compare(directories, table, write=print):
    """Compares the recordings under the directories, session by session. Returns the exit status.

    A recording that did not run to its session's end is not a recording to compare: it is named, with how it
    ended and where it parted from one that ran to its end, and set aside, and the status is 3. A head's that
    ended as no base's did says so. The others are compared with their session's first.
    """
    labels = ["base", "head"] if len(directories) == 2 else ["first"]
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
            status = worse(status, 2)
            write(f"session {name}: the table does not classify {', '.join(unclassified)}")
        whole = [member for member in members if complete(member[2])]
        aside = [member for member in members if not complete(member[2])]

        def counted(group):
            return ", ".join(f"{sum(1 for member in group if member[0] == label)} {label}"
                             for label in labels if any(member[0] == label for member in members))

        if aside:
            status = worse(status, 3)
            sides = ", ".join(f"{sum(1 for member in aside if member[0] == label)} of "
                              f"{sum(1 for member in members if member[0] == label)} {label}"
                              for label in labels if any(member[0] == label for member in members))
            write(f"session {name}: set aside, did not run to the session's end: {sides}")
            seen = set()
            base_ways = {stopped_at(member[2]) for member in aside if member[0] == "base"}
            for label, path, recording, form in aside:
                way = stopped_at(recording)
                if label == "head" and way not in base_ways:
                    # A head that stops where its base never did has a way of failing of its own.
                    way += "; no base recording ended this way"
                if form.identity() in seen:
                    write(f"  {path}: {way}; as the one before")
                    continue
                seen.add(form.identity())
                write(f"  {path}: {way}")
                if whole:
                    names = (whole[0][0], label if label != whole[0][0] else "other")
                    for line in differences(whole[0][3], form, names):
                        write("    " + line)
        missing = [label for label in labels if not any(member[0] == label for member in whole)]
        if missing:
            for label in missing:
                if any(member[0] == label for member in members):
                    # Its recordings were set aside above, and that is the status.
                    write(f"session {name}: no {label} recording ran to the session's end")
                else:
                    status = worse(status, 1)
                    write(f"session {name}: recorded on one side only ({counted(members)})")
            continue
        reference = whole[0]
        unequal = [member for member in whole[1:] if member[3].identity() != reference[3].identity()]
        if not unequal:
            write(f"session {name}: {len(whole)} recordings equal ({counted(whole)})")
            continue
        status = worse(status, 1)
        write(f"session {name}: {len(unequal)} of {len(whole)} recordings differ from {reference[1]} ({counted(whole)})")
        seen = set()
        for label, path, _, form in unequal:
            if form.identity() in seen:
                write(f"  {path}: as the one before")
                continue
            seen.add(form.identity())
            write(f"  {path}:")
            for line in differences(reference[3], form, (reference[0], label if label != reference[0] else "other")):
                write("    " + line)
    return status


# --- A recording for the repository ---------------------------------------------------------------------------------

# What stands in a kept recording for a value that names one machine.
NO_DEVICE = "0123456789abcdef0123456789abcdef"
NO_GPU = "GPU-01234567-89ab-cdef-0123-456789abcdef"
NO_HARDWARE_ADDRESS = "02:00:00:00:00:00"
NO_NETWORK_ADDRESS = "192.0.2.1"
KEPT_FORM = "normal.txt"


UUID = r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"


def identifying(text, names=(), given=()):
    """What in a text names a machine or a person, as lines for a reader; empty when nothing does.

    A recording that is kept in the repository is public. This is the list it is held to: an identifier of 32
    hexadecimal digits, which is how a GPU, a machine and a disk are named; an identifier in a UUID's dashed
    form, a GPU's with its prefix, unless it is one of `given`, which a session gives its application itself; a
    hardware address; a network address that is not the host's own loopback or the unspecified one; a home
    directory; and each of `names`, an account's or a host's, where it stands as a word.
    """
    found = set()
    for value in re.findall(r"(?<![0-9a-fA-F])[0-9a-fA-F]{32}(?![0-9a-fA-F])", text):
        if value != NO_DEVICE:
            found.add(f"a device's identifier, {value}")
    for value in re.findall(rf"(?<![0-9A-Za-z-])(?:GPU-)?{UUID}(?![0-9A-Za-z-])", text):
        if value != NO_GPU and value not in given:
            found.add(f"{'a GPU' if value.startswith('GPU-') else 'a machine'}'s identifier, {value}")
    for value in re.findall(r"(?<![0-9A-Fa-f:])(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:])", text):
        if value != NO_HARDWARE_ADDRESS:
            found.add(f"a hardware address, {value}")
    for value in re.findall(r"(?<![0-9.])(?:\d{1,3}\.){3}\d{1,3}(?![0-9.])", text):
        if value not in ("0.0.0.0", NO_NETWORK_ADDRESS) and not value.startswith("127."):
            found.add(f"a network address, {value}")
    for value in re.findall(r"/home/[A-Za-z0-9_.-]+", text):
        if value != "/home/user":
            found.add(f"a home directory, {value}")
    for name in names:
        if name and re.search(rf"(?<![A-Za-z0-9-]){re.escape(name)}(?![A-Za-z0-9-])", text):
            found.add(f"the name {name}")
    return sorted(found)


def neutralizer(recording):
    """What takes the names of a recording's machine and person out of a text: a function of the text.

    The directories the recorder made and the build's own are replaced by short names, the same wherever they
    stand, so that the directories a recording names are still the ones its output names. The account's home
    and name, the host's name and the identifiers of `identifying` are replaced by values that name nobody.
    """
    environment = recording.get("environment", {})
    roots = recording.get("roots", {})
    paths = {}
    built = re.match(r"(.*/[0-9a-f]{32})/(?:execroot|external)/", recording["cli"]["path"])
    paths[built.group(1) if built else str(Path(recording["cli"]["path"]).parent)] = "/build"
    if roots.get("work"):
        paths[roots["work"]] = "/work"
    for name, where in roots.items():
        if name not in ("work", "home") and where and not where.startswith(roots.get("work", "\0") + "/"):
            paths[where] = "/" + name
    for name in ("HSTREAM_USER_CONFIG_SNAPSHOT", "ALSA_CONFIG_PATH"):
        if environment.get(name):
            paths.setdefault(str(Path(environment[name]).parent), "/scripts" + ("/sessions" if name == "ALSA_CONFIG_PATH" else ""))
    home = environment.get("HOME") or roots.get("home")
    if home:
        paths[home] = "/home/user"
    words = {name: "user" for name in (environment.get("USER"), environment.get("LOGNAME")) if name and name != "user"}
    if recording.get("host") and recording["host"] != "host":
        words[recording["host"]] = "host"

    def neutral(text):
        # The longest directory first, so that a directory inside another is replaced whole.
        for where in sorted(paths, key=len, reverse=True):
            text = text.replace(where, paths[where])
        for name, instead in words.items():
            text = re.sub(rf"(?<![A-Za-z0-9-]){re.escape(name)}(?![A-Za-z0-9-])", instead, text)
        text = re.sub(r"\bgpu_uuid=[0-9a-fA-F]+", "gpu_uuid=" + NO_DEVICE, text)
        text = re.sub("GPU-" + UUID, NO_GPU, text)
        text = re.sub(r"(?<![0-9A-Fa-f:])(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:])", NO_HARDWARE_ADDRESS, text)
        return text

    return neutral


def for_the_repository(recording, output):
    """A recording with what names its machine and its person replaced: (recording, output as text)."""
    neutral = neutralizer(recording)
    return json.loads(neutral(json.dumps(recording))), neutral(output)


def named_here():
    """The account and the host this runs as and on, where they are names of their own and not a role's."""
    found = []
    try:
        found.append(pwd.getpwuid(os.getuid()).pw_name)
    except KeyError:
        pass
    found.append(socket.gethostname().split(".")[0])
    return [name for name in found if name and name not in ("user", "host", "localhost", "root", "nobody", "ubuntu", "build")]


def keep_recording(source, destination, table):
    """Keeps a recording for the repository: its two files rewritten, and its normal form beside them.

    A recording is kept only if nothing of `identifying` is left in it, and only if what is compared of it is
    what was compared of the original, with the same values replaced.
    """
    source, destination = Path(source), Path(destination)
    if destination.exists():
        raise Refused(f"{destination} exists")
    recording, output = read_recording(source)
    kept, text = for_the_repository(recording, output)
    names = {name for name in (recording.get("host"), recording.get("environment", {}).get("USER"),
                               recording.get("environment", {}).get("LOGNAME")) if name not in (None, "user", "host")}
    names |= set(named_here())
    # An identifier the session itself gives its application, as the browser's run, names no machine.
    given = set(re.findall(UUID, " ".join(recording.get("arguments", []))))
    found = identifying(text, names, given) + identifying(json.dumps(kept), names, given)
    if found:
        raise Refused(f"{source} still names a machine or a person after the rewriting: {'; '.join(sorted(set(found)))}. "
                      "Add what it is to the tool's list before the recording is kept")
    form = normal_form(kept, text, table)
    if form.unclassified:
        raise Refused(f"{source}: the table does not classify {', '.join(form.unclassified)}")
    if form.text() != neutralizer(recording)(normal_form(recording, output, table).text()):
        raise Refused(f"{source}: the rewriting changes what is compared of the recording")
    destination.mkdir(parents=True)
    (destination / OUTPUT).write_text(text)
    (destination / RECORDING).write_text(json.dumps(kept, indent=2) + "\n")
    (destination / KEPT_FORM).write_text(form.text())
    return form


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
    keep = commands.add_parser("keep", help="keep a recording for the repository, without what names the machine")
    keep.add_argument("recording", type=Path)
    keep.add_argument("destination", type=Path)
    keep.add_argument("--table", type=Path, default=TABLE)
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
        if args.command == "keep":
            form = keep_recording(args.recording, args.destination, table)
            print(f"{args.destination}: {len(form.sections.get(RECORDS, []))} records kept")
            return 0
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
