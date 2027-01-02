"""Opt-in real-camera AMD Stop/abort and queued-seek qualification.

Requires HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a
saved, unrotated calibrated game with at least two seconds remaining, plus
ffprobe/ffmpeg, and PyYAML for the cases that read the saved game's camera
lists. The standard CLI gives a game saved with a post-stitch rotation to the
shared graph by itself, so on such a game its cases take `--shared-graph`: the
streaming runner's cases with the standard CLI's own structural file, and
nothing asked for in the environment. The rink-map case also needs the game to
have a reviewed rink map saved for that calibration. Video readback here is
solely an offline output verifier.
"""

from decimal import Decimal
from fractions import Fraction
import base64
import contextlib
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import pty
import queue
import re
import select
import shutil
import signal
import sqlite3
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import types
import urllib.error
import urllib.request


# The watch of a test process's launches (launched_apart), a program of its own. It reads, a line a launch, the
# launch's process group and the time the kernel says the group's first process started at, and a line with a
# dash in the time's place once the test has waited for that launch, which it then forgets, until the test's end
# closes its input. Then it kills each group it still knows. A test that ends in order has waited for every
# launch, and its watch kills nothing. It reads no list of processes: a number is signalled only as the group of
# a launch it was told and the test never waited for, and only while the process of that number is there with
# the start it was told. Where the process of that number has another start by then, it is another process;
# where no process has the number, nothing says whose group it is: the watch signals nothing whose start it
# cannot compare, so what a launch whose first process is gone left in its group stays.
WATCH = r"""
import os, signal, sys
launches = {}
for line in sys.stdin:
    words = line.split()
    if len(words) == 2 and words[0].isdigit() and words[1] == "-":
        launches.pop(int(words[0]), None)
    elif len(words) == 2 and words[0].isdigit() and words[1].isdigit():
        launches[int(words[0])] = words[1]
own = os.getpgrp()
for group, started in launches.items():
    if group <= 1 or group == own:
        continue
    try:
        with open("/proc/%d/stat" % group) as stat:
            same = stat.read().rsplit(")", 1)[1].split()[19] == started
    except (OSError, IndexError):
        same = False
    if not same:
        continue
    try:
        os.killpg(group, signal.SIGKILL)
    except OSError:
        pass
"""


def started_at(process):
    """The time the kernel says a process started at, as its `stat` writes it: with its number, which process."""
    with open("/proc/%d/stat" % process) as stat:
        # The fields behind the command's name, which can hold blanks; the twentieth of them is the start.
        return stat.read().rsplit(")", 1)[1].split()[19]


class Apart(subprocess.Popen):
    """A launch that its test's watch was told (launched_apart): once the test has waited for it, the watch is
    told to forget it, since its number is then the kernel's to give to another process."""

    forget = None

    def poll(self):
        return self._waited_for(super().poll())

    def wait(self, timeout=None):
        return self._waited_for(super().wait(timeout=timeout))

    def _waited_for(self, code):
        if code is not None and self.forget is not None:
            forget, self.forget = self.forget, None
            forget(self.pid)
        return code


def launched_apart(args, **words):
    """A case's launch in a session of its own, which ends with the test that made it: `subprocess.Popen` with
    `start_new_session`, and the launch told to the test process's watch.

    A case reads what a launch left behind by the launch's session, and nothing that ends a test reaches another
    session: a test that was killed (its rule's timeout, a job that is cut) left its launch playing, an archive
    with no bound but a clip a day long, or an application that waits paused with its input closed. The watch
    is one process for a test process, in a session of its own, with a pipe from the test: when the test's
    process ends, in order or killed, alone or with its process group as a build tool kills a test at its
    rule's time, the pipe closes and the watch kills the group of each launch the test has not waited for
    whose first process is still there, a stopped one too. Two ends it does not see: a test that is stopped
    has not ended, and a kill that reaches the watch's own session ends the watch with what it knew. Nothing
    here depends on which thread makes a launch or on what else the test's threads do meanwhile: no code of
    the test's runs between a launch's fork and its program. What a launch started in a group of its own ends
    by the program's own handling of its parent's end, as hstream-finalize's program does. The launch is a
    `subprocess.Popen` (Apart) in everything a case does with it.
    """
    state = sys.modules.get("amd_launch_watch")
    if state is None:
        # One for the process, under whatever names this file is loaded in it.
        state = types.ModuleType("amd_launch_watch")
        state.lock, state.watch = threading.Lock(), None
        state = sys.modules.setdefault("amd_launch_watch", state)
    with state.lock:
        if state.watch is None or state.watch.poll() is not None:
            state.watch = subprocess.Popen([sys.executable, "-I", "-c", WATCH], stdin=subprocess.PIPE,
                                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                           start_new_session=True)
        process = Apart(args, start_new_session=True, **words)
        try:
            # The launch is this process's child, which nobody has waited for yet: the number is its own.
            os.write(state.watch.stdin.fileno(), ("%d %s\n" % (process.pid, started_at(process.pid))).encode())
        except OSError as error:
            process.kill()
            process.wait()
            raise AssertionError(("a launch could not be told to its test's watch", str(error)))

    def forget(group):
        with state.lock:
            try:
                os.write(state.watch.stdin.fileno(), ("%d -\n" % group).encode())
            except OSError:
                # The watch is gone, and with it what it knew.
                pass

    process.forget = forget
    return process


def left_by_a_killed_test(cases, call, patience=60, stopped=False, group=False):
    """For a twin's row: what is left of a launch whose test was killed, five seconds later: nothing.

    A test of its own, a process that loads the cases' file `cases` and plays one launch by `call`, Python
    source that is given the launch's arguments as `args`, an environment as `env` and an empty directory as
    `scratch`; the program of `args` says its session and then waits a minute, or with `stopped` stops itself
    for a minute. `call` may put a program between the test and that one, as a finalizer is. The test is
    killed once the program is up: its process alone, or with `group` the process group it was started as the
    first process of, which is how a build tool ends a test at its rule's time. Returns the numbers of the
    processes of the launch's session that still run then. It signals nothing but the test it started and,
    with `group`, what that test kept in its own group: a program that is left ends when its minute is over.

    Where the row's own test did not come as far as its kill (it ended by itself, its program did not come up
    within `patience` seconds or did not stop itself) the row was not played, and what is returned says so in
    two entries of words: neither nothing nor one process, so a row fails for it whichever of the two it
    expects, as an expectation with its reason and not as an error of the twin's own.
    """
    # A program that is left may still write there when the directory is removed.
    with tempfile.TemporaryDirectory(prefix="killed-test-", ignore_cleanup_errors=True) as kept:
        said, scratch = Path(kept) / "session", Path(kept) / "scratch"
        scratch.mkdir()
        program = [
            "import os, signal, sys, time",
            "open(sys.argv[1] + '.part', 'w').write(str(os.getsid(0)))",
            "os.rename(sys.argv[1] + '.part', sys.argv[1])"]
        if stopped:
            # It stops itself, and a child of its own continues it when the minute is over, if it is still
            # that child's parent: a stopped process waits for nothing else.
            program += [
                "me = os.getpid()",
                "if os.fork() == 0:",
                "    time.sleep(60)",
                "    if os.getppid() == me:",
                "        os.kill(me, signal.SIGCONT)",
                "    os._exit(0)",
                "os.kill(me, signal.SIGSTOP)"]
        else:
            program += ["time.sleep(60)"]
        source = "\n".join([
            "import importlib.util, os, sys",
            "sys.path.insert(0, os.path.dirname(sys.argv[1]))",
            "spec = importlib.util.spec_from_file_location('cases', sys.argv[1])",
            "cases = importlib.util.module_from_spec(spec)",
            "spec.loader.exec_module(cases)",
            "args = [sys.executable, '-c', %r, sys.argv[2]]" % "\n".join(program),
            "env = dict(os.environ)",
            "scratch = sys.argv[3]",
            call,
        ])
        test = subprocess.Popen([sys.executable, "-c", source, str(cases), str(said), str(scratch)],
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"),
                                **(dict(process_group=0) if group else {}))

        def running(state=None):
            found = []
            for entry in Path("/proc").iterdir():
                if not entry.name.isdigit():
                    continue
                try:
                    # The fields behind the command's name, which can hold blanks: the state, then the parent,
                    # the group and the session.
                    fields = (entry / "stat").read_text().rsplit(")", 1)[1].split()
                except (OSError, IndexError):
                    continue
                if fields[0] != "Z" and int(fields[3]) == session and state in (None, fields[0]):
                    found.append(int(entry.name))
            return sorted(found)

        unplayed, session = None, None
        try:
            until = time.monotonic() + patience
            while unplayed is None and not said.exists():
                if test.poll() is not None:
                    unplayed = "the test that plays the launch ended by itself, with status %d" % test.returncode
                elif time.monotonic() >= until:
                    unplayed = "the launch's program did not come up in %d s" % patience
                else:
                    time.sleep(0.02)
            if unplayed is None:
                session = int(said.read_text())
            while stopped and unplayed is None and not running("T"):
                if time.monotonic() >= until:
                    unplayed = "the launch's program did not stop itself in %d s" % patience
                else:
                    time.sleep(0.02)
        finally:
            if group and test.returncode is None:
                # The test is this process's child and was not waited for: the number is its own, and the
                # group of that number is the one it was started as the first process of.
                os.killpg(test.pid, signal.SIGKILL)
            else:
                test.kill()
            test.wait()
        if unplayed is not None:
            return ["the row's own test was not played", unplayed]
        until = time.monotonic() + 5
        while running() and time.monotonic() < until:
            time.sleep(0.05)
        return running()


@contextlib.contextmanager
def late_operator(owner, late=0.0):
    """For a twin's row: the launches that cases make through `owner.play`, with an operator of the row's own
    before them, which sends the first command of each launch `late` seconds after the line that asked for it
    was read, and keeps each launch's account.

    `owner` is the module whose `play` the cases call by that name (AmdSeekCases.py for its own cases,
    AmdPauseCommandCases.py for the cases that play through it). Yields a list that gains, a launch, the
    launch's account as `run` and the place among its steps of the first that sends a command as `command`
    (nothing where no step does): `run.taken[command]` then says how many of the launch's lines were read
    when that command was sent. Nothing of a cases' file changes: the name is given back when the row is
    through. A command that comes later than a stand-in's run lasts finds the run where the line that asked
    for it left it only where the stand-in stands behind that line until the command is in, which is what a
    launch that is read in step is for.
    """
    real, launches = owner.play, []

    def play(args, env, steps=(), *rest, **more):
        steps = list(steps)
        command = next((place for place, (_, act) in enumerate(steps) if act is not None), None)
        if command is not None and late:
            when, act = steps[command]

            def later(process, found):
                time.sleep(late)
                return act(process, found) if callable(act) else act

            steps[command] = (when, later)
        run = real(args, env, steps, *rest, **more)
        launches.append(types.SimpleNamespace(run=run, command=command))
        return run

    owner.play = play
    try:
        yield launches
    finally:
        owner.play = real


# A playback record's fields, in the order both AMD runners print them.
PROGRESS_FIELDS = ["processed_ns", "total_ns", "remaining_ns", "eta_ns", "speed_x", "fps", "fps_avg", "fraction",
                   "stage", "instance", "instances", "generation"]


def clean_environment():
    """The caller's environment without what would make a run a desktop's or a managed job's."""
    env = os.environ.copy()
    for name in ["HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID",
                 "HSTREAM_UI_PREVIEW_RINK_MAP", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
                 "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION"]:
        env.pop(name, None)
    return env


def verify_clip(path, frames, audio=True, remuxed=False):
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
        # The published MP4 uses the FFmpeg remuxer's 1000 Hz movie clock for its edit list.
        # The encoder's own MP4 retains its sample-accurate audio length.
        tick = .001 if remuxed else 1 / int(audio["sample_rate"])
        assert abs(float(video["duration"]) - float(audio["duration"])) < tick + 0.000001, streams
    else:
        assert [stream["codec_type"] for stream in streams] == ["video"] and float(video["start_time"]) == 0, streams
    subprocess.run(
        ["ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-f", "null", "-"],
        stdout=subprocess.DEVNULL, check=True, timeout=30,
    )
    return video


# The players' drawing case reads squares of 8 pixels. A pixel is changed when it differs by more than 48 levels
# in the luma or in a chroma plane, which two encodings of one picture do not. A square is drawn on when more
# than this share of its pixels is changed, where 255 is all 64 of them: four or more.
PLAYER_DRAWING_TILE, PLAYER_DRAWING_OVER, PLAYER_DRAWING_LEVEL = 8, 48, 15


# What the terminal progress screen must have drawn of a run: rows of its table, and elements of its graph.
PROGRESS_SCREEN_SHOWS = ("Output FPS", "Dataset length", "Processed", "Remaining", "Speed", "Stitching")
# The graph panel, which only the runner that has a graph to show draws.
PROGRESS_SCREEN_GRAPH = ("hmstitcher0", "dsplaytracker0", "playcropper0")


class PictureMismatch(AssertionError):
    """Why an archive is not a copy of another: its reason is one of the four checks of `same_picture`."""

    def __init__(self, reason, detail):
        super().__init__((reason, detail))
        self.reason = reason
        self.detail = detail


def presentation_times(path):
    """The presentation time of each video frame, as an exact fraction of a second.

    The times are in the order ffprobe returns the decoded frames, which is the order the pictures are shown
    in, and are not sorted: a picture that carries another picture's time is then seen to.
    """
    probe = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=time_base:frame=pts",
         "-of", "json", str(path)], text=True, timeout=60))
    tick = Fraction(probe["streams"][0]["time_base"])
    return [int(frame["pts"]) * tick for frame in probe["frames"]]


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
    late = [i for i in range(frames) if abs(shown[i] - expected[i]) > Fraction(1, 2000)]
    if late:
        raise PictureMismatch("presentation time", (str(copy), late, [float(moment) for moment in shown],
                                                    [float(moment) for moment in expected]))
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
    """The slower frame rate of the two cameras the saved game names: the clock its stereo pairs run on."""
    import yaml  # Only the hardware suite reads a saved game.
    root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    videos = yaml.safe_load((root / "_hockeymon" / "config.yaml").read_text())["game"]["videos"]
    cameras = []
    for side in ("left", "right"):
        rates = set()
        for chapter in videos[side]:
            # A chapter is named from the game's directory, or by its whole path.
            rate = subprocess.check_output(
                ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=r_frame_rate",
                 "-of", "csv=p=0", str(root / chapter)], text=True, timeout=30).strip().split(",")[0]
            numerator, denominator = rate.split("/")
            rates.add(Fraction(int(numerator), int(denominator)))
        assert len(rates) == 1, (side, "the camera's chapters have more than one frame rate", sorted(rates))
        cameras.append(rates.pop())
    return min(cameras)


def run_until(args, enough, env=None):
    """Start a run and ask it to end once `enough(line)` holds for a line it printed.

    Returns its exit code, the lines it printed, and whether that line came. The line counts only if it is
    whole, was read within 150 s of the start, and came before the run was asked to end; at 150 s the run is
    asked to end without it. From that request it has 120 s, which covers the two phases in which it retires
    its descendants and then the release of its claim. The pipe is read here, without a thread, and is never
    waited on for longer than a fifth of a second, so a descendant that keeps it open cannot hold this past the
    run's own end. However this returns, the pipe has been closed, and a run still alive then has been killed
    and waited for.
    """
    process = subprocess.Popen(
        args, env=clean_environment() if env is None else env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT)
    try:
        descriptor = process.stdout.fileno()
        os.set_blocking(descriptor, False)
        pending, log, reached = b"", [], False
        began, asked, ended, closed = time.monotonic(), None, None, False
        deadline = began + 150

        def take(line, whole=True):
            nonlocal reached
            log.append(line)
            if whole and asked is None and not reached and time.monotonic() <= deadline:
                reached = bool(enough(line))

        while True:
            now = time.monotonic()
            if asked is None and (reached or now > deadline):
                process.terminate()
                asked = now
            if asked is not None and now - asked > 120:
                break
            if ended is None and process.poll() is not None:
                ended = now
            if ended is not None and now - ended > 2:
                break
            chunk = None
            # Before the request to end, the wait stops at the deadline.
            wait = 0 if ended is not None else 0.2 if asked is not None else max(0, min(0.2, deadline - now))
            if not closed and select.select([descriptor], [], [], wait)[0]:
                chunk = os.read(descriptor, 65536)
                closed = not chunk
            if chunk:
                *complete, pending = (pending + chunk).split(b"\n")
                for line in complete:
                    take(line.decode(errors="replace") + "\n")
            elif closed and pending:
                # The pipe is at its end, so a last line without a newline is whole.
                take(pending.decode(errors="replace"))
                pending = b""
            elif ended is not None:
                break
            elif closed:
                # Every writer has closed the pipe and the run is still alive: its deadlines still hold.
                time.sleep(0.2)
        if pending:
            # The pipe is still open somewhere: this text could have grown, so it is kept and not judged.
            take(pending.decode(errors="replace"), whole=False)
    finally:
        try:
            if process.poll() is None:
                process.kill()
            code = process.wait(timeout=30)
        finally:
            process.stdout.close()
    return code, log, reached


def video_stream(path):
    probe = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_streams", "-of", "json", str(path)],
        text=True, timeout=20)
    return json.loads(probe)["streams"][0]


def tile_differences(first, second, tile=48):
    """How far two archives of one size differ, square by square.

    For each square of `tile` pixels and each frame: the mean absolute difference of its luma between the two,
    in 8-bit levels. Returns the number of columns, the number of rows, and two lists of one value for each
    square, row by row: the least of those differences over the frames, and the greatest. A square that differs
    on every frame has a high least value; a square that never differs has a low greatest one. Frames are
    paired by their place.
    """
    video = video_stream(first)
    frames = int(video["nb_frames"])
    columns, rows = int(video["width"]) // tile, int(video["height"]) // tile
    place = "format=gray,settb=1/25,setpts=N"
    levels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(first), "-i", str(second), "-lavfi",
         "[0:v]%s[first];[1:v]%s[second];[first][second]blend=all_mode=difference:shortest=1,"
         "crop=%d:%d:0:0,scale=%d:%d:flags=area" % (place, place, columns * tile, rows * tile, columns, rows),
         "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-"],
        stdout=subprocess.PIPE, check=True, timeout=120).stdout
    assert frames > 0 and frames == int(video_stream(second)["nb_frames"]) and len(levels) == frames * columns * rows, (
        str(first), str(second), frames, len(levels))
    squares = columns * rows
    by_square = [[levels[frame * squares + square] for frame in range(frames)] for square in range(squares)]
    return columns, rows, [min(values) for values in by_square], [max(values) for values in by_square]


def tile_levels(first, second, tile, over=None):
    """How far two archives of one size differ, frame by frame and square by square.

    The two are compared in three planes: the luma, and each chroma plane at the luma's size. Without `over`,
    a square's value is the greatest of its three planes' mean absolute differences, in 8-bit levels. With
    `over`, a pixel counts as changed where it differs by more than `over` levels in any one of the three, and
    a square's value is the share of its pixels that are changed, where 255 is all of them: the planes are
    joined pixel by pixel, so a pixel changed in two of them counts once. Returns the number of columns, the
    number of rows, and for each frame a list with one value for each square of `tile` pixels, row by row. A
    picture whose size is not a whole number of squares is padded with black to the next one, so that a mark
    in the last part-square is still seen; the padding itself never differs. Frames are paired by their place.
    """
    video = video_stream(first)
    frames = int(video["nb_frames"])
    columns, rows = -(-int(video["width"]) // tile), -(-int(video["height"]) // tile)
    place = "format=yuv444p,settb=1/25,setpts=N"
    if over is None:
        joined = "crop=iw:ih:0:0"
        planes = 3
        pixel_format = "yuv444p"
    else:
        # Each plane to 0 or 255, then the three joined by taking the greater: the mark of a pixel changed in
        # any plane. `scale=area` then averages those marks over each square.
        joined = ("lutyuv=y='gt(val,%d)*255':u='gt(val,%d)*255':v='gt(val,%d)*255',"
                  "extractplanes=y+u+v[dy][du][dv];[dy][du]blend=all_mode=lighten[dyu];"
                  "[dyu][dv]blend=all_mode=lighten" % (over, over, over))
        planes = 1
        pixel_format = "gray"
    levels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(first), "-i", str(second), "-lavfi",
         "[0:v]%s[first];[1:v]%s[second];[first][second]blend=all_mode=difference:shortest=1,%s,"
         "pad=%d:%d:0:0:black,scale=%d:%d:flags=area"
         % (place, place, joined, columns * tile, rows * tile, columns, rows),
         "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", pixel_format, "-"],
        stdout=subprocess.PIPE, check=True, timeout=300).stdout
    squares = columns * rows
    assert frames > 0 and frames == int(video_stream(second)["nb_frames"]) and (
        len(levels) == frames * planes * squares), (str(first), str(second), frames, len(levels))
    return columns, rows, [
        [max(levels[(frame * planes + plane) * squares + square] for plane in range(planes))
         for square in range(squares)]
        for frame in range(frames)]


def outlined_boxes(levels, columns, rows, tile, boxes, level, label):
    """Whether one frame's differences are the outlines of `boxes`, and where they are not.

    `levels` is one frame's list from `tile_levels`, and `boxes` are rectangles in the picture's pixels, each as
    left, top, right and bottom. A square differs when its value is above `level`.

    Returns five lists. `shown` holds, for each box with at least eight outline points inside the picture,
    the share of all its outline points that lie in a square that differs or beside one: the points are
    taken along the four sides, one every half square. `sides` holds the same share for the worst single
    side of each of those boxes, counting only a side that lies inside the picture whole and a square clear
    of its edges, so that a box drawn with one side missing can be told from one drawn whole; where no side
    is that far inside, a box's entry is its `shown` share. `unseen` holds the boxes with fewer than eight
    points inside. `stray` holds the column and row of each
    square that differs away from every box: outside each box widened by one square, and outside the place of
    a label over it, `label` pixels high and six times as wide, kept inside the picture as the drawing keeps
    it, and widened by one square too. `filled` holds, for each box whose inside differs, the box and the
    number of squares that differ there: the squares wholly within the box inset by one square on each side,
    less the label's place, so a filled rectangle is not read as an outline. A box another box comes within
    a square of is left out of that count, since the other one's own stroke and label are drawn inside it.
    """
    width, height = columns * tile, rows * tile
    differs = [value > level for value in levels]

    def near(x, y):
        column, row = int(x // tile), int(y // tile)
        return any(differs[r * columns + c]
                   for r in range(max(0, row - 1), min(rows, row + 2))
                   for c in range(max(0, column - 1), min(columns, column + 2)))

    shown, sides_shown, unseen, filled, allowed = [], [], [], [], []
    for left, top, right, bottom in boxes:
        step = tile / 2
        across = [left + step * index for index in range(int((right - left) // step) + 1)]
        down = [top + step * index for index in range(int((bottom - top) // step) + 1)]
        sides = [[(x, y) for x in across] for y in (top, bottom)] + [[(x, y) for y in down] for x in (left, right)]
        seen = [[(x, y) for x, y in side if 0 <= x < width and 0 <= y < height] for side in sides]
        inside = [point for side in seen for point in side]
        label_left = min(max(left, 0), max(0, width - 6 * label))
        label_top = max(0, top - label)
        if len(inside) < 8:
            unseen.append((left, top, right, bottom))
        else:
            # Only a side that lies inside the picture whole, a square clear of its edges, is scored on
            # its own: a side the edge cut through, or one that runs along it, is not drawn along its
            # length. Where no side is that far inside, the box is scored on all its points together, as
            # it was before.
            def within(side, points):
                return len(side) == len(points) and len(side) >= 2 and all(
                    tile <= x < width - tile and tile <= y < height - tile for x, y in side)

            whole = [side for side, points in zip(seen, sides) if within(side, points)]
            shown.append(sum(1 for x, y in inside if near(x, y)) / len(inside))
            scored = whole or [inside]
            sides_shown.append(min(sum(1 for x, y in side if near(x, y)) / len(side) for side in scored))
            # The squares wholly inside, a square clear of the stroke, and clear of a label that the top of
            # the picture pushed down over the box. A box that another comes within a square of is left
            # alone: what is drawn inside it is the other one's.
            crowded = any(
                other[0] - tile < right + tile and other[2] + tile > left - tile and
                other[1] - tile < bottom + tile and other[3] + tile > top - tile
                for other in boxes if other != (left, top, right, bottom))
            over_box = label_top + label > top
            differing = 0
            for row in range(max(0, int((top + tile) // tile) + 1), min(rows, int((bottom - tile) // tile))):
                for column in range(max(0, int((left + tile) // tile) + 1), min(columns, int((right - tile) // tile))):
                    x, y = column * tile, row * tile
                    if over_box and x + tile > label_left - tile and x < label_left + 6 * label + tile and \
                            y + tile > label_top - tile and y < label_top + label + tile:
                        continue
                    if differs[row * columns + column]:
                        differing += 1
            if differing and not crowded:
                filled.append(((left, top, right, bottom), differing))
        allowed.append((left - tile, top - tile, right + tile, bottom + tile))
        allowed.append((label_left - tile, label_top - tile, label_left + 6 * label + tile, label_top + label + tile))
    stray = []
    for row in range(rows):
        for column in range(columns):
            if not differs[row * columns + column]:
                continue
            x, y = column * tile, row * tile
            if not any(x + tile > a and x < c and y + tile > b and y < d for a, b, c, d in allowed):
                stray.append((column, row))
    return shown, sides_shown, unseen, stray, filled


def region_pixels(archive, region):
    """The red, green and blue bytes of one region of every frame of an archive, frame after frame."""
    width, height, left, top = region
    pixels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(archive), "-vf",
         "crop=%d:%d:%d:%d" % (width, height, left, top), "-fps_mode", "passthrough", "-f", "rawvideo",
         "-pix_fmt", "rgb24", "-"],
        stdout=subprocess.PIPE, check=True, timeout=120).stdout
    size = width * height * 3
    assert pixels and len(pixels) % size == 0, (str(archive), region, len(pixels))
    return [pixels[offset:offset + size] for offset in range(0, len(pixels), size)]


def colour_share(archive, region, colour, tolerance):
    """The share of a region's pixels within `tolerance` of a colour: the least over the frames, and the greatest."""
    shares = []
    for frame in region_pixels(archive, region):
        near = sum(1 for pixel in range(0, len(frame), 3)
                   if all(abs(frame[pixel + channel] - colour[channel]) < tolerance for channel in range(3)))
        shares.append(near / (len(frame) // 3))
    return min(shares), max(shares)


def region_colour(archive, region):
    """Mean red, green and blue of one region of an archive's first frame."""
    frame = region_pixels(archive, region)[0]
    return tuple(sum(frame[channel::3]) / (len(frame) // 3) for channel in range(3))


def run_clip(cli, game, start, path, extra, refused=None):
    """One short archive from a run that ends by itself, or a run refused with a message. Returns what it printed.

    A run that does not end is asked to end, as an aborted one is, so that it releases its claim on the game.
    """
    code, log, _ = run_until(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
         "-t=0.1", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
         "--options=video_out.output_video_path=" + str(path)] + extra,
        lambda line: False)
    output = "".join(log)
    if refused:
        assert code == 1 and refused in output and not path.exists(), (str(path), code, output[-2000:])
    else:
        assert code == 0 and path.exists(), (str(path), code, output[-2000:])
    # The launch names no telemetry directory, so it records nothing.
    assert not any(line.startswith("HSTREAM_TELEMETRY ") for line in log), (str(path), "recorded telemetry")
    return output


def scoreboard_camera_settings(directory, start, digit=False):
    """A settings overlay that turns on a recorded scoreboard camera: four seconds of one dark blue.

    The colour is far darker than the wall the picture shows under the board, so the place it lands in can be
    measured. The game is `start` seconds in, and the offset brings the recording's first second there. The
    corners span 638 by 319 of the recording, exactly twice as wide as high, as the board is.
    """
    recording = directory / "scoreboard-camera.mp4"
    filters = []
    if digit:
        # Two upright right segments in the 32x48 digit cell at (32,32).
        filters = ["-vf", "drawbox=x=57:y=36:w=5:h=16:c=white:t=fill,drawbox=x=57:y=59:w=5:h=16:c=white:t=fill"]
    subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "color=c=0x2010A0:s=640x320:r=30:d=4",
         *filters, "-c:v", "libx264", "-pix_fmt", "yuv420p", str(recording)], check=True, timeout=60)
    offset = Decimal(start) - 1
    assert offset >= 0, "The scoreboard camera needs a start of at least one second"
    whole, fraction = divmod(offset, 1)
    stamp = "-%02d:%02d:%02d.%04d" % (whole // 3600, whole % 3600 // 60, whole % 60, int(fraction * 10000))
    settings = directory / "scoreboard-camera.yaml"
    settings.write_text(json.dumps({"rink": {"scoreboard": {"camera": {
        "enabled": True, "files": [str(recording)], "source_dimensions": [640, 320],
        "polygon": [[0, 0], [638, 0], [638, 319], [0, 319]], "start_offset": stamp}}}}))
    return settings


def scoreboard_reading_case(cli, game, start, directory):
    settings = scoreboard_camera_settings(directory, start, digit=True)
    options = json.loads(settings.read_text())
    board = options["rink"]["scoreboard"]
    layout = directory / "reader.json"
    layout.write_text(json.dumps({"schema": "hstream-scoreboard-layout-v1", "name": "fixture",
                                  "size": [639, 320],
                                  "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}}))
    board.update({"readings": {"layout": str(layout), "per_second": 1}, "position": "upper-left",
                  "teams": {"home": {"name": "JETS", "color": "#FF20E0"},
                            "away": {"name": "Owls", "color": "#08DDFF"}},
                  "projected_width": "%10", "projected_height": "%20", "scoreboard_scale": 1,
                  "flip_horizontal": False, "flip_vertical": False})
    for mode in ("real", "generated", "both", "hidden"):
        # Generated and hidden modes inherit quiet logging from the baseline.
        # Real and both modes opt in, while all four keep reading the board.
        logging = mode in ("real", "both")
        if logging:
            board["readings"]["log"] = True
        else:
            board["readings"].pop("log", None)
        board["display"] = "both" if mode == "hidden" else mode
        settings.write_text(json.dumps(options))
        path = directory / (mode + ".mp4")
        output = run_clip(cli, game, start, path, [
            "--settings-overlay", str(settings), "--options=pipeline.hmplaycropper.show-scoreboard=" +
            ("0" if mode == "hidden" else "1")])
        readings = [json.loads(line.removeprefix("HSTREAM_SCOREBOARD_READING "))
                    for line in output.splitlines() if line.startswith("HSTREAM_SCOREBOARD_READING ")]
        if logging:
            assert len(readings) == 1 and readings[0]["fields"] == {"home_score": 1}, (mode, readings)
            assert abs(readings[0]["time_ns"] - int(Decimal(start) * 10 ** 9)) < 100_000_000, readings
        else:
            assert not readings, (mode, readings)
        video = video_stream(path)
        width, height = int(video["width"]), int(video["height"])
        # The real inset begins at the output corner. The generated panel has its own top margin.
        real, _ = colour_share(path, (8, 8, 0, 0), (32, 16, 160), 22)
        assert (real > 0.95) == (mode in ("real", "both")), (mode, real)
        # The pair starts at the top edge, with the panel beside the 10% real inset.
        zoom = max(.74, min(width / 1920, height / 1080))
        left = int(120 * zoom) + (width // 10 if mode == "both" else 0)
        top = int(20 * zoom)
        navy, _ = colour_share(path, (8, 4, left, top), (12, 23, 41), 25)
        assert (navy > 0.75) == (mode in ("generated", "both")), (mode, navy)
        if mode in ("generated", "both"):
            margin = min(14 * zoom, .02 * min(width, height))
            x = int(margin + 12 * zoom) + (width // 10 if mode == "both" else 0)
            y = int(8 * zoom + (0 if mode == "both" else margin))
            region = (2 * int(28 * zoom), 2 * int(10.5 * zoom), x, y)
            ink, _ = colour_share(path, region, (255, 32, 224), 65)
            assert ink > .015, (mode, "missing team lettering", ink)


def scoreboard_case(cli, game, start, directory, case):
    """The scoreboard is drawn where its settings place it, on every frame, and nowhere else."""
    plain = directory / (case + "-off.mp4")
    # The run to compare with has the scoreboard switched off, whatever the game has saved.
    run_clip(cli, game, start, plain, ["--options=pipeline.hmplaycropper.show-scoreboard=0"])
    video = video_stream(plain)
    output_width, output_height = int(video["width"]), int(video["height"])
    # The baseline places a tenth of the width at the upper left. Both pictures here are twice as wide as high.
    board = (output_width // 10, output_width // 20, 0, 0)
    settings = directory / (case + ".yaml")
    marked = directory / (case + "-on.mp4")
    if case == "scoreboard_saved":
        # Saved corners in the stitched panorama: a piece of the ice, twice as wide as high as the board is,
        # and far brighter than the wall the picture shows under the board.
        corners = {"perspective_polygon": [[4800, 1400], [5400, 1400], [5400, 1700], [4800, 1700]]}
        settings.write_text(json.dumps({"rink": {"scoreboard": corners}}))
        # Corners saved for another stitched output are refused, and nothing is written.
        stale = directory / (case + "-stale.yaml")
        stale.write_text(json.dumps({"rink": {"stitched_output_generation": "another output", "scoreboard": corners}}))
        run_clip(cli, game, start, directory / (case + "-stale.mp4"), ["--settings-overlay", str(stale)],
                 refused="belongs to another stitched output")
    else:
        settings = scoreboard_camera_settings(directory, start)
    run_clip(cli, game, start, marked, ["--settings-overlay", str(settings)])
    frames = int(video_stream(marked)["nb_frames"])
    assert frames == int(video["nb_frames"]) and frames > 0, (case, frames, video["nb_frames"])
    # The two runs are compared square by square. Two encodings of one picture differ by a few levels, and a
    # square with the scoreboard in it by tens. Every square of the board must differ by more than 16 levels on
    # every frame. No other square of the picture may differ by 16 on any frame.
    tile = 48
    assert board[0] % tile == 0 and board[1] % tile == 0, (case, "the board does not fill whole squares", board)
    columns, rows, least, greatest = tile_differences(marked, plain, tile)
    across, down = board[0] // tile, board[1] // tile
    inside = min(least[row * columns + column] for row in range(down) for column in range(across))
    outside = max(greatest[row * columns + column]
                  for row in range(rows) for column in range(columns) if not (column < across and row < down))
    assert inside > 16 and outside < 16, (case, inside, outside, [least[row * columns:row * columns + across + 1]
                                                                  for row in range(down + 1)])
    colour = share = None
    if case == "scoreboard_camera":
        # The board is the recording's one colour, pixel by pixel: all of it but a margin of 8 at its edges, on
        # every frame, so the least share counts. Just past its right edge and just below it there is none of
        # that colour on any frame, so the greatest share counts.
        tint = (0x20, 0x10, 0xA0)
        share = colour_share(marked, (board[0] - 16, board[1] - 16, 8, 8), tint, 24)[0]
        beside = colour_share(marked, (16, board[1], board[0] + 8, 0), tint, 24)[1]
        below = colour_share(marked, (board[0], 16, 0, board[1] + 8), tint, 24)[1]
        assert share >= 0.99 and beside <= 0.01 and below <= 0.01, (case, share, beside, below)
        colour = region_colour(marked, (board[0] - 16, board[1] - 16, 8, 8))
    print(json.dumps(dict(case=case, frames=frames, inside=inside, outside=outside,
                          colour=colour and [round(value) for value in colour], share=share,
                          beside=beside if colour else None, below=below if colour else None)), flush=True)


def runner_variable_case(cli, game, start, directory, case, opt_in, by_game=False):
    """`HSTREAM_AMD_PROGRAM_RUNNER` names a runner or is refused, and a run it sends to the shared graph says so.

    A launch whose variable is neither `default` nor `streaming` ends with the variable's name before it reads
    the game. The case holds the game's ownership lock for that launch: a launch reads the saved configuration
    under that lock and claims the game under it, so one that refused the variable only after either is seen
    waiting at the lock, and the case fails. The held lock is what keeps a claim out. The case also looks for
    the claim file, every 20 ms while that launch runs and once after it, and fails if it is there then; a
    claim written without the lock and gone between two looks is not seen.
    With `default` the launch runs as it does without the variable: on the default runner, or on the shared
    graph where the game selects that by itself (`by_game`: a saved post-stitch rotation).
    With `streaming` the standard CLI prints `HSTREAM_AMD_RUNNER` once and its frame records are the shared
    graph's, without counts. The opt-in binary, whose runner the variable does not choose, never prints it.
    """
    args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
            "-t=0.1", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"]
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    state = game_root / game / "_hockeymon"
    lock, claim = state / ".game-operation.lock", state / "game-operation.yaml"
    env = clean_environment()
    env["HSTREAM_AMD_PROGRAM_RUNNER"] = "shared"
    output = directory / (case + "-refused.log")
    with os.fdopen(os.open(lock, os.O_CREAT | os.O_RDWR, 0o600), "r+b") as held, open(output, "wb") as printed:
        fcntl.flock(held, fcntl.LOCK_EX)
        held_file = os.fstat(held.fileno())
        process = subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL, stdout=printed, stderr=subprocess.STDOUT)
        waited, claimed, deadline = False, False, time.monotonic() + 240
        try:
            while process.poll() is None and not waited and not claimed and time.monotonic() < deadline:
                for descriptor in Path("/proc/%d/fd" % process.pid).glob("*"):
                    try:
                        opened = descriptor.stat()
                    except OSError:
                        continue  # A descriptor closed while the directory was read.
                    waited = waited or (opened.st_dev, opened.st_ino) == (held_file.st_dev, held_file.st_ino)
                claimed = claim.exists()
                time.sleep(.02)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            claimed = claimed or claim.exists()
    log = output.read_text(errors="replace").splitlines(True)
    assert not waited, (case, "the launch was at the game's lock before it refused the variable", "".join(log)[-2000:])
    assert not claimed, (case, "the launch claimed the game before it refused the variable", "".join(log)[-2000:])
    refusal = "HSTREAM_AMD_PROGRAM_RUNNER is default or streaming"
    assert process.returncode == 1 and any(refusal in line for line in log), (
        case, "shared", process.returncode, "".join(log)[-2000:])
    assert not any(line.startswith("HSTREAM_AMD_FRAME ") for line in log), (case, "a refused launch played")
    assert not claim.exists(), (case, "shared", "claim left")
    played, announced = {}, {}
    for value in ("default", "streaming"):
        env["HSTREAM_AMD_PROGRAM_RUNNER"] = value
        code, log, _ = run_until(args, lambda line: False, env)
        frames = [line for line in log if line.startswith("HSTREAM_AMD_FRAME ")]
        played[value] = len(frames)
        announced[value] = [line.strip() for line in log if line.startswith("HSTREAM_AMD_RUNNER ")]
        assert not claim.exists(), (case, value, "claim left")
        assert code == 0 and frames, (case, value, code, "".join(log)[-2000:])
        # The default runner counts each frame's tracks in its record, and the shared graph's record has none.
        shared_graph = opt_in or by_game or value == "streaming"
        assert all((" tracks=" in line) != shared_graph for line in frames), (case, value, frames[:2])
    record = "HSTREAM_AMD_RUNNER runner=streaming selected-by=HSTREAM_AMD_PROGRAM_RUNNER"
    assert announced == {"default": [], "streaming": [] if opt_in else [record]}, (case, announced)
    print(json.dumps(dict(case=case, refused="shared", frames=played["default"],
                          announced=len(announced["streaming"]))), flush=True)


def private_game(game, directory):
    """A disposable copy of the test game that a run may write to. Returns the games root to launch with.

    The scoreboard selector saves into the game, so its cases play a copy: the recordings as symbolic links,
    which change nothing about the files they name, and `_hockeymon` copied with its timestamps, which
    calibration compares. A claim or a load snapshot another run left in the game is not copied.
    """
    source = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    root = directory / "games"
    state = root / game / "_hockeymon"
    state.mkdir(parents=True)
    for entry in sorted(source.iterdir()):
        if entry.name != "_hockeymon":
            os.symlink(os.path.realpath(entry), root / game / entry.name)
    for entry in sorted((source / "_hockeymon").iterdir()):
        if entry.name.startswith(("game-operation", "hstream-control-mask-snapshot-", ".nfs")):
            continue
        if entry.is_dir():
            shutil.copytree(entry, state / entry.name)
        else:
            shutil.copy2(entry, state / entry.name)
    return root


def scoreboard_corners(config):
    """The game's saved scoreboard corners, or None where it has none. A native alias is refused: no case saves one."""
    import yaml  # Only the hardware suite reads a saved game.
    saved = yaml.safe_load(config.read_text())
    cropper = (saved.get("pipeline") or {}).get("hmplaycropper") or {}
    for bag in (cropper, cropper.get("properties") or {}, cropper.get("private-properties") or {}):
        assert not any("perspective" in str(key) for key in bag), ("native scoreboard corners in the test game", bag)
    return ((saved.get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")


def write_scoreboard_corners(config, corners):
    """Saves `rink.scoreboard.perspective_polygon` in the game as a writer of the game would: four points, or null.

    Only that key's own lines change. The rest of the file keeps its bytes: values such as a mask's signed time
    would not survive being read and written back as YAML.
    """
    lines = config.read_text().split("\n")
    found = [index for index, line in enumerate(lines) if re.match(r"\s*perspective_polygon:", line)]
    assert len(found) == 1, (str(config), "expected rink.scoreboard.perspective_polygon once", found)
    first = found[0]
    indent = len(lines[first]) - len(lines[first].lstrip())
    last = first + 1
    while last < len(lines) and lines[last].strip() and len(lines[last]) - len(lines[last].lstrip()) > indent:
        last += 1
    lines[first:last] = [" " * indent + "perspective_polygon: " + ("~" if corners is None else json.dumps(corners))]
    config.write_text("\n".join(lines))
    assert scoreboard_corners(config) == corners, (str(config), "the corners were not written", corners)


def clear_scoreboard_corners(config):
    """Makes the game one whose scoreboard nobody has chosen: `rink.scoreboard.perspective_polygon` becomes null."""
    write_scoreboard_corners(config, None)


SCOREBOARD_SELECTOR = re.compile(r"(http://127\.0\.0\.1:\d+)/\?token=([0-9a-f]{64})")


def selector(found, path, points=None, post=False):
    """One request of the scoreboard selector's page, as the desktop's dialog and a browser make them.

    `found` is the match of SCOREBOARD_SELECTOR in the line that announced the page. Corners are posted, as
    the page's Save posts them; `post` posts without any, as its Cancel does. Returns the answer's status and
    body. A page that has closed refuses the connection, which is returned as status 0.
    """
    origin, token = found.group(1), found.group(2)
    post = post or points is not None
    body = json.dumps({"points": points}).encode() if points is not None else b"" if post else None
    request = urllib.request.Request(origin + path + "?token=" + token, data=body, method="POST" if post else "GET")
    if post:
        request.add_header("Origin", origin)
        request.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(request, timeout=30) as answer:
            return answer.status, answer.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except (urllib.error.URLError, ConnectionError):
        return 0, b""


def board_pictures(archive, regions, size=(32, 16)):
    """Each frame's picture of the places a scoreboard can be drawn in, reduced to `size`: for each frame one
    byte string a place."""
    places = []
    for width, height, left, top in regions:
        pixels = subprocess.run(
            ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(archive), "-vf",
             "crop=%d:%d:%d:%d,scale=%d:%d:flags=area" % (width, height, left, top, size[0], size[1]),
             "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
            stdout=subprocess.PIPE, check=True, timeout=180).stdout
        frame = size[0] * size[1] * 3
        assert pixels and len(pixels) % frame == 0, (str(archive), (width, height, left, top), len(pixels))
        places.append([pixels[offset:offset + frame] for offset in range(0, len(pixels), frame)])
    assert len({len(frames) for frames in places}) == 1, (str(archive), [len(frames) for frames in places])
    return [[frames[index] for frames in places] for index in range(len(places[0]))]


def board_states(archive, references, regions, near=6.0, apart=3.0):
    """Which reference each frame of an archive shows, in the places a scoreboard can be drawn in.

    `references` names archives of the same pairs, each launched with one scoreboard state. A frame differs
    from a reference's frame of the same number by the mean absolute level of the place where they differ
    most: a board fills one place and leaves the others as they were, so a mean over all of them would thin it
    out. A frame shows the reference it differs least from. That difference must be under `near` levels, which
    two encodings of one picture are, and every other reference at least `apart` times as far and `near` levels
    further, which another scoreboard is. Returns the names in frame order, and for the report the greatest
    difference to the reference shown and the least to any other. Both are printed before anything is held, so
    a run that fails here says by how much.
    """
    shown = board_pictures(archive, regions)
    known = {name: board_pictures(path, regions) for name, path in references.items()}
    for name, frames in known.items():
        assert len(frames) == len(shown), (str(archive), name, len(frames), len(shown))

    def apart_by(first, second):
        return max(sum(abs(a - b) for a, b in zip(place, other)) / len(place) for place, other in zip(first, second))

    distances = [{name: apart_by(frame, frames[index]) for name, frames in known.items()}
                 for index, frame in enumerate(shown)]
    states = [min(distance, key=distance.get) for distance in distances]
    worst = max(distance[state] for distance, state in zip(distances, states))
    others = [value for distance, state in zip(distances, states) for name, value in distance.items() if name != state]
    nearest_other = min(others) if others else None
    runs = []
    for state in states:
        if runs and runs[-1][0] == state:
            runs[-1][1] += 1
        else:
            runs.append([state, 1])
    print(json.dumps(dict(board_states=archive.name, shown=runs, nearest=round(worst, 2),
                          other=nearest_other and round(nearest_other, 2))), flush=True)
    for index, (distance, state) in enumerate(zip(distances, states)):
        assert distance[state] < near and all(
            value > apart * distance[state] and value > distance[state] + near
            for name, value in distance.items() if name != state), (str(archive), index, distance)
    return states, worst, nearest_other


def scoreboard_selection_case(cli, game, start, directory, case, streaming):
    """The scoreboard's corners are chosen while a game plays, and drawn from the next picture on.

    Every run plays a private copy of the test game, which the selector saves into. The selector is the local
    page the desktop's dialog and a browser open: the run prints its address, and the case answers it as they
    do. Two places in the stitched picture stand for scoreboards: the harness game's own board, dark on a white
    wall, and a piece of the ice. What an archive shows is read frame by frame against archives of the same
    pairs launched with those corners saved, so a frame is known to show one board at one place and no other.

    `scoreboard_select` is a game nobody chose corners for. Launched with HM_NO_SCOREBOARD=1 it asks nobody,
    saves the four zeros that switch the scoreboard off and draws nothing. On the shared graph that game then
    takes the footer's request while it plays: a cancelled selection leaves it as it was, and a saved one is
    drawn from then on. The default runner draws saved corners only: launched by the standard CLI without
    telemetry, the same game answers both of the footer's commands with a refusal that names them. With the
    corners cleared again, the first picture waits for the operator. One who declines gets the run without a
    scoreboard and nothing saved. With the stitched snapshot removed as well, the cropper saves the first
    picture as the snapshot, the page serves it and says what it proposes, the run stands still for longer
    than the 30 s it gives each of its own waits, and the saved corners are on every frame. The standard CLI
    plays these games on the shared graph, which is the one with the selector, and admits them as its default
    runner would: a launch that runner refuses is refused with the corners unselected too.

    `scoreboard_reselect` is the streaming runner's: the footer's commands on a game with saved corners. A
    capture of the preview asked for while the page is open is answered at once with the picture of the last
    pair the run completed, no pair is completed while the page stands, and the run plays on when the page is
    answered. While the page is open, or asked for, a seek is refused by name, a cropper setting that would
    wait for the operator is refused by name, the placement and the players' drawing are taken, a pause is
    prepared and resumed, and a Stop ends the run cleanly with the corners as they were, in the middle of a run
    and at its end. An abort while it is open leaves no claim on the game. A run of one pair waits at its end
    for the operator, again for longer than 30 s. A selection then starts from the saved corners, replaces them
    in the same run, and is reported for the run's stitched output; the drawing asked for while its page was
    open is the cropper's afterwards, and the placement command moves the board.

    `scoreboard_faults` is what goes wrong around the selector. On the streaming runner: an aborted run says
    that it was aborted, and a run whose Save the selector refuses, because the snapshot changed under the
    page, says that it was not saved and plays on; neither reports the camera source's interrupted wait. A cropper
    setting sent over and over from the launch of a game without corners is refused by name until the page is
    open, and an abort then ends the run. With a selection asked for before that first picture, and declined,
    the first picture's own page follows, and the setting is refused by name across both. A detached run of
    such a game asks nobody, and takes the cropper's settings after its first picture. With saved corners, one
    command that asks for a selection and sets the cropper applies neither; while the page is open the Pipeline
    tab's edit of the cropper is refused in the tab's words and a second request opens no second page; a
    drawing asked for then is given to the cropper when the page has closed, in a paused run and in a run of a
    few pairs that waits at its end. On the standard CLI: a game without corners is refused the preview's Play
    and Rink layers at launch, as its default runner refuses them, whether the desktop's selection names them
    or the launch's own settings do, its run answers them `unsupported-layer`, and it prepares no preview rink
    map.
    """
    detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
    # A copy for this case alone: the two cases can run one after the other in one directory.
    root = private_game(game, directory / case)
    state = root / game / "_hockeymon"
    config = state / "config.yaml"
    env = clean_environment()
    env["HM_GAME_DIR"] = str(root)
    for name in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"):
        env.pop(name, None)
    width, height = saved_canvas(game)

    def box(left, top, right, bottom):
        return [[int(width * left), int(height * top)], [int(width * right), int(height * top)],
                [int(width * right), int(height * bottom)], [int(width * left), int(height * bottom)]]

    # Where the harness game's own scoreboard hangs, and the piece of the ice `scoreboard_saved` uses.
    wall, ice = box(0.857, 0.076, 0.926, 0.14), box(0.389, 0.43, 0.437, 0.522)
    zeros = [[0, 0]] * 4
    generation = None

    def saved_generation():
        import yaml  # Only the hardware suite reads a saved game.
        return yaml.safe_load(config.read_text())["rink"]["stitched_output_generation"]

    def args(sinks, limit, extra=()):
        return [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                "--start-time=" + start, "-t=" + limit, detector, *extra]

    def reference(name, limit, corners=None, position="upper-left"):
        """An archive of the run's pairs with one scoreboard state, given by the launch.

        It is made on the shared graph, as the runs it is compared with are: the two runners draw a scoreboard
        with different kernels. The standard CLI is given a telemetry directory for that, which changes no
        picture.
        """
        path = directory / ("%s-%s.mp4" % (case, name))
        if corners is None:
            extra = ["--options=pipeline.hmplaycropper.show-scoreboard=0"]
        else:
            settings = directory / ("%s-%s.yaml" % (case, name))
            settings.write_text(json.dumps({"rink": {"scoreboard": {
                "perspective_polygon": corners, "position": position}}}))
            extra = ["--settings-overlay", str(settings)]
        if not streaming:
            recorded = "--options=pipeline.ds-playtracker.private-properties."
            extra += [recorded + "telemetry-db-dir=" + str(directory / ("%s-%s-recording" % (case, name))),
                      recorded + "telemetry-game-id=lifecycle-scoreboard"]
        done = subprocess.run(
            args("ENCODE_FILE", limit, ["--options=video_out.output_video_path=" + str(path), *extra]),
            env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            timeout=600)
        assert done.returncode == 0 and path.exists(), (case, name, done.returncode, done.stdout[-2000:])
        return path

    def play(sinks, limit, steps, extra=(), launch_env=None, expected=0, patience=900, quiet=None, started=None):
        """A run that is talked to. Returns what it printed, after holding its exit code and its claim.

        `patience` is how long the run may take: a first selection may wait for the proposal's model. `quiet`
        is how long it may go without the next step once it has begun to answer.
        """
        code, log, taken = dialogue(args(sinks, limit, extra), launch_env or env, steps, limit=patience,
                                    quiet=quiet, started=started)
        printed = "".join(log)
        assert taken == len(steps), (case, "the run stopped answering at step", taken, printed[-4000:])
        assert code == expected, (case, code, expected, printed[-4000:])
        assert not (state / "game-operation.yaml").exists(), (case, "claim left on the private game")
        return log

    def frames(count):
        """A step's first part: that many more pairs have been completed."""
        seen = [0]

        def match(line):
            seen[0] += line.startswith("HSTREAM_AMD_FRAME ")
            return seen[0] >= count
        return match

    page = SCOREBOARD_SELECTOR.search

    def saved(line):
        # The cropper reads back what a selection saved. A launch with saved corners says the first four words
        # alone.
        return "Loaded scoreboard perspective polygon from config reload" in line

    asked = "@set-property playcropper0 scoreboard-reselect=1"
    taken = "runtime property playcropper0 scoreboard-reselect=1\n"
    pages = []

    def answer(points=None, cancel=False, hold=0, starts_from=None, command=None, leave_open=False):
        """A step's second part for the line that announces the page: what the operator does there.

        The operator looks at the page, waits `hold` seconds, and saves `points` or cancels; `command` is then
        sent to the run. With `leave_open` the page is left unanswered and `command` goes out at once; a later
        step's `finish` then waits `hold` seconds and answers the page.
        """
        def finish(found=None):
            if leave_open and hold:
                time.sleep(hold)
            if cancel:
                code, body = selector(act.page, "/cancel", post=True)
            else:
                code, body = selector(act.page, "/save", points=points)
            assert code == 200, (case, "the page's answer", code, body[:200])

        def act(found):
            assert found.group(0) not in pages, (case, "the page of an earlier selection was announced again")
            pages.append(found.group(0))
            code, body = selector(found, "/initial")
            assert code == 200, (case, "the page's draft", code, body[:200])
            act.draft = json.loads(body)
            if starts_from is not None:
                # A selection of a game with corners starts from them, and one of a game switched off from none.
                assert act.draft["points"] == starts_from, (case, act.draft, starts_from)
            code, picture = selector(found, "/image")
            # The page shows the game's stitched snapshot: a PNG of the saved canvas, byte for byte.
            assert code == 200 and picture[:8] == b"\x89PNG\r\n\x1a\n", (case, "the page's picture", code)
            assert struct.unpack(">II", picture[16:24]) == (width, height), (case, picture[16:24], width, height)
            assert picture == (state / "s.png").read_bytes(), (case, "the page does not show the game's snapshot")
            act.page = found
            if not leave_open:
                if hold:
                    time.sleep(hold)
                finish()
            return command
        act.draft = act.page = None
        act.finish = finish
        return act

    def closed(found):
        # A page that has been answered, or whose run has gone, takes no further request.
        return selector(found, "/initial")[0] == 0

    def inspector(kind, request, status="ok"):
        """A step's first part: the Pipeline tab's answer of that kind and status to that request, parsed."""
        def match(line):
            if not line.startswith("HSTREAM_PIPELINE_INSPECTOR "):
                return None
            parsed = json.loads(line.split(" ", 1)[1])
            return parsed if (parsed["kind"], parsed["requestId"], parsed["status"]) == (kind, request, status) else None
        return match

    def token(text):
        return base64.b64encode(text.encode()).decode()

    def committed_for(log, output):
        """The run's one committed record names `output`: every line of that generation, in its order.

        A generation is several lines, and the record is as long. A line another thread printed can stand
        between two of its lines, so the lines are looked for in their order just after the record's first.
        """
        record = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
        first = [index for index, line in enumerate(log) if line.startswith(record)]
        assert len(first) == 1, (case, "expected one committed record", len(first))
        wanted = (record + output).split("\n")
        at = 0
        for line in log[first[0]:first[0] + len(wanted) + 10]:
            if at < len(wanted) and line.rstrip("\n") == wanted[at]:
                at += 1
        assert at == len(wanted), (case, "the committed record does not name the run's stitched output",
                                   wanted[at:], log[first[0]:first[0] + len(wanted) + 10])

    if case == "scoreboard_select":
        limit = "0.5"
        plain = reference("plain", limit)
        on_wall = reference("wall", limit, wall)
        video = video_stream(plain)
        count = int(video["nb_frames"])
        board = (int(video["width"]) // 10, int(video["width"]) // 20)
        regions = [(board[0], board[1], 0, 0), (board[0], board[1], int(video["width"]) - board[0], 0)]
        references = {"none": plain, "wall": on_wall}
        generation = saved_generation()

        # Nobody to ask: the four zeros are saved, the run plays on, and nothing is drawn.
        clear_scoreboard_corners(config)
        silent = directory / (case + "-unattended.mp4")
        log = play("ENCODE_FILE", limit, [], ["--options=video_out.output_video_path=" + str(silent)],
                   dict(env, HM_NO_SCOREBOARD="1"))
        assert not any(page(line) for line in log), (case, "an unattended run opened the selector")
        # Both binaries play a game without corners on the shared graph, which says so with its precision record.
        assert any(line.startswith("HSTREAM_HIGH_BIT_DEPTH mode=forced-on ") for line in log), (
            case, "a game without corners did not play on the shared graph")
        assert scoreboard_corners(config) == zeros, (case, scoreboard_corners(config))
        unattended, _, _ = board_states(silent, references, regions)
        assert unattended == ["none"] * count, (case, unattended)

        if streaming:
            # The switched-off game takes the footer's request. A cancelled selection keeps the zeros and the
            # picture; a saved one is drawn from the next picture on.
            chosen = directory / (case + "-chosen.mp4")
            first, second = answer(cancel=True, starts_from=[]), answer(points=wall, starts_from=[])
            kept = frames(3)
            log = play("ENCODE_FILE", limit, [
                (frames(4), asked),
                (taken, None),
                (page, first),
                (lambda line: "Scoreboard selection cancelled; keeping previous selection" in line, None),
                (lambda line: kept(line) and scoreboard_corners(config) == zeros, asked),
                (taken, None),
                (page, second),
                (saved, None),
                ("HSTREAM_SCOREBOARD_SELECTION status=committed generation=", None),
            ], ["--options=video_out.output_video_path=" + str(chosen)])
            committed_for(log, generation)
            states, _, _ = board_states(chosen, references, regions)
            turn = states.index("wall") if "wall" in states else -1
            assert turn > 4 and states == ["none"] * turn + ["wall"] * (count - turn), (case, states)
            assert scoreboard_corners(config) == wall and saved_generation() == generation, (
                case, scoreboard_corners(config))
        else:
            # The standard CLI plays a game whose corners are saved, or switched off, on the default runner,
            # which has no selector: the footer's two commands are refused by the names they carry.
            refusal = "runtime command failed: playcropper0 "
            log = play("FAKE", "20", [
                (frames(4), asked),
                (refusal + "scoreboard-reselect:", "@set-property playcropper0 scoreboard-position=upper-right"),
                (refusal + "scoreboard-position:", "q"),
            ], quiet=45)
            assert not any(line.startswith("HSTREAM_HIGH_BIT_DEPTH ") for line in log), (
                case, "the standard CLI played a game with saved corners on the shared graph")
            assert not any(page(line) for line in log), (case, "the default runner opened the selector")
            assert scoreboard_corners(config) == zeros, (case, scoreboard_corners(config))

        # Nobody has chosen, and the operator who is asked at the first picture declines: the run plays on
        # without a scoreboard and saves nothing, so the next run asks again.
        clear_scoreboard_corners(config)
        if not streaming:
            # The selector alone sends this launch to the shared graph, and nothing else of that graph comes
            # with it: what the default runner refuses is refused whatever the state of the corners. Were one
            # of these admitted, it would ask nobody and write under this case's own directory.
            unasked = dict(env, HM_NO_SCOREBOARD="1", HM_OUTPUT_WORK_DIR=str(directory / (case + "-refused")))
            for sinks, extra, said in (
                    ("ENCODE_FILE,ENCODE_STITCHED_FILE", [], "AMD Program has no stitched archive sink"),
                    ("FAKE", ["--options=pipeline.primary-gie.interval=2"],
                     "AMD Program currently requires pipeline.primary-gie.interval=0")):
                refused = subprocess.run(
                    args(sinks, limit, extra), env=unasked, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, text=True, timeout=600)
                assert refused.returncode != 0 and said in refused.stdout, (
                    case, said, refused.returncode, refused.stdout[-2000:])
            assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))
        declined = directory / (case + "-declined.mp4")
        log = play("ENCODE_FILE", limit, [
            (page, answer(cancel=True)),
            (lambda line: "Scoreboard selection cancelled; keeping previous selection" in line, None),
        ], ["--options=video_out.output_video_path=" + str(declined)])
        assert sum(1 for line in log if page(line)) == 1, (case, "a declined selection was asked for again")
        states, _, _ = board_states(declined, references, regions)
        assert states == ["none"] * count, (case, states)
        assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))

        # The operator is asked again, and chooses. The first picture becomes the game's stitched snapshot, the
        # one transfer of a frame to the host this needs. The run stands still for longer than it gives any
        # wait of its own, and the corners are on every frame.
        (state / "s.png").unlink()
        waited = directory / (case + "-asked.mp4")
        operator = answer(points=wall, hold=32)
        log = play("ENCODE_FILE", limit, [
            (page, operator),
            (saved, None),
        ], ["--options=video_out.output_video_path=" + str(waited)])
        before = [line for line in log[:next(i for i, line in enumerate(log) if page(line))]
                  if line.startswith("HSTREAM_AMD_FRAME ")]
        assert not before, (case, "pairs were completed before the operator was asked", before[:3])
        # What the page proposes is the selector's to decide, and depends on its model being at hand: the
        # draft says which, and offers four corners inside the canvas or none.
        proposed = operator.draft["points"]
        assert operator.draft["message"] and len(proposed) in (0, 4) and all(
            0 <= x < width and 0 <= y < height for x, y in proposed), (case, operator.draft)
        assert any(line.startswith("HSTREAM_HIGH_BIT_DEPTH mode=forced-on ") for line in log), (
            case, "a game without corners did not play on the shared graph")
        states, worst, other = board_states(waited, references, regions)
        assert states == ["wall"] * count, (case, states)
        assert scoreboard_corners(config) == wall and saved_generation() == generation, (
            case, scoreboard_corners(config))
        verify_clip(waited, count)
        print(json.dumps(dict(case=case, frames=count, shared_graph=True, turn=turn if streaming else None,
                              proposal=operator.draft, nearest=round(worst, 2), other=round(other, 2))),
              flush=True)
        return

    layers = "playcropper0 player-drawing-layers"
    busy = "runtime command failed: " + layers + ": the scoreboard selector is open\n"
    held = "Player drawing layers=%d applied; they were held for the scoreboard selector\n"

    if case == "scoreboard_faults":
        interrupted = "Camera source generation interrupted"

        def said(log):
            # What the run failed with: the application's one line for it.
            return [line.strip() for line in log if line.startswith("hstream-cli:")]

        if not streaming:
            # The selector alone sends a launch without corners to the shared graph. What the default runner's
            # preview does not draw is refused all the same, at launch and while the run plays: the desktop
            # keeps a layer a run took as its choice for the next launch, which the default runner plays.
            clear_scoreboard_corners(config)
            unasked = dict(env, HM_NO_SCOREBOARD="1", HM_OUTPUT_WORK_DIR=str(directory / (case + "-refused")))
            for layer in ("play", "rink"):
                refused = subprocess.run(
                    args("FAKE", "0.5"), env=dict(unasked, HSTREAM_UI_PREVIEW_OVERLAYS=layer),
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
                wanted = "AMD Program preview does not draw the %s diagnostic overlay" % layer
                assert refused.returncode != 0 and wanted in refused.stdout, (
                    case, layer, refused.returncode, refused.stdout[-2000:])
                # The launch's own settings ask for the layer where no desktop names any: a preview that would
                # draw into no window, refused in the default runner's words for its settings.
                refused = subprocess.run(
                    args("RENDER", "0.5", ["--options=preview_overlays.%s=true" % layer]),
                    env=dict(unasked, HSTREAM_AMD_PREVIEW_OFFSCREEN="1"),
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
                wanted = "AMD Program preview currently supports only the players diagnostic overlay"
                assert refused.returncode != 0 and wanted in refused.stdout, (
                    case, layer, refused.returncode, refused.stdout[-2000:])
                assert "HSTREAM_AMD_FRAME " not in refused.stdout, (case, layer, "a refused launch played")
            assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))
            # A preview that draws into no window, launched as the desktop launches it with its Rink checkbox
            # on: the map is the shared graph's own launches', so this run prepares none and says nothing of
            # one. It asks nobody for the corners.
            devices = directory / (case + "-asound.conf")
            devices.write_text("</usr/share/alsa/alsa.conf>\n"
                               "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
            shown = dict(unasked, HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices),
                         HSTREAM_UI_PREVIEW_OVERLAYS="players", HSTREAM_UI_PREVIEW_RINK_MAP="1",
                         HSTREAM_UI_PREVIEW_RINK_MAP_RUN="7")
            answered = "HSTREAM_PREVIEW_OVERLAYS status=%s generation=%d players=%d play=%d rink=%d%s\n"
            unsupported = " reason=unsupported-layer"
            log = play("RENDER", "20", [
                ("HSTREAM_PREVIEW channel=program status=ready generation=1 ", "@set-preview-overlays 2 1 1 0"),
                (answered % ("failed", 2, 1, 1, 0, unsupported), "@set-preview-overlays 3 0 0 1"),
                (answered % ("failed", 3, 0, 0, 1, unsupported), "@set-preview-overlays 4 0 0 0"),
                (answered % ("applied", 4, 0, 0, 0, ""), "q"),
            ], ["--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program",
                "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"], shown, patience=300, quiet=45)
            assert any(line.startswith("HSTREAM_HIGH_BIT_DEPTH mode=forced-on ") for line in log), (
                case, "a game without corners did not play on the shared graph")
            assert not any(line.startswith("HSTREAM_RINK_MAP ") for line in log), (
                case, "a launch that is on the shared graph for the selector alone prepared the preview's rink map",
                [line for line in log if line.startswith("HSTREAM_RINK_MAP ")])
            assert scoreboard_corners(config) == zeros, (case, scoreboard_corners(config))
            print(json.dumps(dict(case=case, shared_graph=True, refused_layers=["play", "rink"])), flush=True)
            return

        # A run that is aborted says so. The monitor wakes the run's thread by interrupting the camera source,
        # and what that thread was waiting for is not what the run failed with.
        write_scoreboard_corners(config, wall)
        log = play("FAKE", "20", [(frames(40), lambda found: signal.SIGTERM)], expected=143, patience=300, quiet=45)
        aborted = said(log)
        assert len(aborted) == 1 and ("Program aborted" in aborted[0] or "Program runtime cancelled" in aborted[0]), (
            case, "an aborted run's status", aborted)
        assert not any(interrupted in line for line in log), (case, "an aborted run reported its source's wait")

        # A Save the selector refuses, because the snapshot the page opened on is no longer the game's, is a
        # selection that was not made. The page answers with the selector's sentence; the run says that the
        # selection was not saved, with that sentence, then what it says behind a Cancel, and plays on without
        # a scoreboard to its Stop: its cropper fails with nothing, and nothing is saved.
        clear_scoreboard_corners(config)
        refusal = {}
        changed = "Stitched snapshot changed while the scoreboard selector was open"
        kept = "Scoreboard selection cancelled; keeping previous selection"

        def stale(found):
            code, body = selector(found, "/initial")
            assert code == 200, (case, "the page's draft", code, body[:200])
            now = time.time_ns()
            os.utime(state / "s.png", ns=(now, now))
            refusal["save"] = selector(found, "/save", points=wall)

        played = frames(10)
        log = play("FAKE", "20", [(page, stale), (lambda line: kept in line, None), (played, "q")], quiet=60)
        assert refusal["save"][0] == 500 and changed in refusal["save"][1].decode(errors="replace"), (
            case, "the page took corners for a snapshot that changed, or did not say why", refusal)
        assert not said(log), (case, "a run behind a refused Save failed", said(log))
        unsaved = [index for index, line in enumerate(log) if "Scoreboard selection not saved: " in line]
        assert len(unsaved) == 1 and changed in log[unsaved[0]], (
            case, "the run did not say once that the selection was not saved, with the selector's sentence",
            [log[index].strip() for index in unsaved])
        not_saved = log[unsaved[0]].strip()
        went_on = [index for index, line in enumerate(log) if kept in line]
        assert len(went_on) == 1 and went_on[0] > unsaved[0], (
            case, "the cropper did not go on behind the refusal as behind a Cancel", went_on, unsaved)
        assert sum(1 for line in log if page(line)) == 1, (case, "a selection that was not saved was asked for again")
        assert not any(interrupted in line for line in log), (
            case, "a run behind a refused Save reported its source's wait")
        assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))

        # A game without corners is asked for them at its first picture, and the run knows that from its
        # launch: the cropper takes its lock, reads the game and saves the missing snapshot before it says
        # that a selection has begun. A cropper setting sent again and again from the launch on is refused by
        # name every time, and never waits inside the cropper. An abort then ends the run with the page open.
        (state / "s.png").unlink()
        setting, answers, run = "@set-property " + layers + "=1\n", [], []

        def begin(process):
            run.append(process)
            process.stdin.write(setting)
            process.stdin.flush()

        def flooded(line):
            if line.startswith(("runtime command failed: " + layers, "runtime property " + layers)):
                answers.append(line)
                time.sleep(0.02)
                run[0].stdin.write(setting)
                run[0].stdin.flush()
            return page(line)

        log = play("FAKE", "20", [(flooded, lambda found: signal.SIGTERM)], expected=143, quiet=45, started=begin)
        assert len(answers) > 10 and all(line == busy for line in answers), (
            case, "a cropper setting before the first picture's selection was taken or waited",
            len(answers), [line for line in answers if line != busy][:3])
        assert (state / "s.png").exists(), (case, "the first picture did not become the game's snapshot")
        assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))
        flooded_with = len(answers)

        # The same setting, sent again and again, with a selection asked for before that first picture. The
        # cropper answers the request at the picture and, when the operator declines, asks as it does at a first
        # picture, in the same call: two pages, and no picture between them. The run knows that the first
        # picture is still owed when the first page closes, so the setting is refused by name across both pages
        # and at no time waits inside the cropper for the second. Once that page is declined too the setting is
        # taken, and the run plays without a scoreboard.
        answers.clear()
        run.clear()
        opened, marks = [], []

        def begin_asking(process):
            run.append(process)
            process.stdin.write(asked + "\n" + setting)
            process.stdin.flush()

        def flooding(wanted):
            def match(line):
                if line.startswith(("runtime command failed: " + layers, "runtime property " + layers)):
                    answers.append(line)
                    time.sleep(0.02)
                    run[0].stdin.write(setting)
                    run[0].stdin.flush()
                return wanted(line)
            return match

        def another_page(line):
            found = page(line)
            return found if found and found.group(0) not in [seen.group(0) for seen in opened] else None

        def decline(found):
            marks.append(len(answers))
            code, body = selector(found, "/cancel", post=True)
            assert code == 200, (case, "the page's answer", code, body[:200])

        def first_page(found):
            opened.append(found)
            decline(found)

        def second_page(found):
            opened.append(found)
            marks.append(len(answers))

        log = play("FAKE", "20", [
            (flooding(another_page), first_page),
            (flooding(another_page), second_page),
            # The second page stands open for twenty more answers, each of them the refusal.
            (flooding(lambda line: len(answers) >= marks[1] + 20), lambda found: decline(opened[1])),
            (flooding(lambda line: line == "runtime property " + layers + "=1\n"), None),
            (frames(3), "q"),
        ], patience=300, quiet=90, started=begin_asking)
        assert len(opened) == 2 and log.count(taken) == 1, (case, "a request before the first picture", len(opened))
        assert marks[0] > 0 and all(line == busy for line in answers[:marks[2]]), (
            case, "a cropper setting was taken or waited between the two pages", marks,
            [line for line in answers[:marks[2]] if line != busy][:3])
        assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))
        across_pages = marks[2]

        # A detached run asks nobody and saves nothing. Its first picture leaves the cropper without a
        # selection, and the cropper's settings are taken from then on.
        log = play("FAKE", "20", [(frames(3), "@set-property " + layers + "=0"),
                                  ("runtime property " + layers + "=0\n", "q")],
                   launch_env=dict(env, HSTREAM_PROGRAM_BATCH="1"), patience=300, quiet=45)
        assert not any(page(line) for line in log), (case, "a detached run opened the selector")
        assert scoreboard_corners(config) is None, (case, scoreboard_corners(config))

        # With saved corners: one command that asks for a selection and sets the cropper applies neither. The
        # Pipeline tab's edit of the cropper is refused while the page is open, in the tab's own words. A
        # second request then is the selection that is open. A drawing asked for meanwhile is answered at
        # once and given to the cropper once the page has closed, here while the run is paused.
        write_scoreboard_corners(config, wall)
        watcher = answer(cancel=True, starts_from=wall, command="@inspect-pipeline 1 0 1", leave_open=True)

        def edit(parsed):
            path = next(node["path"] for node in parsed["nodes"] if node["name"] == "playcropper0")
            return "@inspect-set-property 2 0 1 0 %s %s %s" % (token(path), token("player-drawing-layers"), token("1"))

        def edit_refused(parsed):
            assert parsed["message"] == "This run does not change this property", (case, parsed)
            return asked

        log = play("FAKE", "20", [
            (frames(3), "@set-properties playcropper0 scoreboard-reselect=1;" + layers + "=1"),
            (busy, asked),
            (taken, None),
            (page, watcher),
            (inspector("graph", 1), edit),
            (inspector("set-result", 2, "error"), edit_refused),
            (taken, "@process-pause 7"),
            ("HSTREAM_PROCESS_PAUSE status=prepared generation=7\n", "@set-player-drawing 1 1"),
            ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", watcher.finish),
            (held % 1, "@process-resume 7"),
            ("HSTREAM_PROCESS_PAUSE status=resumed generation=7\n", None),
            (frames(5), "q"),
        ], patience=300, quiet=45)
        assert sum(1 for line in log if page(line)) == 1, (case, "the selector opened more than once")
        assert log.count(taken) == 2 and not any(line.startswith("runtime property " + layers) for line in log), (
            case, [line for line in log if line.startswith("runtime ")])
        assert any("Scoreboard selection cancelled; keeping previous selection" in line for line in log), case
        assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))

        # A run of a twentieth of a second, three pairs of this recording, has given the graph all of them
        # when the page opens, and waits at its end for the operator. The drawing it is asked for meanwhile is
        # still given to the cropper.
        last = answer(cancel=True, starts_from=wall, command="@set-player-drawing 1 1", leave_open=True)
        log = play("FAKE", "0.05", [
            (lambda line: True, asked),
            (taken, None),
            (page, last),
            ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", last.finish),
            (held % 1, None),
        ], patience=300)
        completed = sum(1 for line in log if line.startswith("HSTREAM_AMD_FRAME "))
        assert 2 <= completed <= 4, (case, "the run's pairs", completed)
        assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))
        print(json.dumps(dict(case=case, aborted=aborted[0], not_saved=not_saved,
                              refused_before_first_picture=flooded_with, refused_across_two_pages=across_pages,
                              last_pairs=completed)), flush=True)
        return

    assert case == "scoreboard_reselect" and streaming, (case, "the footer's commands need the streaming runner")
    write_scoreboard_corners(config, wall)
    generation = saved_generation()

    # A capture of the preview asked for while the page is open waits as a pause does, for the outputs and not
    # for the operator: the pairs behind the cropper reach no output while the page stands. It is answered at
    # once with the picture the window shows, and the run plays on when the page is answered. It is asked for a
    # second after the page has opened, when every picture that left the cropper ahead of the one it holds has
    # been drawn: the capture then names the last pair the run completed, under the request that armed the
    # channel, and no pair is completed from its answer until the page is answered, two seconds later.
    picture = directory / (case + "-capture.png")
    looker = answer(cancel=True, hold=2, starts_from=wall, command="@capture-preview-frame program %s" % picture,
                    leave_open=True)

    def look(found):
        command = looker(found)
        time.sleep(1)
        return command

    pictured = "runtime preview frame channel=program path=%s width=" % picture
    log = play("RENDER", "20", [
        ("HSTREAM_PREVIEW channel=program status=ready generation=1 ", asked),
        (taken, None),
        (page, look),
        (lambda line: pictured in line, looker.finish),
        (frames(5), "q"),
    ], ["--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program",
        "--options=pipeline.hmaudio.enable=0"], dict(env, HSTREAM_AMD_PREVIEW_OFFSCREEN="1"), patience=300, quiet=45)
    assert picture.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", (case, "the capture wrote no picture")
    named = "runtime preview frame identity channel=program path=%s generation=1 pipeline-pts-ns=" % picture
    identity = [line.split(named)[1] for line in log if named in line]
    at = next(index for index, line in enumerate(log) if pictured in line)
    cancelled = [index for index, line in enumerate(log)
                 if "Scoreboard selection cancelled; keeping previous selection" in line]
    assert len(cancelled) == 1 and at < cancelled[0], (case, "the page's answer", at, cancelled)

    def completed(lines):
        return [int(re.search(r" time-ns=(\d+)", line).group(1))
                for line in lines if line.startswith("HSTREAM_AMD_FRAME ")]

    before = completed(log[:at])
    assert len(identity) == 1 and before, (case, "the capture did not name its picture", identity, len(before))
    assert int(identity[0]) == before[-1] - before[0], (
        case, "the capture is not of the last pair the run completed", identity, before[-3:])
    assert not completed(log[at:cancelled[0]]), (
        case, "a pair was completed while the page stood open", completed(log[at:cancelled[0]]))
    assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))

    # While the page is open the run answers. What would move the graph is refused by name, what the cropper
    # takes without its lock is taken, a pause is prepared, and a Stop ends the run with the corners as saved.
    # A cropper setting sent in one write with the request is refused too: the page is as good as open from the
    # request on, and the setting would otherwise wait inside the cropper for the operator.
    watcher = answer(starts_from=wall, command="@seek 0 1", leave_open=True)
    centre = "playcropper0 scoreboard-position=upper-center"
    log = play("FAKE", "20", [
        (frames(3), asked + "\n@set-property " + layers + "=1"),
        (taken, None),
        (lambda line: line.startswith(("runtime command failed: " + layers, "runtime property " + layers)), None),
        (page, watcher),
        ("HSTREAM_SEEK status=failed generation=1 reason=scoreboard-selection\n", "@set-property " + layers + "=1"),
        (busy, "@set-property " + centre),
        ("runtime property " + centre + "\n", "@set-player-drawing 1 1"),
        ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", "@process-pause 7"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=7\n", "@process-resume 7"),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=7\n", "q"),
    ], patience=300, quiet=45)
    assert log.count(busy) == 2, (case, "a cropper setting was not refused twice", [
        line for line in log if line.startswith("runtime ")])
    assert not any(saved(line) for line in log), (case, "a stopped selection saved")
    assert closed(watcher.page), (case, "the page outlived its run")
    assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))
    answered = sum(1 for line in log if line.startswith("HSTREAM_AMD_FRAME "))

    # A Stop is also read by a run that waits at its end for the operator: one pair, asked for before it.
    last = answer(starts_from=wall, command="q", leave_open=True)
    log = play("FAKE", "0.001", [(lambda line: True, asked), (taken, None), (page, last)], patience=300)
    assert closed(last.page), (case, "the page outlived its run")
    assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))
    finished = sum(1 for line in log if line.startswith("HSTREAM_AMD_FRAME "))
    assert finished == 1, (case, "the pair that waited for the operator was not finished", finished)

    # An abort while the page is open ends the run and leaves the game unclaimed.
    play("FAKE", "20", [(frames(3), asked), (taken, None), (page, lambda found: signal.SIGTERM)], expected=143,
         patience=300, quiet=45)
    assert scoreboard_corners(config) == wall, (case, scoreboard_corners(config))

    # A game nobody chose corners for, in a run of one pair. That run has given the graph everything it has
    # when the operator is asked, and waits at its end for longer than the 30 s it gives the last pairs.
    clear_scoreboard_corners(config)
    play("FAKE", "0.001", [(page, answer(points=wall, hold=32))])
    assert scoreboard_corners(config) == wall and saved_generation() == generation, (
        case, scoreboard_corners(config))

    # A selection replaces the saved corners in the run that asked for it, and the placement then moves the
    # board. Three archives of the same pairs say which board a frame shows.
    limit = "1"
    references = {"wall": reference("wall", limit, wall), "ice": reference("ice", limit, ice),
                  "ice-right": reference("ice-right", limit, ice, "upper-right")}
    video = video_stream(references["wall"])
    count = int(video["nb_frames"])
    board = (int(video["width"]) // 10, int(video["width"]) // 20)
    regions = [(board[0], board[1], 0, 0), (board[0], board[1], int(video["width"]) - board[0], 0)]

    moved = directory / (case + "-moved.mp4")
    place = "playcropper0 scoreboard-position=upper-right"
    # The operator takes 32 s here too, with an archive that has begun: no output's wait runs out meanwhile.
    # The drawing asked for while the page is open is the poses': this run estimates none, so no picture changes.
    operator = answer(points=ice, hold=32, starts_from=wall, command="@set-player-drawing 1 2", leave_open=True)
    cropper = {}

    def cropper_properties(parsed):
        cropper["path"] = next(node["path"] for node in parsed["nodes"] if node["name"] == "playcropper0")
        return "@inspect-properties 2 0 1 0 " + token(cropper["path"])

    def drawn_layers(parsed):
        # The players' drawing asked for while the page was open is the cropper's once the page has closed.
        cropper["layers"] = next(entry["value"] for entry in parsed["properties"]
                                 if entry["name"] == "player-drawing-layers")
        return "@set-property " + place

    log = play("ENCODE_FILE", limit, [
        (frames(5), asked),
        (taken, None),
        (page, operator),
        ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=2\n", operator.finish),
        (saved, None),
        ("HSTREAM_SCOREBOARD_SELECTION status=committed generation=", None),
        (frames(5), "@inspect-pipeline 1 0 1"),
        (inspector("graph", 1), cropper_properties),
        (inspector("properties", 2), drawn_layers),
        ("runtime property " + place + "\n", None),
    ], ["--options=video_out.output_video_path=" + str(moved)], patience=300)
    assert int(cropper["layers"]) == 2, (case, "the drawing asked for while the page was open", cropper)
    committed_for(log, generation)
    states, worst, other = board_states(moved, references, regions)
    chosen = states.index("ice") if "ice" in states else -1
    placed = states.index("ice-right") if "ice-right" in states else -1
    assert 5 <= chosen < placed and states == (
        ["wall"] * chosen + ["ice"] * (placed - chosen) + ["ice-right"] * (count - placed)), (case, states)
    assert scoreboard_corners(config) == ice and saved_generation() == generation, (case, scoreboard_corners(config))
    verify_clip(moved, count)
    print(json.dumps(dict(case=case, frames=count, chosen=chosen, placed=placed, held_frames=answered,
                          draft=operator.draft, nearest=round(worst, 2), other=round(other, 2))), flush=True)


def recording_end(cli, game, start):
    """The synchronized end of the recording, from an unbounded run's first progress record."""
    code, log, reached = run_until(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
         "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"],
        lambda line: line.startswith("HSTREAM_PROGRESS processed_ns="))
    assert reached and code == 143, ("recording end", reached, code, "".join(log)[-2000:])
    assert not any(line.startswith("HSTREAM_TELEMETRY ") for line in log), ("recording end", "recorded telemetry")
    record = next(line for line in log if line.startswith("HSTREAM_PROGRESS processed_ns="))
    total = int(next(word[9:] for word in record.split() if word.startswith("total_ns=")))
    return Decimal(start) + Decimal(total) / 10**9


def telemetry_run(database):
    """The one run a play tracker's database holds: its row, its samples' times, and what was recorded with them."""
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        assert connection.execute("PRAGMA integrity_check").fetchall() == [("ok",)], str(database)
        runs = connection.execute("SELECT game_id, completed, outcome, sample_count FROM runs").fetchall()
        assert len(runs) == 1, (str(database), runs)
        samples = [row[0] for row in connection.execute("SELECT pts_ns FROM frames ORDER BY sample_id")]
        tracks = connection.execute("SELECT count(*) FROM tracks").fetchone()[0]
        program = connection.execute("SELECT count(*) FROM cameras WHERE role = 'program'").fetchone()[0]
        configurations = [
            row[0] if isinstance(row[0], str) else bytes(row[0]).decode()
            for row in connection.execute(
                "SELECT artifact_contents FROM config_events WHERE kind = 'run-configuration'")]
    finally:
        connection.close()
    return runs[0], samples, tracks, program, configurations


def telemetry_case(cli, game, start, directory, case, application):
    """A run that is given a telemetry directory records the play tracker's database there.

    A run that completes closes a complete database: one sample for each pair, at that pair's time. A run that
    is aborted leaves its database marked failed and publishes nothing. `application` is the structural file
    the selected CLI reads when a launch names none.
    """
    path = directory / (case + ".mp4")
    recordings = directory / (case + "-recordings")
    # The database is named by the game name the launch gives it, which is not the game's own here.
    name = "lifecycle-recording"
    detector = "config_infer_yolov8_hockey_fp16.yaml"
    args = [
        cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
        "--options=pipeline.primary-gie.config-file=" + detector,
        "--options=video_out.output_video_path=" + str(path),
        "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + str(recordings),
        "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=" + name,
    ]
    aborted = case == "telemetry_abort"
    if aborted:
        # A limit of twenty seconds, far past the twentieth pair, at which the run is ended.
        code, log, reached = run_until(args + ["-t=20"], lambda line: line.startswith("HSTREAM_AMD_FRAME sequence=19 "))
        assert reached and code == 143 and not path.exists(), (case, reached, code, "".join(log)[-2000:])
    else:
        # The run ends by itself. One that does not is asked to end, so that it releases its claim.
        code, log, _ = run_until(args + ["-t=0.251"], lambda line: False)
        assert code == 0 and path.exists(), (case, code, "".join(log)[-2000:])
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    # The run names its database when it starts it: the first one of that name in this directory.
    announced = [line.split("manifest=", 1)[1].strip() for line in log if line.startswith("HSTREAM_TELEMETRY manifest=")]
    database = recordings / (name + "_telemetry-1.db")
    assert announced == [str(database)] and database.is_file(), (case, announced, sorted(recordings.glob("*")))
    (recorded_game, complete, outcome, sample_count), samples, tracks, program, configurations = telemetry_run(database)
    times = [int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
             for line in log if line.startswith("HSTREAM_AMD_FRAME ")]
    finished = [dict(word.split("=", 1) for word in line.split()[1:])
                for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    assert recorded_game == name and len(configurations) == 1, (case, recorded_game, len(configurations))
    # The run's configuration is stored with it.
    import yaml  # Only the hardware suite reads a recording.
    configuration = yaml.safe_load(configurations[0])
    assert configuration["schema"] == "hstream-run-configuration-v1", (case, configuration["schema"])
    # It says where the launch asked the run to begin, and the time of the first sample: the first pair the run
    # reported, within one period after that start.
    launch = configuration["launch"]
    requested = int(Decimal(start) * 10**9)
    assert launch["start-time-ns"] == requested and launch["first-sample-time-ns"] == times[0], (case, launch, times[:1])
    assert 0 <= times[0] - requested < 10**9 / recording_rate(game), (case, times[0], start)
    # It gives the telemetry directory and name in effect.
    private = configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
    assert private["telemetry-db-dir"] == str(recordings) and private["telemetry-game-id"] == name, (case, private)
    # It names the three configuration files the launch read, and holds each one's text, byte for byte. Which
    # files those are is known here without the archive: the selected CLI's structural file, the detector
    # file this launch named, and the play tracker file, which the saved game names in its own directory or
    # else is the structural file's.
    read = launch["configuration-files"]
    assert set(read) == {"application", "play-tracker", "detector"} and len(set(read.values())) == 3, (case, read)
    assert Path(read["application"]).name == application, (case, read)
    assert Path(read["detector"]).name == detector, (case, read)
    saved = yaml.safe_load((game_root / game / "_hockeymon" / "config.yaml").read_text())
    named = ((saved.get("pipeline") or {}).get("ds-playtracker") or {}).get("config-file")
    if named:
        assert Path(read["play-tracker"]).resolve() == (game_root / game / named).resolve(), (case, read, named)
    else:
        assert Path(read["play-tracker"]).name == "play_tracker_config.yaml", (case, read)
    held = {entry["path"]: entry for entry in configuration["referenced-files"]}
    for role, file in read.items():
        entry = held.get(file)
        assert entry and entry["status"] == "captured", (case, role, file, sorted(held))
        assert entry["contents"].encode() == Path(file).read_bytes() != b"", (case, role, file)
    if aborted:
        assert not finished and (complete, outcome) == (0, "failed"), (case, finished, complete, outcome)
    else:
        frames = int(finished[0]["frames"])
        assert len(finished) == 1 and frames == len(times) > 0, (case, finished, len(times))
        assert (complete, outcome, sample_count) == (1, "end-of-stream", frames), (case, complete, outcome, sample_count)
        # One sample for each pair the run completed, at that pair's time from the first.
        assert samples == [moment - times[0] for moment in times], (case, samples, times)
        assert tracks == int(finished[0]["track-observations"]), (case, tracks, finished)
        # The Program camera's rectangle is recorded with the pairs that have one: some, and no more than all.
        assert 0 < program <= frames, (case, program, frames)
        verify_clip(path, frames)
    print(json.dumps(dict(case=case, exit=code, frames=len(times), samples=len(samples), outcome=outcome,
                          published=path.exists())), flush=True)


def announced_archives(log):
    """What a run said it would write: each archive's kind with its file, codec and size.

    Each sink and each kind is announced once. A second announcement of either is an archive nobody asked for.
    """
    kinds, archives = {}, {}
    for line in log:
        if line.startswith("HSTREAM_OUTPUT type=archive "):
            fields, _, filename = line.rstrip("\n").partition(" path=")
            record = dict(word.split("=", 1) for word in fields.split()[1:])
            assert record["sink"] not in kinds and record["kind"] not in archives, ("announced twice", line)
            kinds[record["sink"]] = record["kind"]
            archives[record["kind"]] = [Path(filename), record["codec"], None]
        elif line.startswith("HSTREAM_AMD_ARCHIVE "):
            record = dict(word.split("=", 1) for word in line.split()[1:])
            assert archives[kinds[record["sink"]]][2] is None, ("sized twice", line)
            archives[kinds[record["sink"]]][2] = (int(record["width"]), int(record["height"]))
    return {kind: tuple(values) for kind, values in archives.items()}


def picture_levels(archive):
    """The mean luma of an archive's first frame and how far it spreads, in 8-bit levels."""
    width, height = 256, 64
    pixels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(archive), "-frames:v", "1", "-vf",
         "scale=%d:%d:flags=area" % (width, height), "-f", "rawvideo", "-pix_fmt", "gray", "-"],
        stdout=subprocess.PIPE, check=True, timeout=120).stdout
    assert len(pixels) == width * height, (str(archive), len(pixels))
    mean = sum(pixels) / len(pixels)
    return mean, (sum((value - mean) ** 2 for value in pixels) / len(pixels)) ** 0.5


def pause_and_resume(args, env=None):
    """A launch that is paused at its twelfth pair, stopped for a second and resumed. Ten pairs on it is paused
    again and, when it acknowledges that, resumed and asked to end in one write. `env` is the launch's
    environment where it is not the clean one.

    Returns its exit status, what it printed, the pairs it reported, how far the exchange got, which is
    `ending` once the run was asked to end, and the pairs it had reported when it acknowledged the second
    pause. The runner prints that acknowledgement after the record of every pair the source was given, so
    the count is the run's own and not how far this reader had come.
    """
    process = subprocess.Popen(args, env=env or clean_environment(), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()

    def send(command):
        process.stdin.write(command + "\n")
        process.stdin.flush()

    log, frames, state, resumed_at, asked_at = [], 0, "running", None, None
    began = time.monotonic()
    try:
        while time.monotonic() - began < 150:
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                break
            log.append(line)
            if line.startswith("HSTREAM_AMD_FRAME "):
                frames += 1
                if frames == 12 and state == "running":
                    send("@process-pause 9")
                    state = "asked"
                elif state == "resumed" and frames >= resumed_at + 10:
                    send("@process-pause 10")
                    state = "asked again"
            elif "HSTREAM_PROCESS_PAUSE status=prepared generation=9" in line and state == "asked":
                # The desktop stops the process when it reads this line.
                os.kill(process.pid, signal.SIGSTOP)
                os.waitpid(process.pid, os.WUNTRACED)
                time.sleep(1)
                os.kill(process.pid, signal.SIGCONT)
                send("@process-resume 9")
                state = "paused"
            elif "HSTREAM_PROCESS_PAUSE status=resumed generation=9" in line and state == "paused":
                resumed_at = frames
                state = "resumed"
            elif "HSTREAM_PROCESS_PAUSE status=prepared generation=10" in line and state == "asked again":
                asked_at = frames
                send("@process-resume 10\nq")
                state = "ending"
        return process.wait(timeout=30), log, frames, state, asked_at
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def stitched_case(cli, game, start, directory, case, filter_options):
    """The stitched archive is the uncropped panorama, in its own shape, as the encoder takes it.

    It is written beside the Program archive, alone, and not at all when the run is aborted. A tone setting
    reaches it once, beside the Program archive or alone, and the Program archive alike.

    The archive's scaling filter is its sink's own, and a sink without one is refused. `filter_options` is what
    a launch must add to name one: nothing where the CLI's own structural file names it, as the opt-in
    binary's does, and the option where it does not, as the standard CLI's does not. There the same launch
    without the option is refused by the sink's name before it writes anything.
    """
    alone = case == "stitched_only"
    aborted = case == "stitched_abort"
    limit = Decimal("0.251")

    def launch(name, filtered=True):
        """A launch's arguments, and the two files they tell it to write."""
        program = directory / (name + "-program.mp4")
        stitched = directory / (name + "-stitched.mp4")
        return [
            cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--start-time=" + start,
            "--enable-sinks=" + ("ENCODE_STITCHED_FILE" if alone else "ENCODE_FILE,ENCODE_STITCHED_FILE"),
            "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
            "--options=video_out.output_video_path=" + str(program),
            "--options=pipeline.sink5.output-file=" + str(stitched),
        ] + (filter_options if filtered else []), program, stitched

    if filter_options and case == "stitched":
        args, program, stitched = launch(case + "-unfiltered", filtered=False)
        code, log, _ = run_until(args + ["-t=" + str(limit)], lambda line: False)
        refusal = "The stitched archive needs a scaling filter: pipeline.sink5.interpolation-method"
        assert code == 1 and any(refusal in line for line in log), (case, code, "".join(log)[-2000:])
        assert not program.exists() and not stitched.exists(), (case, "a refused launch wrote an archive")
        assert not any(line.startswith("HSTREAM_AMD_FRAME ") for line in log), (case, "a refused launch played")

    def run(name, extra):
        """One launch: its exit status, what it printed, and the two files it was told to write."""
        args, program, stitched = launch(name)
        args += extra
        if aborted:
            code, log, reached = run_until(
                args + ["-t=20"], lambda line: line.startswith("HSTREAM_AMD_FRAME sequence=19 "))
            assert reached and code == 143, (name, reached, code, "".join(log)[-2000:])
        else:
            # The run ends by itself. One that does not is asked to end, as an aborted one is, so that it
            # releases its claim.
            code, log, _ = run_until(args + ["-t=" + str(limit)], lambda line: False)
            assert code == 0, (name, code, "".join(log)[-2000:])
        game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (name, "claim left")
        # The launch names no telemetry directory, so it records nothing.
        assert not any(line.startswith("HSTREAM_TELEMETRY ") for line in log), (name, "recorded telemetry")
        return code, log, program, stitched

    code, log, program, stitched = run(case, [])
    # The run announces the panorama and the size the encoder takes it at, then each archive.
    panoramas = [dict(word.split("=", 1) for word in line.split()[1:])
                 for line in log if line.startswith("HSTREAM_AMD_PANORAMA ")]
    assert len(panoramas) == 1, (case, panoramas)
    width, height = int(panoramas[0]["width"]), int(panoramas[0]["height"])
    encoded = (int(panoramas[0]["encoded-width"]), int(panoramas[0]["encoded-height"]))
    # The fit keeps the panorama's shape to the rounding of an even size, and never enlarges it.
    assert 0 < encoded[0] <= width and 0 < encoded[1] <= height and not (encoded[0] | encoded[1]) & 1, (case, panoramas)
    assert abs(encoded[0] * height - encoded[1] * width) <= 2 * max(width, height), (case, panoramas)
    announced = announced_archives(log)
    expected = {"stitched": (stitched, "hevc", encoded)}
    if not alone:
        expected["program"] = (program, "hevc", announced.get("program", (None, None, None))[2])
    assert announced == expected and (alone or announced["program"][2]), (case, announced)
    # The panorama is wider for its height than Program is: it is not a copy of Program.
    assert alone or encoded[0] * announced["program"][2][1] > encoded[1] * announced["program"][2][0], (case, announced)
    finished = [dict(word.split("=", 1) for word in line.split()[1:])
                for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    reported = sum(line.startswith("HSTREAM_AMD_FRAME ") for line in log)
    detail = toned = None
    if aborted:
        assert not finished and not stitched.exists() and not program.exists(), (case, finished)
    else:
        frames = int(finished[0]["frames"])
        assert len(finished) == 1 and frames == reported > 0, (case, finished, reported)
        # As many pairs as the limit takes on the recording's clock.
        assert frames == math.ceil(Fraction(limit) * recording_rate(game)), (case, frames, str(limit))
        assert program.exists() == (not alone), (case, "Program archive")
        sizes = {stitched: encoded} if alone else {stitched: encoded, program: announced["program"][2]}
        for archive, size in sizes.items():
            video = verify_clip(archive, frames)
            assert video["codec_name"] == "hevc" and (int(video["width"]), int(video["height"])) == size, (
                case, str(archive), video["codec_name"], video["width"], video["height"], size)
            # The stitcher's ten-bit panorama, and Program's, are both written as ten-bit HEVC.
            assert video["pix_fmt"] == "yuv420p10le", (case, str(archive), video["pix_fmt"])
        # A picture with detail in it, not one flat value.
        detail = picture_levels(stitched)[1]
        assert detail > 16, (case, "the stitched archive's first frame is flat", detail)
    if not aborted:
        # The same launch with an exposure of 0.3, which is a gain of 2 ** 0.15, about 1.11. The stitcher applies
        # it, so each archive the launch writes is that much brighter than it was, and none by that much twice.
        _, _, bright_program, bright_stitched = run(case + "-exposed", ["--options=video_out.tone.exposure=0.3"])
        pairs = [(bright_stitched, stitched)] if alone else [(bright_program, program), (bright_stitched, stitched)]
        toned = [round(picture_levels(bright)[0] / picture_levels(plain)[0], 3) for bright, plain in pairs]
        assert all(1.07 < gain < 1.16 for gain in toned), (case, "exposure", toned)
    paused = None
    if alone:
        # With the stitched archive alone, no output takes the Program path's picture, and a pause waits for
        # that path's own end. The run is paused, stopped and resumed, and ten pairs on paused again; at that
        # acknowledgement it is resumed and asked to end in one write. It must acknowledge both pauses and
        # the first resume, report at most sixty pairs after the second acknowledgement, and publish as many
        # pictures as the pairs it reported. The count at an acknowledgement is the run's own: every pair
        # the source was given is reported before it. Sixty pairs are a second of video. The launch has a
        # clip end 20 s after its start, so that the run says why it ended: `interrupted` where a stop was
        # requested, `end-boundary` or `source-eos` where it reached its clip end or the recording's end
        # without one.
        args, _, held = launch(case + "-paused")
        status, text, paused, state, asked_at = pause_and_resume(
            args + ["--clip-end-time=" + str(Decimal(start) + 20)])
        assert status == 0 and state == "ending", (case, status, state, "".join(text)[-2000:])
        finished = [line for line in text if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(finished) == 1 and ("frames=%d " % paused) in finished[0], (case, finished, paused)
        assert 22 <= asked_at <= paused <= asked_at + 60, (case, "the run did not end at its stop", asked_at, paused)
        ended = [line.strip().split("reason=", 1)[1] for line in text if line.startswith("HSTREAM_CLIP_RESULT ")]
        assert ended == ["interrupted"], (case, "the run did not end by its stop", ended)
        verify_clip(held, paused)
    print(json.dumps(dict(case=case, exit=code, frames=reported, panorama=[width, height], encoded=list(encoded),
                          detail=None if detail is None else round(detail), exposure=toned,
                          published=stitched.exists(), paused=paused)), flush=True)


def rink_framing_case(cli, game, start, directory, case):
    """Rink-aware framing runs on the game's reviewed rink map and records what it does.

    The game needs a rink map saved for its calibration. The run records its telemetry, where the play tracker
    keeps the camera it framed with beside the one its native policy chose.
    """
    path = directory / (case + ".mp4")
    recordings = directory / (case + "-recordings")
    name = "lifecycle-framing"
    settings = "pipeline.ds-playtracker.private-properties."
    args = [
        cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
        "-t=0.251", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
        "--options=video_out.output_video_path=" + str(path),
        "--options=" + settings + "telemetry-db-dir=" + str(recordings),
        "--options=" + settings + "telemetry-game-id=" + name,
    ]
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    # Framing switched on with every adjustment off is refused, as the NVIDIA application refuses it, and
    # neither the archive nor the recordings directory is made. Both launches name all three adjustments, so
    # neither depends on what the game has saved for them.
    code, log, _ = run_until(
        args + ["--options=" + settings + "rink-camera-enable=1," + settings + "rink-camera-anticipate=0,"
                + settings + "rink-camera-frame-goals=0," + settings + "rink-camera-adaptive-zoom=0"],
        lambda line: False)
    assert code == 1 and "Select a rink-framing adjustment or turn off rink-aware framing" in "".join(log), (
        case, code, "".join(log)[-2000:])
    assert not path.exists() and not recordings.exists(), (case, "a refused run made its archive or recordings")
    # The refusal comes before the run opens an archive, which it would announce.
    assert not any(line.startswith("HSTREAM_OUTPUT type=archive") for line in log), (case, "an archive was opened")
    # All three adjustments. The play tracker prepares the map when it starts, and says that the run's frames
    # are of the map's calibration when the first one arrives.
    code, log, _ = run_until(
        args + ["--options=" + settings + "rink-camera-enable=1," + settings + "rink-camera-anticipate=1,"
                + settings + "rink-camera-frame-goals=1," + settings + "rink-camera-adaptive-zoom=1"],
        lambda line: False)
    assert code == 0 and path.exists(), (case, code, "".join(log)[-2000:])
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    said = [line.split()[1] for line in log if line.startswith("HSTREAM_RINK_CAMERA ")]
    assert said == ["status=prepared", "status=ready"], (case, said)
    database = recordings / (name + "_telemetry-1.db")
    (_, complete, outcome, sample_count), samples, _, program, configurations = telemetry_run(database)
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        roles = dict(connection.execute("SELECT role, count(*) FROM cameras GROUP BY role").fetchall())
        chosen = [row[0] for row in connection.execute(
            "SELECT value FROM config_events WHERE kind = 'rink-camera' AND key = 'settings'")]
        # The samples that have both cameras, and the largest distance between the two: the differences in
        # left, top, width and height, summed.
        paired, apart = connection.execute(
            "SELECT count(*), max(abs(a.left - b.left) + abs(a.top - b.top) + abs(a.width - b.width)"
            " + abs(a.height - b.height))"
            " FROM cameras a JOIN cameras b ON a.run_id = b.run_id AND a.sample_id = b.sample_id"
            " WHERE a.role = 'program' AND b.role = 'program-native'").fetchone()
    finally:
        connection.close()
    times = [int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
             for line in log if line.startswith("HSTREAM_AMD_FRAME ")]
    frames = len(times)
    assert complete == 1 and outcome == "end-of-stream" and sample_count == frames > 0, (
        case, complete, outcome, sample_count, frames)
    # One sample for each pair the run completed, at that pair's time from the first.
    assert samples == [moment - times[0] for moment in times], (case, samples, times)
    # The camera the run framed with is recorded as `program`, and the native policy's beside it: every sample
    # that has one has the other. The settings the play tracker framed with are recorded once.
    assert program > 0 and roles.get("program-native") == program == paired, (case, roles, paired)
    assert chosen == ["anticipate=1;frame-goals=1;adaptive-zoom=1"], (case, chosen)
    # The stored configuration names the directory the play tracker read the map from: this game's.
    import yaml  # Only the hardware suite reads a recording.
    assert len(configurations) == 1, (case, len(configurations))
    private = yaml.safe_load(configurations[0])["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
    assert Path(private["rink-camera-game-directory"]).resolve() == (game_root / game).resolve(), (case, private)
    verify_clip(path, frames)
    print(json.dumps(dict(case=case, exit=code, frames=frames, cameras=roles, apart=apart, settings=chosen[0])),
          flush=True)


def player_drawing_read(case, plain, boxed, debugged, database, frames):
    """What the players' drawing case holds its three archives and its recording to. Returns what it measured.

    `boxed` is the archive of the run that drew the players and recorded `database`. `plain` is the archive of
    the same pairs without drawing, and `debugged` the one with the debug switch.
    """
    video = video_stream(boxed)
    width, height = int(video["width"]), int(video["height"])
    (_, complete, outcome, sample_count), _, _, _, _ = telemetry_run(database)
    assert (complete, outcome, sample_count) == (1, "end-of-stream", frames), (case, complete, outcome, sample_count)
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        canvas = connection.execute("SELECT DISTINCT width, height FROM geometries").fetchall()
        cameras = {sample: box for sample, *box in connection.execute(
            "SELECT sample_id, left, top, width, height FROM cameras WHERE role = 'program'")}
        tracked = {}
        for sample, *box in connection.execute("SELECT sample_id, left, top, width, height FROM tracks"):
            tracked.setdefault(sample, []).append(box)
        counted = dict(connection.execute("SELECT sample_id, track_count FROM frames").fetchall())
        turned = connection.execute(
            "SELECT count(*) FROM replay_frames WHERE edge_rotation_left != 0 OR edge_rotation_right != 0").fetchone()[0]
    finally:
        connection.close()
    # The placing below is of a picture the cropper did not turn, cut from one panorama.
    assert len(canvas) == 1 and turned == 0, (case, canvas, turned)
    assert {sample: len(boxes) for sample, boxes in tracked.items()} == {
        sample: count for sample, count in counted.items() if count}, (case, "the tracks are not the counted ones")
    # The lines are as wide as the cropper draws them: twice the picture's height over 1080.
    tile, level = PLAYER_DRAWING_TILE, PLAYER_DRAWING_LEVEL
    line = 2 * min(max(height / 1080, 0.5), 8)
    columns, rows, differences = tile_levels(boxed, plain, tile, PLAYER_DRAWING_OVER)
    assert len(differences) == frames, (case, len(differences), frames)
    drawn = bare = hidden = players = 0
    least = side_least = 1.0
    drawn_boxes = {}
    for frame, levels in enumerate(differences):
        # The recording's samples are numbered from one, in the order of the archive's frames.
        sample = frame + 1
        boxes = []
        for left, top, across, down in tracked.get(sample, []):
            # A track has the Program camera of its frame, which says where the picture was cut.
            assert sample in cameras, (case, sample, "tracked players and no Program camera")
            camera_left, camera_top, camera_width, camera_height = cameras[sample]
            # The box as the tracker gives it to the cropper: kept inside the panorama.
            right, bottom = min(left + across, canvas[0][0]), min(top + down, canvas[0][1])
            left, top = max(left, 0), max(top, 0)
            boxes.append(((left - camera_left) * width / camera_width, (top - camera_top) * height / camera_height,
                          (right - camera_left) * width / camera_width,
                          (bottom - camera_top) * height / camera_height))
        # A label is 24 pixels high where the picture is 1080 high: six times the line's width.
        shown, worst, unseen, stray, filled = outlined_boxes(levels, columns, rows, tile, boxes, level, 12 * line)
        # Nothing is drawn away from the boxes, so a frame without tracked players is the plain picture. Every
        # tracked player the picture shows has its box: each of its four sides is scored on its own, and at
        # least half of the worst side's points are drawn on. A grey box over a grey part of the picture
        # changes its pixels by less than a changed pixel needs. Nothing is drawn inside a box either: an
        # outline, not a filled rectangle.
        assert not stray, (case, sample, len(boxes), stray[:8], max(levels))
        assert all(share >= 0.5 for share in shown), (case, sample, sorted(shown)[:4])
        # A side of a box can be invisible to this reading where the stroke runs over a part of the picture
        # of its own colour, so the worst side is reported rather than held to the same bar. The synthetic
        # pictures of `amd_program_lifecycle_picture_test` hold it: there a box drawn with two of its four
        # sides reads about a quarter on its worst side, against three quarters over the whole outline.
        side_least = min([side_least] + list(worst)) if worst else side_least
        assert not filled, (case, sample, "a box is filled, not outlined", filled[:4])
        hidden += len(unseen)
        players += len(shown)
        if shown:
            drawn += 1
            least = min(least, min(shown))
            drawn_boxes[sample] = boxes
        elif not boxes:
            bare += 1
    # That the picture is drawn on only where the players are is held above, on every frame: a changed
    # square away from a box is a stray one, and a frame the recording gives no player is a frame where
    # every square is away from a box. What this interval must supply is the other half: one frame whose
    # tracked players are in the picture, or there is no drawing to read at all. How many frames have none
    # is a property of the footage, not of the drawing.
    assert drawn > 0, (case, "no tracked player is in the picture over this interval; the drawing is not "
                       "read at all. Choose a start time whose players the detector finds.", counted, bare)
    # The debug switch adds the play tracker's drawing, which no archive shows: no square of its picture is
    # drawn on beside the players' one.
    _, _, beside = tile_levels(debugged, boxed, tile, PLAYER_DRAWING_OVER)
    apart = max(max(levels) for levels in beside)
    assert apart <= level, (case, "the debug switch changed the archive", apart)
    # Which of the two archives carries the boxes. The differences above are the same either way, so the
    # strokes are read as colour: the cropper draws each box in a colour of the players' palette, and the ice
    # and the boards under it are near grey. The top stroke of one box, in both archives, as the mean distance
    # between a pixel's greatest and least of red, green and blue. Every drawn box is a candidate, widest
    # first within its frame, and the first whose strip is wide enough and inside the picture is read: how
    # wide a box the interval holds is a property of the footage, and a short one holds few.
    coloured, candidates = None, 0
    for sample, boxes in sorted(drawn_boxes.items()):
        for box in sorted(boxes, key=lambda box: box[0] - box[2]):
            candidates += 1
            left, top, right, _ = (int(round(value)) for value in box)
            # Even sides and even offsets: the crop of a 4:2:0 picture rounds an odd one, and the reading
            # below counts on the size it asked for.
            at_left, at_top = max(left, 0) & ~1, max(0, int(top - line)) & ~1
            strip = ((min(right, width) - at_left) & ~1, (int(2 * line) + 2) & ~1, at_left, at_top)
            if strip[0] < 8 * tile or strip[1] < 2 or at_top + strip[1] > height or at_left + strip[0] > width:
                continue

            def saturation(archive):
                frame = region_pixels(archive, strip)[sample - 1]
                return sum(max(frame[at:at + 3]) - min(frame[at:at + 3]) for at in range(0, len(frame), 3)) / (
                    len(frame) / 3)

            coloured = (saturation(boxed), saturation(plain))
            break
        if coloured:
            break
    assert coloured, (case, "no drawn box of this interval is wide enough to read its colour; choose a longer "
                      "interval or a start time with a player nearer the camera", candidates, drawn, players)
    # The strip is ten pixels tall over a line of four, so the drawn one is about twice as coloured as the
    # picture under it rather than many times: 9.3 against 4.6 on the fixture this runs against. The bound
    # sits at 7.4, a fifth below the drawn reading, and the other order fails it by far.
    assert coloured[0] > 1.4 * coloured[1] + 1, (case, "the plain archive carries the strokes", coloured)
    return dict(case=case, frames=frames, drawn=drawn, bare=bare, boxes=players, least=round(least, 3),
                side_least=round(side_least, 3), hidden=hidden, debug=apart,
                coloured=[round(value, 1) for value in coloured])


def player_drawing_case(cli, game, start, directory, case):
    """A run asked to draw the tracked players draws each one's box on the Program picture, and nothing else.

    Three runs of the same quarter second: a plain one, one with the players' switch, and one with the debug
    switch, which also turns on the play tracker's drawing and the cropper's play tracking. The second records
    its telemetry, which says which players were tracked on each frame, where, and which part of the panorama
    the Program picture showed.
    """
    import yaml  # Only the hardware suite reads a saved game.
    recordings = directory / (case + "-recordings")
    name = "lifecycle-drawing"
    settings = "pipeline.ds-playtracker.private-properties."
    plain, boxed, debugged = (directory / (case + "-" + kind + ".mp4") for kind in ("plain", "players", "debug"))
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    # A drawing switch the game or the operator saved for the cropper itself outranks the canonical ones the
    # launches name: its private property wins across layers, and its own key wins at this one. The case is
    # about the canonical mapping, so it requires a game and a home that leave those keys to it.
    for saved in (game_root / game / "_hockeymon" / "config.yaml", Path.home() / ".hstream" / "hstream.yaml",
                  Path.home() / ".config" / "hstream-ui" / "defaults.yaml"):
        if not saved.exists():
            continue
        cropper = ((yaml.safe_load(saved.read_text()) or {}).get("pipeline") or {}).get("hmplaycropper") or {}
        held = [where + "." + key
                for where, group in (("", cropper), (".properties", cropper.get("properties") or {}),
                                     (".private-properties", cropper.get("private-properties") or {}))
                for key in group
                if str(key).replace("_", "-") in ("plot-player-tracking", "plot-play-tracking")]
        assert not held, (case, "pipeline.hmplaycropper" + " and ".join(held) + " in " + str(saved) +
                          " would decide the drawing instead of the canonical switches")

    def run(path, extra):
        code, log, _ = run_until(
            [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE",
             "--start-time=" + start, "-t=0.251",
             "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
             "--options=video_out.output_video_path=" + str(path),
             # The three canonical switches are named by every launch, so none depends on what the game
             # saved. The placing below reads the Program picture as the camera's rectangle cut from the
             # panorama and not turned, so the crop and the fixed-edge angle are named too.
             "--options=plot.debug_play_tracker=false,plot.plot_moving_boxes=false,"
             "plot.plot_individual_player_tracking=false",
             "--options=apply_camera.crop_output_image=true",
             "--options=rink.camera.fixed_edge_rotation_angle=0"] + extra,
            lambda line: False)
        assert code == 0 and path.exists(), (case, str(path), code, "".join(log)[-2000:])
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
        return sum(1 for line in log if line.startswith("HSTREAM_AMD_FRAME "))

    frames = run(plain, [])
    assert run(boxed, ["--options=plot.plot_individual_player_tracking=true",
                       "--options=" + settings + "telemetry-db-dir=" + str(recordings),
                       "--options=" + settings + "telemetry-game-id=" + name]) == frames > 0, (case, frames)
    assert run(debugged, ["--options=plot.debug_play_tracker=true"]) == frames, (case, frames)
    for archive in (plain, boxed, debugged):
        verify_clip(archive, frames)
    print(json.dumps(player_drawing_read(case, plain, boxed, debugged,
                                         recordings / (name + "_telemetry-1.db"), frames)), flush=True)


def dialogue(args, env, steps, limit=200, quiet=None, started=None):
    """Run a launch as the desktop does: read what it prints, and answer each expected line with the next command.

    A step is a pair. Its first part says which line the step waits for: a text the line begins with, or a
    function of the line that returns something true for it. The desktop anchors what it reads at the start
    of a line, so a text is matched there and nowhere else; one that ends in a newline is the whole line,
    which is how a value is held to the one that was asked for. Its second part is the command to send then:
    a text, a function of what the first part returned, or nothing; a signal's number is sent to the run as
    that signal. Returns the exit code, the lines printed, and the number of steps taken. A run that is still
    alive at the limit is ended. With `quiet`, so is a run that, once its first step is taken, lets that many
    seconds pass without taking the next or, after the last, without ending: a run that has stopped answering
    is then known in seconds. `started` is given the process once it runs, for a case that writes to the run
    between its steps.
    """
    process = subprocess.Popen(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1)
    if started:
        started(process)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    log, step, began = [], 0, time.monotonic()
    taken = began
    try:
        while time.monotonic() - began < limit:
            if quiet is not None and step and time.monotonic() - taken > quiet:
                # Killed, so that its exit code is none a case expects.
                process.kill()
                break
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                break
            log.append(line)
            if step == len(steps):
                continue
            expected, answer = steps[step]
            found = line.startswith(expected) if isinstance(expected, str) else expected(line)
            if not found:
                continue
            command = answer(found) if callable(answer) else answer
            if isinstance(command, int):
                process.send_signal(command)
            elif command:
                process.stdin.write(command + "\n")
                process.stdin.flush()
            step += 1
            taken = time.monotonic()
        code = process.wait(timeout=30)
        return code, log, step
    except BaseException:
        print("".join(log), file=sys.stderr)
        raise
    finally:
        if process.poll() is None:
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


def runtime_controls_case(cli, game, start, directory, case):
    """A running graph takes the desktop's property commands, its player drawing and its Pipeline tab.

    Short archives first, of the same pairs: a plain one, one whose launch is given a tone command before it
    reads its first pair, one given the players' drawing command the same way, and one launched with the
    players' switch. Then a run that writes nothing, long enough to be talked to: each step waits for one
    answer and sends the next command, as the desktop does.
    """
    detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))

    def archive(path, commands, extra=(), exposure=0):
        done = subprocess.run(
            [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
             "-t=0.1", detector, "--options=video_out.output_video_path=" + str(path),
             # The launch names the exposure and the drawing switches, so that the measures below do not depend
             # on what the game saved.
             "--options=video_out.tone.exposure=" + str(exposure),
             "--options=plot.debug_play_tracker=false,plot.plot_moving_boxes=false,"
             "plot.plot_individual_player_tracking=false", *extra],
            env=clean_environment(), input=commands, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            timeout=300)
        assert done.returncode == 0 and path.exists(), (case, str(path), done.returncode, done.stdout[-2000:])
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
        return done.stdout

    plain, toned = directory / (case + "-plain.mp4"), directory / (case + "-toned.mp4")
    launched = directory / (case + "-launched.mp4")
    archive(plain, "")
    # The exposure sent to the running graph is the one the launch would have set. The command is read
    # before the first pair, so the two archives are of the same pictures, and what the exposure does to
    # this footage, which is clipped at the top like any other, is measured by the pair rather than
    # assumed. The run without it is the control: the tone must do something here, or the pair proves
    # nothing.
    said = archive(toned, "@set-properties hmstitcher0 exposure=0.3\n")
    assert "runtime property hmstitcher0 exposure=0.3\n" in said, (case, said[-2000:])
    archive(launched, "", exposure=0.3)
    levels = {name: picture_levels(path)[0] for name, path in
              (("plain", plain), ("toned", toned), ("launched", launched))}
    gain = levels["toned"] / levels["plain"]
    assert levels["launched"] - levels["plain"] > 1, (case, "the exposure does not show in this footage", levels)
    assert abs(levels["toned"] - levels["launched"]) < 0.25 * (levels["launched"] - levels["plain"]), (
        case, "the exposure sent to the running graph is not the one the launch sets", levels)

    # The players' drawing sent to a running graph draws what the launch's switch draws. One run is told to
    # draw the boxes before it reads its first pair, and records its telemetry. Another is launched with the
    # players' switch. The first run's archive is held to its own recording's boxes, and to the second's.
    recordings = directory / (case + "-recordings")
    name = "lifecycle-controls"
    settings = "pipeline.ds-playtracker.private-properties."
    told, switched = directory / (case + "-told.mp4"), directory / (case + "-switched.mp4")
    said = archive(told, "@set-player-drawing 1 1\n",
                   ["--options=" + settings + "telemetry-db-dir=" + str(recordings),
                    "--options=" + settings + "telemetry-game-id=" + name])
    assert "HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n" in said, (case, said[-2000:])
    archive(switched, "", ["--options=plot.plot_individual_player_tracking=true"])
    frames = int(video_stream(plain)["nb_frames"])
    for path in (toned, launched, told, switched):
        verify_clip(path, frames)
    boxes = player_drawing_read(case, plain, told, switched, recordings / (name + "_telemetry-1.db"), frames)

    prefix = "HSTREAM_PIPELINE_INSPECTOR "

    def record(kind, request, status="ok", session=(0, 1)):
        """A step's first part: the inspector's record of that kind, request and session, parsed.

        The desktop keeps a record only while it belongs to the session it asked in, so the stage and the
        generation are part of what is waited for. A stale answer carries the session of the request that
        was refused.
        """
        def match(line):
            if not line.startswith(prefix):
                return None
            parsed = json.loads(line[len(prefix):])
            wanted = parsed["version"] == 1 and parsed["kind"] == kind and parsed["requestId"] == request
            if not (wanted and parsed["status"] == status):
                return None
            # A run opens one session record per session and nothing distinguishes them but the session
            # itself, so that one is waited for. Every other record answers one request, and a session
            # other than the one asked in is a failure of this step rather than of a later one.
            if kind == "session":
                return parsed if (parsed["stage"], parsed["generation"]) == session else None
            assert (parsed["stage"], parsed["generation"]) == session, (case, kind, request, parsed)
            return parsed
        return match

    def token(text):
        return base64.b64encode(text.encode()).decode()

    found = {}

    def stale(parsed, command):
        """A step's second part for a stale answer: hold its message, then send the next command.

        An answer callable that returns something false advances the step without sending anything, and the
        run then stalls at the step after this one. Assert instead, so the step that was wrong is named.
        """
        assert parsed["message"].startswith("Stale pipeline inspector"), (case, parsed)
        return command

    def graph(parsed):
        # The three shared elements are in the graph under the names the desktop addresses, and are linked.
        nodes = {node["name"]: node for node in parsed["nodes"]}
        assert {"hmstitcher0", "dsplaytracker0", "playcropper0"} <= set(nodes), (case, sorted(nodes))
        assert all(node["id"] == "0:" + node["path"] and node["appIndex"] == 0 for node in nodes.values()), case
        linked = {edge["source"] for edge in parsed["edges"]} | {edge["sink"] for edge in parsed["edges"]}
        assert {nodes[name]["id"] for name in ("hmstitcher0", "dsplaytracker0", "playcropper0")} <= linked, case
        found["stitcher"] = nodes["hmstitcher0"]["path"]
        found["nodes"] = len(nodes)
        return "@inspect-properties 2 0 1 0 " + token(found["stitcher"])

    def exposure(parsed, value=None):
        listed = {entry["name"]: entry for entry in parsed["properties"]}
        entry = listed["exposure"]
        assert entry["kind"] == "float" and entry["applyMode"] == "playing" and entry["editable"], (case, entry)
        assert value is None or abs(float(entry["value"]) - value) < 1e-6, (case, entry["value"], value)
        return listed

    def first_properties(parsed):
        listed = exposure(parsed, 0)
        # A text property is listed, is not sent, and is not offered for editing.
        assert listed["config-file"]["value"] == "[redacted]" and not listed["config-file"]["editable"], case
        return "@inspect-set-property 3 0 1 0 %s %s %s" % (token(found["stitcher"]), token("exposure"), token("0.5"))

    properties = "@inspect-properties %d 0 %d 0 "
    steps = [
        # The run says its precision, which tells the desktop that the tone controls are the stitcher's.
        ("HSTREAM_HIGH_BIT_DEPTH mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0\n", None),
        (record("session", 0), "@inspect-pipeline 1 0 1"),
        (record("graph", 1), graph),
        (record("properties", 2), first_properties),
        (record("set-result", 3), lambda parsed: (properties % (4, 1)) + token(found["stitcher"])),
        # The Pipeline tab's set is what the element then holds. A batch of two is acknowledged one by one.
        (record("properties", 4),
         lambda parsed: exposure(parsed, 0.5) and "@set-properties hmstitcher0 exposure=0.2;hmstitcher0 shadow-lift=10"),
        ("runtime property hmstitcher0 exposure=0.2\n", None),
        ("runtime property hmstitcher0 shadow-lift=10\n", "@set-properties hmstitcher0 exposure=0.1;hmstitcher0 nothing=1"),
        # A batch with a property the element does not have changes nothing.
        ("runtime command failed: hmstitcher0 nothing", (properties % (5, 1)) + token("x")),
        (record("properties", 5, "error"), lambda parsed: (properties % (6, 1)) + token(found["stitcher"])),
        (record("properties", 6),
         lambda parsed: exposure(parsed, 0.2) and "@set-property playcropper0 exposure=0.4"),
        # A tone edit the desktop addresses to the cropper is applied to the stitcher, which is where
        # this run holds the tone. The answer names the element the command named, which is what the
        # desktop matches its own pending edit against, and the stitcher reads the new value.
        ("runtime property playcropper0 exposure=0.4\n", lambda _: (properties % (11, 1)) + token(found["stitcher"])),
        (record("properties", 11),
         lambda parsed: exposure(parsed, 0.4) and "@set-property hmstitcher0 exposure=0.2"),
        # The scoreboard's corners are the selector's to save, not a command's, and a value outside the
        # property's range is refused.
        ("runtime property hmstitcher0 exposure=0.2\n",
         "@set-property playcropper0 scoreboard-perspective-polygon=1,1,9,1,9,5,1,5"),
        ("runtime command failed: playcropper0 scoreboard-perspective-polygon", "@set-property hmstitcher0 exposure=9"),
        ("runtime command failed: hmstitcher0 exposure", "@set-property dsplaytracker0 dynamic-acceleration-scaling=1.5"),
        ("runtime property dsplaytracker0 dynamic-acceleration-scaling=1.5\n", "@set-player-drawing 1 1"),
        ("HSTREAM_PLAYER_DRAWING status=applied generation=1 layers=1\n", "@set-player-drawing 1 0"),
        ("HSTREAM_PLAYER_DRAWING status=failed generation=1 layers=0 reason=stale-generation\n",
         "@inspect-pipeline 7 0 9"),
        (record("graph", 7, "error", (0, 9)),
         lambda parsed: stale(parsed, "@seek 0 1")),
        # A seek replaces the cameras' elements, and the tab's next session says so. The last session's
        # requests are stale, and the stitcher keeps what it was told.
        ("HSTREAM_SEEK status=ok generation=1 position_ns=", None),
        (record("session", 0, session=(0, 2)), "@inspect-pipeline 8 0 1"),
        (record("graph", 8, "error", (0, 1)),
         lambda parsed: stale(parsed, "@inspect-pipeline 9 0 2")),
        (record("graph", 9, session=(0, 2)), lambda parsed: (properties % (10, 2)) + token(
            {node["name"]: node["path"] for node in parsed["nodes"]}["hmstitcher0"])),
        (record("properties", 10, session=(0, 2)), lambda parsed: exposure(parsed, 0.2) and "q"),
    ]
    code, log, taken = dialogue(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start, "-t=20",
         detector, "--options=video_out.tone.exposure=0"], clean_environment(), steps)
    assert taken == len(steps), (case, "the run stopped answering at step", taken, "".join(log)[-3000:])
    played = sum(1 for line in log if line.startswith("HSTREAM_AMD_FRAME "))
    assert code == 0 and played > 0, (case, code, played)
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    print(json.dumps(dict(case=case, exit=code, frames=played, steps=taken, gain=round(gain, 3),
                          nodes=found["nodes"], boxes=boxes["boxes"], drawn=boxes["drawn"])), flush=True)


def seek_camera_case(cli, game, start, directory, case):
    """At a seek the camera comes from a recording of the game that fits, and the run says which.

    A first run records one second of telemetry under the game's own name. Its database is put into the game's
    directory under a recording's name, with a version above any the game has, for the length of this case. A
    second run, which writes nothing, starts one second earlier and is sent three seeks: into the recording,
    before its beginning, and past its end. The case reads what the run says of each. It does not read the
    camera after a seek: a run that seeks records nothing.
    """
    detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    recordings = directory / (case + "-recordings")
    settings = "pipeline.ds-playtracker.private-properties."
    code, log, _ = run_until(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start, "-t=1",
         detector, "--options=" + settings + "telemetry-db-dir=" + str(recordings),
         "--options=" + settings + "telemetry-game-id=" + game],
        lambda line: False)
    recorded = recordings / (game + "_telemetry-1.db")
    assert code == 0 and recorded.is_file(), (case, code, "".join(log)[-2000:])
    (_, complete, outcome, samples), _, _, _, _ = telemetry_run(recorded)
    assert (complete, outcome) == (1, "end-of-stream") and samples > 30, (case, complete, outcome, samples)
    # The name is a recording's, one version past the game's newest, so the seed tries it first. It is not
    # given an arbitrarily high version: `publication::next_generation` numbers every later artifact of
    # this game from the highest it finds here, so one left behind by a case that was killed would
    # renumber the game's archives for ever. One version costs one version. A leftover from a killed run
    # is not replaced: the next invocation counts it and takes the version above it, and because it is a
    # complete one-second recording of this game it would be the first candidate a later seek tries.
    newest = 0
    for existing in (game_root / game).glob(game + "_telemetry-*.db"):
        version = existing.stem.rsplit("-", 1)[-1]
        if version.isdigit():
            newest = max(newest, int(version))
    published = game_root / game / (game + "_telemetry-%d.db" % (newest + 1))
    earlier = Decimal(start) - 1
    assert earlier >= 0, "The case needs a start of at least one second"
    took = "HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=" % published
    passed = "HSTREAM_SEEK_TRACKER skipped=%s reason=" % published
    kept = "HSTREAM_SEEK_TRACKER source=last-position"
    steps = [
        ("HSTREAM_AMD_FRAME sequence=3 ", "@seek 1500000000 1"),
        # A place half a second into the recording: the recording's camera is taken.
        (took, None),
        ("HSTREAM_SEEK status=ok generation=1 position_ns=", "@seek 0 2"),
        # The run's own start is a second before the recording's beginning: no recording has that place.
        (passed + "it began after the position", None),
        (kept, None),
        ("HSTREAM_SEEK status=ok generation=2 position_ns=", "@seek 8000000000 3"),
        # A place six seconds past the recording's end, which is one second long from the first run's start: the recording has no sample there.
        (passed, None),
        (kept, None),
        ("HSTREAM_SEEK status=ok generation=3 position_ns=", "q"),
    ]
    try:
        shutil.copyfile(recorded, published)
        code, log, taken = dialogue(
            [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
             "--start-time=" + str(earlier), "-t=20", detector], clean_environment(), steps)
    finally:
        published.unlink(missing_ok=True)
    assert taken == len(steps), (case, "the run stopped answering at step", taken, "".join(log)[-3000:])
    assert code == 0, (case, code)
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    said = [line.rstrip("\n") for line in log if line.startswith("HSTREAM_SEEK_TRACKER ")]
    # Each seek is answered once: three records that say where the camera came from, the first of them the
    # recording. No other recording of the game was taken.
    sources = [line for line in said if " source=" in line]
    assert len(sources) == 3 and sources[0].startswith(took) and sources[1:] == [kept, kept], (case, said)
    reasons = [line[len(passed):] for line in said if line.startswith(passed)]
    assert len(reasons) == 2 and reasons[0] == "it began after the position" and reasons[1], (case, said)
    print(json.dumps(dict(case=case, exit=code, samples=samples, steps=taken, past=reasons[1],
                          others=len([line for line in said if " skipped=" in line]) - 2)), flush=True)


def detector_interval_case(cli, game, start, directory, case):
    """A detector with an interval of one reads every other pair, and the tracker carries its tracks over the rest.

    The run records its telemetry, which holds for each sample how many detections the detector gave and how
    many tracks the tracker had.
    """
    path = directory / (case + ".mp4")
    recordings = directory / (case + "-recordings")
    name = "lifecycle-interval"
    settings = "pipeline.ds-playtracker.private-properties."
    code, log, _ = run_until(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE", "--start-time=" + start,
         "-t=0.251", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
         "--options=video_out.output_video_path=" + str(path), "--options=pipeline.primary-gie.interval=1",
         "--options=" + settings + "telemetry-db-dir=" + str(recordings),
         "--options=" + settings + "telemetry-game-id=" + name],
        lambda line: False)
    assert code == 0 and path.exists(), (case, code, "".join(log)[-2000:])
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    database = recordings / (name + "_telemetry-1.db")
    (_, complete, outcome, frames), _, _, _, _ = telemetry_run(database)
    assert (complete, outcome) == (1, "end-of-stream") and frames >= 8, (case, complete, outcome, frames)
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        counted = connection.execute(
            "SELECT sample_id, detection_count, track_count FROM frames ORDER BY sample_id").fetchall()
    finally:
        connection.close()
    assert [sample for sample, _, _ in counted] == list(range(1, frames + 1)), (case, counted)
    # Every other pair is passed by. Which of the two the first sample is comes from the graph, not from
    # this setting, so the phase is read from the first sample that carries detections rather than
    # assumed: a pair the detector read may find nobody, but a pair it passed by can have no detection
    # at all, and the two kinds alternate.
    phase = next((sample % 2 for sample, detections, _ in counted if detections), None)
    assert phase is not None, (case, "no sample of this interval carries a detection", counted)
    read = [detections for sample, detections, _ in counted if sample % 2 == phase]
    passed_by = [detections for sample, detections, _ in counted if sample % 2 != phase]
    assert max(passed_by) == 0 and max(read) > 0, (case, counted)
    # The tracker has its tracks from the second pair it was given detections for, and keeps them over each
    # pair after that, read or passed by.
    kept = [tracks for sample, _, tracks in counted if sample >= 4]
    assert kept and min(kept) > 0, (case, counted)
    verify_clip(path, frames)
    print(json.dumps(dict(case=case, exit=code, frames=frames, read=len(read), passed=len(passed_by),
                          tracks=[min(kept), max(kept)])), flush=True)


def progress_screen_case(cli, game, start, directory, case, streaming):
    """`--progress-ui` draws the terminal screen where stderr is a terminal, and says so where it is not.

    The run writes nothing and is half a second long. It is launched twice: on pipes, and on a pseudo-terminal
    of 140 columns and 50 rows, whose output is everything the screen drew. Both runners draw the rows; the
    graph panel is the streaming runner's, which is the one with a graph to show.
    """
    args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
            "-t=0.5", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
            "--progress-ui", "--progress-ui-refresh-ms=100"]
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    # On pipes there is no screen. The run says why and prints its records as it does without the option.
    code, log, _ = run_until(args, lambda line: False)
    assert code == 0, (case, code, "".join(log)[-2000:])
    assert any(line.startswith("--progress-ui could not take the terminal") for line in log), (case, "no notice")
    plain = sum(1 for line in log if line.startswith("HSTREAM_PROGRESS processed_ns="))
    assert plain > 0 and any(line.startswith("HSTREAM_AMD_COMPLETE ") for line in log), (case, plain)
    # On a terminal the screen is drawn.
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 50, 140, 0, 0))
    environment = clean_environment()
    environment["TERM"] = "xterm"
    process = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=slave, env=environment, close_fds=True)
    os.close(slave)
    drawn, began = b"", time.monotonic()
    try:
        while time.monotonic() - began < 240:
            ready, _, _ = select.select([master], [], [], 0.2)
            if ready:
                try:
                    chunk = os.read(master, 65536)
                except OSError:
                    # The terminal's other side is closed: the run has ended.
                    break
                if not chunk:
                    break
                drawn += chunk
            elif process.poll() is not None:
                break
        code = process.wait(timeout=30)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)
    text = drawn.decode(errors="replace")
    assert code == 0, (case, code, text[-2000:])
    assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    # The screen's title is the game. Its rows are the NVIDIA application's, and its graph panel names the
    # elements of this runner's graph.
    for shown in PROGRESS_SCREEN_SHOWS + (game,):
        assert shown in text, (case, "the screen never drew", shown, text[-1500:])
    for shown in PROGRESS_SCREEN_GRAPH:
        assert (shown in text) == streaming, (case, "the graph panel", shown, streaming, text[-1500:])
    # No notice this time: the screen started.
    assert "--progress-ui could not take the terminal" not in text, (case, "the screen did not start")

    # A run interrupted while the screen holds the terminal puts it back. The interrupt is sent once the
    # screen has drawn, which on this runner is before the first pair: at that point the run's own
    # handlers may not be installed yet, and only the screen's own put the terminal back.
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 50, 140, 0, 0))
    process = subprocess.Popen(args, stdin=slave, stdout=slave, stderr=slave, env=environment, close_fds=True)
    os.close(slave)
    interrupted, sent, began = b"", False, time.monotonic()
    try:
        while time.monotonic() - began < 240:
            ready, _, _ = select.select([master], [], [], 0.2)
            if ready:
                try:
                    chunk = os.read(master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                interrupted += chunk
            elif process.poll() is not None:
                break
            # The alternate screen is entered, so the terminal is the screen's to put back.
            if not sent and b"\x1b[?1049h" in interrupted:
                sent = True
                process.send_signal(signal.SIGINT)
        process.wait(timeout=60)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)
    assert sent, (case, "the screen never took the terminal", interrupted[-800:])
    assert b"\x1b[?1049l" in interrupted, (case, "the alternate screen was not left", interrupted[-800:])
    assert b"\x1b[?25h" in interrupted, (case, "the cursor was not put back", interrupted[-800:])
    claim = game_root / game / "_hockeymon" / "game-operation.yaml"
    assert not claim.exists(), (case, "the interrupted run left its claim")
    print(json.dumps(dict(case=case, exit=code, records=plain, drawn=len(drawn),
                          interrupted=len(interrupted), claim_left=False)), flush=True)


def rink_map_panel(width, height, length, across):
    """Where the compact rink map is drawn at the upper right of a picture, as `RinkMiniMap` places it.

    Returns the panel's rectangle, the rink's rectangle inside it, both as left, top, right, bottom, and the
    drawing's scale. `length` and `across` are the rink's two dimensions.
    """
    factor = 0.75
    rink_width = min(width * 0.29 * factor, height * 0.25 * factor * length / across, width * 400 / 448,
                     height * 400 / (400 * across / length + 80))
    scale = rink_width / 400
    rink_height = rink_width * across / length
    margin, header, footer = 12 * scale, 24 * scale, 20 * scale
    left, top = width - rink_width - 2 * margin, margin
    panel = (left - margin, top, left + rink_width + margin, top + rink_height + header + footer + margin)
    return panel, (left, top + header, left + rink_width, top + header + rink_height), scale


def rink_map_case(cli, game, start, directory, case, streaming, filter_options):
    """The game's reviewed rink map is drawn in the corner of every archive, on every frame, and nowhere else.

    The game needs a rink map saved for its calibration. The same launch runs with the map switched off and on,
    and each archive of the second is compared with its counterpart of the first. `filter_options` names the
    stitched archive's scaling filter where the CLI's own structural file does not, as in `stitched_case`.
    """
    import yaml  # Only the hardware suite reads a saved game.
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    saved = game_root / game / "_hockeymon" / "rink-map.yaml"
    assert saved.exists(), "The rink-map case needs a game with a reviewed rink map: " + str(saved)
    length, across, blue = yaml.safe_load(saved.read_text())["dimensions_m"][:3]
    # The streaming runner draws on every archive it writes: Program's ten-bit one, the eight-bit mobile copy and
    # the stitched panorama. The default runner is given Program's alone.
    kinds = {"program": "ENCODE_FILE"}
    if streaming:
        kinds.update({"program-mobile": "ENCODE_PROGRAM_MOBILE_FILE", "stitched": "ENCODE_STITCHED_FILE"})

    def run(name, enabled):
        paths = {kind: directory / ("%s-%s.mp4" % (name, kind)) for kind in kinds}
        args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--start-time=" + start, "-t=0.1",
                "--enable-sinks=" + ",".join(kinds.values()),
                "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
                "--options=video_out.output_video_path=" + str(paths["program"]),
                "--options=output.rink-map.enable=" + ("true" if enabled else "false"),
                "--options=output.rink-map.size=compact,output.rink-map.position=upper-right"]
        if streaming:
            args += ["--options=pipeline.sink7.output-file=" + str(paths["program-mobile"]),
                     "--options=pipeline.sink5.output-file=" + str(paths["stitched"])] + filter_options
        code, log, _ = run_until(args, lambda line: False)
        assert code == 0 and all(path.exists() for path in paths.values()), (name, code, "".join(log)[-2000:])
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (name, "claim left")
        # A map that could not be drawn says so. Neither run may.
        said = [line.strip() for line in log if line.startswith("HSTREAM_OUTPUT_RINK_MAP ")]
        assert not said, (name, said)
        return paths

    plain, mapped = run(case + "-off", False), run(case + "-on", True)
    tile = 48
    measured = {}
    for kind in kinds:
        video = video_stream(mapped[kind])
        width, height = int(video["width"]), int(video["height"])
        panel, rink, scale = rink_map_panel(width, height, length, across)
        # Nowhere else: a square that lies wholly outside the panel never differs between the two runs.
        columns, rows, least, greatest = tile_differences(mapped[kind], plain[kind], tile)
        outside = max(greatest[row * columns + column] for row in range(rows) for column in range(columns)
                      if (column + 1) * tile <= panel[0] or column * tile >= panel[2] or row * tile >= panel[3])
        # The panel's ground is nearly white on every frame: the lower part of the rink's rectangle, between the
        # centre line and the right blue line, where nothing but tracked players is drawn.
        # Regions have even sizes and places: the archives are 4:2:0, and a crop is rounded to that.
        def even(value):
            return int(value) // 2 * 2
        middle, line = (rink[0] + rink[2]) / 2, (rink[2] - rink[0]) * blue / length
        low, rows_high = even(rink[1] + 0.72 * (rink[3] - rink[1])), even(0.2 * (rink[3] - rink[1]))
        clear = (even(line - 8 * scale), rows_high, even(middle + 4 * scale), low)
        ground = (245, 250, 255)
        white = colour_share(mapped[kind], clear, ground, 40)[0]
        before = colour_share(plain[kind], clear, ground, 40)[1]
        # The centre line is red and the blue lines are blue: a strip over the line, against the ground beside
        # it, in the same rows.
        thick = max(2, even(1.5 * scale + 1))
        def tint(archive, x):
            red, green, bluish = region_colour(archive, (thick, rows_high, even(x - thick / 2 + 1), low))
            return red - green, bluish - red
        centre, right = tint(mapped[kind], middle), tint(mapped[kind], middle + line)
        beside = tint(mapped[kind], middle + line / 2)
        # The tracked players come onto Program's maps with the second frame: the play tracker's first frame has
        # none yet. The stitched archive leaves the graph before tracking, so its map never has any. Each later
        # frame is compared with the first inside the rink's rectangle, a little in from its edge: the share of
        # that area that differs is the players'. The least and the greatest share over the later frames are kept.
        within = (even(rink[2] - rink[0] - 8 * scale), even(rink[3] - rink[1] - 8 * scale),
                  even(rink[0] + 4 * scale), even(rink[1] + 4 * scale))
        pictures = region_pixels(mapped[kind], within)
        first = pictures[0]
        shares = [sum(1 for pixel in range(0, len(first), 3)
                      if max(abs(first[pixel + channel] - later[pixel + channel]) for channel in range(3)) > 60
                      ) / (len(first) // 3) for later in pictures[1:]]
        assert shares, (case, kind, "one frame")
        players = [min(shares), max(shares)]
        measured[kind] = dict(size=[width, height], outside=outside, white=round(white, 3), before=round(before, 3),
                              centre=[round(value) for value in centre], blue=[round(value) for value in right],
                              beside=[round(value) for value in beside],
                              players=[round(value, 4) for value in players])
        assert outside < 16, (case, kind, "the picture changed outside the map", outside)
        # The ground comes with the option: the run without it has none of it there.
        assert white >= 0.75 and before <= 0.25, (case, kind, "the map's ground", white, before)
        assert centre[0] - beside[0] > 20 and right[1] - beside[1] > 20, (case, kind, "the map's lines", measured[kind])
        # Every later frame of a Program archive has players, and no frame of the stitched archive has any.
        assert players[1] < 0.002 if kind == "stitched" else players[0] > 0.01, (case, kind, "the players", players)
    print(json.dumps(dict(case=case, **measured)), flush=True)


def recording_audio(game):
    """The recorded audio a run of the saved game plays: its sample rate, and its camera's start in frames.

    The track is the camera's whose saved synchronization offset is the smaller, as a launch that names no
    audio source takes it, and the rate is that of the camera's first chapter.
    """
    import yaml  # Only the hardware suite reads a saved game.
    root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    saved = yaml.safe_load((root / "_hockeymon" / "config.yaml").read_text())["game"]
    offsets = saved["stitching"]["frame_offsets"]
    side = "left" if offsets["left"] <= offsets["right"] else "right"
    rate = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries", "stream=sample_rate",
         "-of", "csv=p=0", str(root / saved["videos"][side][0])], text=True, timeout=30).strip().split(",")[0]
    return int(rate), Fraction(str(offsets[side]))


def paced_mapping_log(directory):
    """What the paced mapping wrote of one run into GStreamer's log: its pictures and the audio admitted for them.

    The run was launched with GST_DEBUG=paced-playback:6 and GST_DEBUG_FILE under `directory`. For each
    timeline, in the run's order, the pictures the mapping recorded as (start, end) and the ends of the audio
    it admitted, all in nanoseconds on the timeline. A timeline is an epoch of the mapping that recorded a
    picture; a seek starts a new one.
    """
    pictures, admitted = {}, {}
    for path in sorted(directory.iterdir()):
        for line in path.read_text(errors="replace").splitlines():
            if " record epoch=" in line:
                words = dict(word.split("=", 1) for word in line.split(" record ", 1)[1].split())
                pictures.setdefault(int(words["epoch"]), []).append((int(words["start"]), int(words["end"])))
            elif " admit epoch=" in line:
                words = dict(word.split("=", 1) for word in line.split(" admit ", 1)[1].split())
                admitted.setdefault(int(words["epoch"]), []).append(int(words["audio-end"]))
    return [(pictures[epoch], admitted.get(epoch, [])) for epoch in sorted(pictures)]


def audio_packets(path):
    """An archive's audio as its container holds it: the stream's length, and each packet's times, size and hash."""
    probe = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
         "stream=sample_rate,time_base,duration_ts,duration,nb_frames:packet=pts,dts,duration,size,data_hash",
         "-show_data_hash", "sha256", "-of", "json", str(path)], text=True, timeout=60))
    return probe["streams"][0], probe["packets"]


def paced_audio_case(cli, game, start, directory, case):
    """A paced preview shows each picture with that picture's own audio, and an archive keeps the audio it had.

    A paced preview with audio presents a picture once it has the audio up to the picture's end. Read to the
    sample nearest that end, a pair's audio can stop a part of a sample short of its picture: at 60000/1001
    pairs a second and 48 kHz one pair position in five is given 800 samples for a picture of 800.8. That
    picture then waited for the next pair's audio, and an owner that waited for the picture before it gave the
    next pair waited for good. The paced preview is now given every sample that begins before the picture
    ends. Every other output keeps the nearest sample.

    The first launch plays a paced preview with the recorded audio, offscreen, to the null device
    `preview_case` describes, with a discard output beside it that takes the same track. It seeks five times,
    to five pair positions one after the other, and plays ten pairs at each. GStreamer's log of the paced
    mapping (GST_DEBUG=paced-playback:6) has every picture the preview was given and every end of audio it
    admitted. For each picture but the last three of a timeline, whose audio a seek can flush on its way,
    there is an admitted end at or past the picture's end and no more than a sample past it: the picture's own
    audio let it through. The case works out, from each timeline's first pair and the track's start, which
    pictures the nearest sample would have left short; where the game's rates repeat every five pairs, at
    least one of the five seeks landed on such a place as its first picture. An output refuses audio that
    does not follow what it holds, so the run ends without an error only if the preview and the discard
    output beside it each took every sample once. The case also says, for each seek, whether the preview had
    drawn its first picture before the run reported the second pair; that is not held, since the draw races
    the pair's work.

    Two more launches write an archive of six pairs from the first place the case worked out as short, where
    the sixth pair is short again: one alone, and one beside the paced preview, where the archive takes the
    sample the preview was given early with the pair after it, and after the last pair not at all. Each
    archive's audio ends before its pictures do, as the nearest sample leaves it, which also shows that the
    place is a short one; and the two hold the same audio packets with the same times. The run beside the
    preview is one that starts on a short place, as every run of the desktop's seek check does: the mapping's
    log of it has each of its six pictures let through by its own audio.
    """
    fps = recording_rate(game)
    period = Fraction(10**9) / fps
    sample_rate, track_start = recording_audio(game)
    sample = Fraction(10**9, sample_rate)
    track_start = round(track_start * period)

    def nearest(at):
        """The sample the recorded track is read to for a time on its clock: the nearest, a half rounded up."""
        return (at * sample_rate + 500000000) // 10**9

    def let_through(timelines, firsts, unheld):
        """Holds the mapping's log of a run to the rule: each picture's own audio let it through.

        `firsts` has the source time of each timeline's first pair, and the last `unheld` pictures of a
        timeline are left out. Returns how many pictures were held, how many of them the nearest sample would
        have left short, and which timelines began with such a picture.
        """
        assert len(timelines) == len(firsts), (case, "the mapping's log has other timelines", len(timelines))
        window = sample + 2
        held = short = 0
        began_short = []
        for index, (pictures, admitted) in enumerate(timelines):
            assert len(pictures) > unheld, (case, "a timeline has too few pictures in the mapping's log", index, pictures)
            # Where the timeline's audio begins on the track's clock.
            begins = firsts[index] + track_start
            for start_ns, end in pictures[:len(pictures) - unheld]:
                covering = [at for at in admitted if end <= at <= end + window]
                assert covering, (case, "a picture's own audio did not let it through", index, start_ns, end,
                                  [at for at in admitted if abs(at - end) < 4 * period][:6])
                held += 1
                # The samples up to the one nearest the picture's end, against those that begin before it.
                if nearest(begins + end) - nearest(begins) < -(-end * sample_rate // 10**9):
                    short += 1
                    if start_ns == 0:
                        began_short.append(index)
        return held, short, began_short

    # Whether five pair positions in a row hold every way a pair can lie on the sample clock, and some lie short.
    repeats = (5 * sample_rate * fps.denominator) % fps.numerator == 0
    fractional = (sample_rate * fps.denominator) % fps.numerator != 0
    env = clean_environment()
    env["HSTREAM_AMD_PREVIEW_OFFSCREEN"] = "1"
    devices = directory / "paced-asound.conf"
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    env["ALSA_CONFIG_PATH"] = str(devices)
    common = ["-g", game, "--enable-sources=URI-MULTIPLE",
              "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"]
    preview = ["--render-realtime", "--ui-preview-windows=program:1001", "--ui-preview-active=program",
               "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"]
    mapping = directory / "paced-mapping"
    mapping.mkdir()
    logged = dict(env, GST_DEBUG="paced-playback:6", GST_DEBUG_NO_COLOR="1", GST_DEBUG_FILE=str(mapping / "%p.log"))
    args = [cli] + common + ["--enable-sinks=RENDER,FAKE", "--start-time=" + start, "-t=60"] + preview
    process = subprocess.Popen(args, env=logged, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    log, began = [], time.monotonic()
    ready = "HSTREAM_PREVIEW channel=program status=ready generation=1 "

    def wait_for(found, what):
        """Reads the run until a line for which `found` holds, or fails saying what the case waited for."""
        while time.monotonic() - began < 240:
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            assert line is not None, (case, "the run ended while the case waited for", what)
            log.append(line)
            assert "HSTREAM_SEEK status=failed" not in line, (case, line.strip())
            if found(line):
                return
        raise AssertionError((case, "the run did not say", what))

    def pair_time(line):
        return int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))

    def timeline(begins):
        """Plays ten pairs of the timeline whose records begin at log[begins] and waits for its first drawn picture.

        Returns its first pair's time, and whether the preview had drawn a picture before the second pair was
        reported.
        """
        wait_for(lambda line: line.startswith("HSTREAM_AMD_FRAME sequence=9 "), "ten pairs of a timeline")
        if not any(ready in line for line in log[begins:]):
            wait_for(lambda line: ready in line, "that the preview drew a picture of the timeline")
        said = log[begins:]
        first_pair = next(line for line in said if line.startswith("HSTREAM_AMD_FRAME sequence=0 "))
        drawn = next(index for index, line in enumerate(said) if ready in line)
        second = next(index for index, line in enumerate(said) if line.startswith("HSTREAM_AMD_FRAME sequence=1 "))
        return pair_time(first_pair), drawn < second

    try:
        first, _ = timeline(0)
        # Five places one pair apart, two seconds into the run. A seek goes to the first pair at or after its
        # position, so each is asked for half a pair early. Each timeline plays ten pairs, so that its first
        # pictures' audio has been admitted before the next seek flushes what is still on its way.
        origin = Fraction(start) * 10**9
        landed, drawn_first = [], []
        for seek in range(5):
            place = first + (120 + seek) * period
            process.stdin.write("@seek %d %d\n" % (round(place - period / 2 - origin), seek + 1))
            process.stdin.flush()
            wait_for(lambda line: line.startswith("HSTREAM_SEEK status=ok generation=%d " % (seek + 1)), "the seek")
            at, drawn = timeline(len(log) - 1)
            assert abs(at - place) < period / 4, (case, "the seek landed on another pair", seek, at, float(place))
            landed.append(at)
            drawn_first.append(drawn)
        process.stdin.write("q\n")
        process.stdin.flush()
        while True:
            try:
                line = lines.get(timeout=120)
            except queue.Empty:
                raise AssertionError((case, "the run did not end after its stop"))
            if line is None:
                break
            log.append(line)
        code = process.wait(timeout=60)
        # A sample given to an output twice, or not at all, ends the run with an error.
        assert code == 0 and any(line.startswith("HSTREAM_AMD_COMPLETE ") for line in log), (case, code)
        # The start and the five seeks, each with its first pictures: a seek can flush the audio of the last ones.
        checked, short, began_short = let_through(paced_mapping_log(mapping), [first] + landed, 3)
        short_first = [index - 1 for index in began_short if index]
        if repeats and fractional:
            assert short_first, (case, "none of five pair positions in a row was short", landed)
        result = dict(case=case, exit=code, pictures=checked, short=short, short_first=short_first,
                      drawn_before_second_pair=drawn_first)
        game_root = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
    except BaseException:
        print("".join(log), file=sys.stderr)
        raise
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=60)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        reader.join(timeout=2)
        process.stdout.close()
        if not process.stdin.closed:
            process.stdin.close()
    if not short_first:
        # The game's rates leave no first pair short within five places: there is no such place to archive.
        print(json.dumps(result), flush=True)
        return
    # Six pairs from the short place: the limit ends the run at the pair that completes five and a half.
    place = landed[short_first[0]]
    clip = ["--start-time=%.9f" % float((place - period / 2) / 10**9), "-t=%.9f" % float(5.5 * period / 10**9)]
    archives = {}
    started = directory / "paced-mapping-start"
    started.mkdir()
    for name, sinks, extra, environment in (
            ("alone", "ENCODE_FILE", [], clean_environment()),
            ("beside", "RENDER,ENCODE_FILE", preview, dict(logged, GST_DEBUG_FILE=str(started / "%p.log")))):
        path = directory / ("paced-audio-" + name + ".mp4")
        run = subprocess.Popen(
            [cli] + common + ["--enable-sinks=" + sinks, "--options=video_out.output_video_path=" + str(path)] +
            clip + extra, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True)
        try:
            output, _ = run.communicate(timeout=300)
        except subprocess.TimeoutExpired:
            # Asked to end, a run releases its claim on the game.
            run.terminate()
            output, _ = run.communicate(timeout=120)
            raise AssertionError((case, name, "the archive run did not end", output[-2000:]))
        pairs = [pair_time(line) for line in output.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")]
        assert run.returncode == 0 and path.exists(), (case, name, run.returncode, output[-2000:])
        assert len(pairs) == 6 and pairs[0] == place, (case, name, "not six pairs from the short place", pairs, place)
        video = verify_clip(path, 6)
        stream, packets = audio_packets(path)
        # The nearest sample to the sixth picture's end is short of it, and the archive's audio ends there.
        if repeats and fractional:
            assert Fraction(stream["duration"]) < Fraction(video["duration"]), (
                case, name, "the archive's audio does not end before its pictures: an archive past the nearest "
                "sample, or a place the case took for short that is not", stream, video["duration"])
        archives[name] = (stream, packets)
    # The run beside the preview began on the short place: its first picture, and every one of the six, was let
    # through by its own audio.
    at_start = let_through(paced_mapping_log(started), [place], 0)
    assert at_start[0] == 6 and at_start[2] == [0], (case, "the run that starts on the short place", at_start)
    assert archives["alone"] == archives["beside"], (
        case, "an archive beside a paced preview does not hold the audio of one made alone",
        archives["alone"][0], archives["beside"][0])
    result["archive"] = dict(audio=archives["alone"][0]["duration"], packets=len(archives["alone"][1]))
    print(json.dumps(result), flush=True)


def seek_case(cli, game, start, directory, case):
    """A run that writes nothing goes back to its start, then forward, and counts its limit over all it played.

    The run is given three seeks, each after twelve pairs of the run of pairs before it: one past the run's
    length, which is refused; one to the start; and one a second forward of where it is. Each run of pairs
    starts where its seek put it and goes on one period at a time, and the limit ends the run when the pairs
    of all three add up to it. The run draws a recorded scoreboard camera, which the cropper has to find again
    at each new place. A second launch records its telemetry, which holds one run from its start to its end:
    its seek is refused and the recording completes. A third seeks to the recording's last pair with a pause
    queued behind the seek: it shows that pair and ends, without taking the pause.
    """
    rate = recording_rate(game)
    period = Fraction(10**9) / rate
    limit = Decimal("1.5")
    origin = Fraction(start) * 10**9
    args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
            "--settings-overlay", str(scoreboard_camera_settings(directory, start)),
            "-t=" + str(limit), "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"]
    process = subprocess.Popen(args, env=clean_environment(), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    # One list of pair times for each run of pairs, and the seeks' answers in the order they came.
    runs, answers, log, sent = [[]], [], [], 0
    began = time.monotonic()
    try:
        while time.monotonic() - began < 150:
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                break
            log.append(line)
            if line.startswith("HSTREAM_AMD_FRAME "):
                # A seek starts the count of pairs again.
                assert ("sequence=%d " % len(runs[-1])) in line, (case, len(runs) - 1, len(runs[-1]), line)
                runs[-1].append(int(next(word[8:] for word in line.split() if word.startswith("time-ns="))))
                if len(runs[-1]) == 12 and sent == len(runs) - 1 and sent < 2:
                    commands = (["@seek 1600000000 1", "@seek 0 2"], ["@seek-relative 1000000000 3"])[sent]
                    for command in commands:
                        process.stdin.write(command + "\n")
                    process.stdin.flush()
                    sent += 1
            elif line.startswith("HSTREAM_SEEK "):
                answers.append(line.strip())
                if " status=ok " in line:
                    runs.append([])
        code = process.wait(timeout=30)
        assert code == 0, (case, code)
        assert len(answers) == 3 and len(runs) == 3, (case, answers, [len(run) for run in runs])
        assert answers[0] == "HSTREAM_SEEK status=failed generation=1 reason=position-out-of-range", (case, answers)
        # A seek answers with the place of the first pair it found, which lies up to one period after the
        # place asked for. The seek to the start finds the run's first pair again.
        assert answers[1] == "HSTREAM_SEEK status=ok generation=2 position_ns=%d" % (runs[0][0] - origin), (
            case, answers, runs[0][0])
        accepted = "HSTREAM_SEEK status=ok generation=3 position_ns="
        assert answers[2].startswith(accepted), (case, answers)
        reached = int(answers[2][len(accepted):])
        for index, run in enumerate(runs):
            assert len(run) >= (12 if index < 2 else 1), (case, index, len(run))
            for place, moment in enumerate(run):
                assert abs(moment - (run[0] + place * period)) <= 1000, (case, index, place, moment, run[0])
        # The first run and the second both start with the first pair at or after the requested start.
        assert 0 <= runs[0][0] - origin < period and runs[1][0] == runs[0][0], (case, runs[0][0], runs[1][0], start)
        # The third starts where the seek said it had reached, which is the place of its first pair. The jump
        # counts a second from where the second run stood, the end of its last pair, and lands inside the
        # run's horizon, which here is the limit. The seek finds the first pair at or after that place.
        assert runs[2][0] - origin == reached, (case, runs[2][0], reached)
        target = min(runs[1][-1] + period - origin + 10**9, Fraction(limit) * 10**9)
        assert target - 1000 <= reached < target + period + 1000, (case, reached, float(target))
        # The limit counts the video of all three runs: the last pair is the first whose end completes it.
        frames = sum(len(run) for run in runs)
        assert frames == math.ceil(Fraction(limit) * rate), (case, frames, [len(run) for run in runs])
        completed = [line for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert completed and ("frames=" + str(frames) + " ") in completed[0], (case, frames, completed)
        game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
        # A run that records does not seek. The command is queued before the first pair and names a place
        # inside the run, half way through it: the run must refuse it and still start at its start.
        recordings = directory / (case + "-recordings")
        settings = "--options=pipeline.ds-playtracker.private-properties."
        recorded = subprocess.run(
            args[:-2] + ["-t=0.1", args[-1], settings + "telemetry-db-dir=" + str(recordings),
                         settings + "telemetry-game-id=lifecycle-seek"],
            env=clean_environment(), input="@seek 50000000 1\n", stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, timeout=300)
        log.append(recorded.stdout)
        assert recorded.returncode == 0, (case, recorded.returncode)
        assert "HSTREAM_SEEK status=failed generation=1 reason=recording-telemetry\n" in recorded.stdout, case
        first = next(int(word[8:]) for line in recorded.stdout.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")
                     for word in line.split() if word.startswith("time-ns="))
        assert 0 <= first - origin < period, (case, "the refused seek moved the run", first, float(origin))
        (_, complete, outcome, samples), *_ = telemetry_run(recordings / "lifecycle-seek_telemetry-1.db")
        assert complete == 1 and outcome == "end-of-stream" and samples == math.ceil(Fraction("0.1") * rate), (
            case, complete, outcome, samples)
        # A pause queued behind a seek to the recording's last pair is not taken: the run shows that pair,
        # finds the recording's end before its next command, and ends. The last pair's time is the one a
        # run of the recording's last 0.4 s reports last.
        tail_start = str(recording_end(cli, game, start) - Decimal("0.4"))
        tail = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--start-time=" + tail_start,
                "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"]
        status, played, _ = run_until(tail, lambda line: False)
        assert status == 0, (case, "the recording's last 0.4 s", status)
        times = [int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
                 for line in played if line.startswith("HSTREAM_AMD_FRAME ")]
        assert len(times) >= 2, (case, "the recording's last 0.4 s has fewer than two pairs", times)
        # A place a microsecond before the last pair, counted from this run's start.
        place = times[-1] - int(Decimal(tail_start) * 10**9) - 1000
        held = subprocess.run(tail, env=clean_environment(), input="@seek %d 1\n@process-pause 2\n" % place,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=300)
        log.append(held.stdout)
        assert held.returncode == 0, (case, "last pair", held.returncode)
        last = [line for line in held.stdout.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")]
        assert len(last) == 1 and ("time-ns=%d" % times[-1]) in last[0].split(), (case, last, times[-1])
        # The answer names the last pair's place. The run counts it from its own reading of the start,
        # which can differ from this one's by the rounding of a nanosecond.
        found = [int(line.rsplit("=", 1)[1]) for line in held.stdout.splitlines()
                 if line.startswith("HSTREAM_SEEK status=ok generation=1 position_ns=")]
        assert len(found) == 1 and abs(found[0] - (place + 1000)) <= 2, (
            case, "the seek did not find the last pair", found, place + 1000)
        assert "HSTREAM_PROCESS_PAUSE status=prepared" not in held.stdout, (
            case, "a run at the recording's end took a pause")
        print(json.dumps(dict(case=case, exit=code, frames=frames, runs=[len(run) for run in runs],
                              reached=reached, recorded=samples, tail=len(times))), flush=True)
    except BaseException:
        print("".join(log), file=sys.stderr)
        raise
    finally:
        if process.poll() is None:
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


def seek_clip_case(cli, game, start, directory, case):
    """A clip end is a place on the frame grid from the run's first pair, also for a run a seek has moved.

    Three launches that write nothing. The first shows where the run's first pair lies. The second seeks, before
    its first pair, to a second into a clip of a second and a half: it delivers the pairs from there to the
    clip's last place and none after it. The third seeks to the clip's very end, where no pair of the clip is
    left: it ends at the boundary without delivering one.
    """
    rate = recording_rate(game)
    period = Fraction(10**9) / rate
    length = Decimal("1.5")
    count = math.ceil(Fraction(length) * rate)
    base = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
            "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"]
    logs = []

    def launch(bound, commands=""):
        run = subprocess.run(base + [bound], env=clean_environment(), input=commands, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, timeout=600)
        logs.append(run.stdout)
        assert run.returncode == 0, (case, bound, commands, run.returncode)
        times = [int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
                 for line in run.stdout.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")]
        return run.stdout, times

    try:
        _, first = launch("-t=0.001")
        assert len(first) == 1, (case, "a run of one pair", first)
        origin = first[0]
        clip = "--clip-end-time=" + str(Decimal(start) + length)
        log, moved = launch(clip, "@seek 1000000000 1\n")
        assert "HSTREAM_SEEK status=ok generation=1 position_ns=" in log, (case, "the seek into the clip")
        assert moved, (case, "no pair after the seek into the clip")
        # The seek lands inside the clip, on the grid of the run's first pair.
        place = round(Fraction(moved[0] - origin) / period)
        assert 0 < place < count, (case, place, count, moved[0], origin)
        for index, moment in enumerate(moved):
            assert abs(moment - (origin + (place + index) * period)) <= 1000, (case, index, moment, origin, place)
        # The clip's last pair lies count - 1 places after the run's first pair, wherever the seek began.
        assert place + len(moved) == count, (case, place, len(moved), count)
        assert "HSTREAM_CLIP_RESULT reason=end-boundary\n" in log, (case, "the moved run's clip result")
        log, last = launch(clip, "@seek %d 1\n" % int(length * 10**9))
        assert "HSTREAM_SEEK status=ok generation=1 position_ns=" in log, (case, "the seek to the clip's end")
        # The seek finds the first pair at or after the clip's end. For a start on the frame grid, and for most
        # others, that pair lies at the clip's count or past it and is not delivered.
        end_place = math.ceil((Fraction(start) * 10**9 + Fraction(length) * 10**9 - origin) / period)
        assert len(last) == max(0, count - end_place), (case, "pairs at the clip's end", last, end_place, count)
        assert "HSTREAM_CLIP_RESULT reason=end-boundary\n" in log, (case, "the clip result at the clip's end")
        game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
        print(json.dumps(dict(case=case, clip_frames=count, seek_place=place, delivered=len(moved),
                              end_place=end_place, at_end=len(last))), flush=True)
    except BaseException:
        print("".join(logs), file=sys.stderr)
        raise


# What the preview cases name of the desktop's preview limits, so that each channel's size is known before a run
# says anything, on a card of any size: the GPU budget of one preview, which is the shipped low-memory one and is
# given as the ordinary budget too, the surfaces a preview's pool holds, and the bounds of a side.
PREVIEW_BUDGET, PREVIEW_POOL, PREVIEW_SIDE = 32 * 1024 * 1024, 8, 16384
# Program's size, which the cases name with them.
PREVIEW_PROGRAM = (3840, 2160)


def native_preview_size(picture):
    """A picture as a preview shows it: in its own shape, as large as the desktop's budget for one preview allows.

    This is `hm::preview::NativePreviewSize` for the limits above. The budget counts the pool's surfaces and two
    more for the texture, each of four bytes a pixel in rows of a multiple of 256 bytes. A picture that fits is
    shown at its own size, and is never enlarged. One that does not is scaled down, both sides alike and even.
    """
    def stored(width, height):
        return ((width * 4 + 255) & ~255) * height * (PREVIEW_POOL + 2)

    width, height = picture
    scale = min(1.0, PREVIEW_SIDE / width, PREVIEW_SIDE / height)
    size = max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)
    while stored(*size) > PREVIEW_BUDGET:
        scale *= min(0.999, math.sqrt(PREVIEW_BUDGET / stored(*size)))
        size = max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)
    return size


def saved_canvas(game):
    """The stitched canvas of the game's saved calibration, as its provenance names it."""
    root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    named = dict(line.split("=", 1) for line in
                 (root / "_hockeymon" / "stitching_canvas_provenance").read_text().splitlines() if "=" in line)
    return int(named["canvas-width"]), int(named["canvas-height"])


def camera_picture(game, side):
    """The size a camera's picture is displayed at: its first chapter's, turned as its display matrix says."""
    import yaml  # Only the hardware suite reads a saved game.
    root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    chapter = yaml.safe_load((root / "_hockeymon" / "config.yaml").read_text())["game"]["videos"][side][0]
    stream = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
         "stream=width,height:stream_side_data=rotation", "-of", "json", str(root / chapter)],
        text=True, timeout=30))["streams"][0]
    turned = any(abs(int(data.get("rotation", 0))) % 180 == 90 for data in stream.get("side_data_list", []))
    return (stream["height"], stream["width"]) if turned else (stream["width"], stream["height"])


def preview_case(cli, game, start, directory, case, streaming):
    """The preview answers the desktop's protocol while it draws, offscreen.

    The run is launched as the desktop launches it, with a window for Program, one for Stitched and one for the
    first camera, and with HSTREAM_AMD_PREVIEW_OFFSCREEN=1: each preview's sink imports and draws its pictures
    on the GPU, into no window, so the case needs no display, and the window numbers only name the channels.
    The streaming runner has every channel it is given a window for, and the default runner Program alone.
    The second camera is given no window, so its channel has no route: asking for it switches the shown
    channel off and is answered `unavailable`, as the NVIDIA application's route owner answers. The channel that
    was switched off says so, and is shown again when it is asked for again. The recorded audio
    plays to a device the case defines for the run: ALSA's null device behind a wrapper that offers linear PCM
    alone, the one va_program_sink_test defines. GStreamer 1.24's ALSA sink does not finish probing the bare
    null device; that test's comment says why. Each step waits for its answer, or for its answers in whichever
    order they come, and then sends the next command. After the run the channels' answers are compared with the
    steps' own, one for one and in their order: an answer too many, or one under another request, fails the case.

    `preview_realtime` paces the pictures to the source clock, as the desktop's normal-speed playback asks, and
    plays no audio: the device above keeps no time, and a run that follows its clock is not paced. On the
    streaming runner this case starts on Stitched, so Program keeps the pace from the start without being shown.
    The case holds the pace: over its pairs, no more video than the time that passed. Before that run a
    shorter one plays the same way with its audio, to that device, and is paused, stopped and resumed, and
    paused and resumed again: it acknowledges each and ends when it is asked to. On a device without a clock
    every picture has left the preview's renderer when the pause comes. Such a run used to end at its resume
    with "Program audio device refused resume", because the output restarted the device before the audio sink
    had reached PLAYING again.

    `preview_rink_map` is the streaming runner's: the desktop's Rink checkbox, for a game with a reviewed rink
    map. The run says the map is ready for the run the desktop named. Each of Program and Stitched says once
    whether its map is drawn, for the first picture it converts, and again only if that changes: each says once
    that it is, before it answers that its window has drawn a picture. A second launch plays one pair, with
    Stitched shown from the start: Program and Stitched each convert that one picture, and each must say that
    its map is drawn on it.

    `preview_start` is the streaming runner's: a run the desktop starts with no channel shown. Program keeps
    the run's pace and draws no picture. Stitched draws once it is selected, and the camera's channel, never
    selected, converts and draws nothing. The run, which draws into no window, says at its end what each
    channel's draws did.

    `preview_window` is the streaming runner's: a window launched without the desktop's channels. It has none
    to select. A request for no channel and one for Program are queued before the run's first pair: both are
    answered `unavailable` before that pair, and the window then draws pictures and is never cleared.
    """
    env = clean_environment()
    env["HSTREAM_AMD_PREVIEW_OFFSCREEN"] = "1"
    devices = directory / "asound.conf"
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    env["ALSA_CONFIG_PATH"] = str(devices)
    args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--start-time=" + start,
            "-t=20", "--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program",
            "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
            "--options=desktop_preview.max_gpu_bytes=%d,desktop_preview.low_memory_max_gpu_bytes=%d" % (
                PREVIEW_BUDGET, PREVIEW_BUDGET),
            "--options=desktop_preview.max_width=%d,desktop_preview.max_height=%d" % (PREVIEW_SIDE, PREVIEW_SIDE),
            "--options=runtime.amd.output_pool_frames=%d" % PREVIEW_POOL,
            "--options=runtime.amd.output.width=%d,runtime.amd.output.height=%d" % PREVIEW_PROGRAM,
            "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"]
    mapped = case == "preview_rink_map"
    dark = case == "preview_start"
    plain = case == "preview_window"
    if dark:
        args[args.index("--ui-preview-active=program")] = "--ui-preview-active=none"
    if plain:
        args = [arg for arg in args if not arg.startswith("--ui-preview-")]
    if mapped:
        game_root = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        saved = game_root / game / "_hockeymon" / "rink-map.yaml"
        assert saved.exists(), "The preview's rink map needs a game with a reviewed rink map: " + str(saved)
        env.update({"HSTREAM_UI_PREVIEW_RINK_MAP": "1", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN": "7",
                    "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE": "compact",
                    "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION": "upper-right"})
    paced = case == "preview_realtime"
    if paced:
        args[-1:] = ["--render-realtime", "--options=pipeline.hmaudio.enable=0"]
        # The paced playback with its audio, to the device that keeps no time, through two pauses.
        status, text, pairs, state, _ = pause_and_resume(
            args[:-1] + ["--options=pipeline.hmaudio.alsa-dest-device=hstream_null"], env)
        if status != 0 or state != "ending":
            print("".join(text), file=sys.stderr)
        assert status == 0 and state == "ending", (
            case, "the paced run with audio did not take its pauses", status, state)
        assert pairs >= 22 and not any("refused resume" in line for line in text), (case, pairs)
    # The preview is the one branch that plays the recorded audio, where the run has any.
    branches = 0 if paced else 1
    shown = "HSTREAM_PREVIEW channel=%s status=ready generation=%d message=First GPU frame presented resolution="
    ready = shown.replace("%s", "program", 1)

    def answer(channel, status, request):
        return "HSTREAM_PREVIEW channel=%s status=%s generation=%d " % (channel, status, request)

    audio = [
        ("HSTREAM_RENDER_AUDIO muted=1 branches=%d" % branches, "@set-render-audio-muted 0"),
        ("HSTREAM_RENDER_AUDIO muted=0 branches=%d" % branches, "@set-preview-active none 14"),
        # With no channel shown, the one that was shown says that it is switched off, and then the request
        # is answered.
        (answer("program", "deactivated", 14), None),
        (answer("none", "deactivated", 14), "q"),
    ]
    # The Rink layer's mask is the game's saved one. Each of the two previews says that it has it, once,
    # when it has put it on its device.
    mask_file = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game / "_hockeymon" / "rink_mask_0.png"
    mask_loaded = "HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=" + str(mask_file) + " status=loaded"
    rink_applied = "HSTREAM_PREVIEW_OVERLAYS status=applied generation=5 players=1 play=1 rink=1"
    steps = [
        # The protocol is announced, the first selection is taken, and its first picture is drawn. The
        # previews draw the Players, Play and Rink layers.
        ("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=1", None),
        (answer("program", "activated", 1), None),
        (ready % 1, "@set-preview-overlays 2 1 0 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=applied generation=2 players=1 play=0 rink=0", "@set-preview-active stitched 3"),
        # Stitched shows the panorama, with the boxes, and Program says that it is switched off. The Play
        # layer is drawn with them, and then the Rink layer, whose mask the run reads when the layer is first
        # asked for. Stitched is the channel shown, and says that it has the mask once it has tinted a picture:
        # its worker says so, and the run that the layers are applied, in whichever order. An older selection
        # of layers is refused.
        (answer("program", "deactivated", 3), None),
        (answer("stitched", "activated", 3), None),
        (shown % ("stitched", 3), "@set-preview-overlays 4 1 1 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=applied generation=4 players=1 play=1 rink=0", "@set-preview-overlays 5 1 1 1"),
        ((rink_applied, mask_loaded % "stitched"), "@set-preview-overlays 4 0 0 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=failed generation=4 players=0 play=0 rink=0 reason=stale-generation",
         "@set-preview-active source0 5"),
        # The first camera's channel shows that camera's picture. The second camera has no window, so its
        # channel has no route: it is unavailable, and the channel that was shown says that it is switched
        # off. Asked for again, that channel is shown again.
        (answer("stitched", "deactivated", 5), None),
        (answer("source0", "activated", 5), None),
        (shown % ("source0", 5), "@set-preview-active source1 6"),
        (answer("source0", "deactivated", 6), None),
        (answer("source1", "unavailable", 6), "@set-preview-active source0 7"),
        (answer("source0", "activated", 7), None),
        (shown % ("source0", 7), "@set-preview-active stitched 8"),
        (answer("source0", "deactivated", 8), None),
        (answer("stitched", "activated", 8), None),
        (shown % ("stitched", 8), "@process-pause 9"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=9", "@process-resume 9"),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=9", "@seek 0 10"),
        # A seek starts the previews' timelines again, and the selection is ready again once it has drawn,
        # under the request that selected it.
        ("HSTREAM_SEEK status=ok generation=10 position_ns=", None),
        (shown % ("stitched", 8), "@set-preview-active stitched 11"),
        # The shown channel asked for again is armed again, and is ready again under the new request. The
        # same request once more is stale.
        (answer("stitched", "activated", 11), None),
        (shown % ("stitched", 11), "@set-preview-active program 12"),
        (answer("stitched", "deactivated", 12), None),
        (answer("program", "activated", 12), None),
        (ready % 12, "@set-preview-active program 12"),
        (answer("program", "stale", 12), "@set-preview-overlays 13 0 0 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=applied generation=13 players=0 play=0 rink=0", "@set-render-audio-muted 1"),
    ] + audio if streaming else [
        # The protocol is announced, the first selection is taken, and its first picture is drawn.
        ("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=1", None),
        (answer("program", "activated", 1), None),
        (ready % 1, "@set-preview-active stitched 2"),
        # A channel this runner has no picture for switches Program off and says so.
        (answer("program", "deactivated", 2), None),
        (answer("stitched", "unavailable", 2), "@set-preview-active program 3"),
        (answer("program", "activated", 3), None),
        (ready % 3, "@set-preview-active program 3"),
        (answer("program", "stale", 3), "@set-preview-overlays 4 1 0 0"),
        # Player boxes are the layer the preview draws. Another layer is refused and changes nothing.
        ("HSTREAM_PREVIEW_OVERLAYS status=applied generation=4 players=1 play=0 rink=0", "@set-preview-overlays 5 1 1 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=failed generation=5 players=1 play=1 rink=0 reason=unsupported-layer",
         "@set-preview-overlays 6 0 0 0"),
        ("HSTREAM_PREVIEW_OVERLAYS status=applied generation=6 players=0 play=0 rink=0", "@set-render-audio-muted 1"),
        ("HSTREAM_RENDER_AUDIO muted=1 branches=%d" % branches, "@set-render-audio-muted 0"),
        ("HSTREAM_RENDER_AUDIO muted=0 branches=%d" % branches, "@process-pause 7"),
        ("HSTREAM_PROCESS_PAUSE status=prepared generation=7", "@process-resume 7"),
        ("HSTREAM_PROCESS_PAUSE status=resumed generation=7", "@seek 0 8"),
        # A seek starts the preview's timeline again, and the selection is ready again once it has drawn.
        ("HSTREAM_SEEK status=ok generation=8 position_ns=", None),
        (ready % 3, "@set-preview-active none 9"),
        (answer("none", "deactivated", 9), "q"),
    ]
    if paced and streaming:
        # The run starts on Stitched with its three layers, as the desktop starts one, and then takes the
        # other case's steps from Program's first picture on.
        env["HSTREAM_UI_PREVIEW_OVERLAYS"] = "players,play,rink"
        args[args.index("--ui-preview-active=program")] = "--ui-preview-active=stitched"
        steps[:3] = [
            ("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=1", None),
            (answer("stitched", "activated", 1), None),
            (shown % ("stitched", 1), "@set-preview-active program 2"),
            (answer("stitched", "deactivated", 2), None),
            (answer("program", "activated", 2), None),
            (ready % 2, "@set-preview-overlays 2 1 0 0"),
        ]
        # The layers are on from the start, so Stitched has said that it has the mask by its first pictures:
        # the step that waited for that record waits for the layers alone.
        waits = steps.index(((rink_applied, mask_loaded % "stitched"), "@set-preview-overlays 4 0 0 0"))
        steps[waits] = (rink_applied, "@set-preview-overlays 4 0 0 0")
    drawn = "HSTREAM_RINK_MAP_FRAME channel=%s run=7 status=ready message=Mini-map drawing with matching playback geometry."
    if mapped:
        # One pair, with Stitched shown from the start. Program converts every picture and Stitched the ones it
        # shows, so each converts this one, and its record is that picture's.
        single = [arg for arg in args if arg != "-t=20"] + ["-t=0.001"]
        single[single.index("--ui-preview-active=program")] = "--ui-preview-active=stitched"
        one = subprocess.run(single, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, timeout=300)
        said = sorted(line for line in one.stdout.splitlines() if line.startswith("HSTREAM_RINK_MAP_FRAME "))
        pairs = [line for line in one.stdout.splitlines() if line.startswith("HSTREAM_AMD_FRAME ")]
        if one.returncode != 0 or len(pairs) != 1 or said != [drawn % "program", drawn % "stitched"]:
            print(one.stdout, file=sys.stderr)
        assert one.returncode == 0 and len(pairs) == 1, (case, "the one-pair run", one.returncode, len(pairs))
        assert said == [drawn % "program", drawn % "stitched"], (case, "the first picture's map", said)
    process = subprocess.Popen(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = queue.Queue()

    # The reader takes the moment each line arrived. The loop below can fall
    # behind the run, and timing a line when the loop reaches it would read a
    # drained queue as a burst of pictures the run never played that fast.
    def read():
        for line in process.stdout:
            lines.put((time.monotonic(), line))
        lines.put((time.monotonic(), None))

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    if mapped:
        # The map is prepared before the run starts. Each of the two channels says that its map is drawn
        # before it answers that its window has drawn a picture: the picture is converted, with its map,
        # before it is drawn.
        steps = [("HSTREAM_RINK_MAP status=ready teams=unknown run=7", None),
                 (answer("program", "activated", 1), None),
                 (drawn % "program", None),
                 (ready % 1, "@set-preview-active stitched 2"),
                 (answer("program", "deactivated", 2), None),
                 (answer("stitched", "activated", 2), None),
                 (drawn % "stitched", None),
                 (shown % ("stitched", 2), "q")]
    if dark:
        # No channel is shown at the start. After ten pairs Stitched is asked for, and the run is stopped
        # once Stitched has drawn.
        steps = [("HSTREAM_PREVIEW_RUNTIME status=ready channel=none generation=1", None),
                 (answer("none", "deactivated", 1), None)]
        steps += [("HSTREAM_AMD_FRAME ", None)] * 9 + [("HSTREAM_AMD_FRAME ", "@set-preview-active stitched 2")]
        steps += [(answer("stitched", "activated", 2), None), (shown % ("stitched", 2), "q")]
    # Commands the run finds waiting when it first looks for one, which is before its first pair.
    queued = []
    if plain:
        # The window has no channels. It is asked to show Program, then none, before its first pair, and is
        # stopped after ten pairs. None comes last so that every draw of the run follows it: a refusal that
        # hid the window would clear those draws instead of drawing them.
        queued = ["@set-preview-active program 2", "@set-preview-active none 3"]
        steps = [(answer("program", "unavailable", 2), None), (answer("none", "unavailable", 3), None)]
        steps += [("HSTREAM_AMD_FRAME ", None)] * 9 + [("HSTREAM_AMD_FRAME ", "q")]
    for command in queued:
        process.stdin.write(command + "\n")
    process.stdin.flush()
    log, step, frames, began = [], 0, 0, time.monotonic()
    # The answers of a step that are still to come.
    wanted = []
    # When each pair was reported, for the paced case.
    reported = []
    try:
        while time.monotonic() - began < 200:
            try:
                arrived, line = lines.get(timeout=0.1)
            except queue.Empty:
                continue
            if line is None:
                break
            log.append(line)
            if line.startswith("HSTREAM_AMD_FRAME "):
                frames += 1
                reported.append(
                    (arrived, int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))))
            # A host that cannot prepare the map, for want of Hugin's tools, says so at once.
            assert not (mapped and line.startswith("HSTREAM_RINK_MAP status=unavailable")), (case, line.strip())
            if step < len(steps):
                if not wanted:
                    wanted = [steps[step][0]] if isinstance(steps[step][0], str) else list(steps[step][0])
                found = next((text for text in wanted if text in line), None)
                if found:
                    wanted.remove(found)
                if not wanted:
                    if steps[step][1]:
                        process.stdin.write(steps[step][1] + "\n")
                        process.stdin.flush()
                    step += 1
        # A run that stopped answering is ended here, and the step it stopped at is named.
        if step < len(steps) and process.poll() is None:
            process.terminate()
        code = process.wait(timeout=60)
        assert step == len(steps), (case, "the preview stopped answering at", steps[min(step, len(steps) - 1)][0])
        assert code == 0 and frames > 0, (case, code, frames)

        # Every answer about a channel, in the order the run gave them, is one the steps waited for, and no
        # other: the channel, what it answered, and the request it answered under.
        def record(text):
            words = text.split()
            return tuple(word.split("=", 1)[1] for word in words[1:4])

        answered = [record(line) for line in log if line.startswith("HSTREAM_PREVIEW channel=")]
        expected = [record(text) for texts, _ in steps for text in ([texts] if isinstance(texts, str) else texts)
                    if text.startswith("HSTREAM_PREVIEW channel=")]
        assert answered == expected, (case, "the channels' answers are not the steps' own", answered, expected)
        completed = [line for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert completed and ("frames=" + str(frames) + " ") in completed[0], (case, frames, completed)
        game_root = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), (case, "claim left")
        ahead = None
        if paced:
            # A paced run plays no faster than the source. Within each stretch of pairs whose times go up,
            # which a seek ends, the video since the stretch's first pair is never more than the time that
            # passed since it was reported, but for the pictures an output holds ready: half a second covers
            # those. A host that works slower than the source, as the ones these suites run on do at this
            # picture size, cannot tell a paced run from one that is not.
            first = None
            for moment, at in reported:
                if first is None or at < last:
                    first = (moment, at)
                last = at
                ahead = max(ahead or 0.0, (at - first[1]) / 1e9 - (moment - first[0]))
            assert ahead is not None and ahead < 0.5, (case, "the run played ahead of the source by", ahead)
        sizes = {}
        if streaming:
            # Each channel says the size of the picture it shows: Program's picture, the stitcher's panorama or
            # the first camera's picture, each as the desktop's preview budget shows it.
            for line in log:
                if line.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in line:
                    channel = line.split()[1].split("=", 1)[1]
                    size = tuple(int(side) for side in line.rsplit("resolution=", 1)[1].split("x"))
                    assert sizes.setdefault(channel, size) == size, (case, channel, sizes, size)
            panorama = saved_canvas(game)
            # What each channel's draws did, which a run that draws into no window says at its end.
            draws = {}
            for line in log:
                if line.startswith("HSTREAM_AMD_PREVIEW_DRAWN "):
                    words = dict(word.split("=", 1) for word in line.split()[1:])
                    draws[words["channel"]] = (int(words["pictures"]), int(words["cleared"]))
            if plain:
                # Both requests were answered before the first pair, the refusal of none last. The window
                # then drew pictures and was never cleared, over the whole run: asking for no channel did
                # not hide it, and nothing restored it either.
                first_pair = next(index for index, line in enumerate(log) if line.startswith("HSTREAM_AMD_FRAME "))
                refused = [index for index, line in enumerate(log) if line.startswith("HSTREAM_PREVIEW channel=")]
                assert len(refused) == 2 and refused[-1] < first_pair, (case, refused, first_pair)
                assert "channel=none" in log[refused[-1]], (case, "none must be the last request", log[refused[-1]])
                assert not sizes and set(draws) == {"program"}, (case, sizes, draws)
                assert draws["program"][0] > 0 and draws["program"][1] == 0, (case, draws)
                print(json.dumps(dict(case=case, exit=code, frames=frames, steps=step, draws=draws)), flush=True)
                return
            assert set(draws) == {"program", "stitched", "source0"}, (case, draws)
            if dark:
                # Program was never shown: it took every picture and its window drew none. Stitched drew
                # once it was selected. The camera's channel, never selected, gave its window nothing.
                assert sizes == {"stitched": native_preview_size(panorama)}, (case, panorama, sizes)
                assert draws["program"][0] == 0 and draws["program"][1] > 0, (case, draws)
                assert draws["stitched"][0] > 0 and draws["source0"] == (0, 0), (case, draws)
                print(json.dumps(dict(case=case, exit=code, frames=frames, steps=step, sizes=sizes, draws=draws)),
                      flush=True)
                return
            assert set(sizes) == {"program", "stitched"} | (set() if mapped else {"source0"}), (case, sizes)
            assert sizes["program"] == native_preview_size(PREVIEW_PROGRAM), (case, sizes)
            assert sizes["stitched"] == native_preview_size(panorama), (case, panorama, sizes)
            assert draws["program"][0] > 0 and draws["stitched"][0] > 0, (case, draws)
            if not mapped:
                camera = camera_picture(game, "left")
                assert sizes["source0"] == native_preview_size(camera), (case, camera, sizes)
                assert draws["source0"][0] > 0, (case, draws)
            if mapped:
                # Each channel said once whether its map is drawn, and that it is.
                said = [line for line in log if line.startswith("HSTREAM_RINK_MAP_FRAME ")]
                assert said == [drawn % "program" + "\n", drawn % "stitched" + "\n"], (case, said)
            else:
                # Each of the two previews said once that it has the Rink layer's mask.
                for channel in ("program", "stitched"):
                    assert log.count(mask_loaded % channel + "\n") == 1, (
                        case, channel, "the preview did not say once that it has the Rink layer's mask")
        print(json.dumps(dict(case=case, exit=code, frames=frames, steps=step, sizes=sizes,
                              ahead=None if ahead is None else round(ahead, 3))), flush=True)
    except BaseException:
        print("".join(log), file=sys.stderr)
        raise
    finally:
        if process.poll() is None:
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


STITCHED_PLAYBACK_CASES = ["stitched_playback_bounded", "stitched_playback_one", "stitched_playback_whole_periods",
                           "stitched_playback_clip", "stitched_playback_saved_start", "stitched_playback_source_end",
                           "stitched_playback_quit", "stitched_playback_quit_split", "stitched_playback_sigint"]
# What a stitched playback may leave changed in a game's saved state, whichever program plays: the two
# journals touched, the inventory and the settings written again, and, on a copy's first launch, the
# generation's identity bound to the copy's own files. Nothing else, and no artifact of the calibration.
# The one application writes the settings again as the same document; the launcher changes them on a copy's
# first launch (a rink mask's invalidation, the reference time, the spelling of empty maps).
STITCHED_PLAYBACK_WRITES = (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1", "manifest.json",
                            "config.yaml", "stitching_generation_id")


def saved_state(root, game):
    """Every path of a game's saved state: a link's target, a directory's name, a file's size and time, and
    the bytes of a file of at most 64 MiB (the settings, the projects, the maps, the seam, the mask; the
    retained stills and the panorama are told by size and time)."""
    state = root / game / "_hockeymon"
    found = {}
    for path in sorted(state.rglob("*")):
        name = str(path.relative_to(state))
        if path.is_symlink():
            found[name] = ("link", os.readlink(path))
        elif path.is_dir():
            found[name] = ("directory",)
        else:
            status = path.lstat()
            digest = hashlib.sha256()
            if status.st_size <= 64 << 20:
                with open(path, "rb") as stream:
                    for block in iter(lambda: stream.read(1 << 22), b""):
                        digest.update(block)
            found[name] = ("file", status.st_size, status.st_mtime_ns, digest.hexdigest())
    return found


def stitched_playback(args, env, steps=(), patience=300):
    """One stitched playback, read to its end. `steps` are (frames, act): once that many frame records have come,
    `act(process)` is called, once, in the order given. Returns the exit code, every line with the time it was
    read at, the time each step was taken at, and the processes the launch left behind: it is started in a
    session of its own, and whatever is still in that session when it has ended is one. A run that outlives
    `patience` seconds is killed and fails. A launch ends with the test that made it (launched_apart)."""
    process = launched_apart(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, bufsize=1)
    lines = queue.Queue()

    def read():
        for line in process.stdout:
            lines.put(line)
        lines.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    began = time.monotonic()
    log, taken, frames, pending = [], [], 0, list(steps)
    try:
        while True:
            try:
                line = lines.get(timeout=1)
            except queue.Empty:
                assert time.monotonic() - began < patience, ("stitched playback", "no end", "".join(
                    text for _, text in log)[-3000:])
                continue
            if line is None:
                break
            log.append((time.monotonic() - began, line))
            frames += line.startswith("HSTREAM_AMD_FRAME ")
            while pending and frames >= pending[0][0]:
                taken.append(time.monotonic() - began)
                pending.pop(0)[1](process)
        code = process.wait(timeout=60)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        reader.join(timeout=2)
        process.stdout.close()
        try:
            process.stdin.close()
        except OSError:
            pass
    left = subprocess.run(["pgrep", "-s", str(process.pid)], capture_output=True, text=True).stdout.split()
    return code, log, taken, left


def stitched_playback_case(cli, game, start, directory, case, launcher=None, rate=None, line_end_after=2.0,
                           patience=300):
    """Stitched playback of a saved game into the sink that discards: `--stitching-calibration-only
    --enable-sinks=FAKE`, the launch the one application plays on AMD.

    `cli` is the program under test: the AMD launcher, or the one application. For the one application
    `launcher` is the launcher's program, and each launch is made by both on copies of the game: the pairs
    and their times, the clip's reason, the status and the last record have to be the same. `rate` is the
    pairs' rate where the game's chapters cannot be read for it (a stand-in's game). `line_end_after` is how
    long a `q` waits for the end of its line in the case that sends the two apart, and `patience` how long a
    launch may take before it is killed and the case fails.

    Every launch is held to: status 0 and no error of the graph; frame records that count from nought with
    no gap and one last record with their number; a first pair at or after the start and less than one period
    after it; each pair one period after the one before; no claim left on the game; nothing changed in the
    game's saved state but what a playback writes (STITCHED_PLAYBACK_WRITES), no artifact of the calibration
    among it, and for the one application the settings the same document as before. A bounded run holds
    ceil(length x rate) pairs. A run that is stopped holds the twenty pairs before its stop, and its last pair
    comes less than five seconds after the stop.

    Every line names its start but one: `stitched_playback_saved_start` leaves `--start-time` out and gives
    the start as the configuration's `playback.start_seconds`, by `--options`, which is where both programs
    take the start of a line that names none.
    """
    application = launcher is not None
    rate = recording_rate(game) if rate is None else rate
    period = Fraction(10**9) / rate
    limit = Fraction("0.251")
    extra, steps, ends_itself, bounded = [], [], True, None
    if case == "stitched_playback_bounded":
        extra, bounded = ["-t=0.251"], limit
    elif case == "stitched_playback_one":
        extra, bounded = ["-t=0.001"], Fraction("0.001")
    elif case == "stitched_playback_whole_periods":
        # Three periods exactly, written with every digit the rate needs: a length that is a whole number of
        # periods holds that many pairs and not one more.
        bounded = 3 / rate
        text = "%.9f" % float(bounded)
        if Fraction(text) != bounded:
            # The rate has no such decimal: the next nanosecond below three periods still holds three pairs.
            text = str((Decimal(bounded.numerator * 10**9 // bounded.denominator) / 10**9).normalize())
            bounded = Fraction(text)
        extra = ["-t=" + text]
    elif case == "stitched_playback_clip":
        extra, bounded = ["--clip-end-time=" + str(Decimal(start) + Decimal("0.251"))], limit
    elif case == "stitched_playback_saved_start":
        extra, bounded = ["-t=0.251"], limit
    elif case == "stitched_playback_source_end":
        pass
    elif case in ("stitched_playback_quit", "stitched_playback_quit_split", "stitched_playback_sigint"):
        ends_itself = False
    else:
        raise AssertionError(("stitched playback", "no such case", case))

    def say(process, text):
        try:
            process.stdin.write(text)
            process.stdin.flush()
        except (OSError, ValueError):
            # The run has ended and closed its input: the case fails on what it printed.
            pass

    def quit(process):
        say(process, "q\n")

    def quit_without_its_line_end(process):
        say(process, "q")
        timer = threading.Timer(line_end_after, say, [process, "\n"])
        timer.daemon = True
        timer.start()

    if case == "stitched_playback_quit":
        steps = [(20, quit)]
    elif case == "stitched_playback_quit_split":
        steps = [(20, quit_without_its_line_end)]
    elif case == "stitched_playback_sigint":
        steps = [(20, lambda process: process.send_signal(signal.SIGINT))]

    def records(log):
        frames = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in log
                  if line.startswith("HSTREAM_AMD_FRAME ")]
        complete = [line.strip() for _, line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        reasons = [line.strip() for _, line in log if line.startswith("HSTREAM_CLIP_RESULT ")]
        return ([(int(frame["sequence"]), int(frame["time-ns"])) for frame in frames], complete, reasons)

    def launch(program, name, begin):
        import yaml  # Only this case reads a saved game's settings as a document.
        root = private_game(game, directory / (case + "-" + name))
        settings = root / game / "_hockeymon" / "config.yaml"
        document = yaml.safe_load(settings.read_text())
        before = saved_state(root, game)
        env = clean_environment()
        env["HM_GAME_DIR"] = str(root)
        named = "--options=playback.start_seconds=" if case == "stitched_playback_saved_start" else "--start-time="
        args = [program, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--stitching-calibration-only", named + begin] + extra
        code, log, taken, left = stitched_playback(args, env, steps, patience)
        text = "".join(line for _, line in log)
        after = saved_state(root, game)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        return dict(code=code, log=log, text=text, taken=taken, changed=changed, root=root, begin=begin, left=left,
                    records=records(log), same_settings=yaml.safe_load(settings.read_text()) == document)

    begin = start
    source_end = None
    if case == "stitched_playback_source_end":
        # The recording's synchronized end, from the launcher's first playback record of an unbounded run.
        probe_root = private_game(game, directory / (case + "-end"))
        env = clean_environment()
        env["HM_GAME_DIR"] = str(probe_root)
        code, log, reached = run_until(
            [launcher or cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
             "--stitching-calibration-only", "--start-time=" + start],
            lambda line: line.startswith("HSTREAM_PROGRESS processed_ns="), env=env)
        assert reached, (case, "the recording's end", code, "".join(log)[-2000:])
        record = next(line for line in log if line.startswith("HSTREAM_PROGRESS processed_ns="))
        total = int(next(word[9:] for word in record.split() if word.startswith("total_ns=")))
        source_end = Decimal(start) + Decimal(total) / 10**9
        begin = str(source_end - Decimal("0.4"))

    def held(run, name):
        frames, complete, reasons = run["records"]
        tail = run["text"][-3000:]
        # (1) The status, and no error of the graph.
        assert run["code"] == 0, (case, name, run["code"], tail)
        assert "ERROR from" not in run["text"] and "Internal data stream error" not in run["text"], (case, name, tail)
        # (2) The frame records count from nought with no gap, and one last record has their number.
        assert [sequence for sequence, _ in frames] == list(range(len(frames))), (case, name, frames[:5], tail)
        assert complete == ["HSTREAM_AMD_COMPLETE frames=%d track-observations=0" % len(frames)], (
            case, name, complete, len(frames), tail)
        assert frames, (case, name, "no pair", tail)
        times = [moment for _, moment in frames]
        # (3) The first pair lies at or after the start and less than one period after it.
        assert 0 <= times[0] - Fraction(run["begin"]) * 10**9 < period, (case, name, times[0], run["begin"])
        # (4) Each pair is one period after the one before it.
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * period)) <= 1000, (case, name, index, moment, times[0], rate)
        # (5) The game is not claimed any more, and no process of the launch is left.
        assert not (run["root"] / game / "_hockeymon" / "game-operation.yaml").exists(), (case, name, "claimed")
        assert not run["left"], (case, name, "a process is left", run["left"])
        # (6) A bounded run holds the pairs whose time from the first is less than its length.
        if bounded is not None:
            assert len(frames) == math.ceil(bounded * rate), (case, name, len(frames), bounded, rate)
            covered = times[-1] - times[0]
            assert covered < bounded * 10**9 <= covered + period + 1, (case, name, covered, bounded)
        if case == "stitched_playback_clip":
            assert reasons == ["HSTREAM_CLIP_RESULT reason=end-boundary"], (case, name, reasons)
        else:
            assert reasons == [], (case, name, reasons)
        if case == "stitched_playback_source_end":
            # The pairs from the first one fill the time to the recording's end, to a thousandth of a period.
            fit = (Fraction(source_end) * 10**9 - times[0]) / period
            assert abs(fit - len(frames)) <= Fraction(1, 1000), (case, name, len(frames), float(fit))
        if not ends_itself:
            # A stop stops the run: it holds the pairs before the stop, and its last pair comes less than five
            # seconds after the stop, or after the end of the stop's line where that is sent apart.
            assert len(frames) >= 20, (case, name, "ended before its stop", len(frames))
            wait = line_end_after if case == "stitched_playback_quit_split" else 0
            last = max(moment for moment, line in run["log"] if line.startswith("HSTREAM_AMD_FRAME "))
            assert last < run["taken"][0] + wait + 5, (case, name, "not stopped", last, run["taken"][0])
        if case == "stitched_playback_quit_split":
            # Nothing ends at the `q`: pairs keep coming until its line has ended, and the run ends after it.
            asked = run["taken"][0]
            between = [moment for moment, line in run["log"]
                       if line.startswith("HSTREAM_AMD_FRAME ") and asked + 0.2 < moment < asked + line_end_after]
            last = max(moment for moment, line in run["log"] if line.startswith("HSTREAM_AMD_FRAME "))
            assert between, (case, name, "no pair between the q and its line's end", asked)
            assert last >= asked + line_end_after - 0.5, (case, name, "ended before the line's end", last, asked)
        # (7) The saved state: only what a playback writes, no artifact among it, and for the one
        # application the settings as the same document.
        artifacts = [path for path in run["changed"]
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (case, name, "an artifact of the calibration changed", artifacts)
        strangers = [path for path in run["changed"] if path not in STITCHED_PLAYBACK_WRITES]
        assert not strangers, (case, name, "changed in the game", strangers)
        assert name != "one" or run["same_settings"], (case, name, "the settings are another document")
        return frames, complete, reasons

    run = launch(cli, "one" if application else "launcher", begin)
    try:
        mine = held(run, "one" if application else "launcher")
        if application:
            # What the application says of itself that the launcher does not.
            assert "HSTREAM_PIPELINE_MODE mode=stitching-calibration-only" in run["text"], (
                case, "no HSTREAM_PIPELINE_MODE record of the stage", run["text"][-2000:])
            assert ("Bounded run: the cameras deliver %d pairs" % len(mine[0]) in run["text"]) == (
                bounded is not None), (case, "the bounded run's line", bounded, run["text"][-2000:])
            assert "HSTREAM_CALIBRATION " not in run["text"], (case, "a calibration's record", run["text"][-2000:])
            reference = launch(launcher, "launcher", begin)
            theirs = held(reference, "launcher")
            if ends_itself:
                # The same pairs at the same times, the same reason and the same last record.
                assert mine == theirs, (case, "the one application against the launcher", mine[0][:3], theirs[0][:3],
                                        len(mine[0]), len(theirs[0]), mine[1:], theirs[1:])
            else:
                # A run that is stopped holds the pairs that had come: the first is the same pair.
                assert mine[0][0] == theirs[0][0], (case, mine[0][0], theirs[0][0])
        print(json.dumps(dict(case=case, exit=run["code"], frames=len(mine[0]), changed=run["changed"])), flush=True)
    except BaseException:
        print(run["text"], file=sys.stderr)
        raise


# The keys of a game's settings that the configurator changes when it finds the game's alignment stale and
# marks the game for a calibration: the calibration's state and its claim, and what the dropped rink mask
# and the stitched output it belonged to had left there.
STALE_GAME_KEYS = (
    "hstream_ui.stitching_calibration.status",
    "hstream_ui.stitching_calibration.rink_mask_status",
    "hstream_ui.stitching_calibration.stale_from",
    "hstream_ui.stitching_calibration.artifacts_invalidated",
    "hstream_ui.stitching_calibration.backend_generation.invalidation_id",
    "hstream_ui.stitching_calibration.backend_generation.stitch_frame_time",
    "rink.ice_contours_combined_bbox",
    "rink.ice_contours_mask_centroid",
    "rink.ice_contours_mask_count",
    "rink.scoreboard.perspective_polygon",
    "rink.stitched_output_generation",
    "rink.stitched_output_persisted_rotation_degrees",
    # The record of what the Left and Right roles were inferred from and of the offsets synchronization gave:
    # a start that has a calibration to make infers and synchronizes again, and leaves the record of that
    # where the game had none or another.
    "game.stitching.source_identity",
)


def changed_keys(before, after, path=""):
    """The keys in which two documents differ, by their dotted paths: maps are compared key by key, anything
    else whole."""
    if isinstance(before, dict) and isinstance(after, dict):
        found = []
        for key in sorted(set(before) | set(after), key=str):
            name = f"{path}.{key}" if path else str(key)
            if key not in before or key not in after:
                found.append(name)
            else:
                found.extend(changed_keys(before[key], after[key], name))
        return found
    return [] if before == after else [path]


def stitched_playback_stale_case(cli, game, start, directory, case="stitched_playback_stale",
                                 stage=("--stitching-calibration-only",), extra=()):
    """A game the one application's start-up reads as complete and its configurator does not: the game's
    project file is newer than the maps made from it. And a calibration that then ends behind the game's
    claim: what it leaves.

    `stage` is what makes the line the stitched playback's; without it the line is Program's
    (`program_fake_stale`), which ends at the same place: the application begins with the calibration's own
    pass, which runs no detector, so none is prepared and the model cache is not asked. `extra` names the
    detector and a model cache of the harness's own all the same, so that a launch that did prepare one would
    not write the account's.

    `cli` is the one application; the game has a saved rink mask. The start-up opens the launch, because the
    saved state says complete and the files are there. The configurator then judges the alignment stale and
    invalidates the game, as on NVIDIA, and the application calibrates it (unit 30a; the calibration's cases
    hold a stale game that is calibrated and played, AmdCalibrationCases.py). This game's calibration cannot
    be made again: it was solved from a frame plan whose frames were retained, and the game here is given
    none of them, so the solve ends where it looks for them, in the stitching library's words. Held,
    exactly: status 13 and those words; no pair and no last record; no claim and no process left; and what
    such a launch leaves in the game: the settings changed in the keys STALE_GAME_KEYS names and no other,
    with the calibration and its mask pending from the input; the inventory and the two journals written;
    the game's rink masks and the stitched still gone; and nothing else.
    """
    import yaml  # Only this case reads a saved game's settings as a document.
    root = private_game(game, directory / case)
    state = root / game / "_hockeymon"
    # The frames the saved calibration's plan retained, where the source game has them.
    shutil.rmtree(state / "player-frame-inputs", ignore_errors=True)
    with open(state / "hm_project.pto", "ab") as project:
        project.write(b"\n")
    saved = yaml.safe_load((state / "config.yaml").read_text())
    before = saved_state(root, game)
    env = clean_environment()
    env["HM_GAME_DIR"] = str(root)
    code, log, _, left = stitched_playback(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", *stage,
         "--start-time=" + start, "-t=0.251", *extra], env, patience=300 if stage else 1500)
    text = "".join(line for _, line in log)
    after = saved_state(root, game)
    try:
        assert code == 13, (case, "the status", code, text[-3000:])
        assert "FAILED_PRECONDITION: The selected frame inputs were previously retained but are now missing" in text, (
            case, "the refusal's words", text[-3000:])
        assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case, "a record", text[-2000:])
        assert not (state / "game-operation.yaml").exists(), (case, "claimed")
        assert not left, (case, "a process is left", left)
        gone = sorted(path for path in before if path not in after)
        made = sorted(path for path in after if path not in before)
        changed = sorted(path for path in before if path in after and before[path] != after[path])
        # Every rink mask the game had, and the stitched still.
        masks = [path for path in before if re.fullmatch(r"rink_mask_[0-9]+\.png", path)]
        assert masks and gone == sorted(masks + ["s.png"]), (case, "gone from the game", gone)
        # On Program's line the configurator may have written the play tracker's generated configuration.
        assert [path for path in made if stage or not PROGRAM_TRACKER_FILE.match(path)] == [], (
            case, "new in the game", made)
        strangers = [path for path in changed if path not in (
            ".hstream-rink-journal-v1", ".hstream-stitch-journal-v1", "manifest.json", "config.yaml")]
        assert not strangers and "config.yaml" in changed, (case, "changed in the game", changed)
        left_settings = yaml.safe_load((state / "config.yaml").read_text())
        keys = changed_keys(saved, left_settings)
        strangers = [key for key in keys if key not in STALE_GAME_KEYS]
        assert not strangers, (case, "a key of the settings that such a launch does not change", strangers)
        calibration = left_settings["hstream_ui"]["stitching_calibration"]
        marked = (calibration.get("status"), calibration.get("rink_mask_status"), calibration.get("stale_from"))
        assert marked == ("pending", "pending", "input"), (case, "the saved calibration's state", marked)
        # A launch that ends in the calibration's own pass has prepared no detector.
        asked = [match.group(1) for match in (MODEL_CACHE_LINE.match(line.strip()) for _, line in log) if match]
        assert not asked, (case, "the model cache was asked", asked)
        print(json.dumps(dict(case=case, exit=code, frames=0, changed=changed, gone=gone)), flush=True)
    except BaseException:
        print(text, file=sys.stderr)
        raise


# Unit 25: Program of a saved game into the sink that discards, with the play tracker's database named by the
# launch: the launch the one application plays on AMD beside the stitched playback.
PROGRAM_FAKE_CASES = ["program_fake_bounded", "program_fake_quit", "program_fake_sigint"]
# What such a launch may leave changed in a game's saved state: what a stitched playback may. The one
# application leaves one thing more, as NVIDIA's application does: its configurator writes the play tracker's
# generated configuration into the game, one file named by its content's digest, in a directory it makes.
# The AMD launcher resolves the play tracker's configuration in memory and writes no such file.
PROGRAM_FAKE_WRITES = STITCHED_PLAYBACK_WRITES
PROGRAM_TRACKER_FILE = re.compile(r"^hstream-runtime(/play_tracker_config-[0-9a-f]+\.yaml)?$")


def program_fake_strangers(changed, application):
    """The paths a Program launch changed in a game's saved state that it may not."""
    return [path for path in changed
            if path not in PROGRAM_FAKE_WRITES and not (application and PROGRAM_TRACKER_FILE.match(path))]
MODEL_CACHE_LINE = re.compile(r"^MIGraphX cache (hit|miss): ([0-9a-f]{64})$")
PROGRAM_FAKE_DETECTOR = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"


def program_fake_cache(directory):
    """The model cache Program's cases are launched with: the directory HSTREAM_AMD_TEST_MODEL_CACHE names, so
    that a second run of the cases compiles nothing, else one of the run's own. A launch of the harness never
    has the account's."""
    kept = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
    cache = Path(kept) if kept else directory / "program-fake-model-cache"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    return cache


def camera_rectangles():
    """The comparison of two recordings by what they hold (amd_sides/CameraRectangles.py)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "camera_rectangles", Path(__file__).with_name("amd_sides") / "CameraRectangles.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def recordings_differ(one, other):
    """Why two recordings are not the same to the bit, or nothing: the comparer's own account, in which the
    samples, the `program` and the `fast` rectangles, the detections and the tracks each have to be equal.
    What the comparer refuses to compare (a file that is no recording, one recording given twice) is no
    equal answer: its one line is the account."""
    import contextlib
    import io
    told = io.StringIO()
    with contextlib.redirect_stderr(told):
        status = camera_rectangles().main(["--show", "3", str(one), str(other)], out=told)
    text = told.getvalue()
    equal = [line.split(":")[0] for line in text.splitlines() if line.endswith(", equal to the bit")]
    if status == 0 and sorted(equal) == ["detections", "fast", "frames", "program", "tracks"]:
        return None
    return text or f"the comparison ended with status {status} and said nothing"


def one_compiled_detector(case, launcher_keys, run):
    """Holds a launch of the one application to the launcher's compiled detector.

    Why the two programs are compared under ONE compiled detector, and not each under its own. A model
    compiled twice does not give the same numbers twice, whichever program compiles it: on a Radeon RX 9060 XT
    the AMD launcher's own two compiles of the reference detector gave 205,840 and 205,824 detections of the
    reference minute, 56,298 of them not equal to the bit, and other camera rectangles. So there is no
    tolerance inside which two compiles agree, and a comparison of two compiles says nothing about the two
    programs. Under one compiled detector they are equal to the bit, which is what says the two graphs are
    the same. Do not replace this by letting each program compile and comparing within a tolerance.

    How the two come to have one. The model cache names a compiled detector by a key that takes in which SDK
    libraries are loaded when the cache is asked. The launcher has GStreamer's VA plugin loaded by then, and
    with it Mesa's driver and its LLVM; the one application requires that plugin before it asks the cache
    (amd_sides/PreparedDetector.h, unit 25b). So both ask for one key: the launcher's launch, which comes
    first, compiles or finds the entry, and the application's finds it. That is what is held here: the
    application says the cache's line once, with the launcher's key, and it is a hit. Nothing is copied from
    one key to another: an application that asks for a key of its own compiles a detector of its own, and the
    case fails.
    """
    said = [(match.group(1), match.group(2))
            for match in (MODEL_CACHE_LINE.match(line.strip()) for _, line in run["log"]) if match]
    assert len(launcher_keys) == 1 and said == [("hit", launcher_keys[0])], (
        case, "the application's detector was not the launcher's compiled one", said, launcher_keys,
        run["text"][-2000:])


def program_fake_case(cli, game, start, directory, case, launcher=None, rate=None, compiles=True):
    """Program of a saved game into the sink that discards: `--enable-sinks=FAKE` with no stage's flag, the
    FP16 detector named and the play tracker's database named by the launch.

    `cli` is the program under test: the AMD launcher, or the one application. For the one application
    `launcher` is the launcher's program; each launch is made by both on copies of the game, and the two
    recordings have to be the same to the bit: the samples and their times, the `program` and the `fast`
    rectangles, the detections and the tracks. They are compared under one compiled detector, the launcher's,
    which the application has to find by the launcher's key (one_compiled_detector); `compiles` is false for
    a stand-in that compiles nothing and says no key.
    `rate` is the pairs' rate where the game's chapters cannot be read for it.

    Every launch is held to: status 0 and no error of the graph; frame records that count from nought with no
    gap and one last record with their number and the number of track observations the recording holds; a
    recording that is complete, of one run that ended at the end of its stream, with one sample for each
    frame record, at that pair's time from the first, `program` rectangles and tracks in it; no
    claim left on the game and no process of the launch; nothing changed in the game's saved state but what a
    playback writes (PROGRAM_FAKE_WRITES; for the one application the play tracker's generated configuration
    too), no artifact of the calibration among it. A bounded run holds
    ceil(length x rate) pairs. A run that is stopped (`q` at its line's end, an interrupt) ends with status 0
    and a complete recording of the pairs that had come.

    The model cache is program_fake_cache's, in which the launcher compiles its detector once.
    """
    application = launcher is not None
    rate = recording_rate(game) if rate is None else rate
    limit = Fraction(2)
    extra, steps, bounded = [], [], None
    if case == "program_fake_bounded":
        extra, bounded = ["-t=2"], limit
    elif case == "program_fake_quit":
        steps = [(40, lambda process: (process.stdin.write("q\n"), process.stdin.flush()))]
    elif case == "program_fake_sigint":
        steps = [(40, lambda process: process.send_signal(signal.SIGINT))]
    else:
        raise AssertionError(("Program into FAKE", "no such case", case))
    cache = program_fake_cache(directory)

    def arguments(program, database):
        return [program, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                "--start-time=" + start, *extra, PROGRAM_FAKE_DETECTOR,
                "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + str(database),
                "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=" + game,
                "--options=runtime.amd.model_cache.directory=" + str(cache)]

    def launch(program, name):
        root = private_game(game, directory / (case + "-" + name))
        database = directory / (case + "-" + name + "-telemetry")
        before = saved_state(root, game)
        env = clean_environment()
        env["HM_GAME_DIR"] = str(root)
        code, log, taken, left = stitched_playback(arguments(program, database), env, steps, patience=1500)
        text = "".join(line for _, line in log)
        after = saved_state(root, game)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        keys = [match.group(2) for match in (MODEL_CACHE_LINE.match(line.strip()) for _, line in log) if match]
        return dict(code=code, log=log, text=text, changed=changed, root=root, left=left, keys=keys,
                    databases=sorted(database.glob("*.db")) if database.is_dir() else [])

    def held(run, name):
        tail = run["text"][-3000:]
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run["log"]
                   if line.startswith("HSTREAM_AMD_FRAME ")]
        frames = [int(record["sequence"]) for record in records]
        times = [int(record["time-ns"]) for record in records]
        complete = [line.strip() for _, line in run["log"] if line.startswith("HSTREAM_AMD_COMPLETE ")]
        # (1) The status, and no error of the graph.
        assert run["code"] == 0, (case, name, run["code"], tail)
        assert "ERROR from" not in run["text"] and "Internal data stream error" not in run["text"], (case, name, tail)
        assert "MIOpen Error" not in run["text"], (case, name, "MIOpen could not keep its kernels", tail)
        # (2) The frame records count from nought with no gap.
        assert frames and frames == list(range(len(frames))), (case, name, frames[:5], tail)
        # (3) One recording, complete: a sample for each frame record, at that pair's time from the first; a
        # Program rectangle with the pairs that have one, some and no more than all; and tracks.
        assert len(run["databases"]) == 1, (case, name, "the recordings", run["databases"], tail)
        (identity, completed, outcome, count), samples, tracks, program, _ = telemetry_run(run["databases"][0])
        assert (identity, completed, outcome) == (game, 1, "end-of-stream"), (
            case, name, "the recording's run", identity, completed, outcome)
        assert count == len(samples) == len(frames), (case, name, "the samples", count, len(samples), len(frames))
        assert samples == [moment - times[0] for moment in times], (case, name, "the samples' times", samples[:5])
        assert 0 < program <= len(frames), (case, name, "the program rectangles", program, len(frames))
        assert tracks > 0, (case, name, "no track in the recording")
        # (4) One last record, with the frames' number and the recording's track observations.
        assert complete == ["HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (len(frames), tracks)], (
            case, name, complete, len(frames), tracks, tail)
        # (5) The game is not claimed any more, and no process of the launch is left.
        assert not (run["root"] / game / "_hockeymon" / "game-operation.yaml").exists(), (case, name, "claimed")
        assert not run["left"], (case, name, "a process is left", run["left"])
        # (6) A bounded run holds the pairs whose time from the first is less than its length.
        if bounded is not None:
            assert len(frames) == math.ceil(bounded * rate), (case, name, len(frames), bounded, rate)
        else:
            assert len(frames) >= 40, (case, name, len(frames))
        # (7) The saved state: only what a playback writes, and no artifact among it.
        artifacts = [path for path in run["changed"]
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (case, name, "an artifact of the calibration changed", artifacts)
        strangers = program_fake_strangers(run["changed"], name == "one")
        assert not strangers, (case, name, "changed in the game", strangers)
        return len(frames), tracks

    reference = None
    if application:
        # The launcher first: its compiled detector is the one both play with.
        reference = launch(launcher, "launcher")
        try:
            held(reference, "launcher")
        except BaseException:
            print(reference["text"], file=sys.stderr)
            raise
        if compiles:
            assert len(reference["keys"]) == 1, (case, "the launcher's model cache key", reference["keys"])
    run = launch(cli, "one" if application else "launcher")
    try:
        frames, tracks = held(run, "one" if application else "launcher")
        if application:
            assert "HSTREAM_CALIBRATION " not in run["text"], (case, "a calibration's record", run["text"][-2000:])
            if compiles:
                # The application loaded what the launcher compiled: it asked for the launcher's key, found
                # the entry, and compiled nothing.
                one_compiled_detector(case, reference["keys"], run)
            if bounded is not None:
                differ = recordings_differ(reference["databases"][0], run["databases"][0])
                assert differ is None, (case, "the one application's recording against the launcher's", differ)
        print(json.dumps(dict(case=case, exit=run["code"], frames=frames, tracks=tracks, changed=run["changed"])),
              flush=True)
    except BaseException:
        print(run["text"], file=sys.stderr)
        raise


def program_fake_refused_case(cli, game, start, directory, case="program_fake_refused"):
    """A Program launch that the one application's model preparation would refuse, refused before the game is
    claimed.

    The AMD launcher reads no stage's own device, and model preparation, the first AMD side the application
    asks once it holds the game, holds every stage to the launch's one device: a field mask named on another
    device was refused there, with the game claimed and written as a playback writes it. Since the application
    calibrates (unit 30a), a launch may write far more of a game before that side is asked, so the start-up
    asks the sides' rules itself, of every line it opens, before the claim. Held: status 78 and the start-up's
    words, which hold the side's; no pair and no last record; no model cache asked; no claim and no process
    left; and the game as it was, in every file.
    """
    root = private_game(game, directory / case)
    state = root / game / "_hockeymon"
    before = saved_state(root, game)
    env = clean_environment()
    env["HM_GAME_DIR"] = str(root)
    code, log, _, left = stitched_playback(
        [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start, "-t=0.251",
         "--options=pipeline.ds-fieldmask.gpu-id=7"], env)
    text = "".join(line for _, line in log)
    after = saved_state(root, game)
    try:
        assert code == 78, (case, "the status", code, text[-3000:])
        assert ("what an AMD side refuses once the game is claimed (the launch's own graph): "
                "pipeline.ds-fieldmask.gpu-id is 7 and runtime.amd.gpu_id is 0: an AMD launch runs on one device "
                "(hm::application::PrepareModels)") in text, (case, "the refusal's words", text[-3000:])
        assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (
            case, "a record", text[-2000:])
        assert "MIGraphX cache " not in text, (case, "the model cache was asked", text[-2000:])
        assert not (state / "game-operation.yaml").exists(), (case, "claimed")
        assert not left, (case, "a process is left", left)
        changed = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (case, "an artifact of the calibration changed", artifacts)
        assert not changed, (case, "changed in the game", changed)
        print(json.dumps(dict(case=case, exit=code, frames=0, changed=changed)), flush=True)
    except BaseException:
        print(text, file=sys.stderr)
        raise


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
    # The three-archive cases name the Program size and the mobile bound themselves, so the size each archive
    # must have is known before the run says anything: Program as named, the 4K copy inside 3840x2160, and the
    # mobile copy inside its bound. The bound below is a literal that matches the shipped ceiling rather than
    # the baseline's own value, so lowering the baseline leaves this running UHD; it is here to put 4K H.264
    # through the VA encoder. No host can run this case today - it needs a game with both a saved calibration
    # and a saved scoreboard polygon, and none has both - so these sizes are checked by a direct three-archive
    # run instead, which confirms an RX 9060 XT takes 4096x2304 HEVC and both 3840x2160 copies at once.
    # Program is larger than both copies, so a copy standing in for it cannot pass; the two copies are the same
    # size as each other, and only the per-file codec check separates those.
    archive_sizes = {"program": (4096, 2304), "program-4k": (3840, 2160), "program-mobile": (3840, 2160)}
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
                     "--options=pipeline.sink7.output-file=" + str(archives["program-mobile"][0]),
                     "--options=runtime.amd.output.width=%d,runtime.amd.output.height=%d" % archive_sizes["program"],
                     "--options=video_out.program_mobile.max_width=%d,video_out.program_mobile.max_height=%d"
                     % archive_sizes["program-mobile"]])
    if discard or video_only:
        args.append("-t=" + str(limit))
    if video_only:
        args.append("--options=pipeline.hmaudio.enable=0")
    if streaming:
        if case == "archive_controls":
            args.append("-t=.6")
        elif not clip and not archives and case not in (
                "limit_one", "discard", "source_eos", "video_only", "queued_end_seek"):
            # A limit also bounds where a seek can go, so the queued seek to the end runs without one.
            args.append("-t=20")
    clip_frames = None
    if clip:
        # Start is the synchronized source time, including when supplied by the game.
        endpoint = Decimal(start) + (Decimal("0.251") if boundary or case == "clip_drain_abort" else 86400)
        args.append("--clip-end-time=" + str(endpoint))
        if boundary or case == "clip_drain_abort":
            # A clip holds as many pairs as a time limit of its length: the pairs whose time from the first
            # pair is less than the length, and none after them.
            clip_frames = math.ceil(Fraction("0.251") * recording_rate(game))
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
    resumed_at = None
    seek_ok = False
    started = time.monotonic()
    log = []
    try:
        if seek:
            # The jump puts the run at the recording's end. A pause queued behind it is not taken: the run
            # looks at where the seek put it first, and ends.
            send("@seek-relative 9223372036854775807 1")
            send("@process-pause 2")
        elif case in ("queued_quit", "clip_queued_quit"):
            # A seek that an archive run refuses moves nothing, and the Stop queued behind it still comes
            # before the first pair.
            send("@seek 0 1")
            send("q")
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
                if case == "clip_drain_abort" and not acted and frames >= clip_frames:
                    # The clip's last pair is reported and the outputs are being finished.
                    acted = True
                    process.terminate()
                if case != "clip_drain_abort" and not acted and frames >= (1 if case in ("quit_one", "archive_controls") else 20):
                    acted = True
                    if case == "archive_controls":
                        for command in ["@seek 0 1", "@reset-progress-rate 2", "@set-preview-active program 3",
                                        "@set-preview-overlays 4 1 0 0", "@process-pause 5"]:
                            send(command)
                    elif case == "quit_one":
                        send("q")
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
            if "HSTREAM_PROCESS_PAUSE status=prepared generation=5" in line and case == "archive_controls":
                # The paused run takes its resume and goes on to its limit.
                send("@process-resume 5")
            if "HSTREAM_PROCESS_PAUSE status=prepared generation=9" in line:
                pause_acknowledged = True
                if case == "paused_quit":
                    send("q")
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
                elif case == "paused_long":
                    # The process stands still for longer than the baseline's 30 s operation timeout, then
                    # goes on: no deadline of the run may have been running while it stood.
                    os.kill(process.pid, signal.SIGSTOP)
                    os.waitpid(process.pid, os.WUNTRACED)
                    time.sleep(32)
                    os.kill(process.pid, signal.SIGCONT)
                    send("@process-resume 9")
            if "HSTREAM_PROCESS_PAUSE status=resumed generation=9" in line and case == "paused_long":
                resumed_at = frames
            if case == "paused_long" and resumed_at is not None and frames >= resumed_at + 10:
                # Ten more pairs after the long pause, then an ordinary stop.
                send("q")
                resumed_at = None
                pause_acknowledged = "resumed"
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
        if case == "paused_long":
            assert pause_acknowledged == "resumed", (case, "the run did not go on after its pause")
        if clip:
            reason = "end-boundary" if boundary else "source-eos" if seek else "interrupted"
            assert clip_result == [reason], (case, clip_result)
            if boundary:
                # The last pair lies less than the clip's length after the first, and the next one would not.
                length_ns = Fraction("0.251") * 10**9
                period = Fraction(10**9) / recording_rate(game)
                assert frames == clip_frames, (case, frames, clip_frames)
                covered = frame_times[-1] - frame_times[0]
                assert covered < length_ns <= covered + period + 1, (case, frame_times)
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
            assert sizes == archive_sizes, (case, sizes)
        if discard or source_eos or video_only or case == "archive_codecs":
            # The run ended where it was asked to, not merely with some frames. The clock is the recording's
            # own, read from its files: each pair is one period after the one before it.
            rate = recording_rate(game)
            period = Fraction(10**9) / rate
            assert frame_times, (case, "no frames")
            # The first reported pair lies within one period after the start.
            assert 0 <= frame_times[0] - Fraction(start) * 10**9 < period, (case, frame_times[0], start, float(period))
            for index, moment in enumerate(frame_times):
                assert abs(moment - (frame_times[0] + index * period)) <= 1000, (
                    case, index, moment, frame_times[0], rate)
            if source_eos:
                # The recording ends where its last pair does, so the pairs from the first one fill the time
                # to that end, to a thousandth of a period.
                fit = (Fraction(source_end) * 10**9 - frame_times[0]) / period
                assert abs(fit - frames) <= Fraction(1, 1000), (case, frames, float(fit))
            else:
                # The last pair is the first whose end completes the limit.
                assert frames == math.ceil(Fraction(limit) * rate), (case, frames, limit, rate)
        if case == "archive_controls":
            for ack in ["HSTREAM_SEEK status=failed generation=1 reason=local-render-required",
                        "HSTREAM_PROGRESS status=reset generation=2", "HSTREAM_PREVIEW channel=program status=unavailable generation=3",
                        "HSTREAM_PREVIEW_OVERLAYS status=failed generation=4",
                        "HSTREAM_PROCESS_PAUSE status=prepared generation=5",
                        "HSTREAM_PROCESS_PAUSE status=resumed generation=5"]:
                assert any(ack in line for line in log), (case, ack)
            assert any(line.startswith("HSTREAM_PROGRESS processed_ns=") and "generation=2" in line for line in log)
        if streaming:
            game_root = Path(env.get("HM_GAME_DIR", str(Path.home() / "Videos")))
            assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists()
            # None of these runs names a telemetry directory, so none records.
            assert not any(line.startswith("HSTREAM_TELEMETRY ") for line in log), (case, "recorded telemetry")
            completed = [line for line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
            assert bool(completed) == (code == 0), (case, completed)
            # As many playback records as pairs, each with the default runner's fields in its order. What the
            # rates say is amd_playback_record_test's, at moments it chooses: a slow host can leave every
            # interval here without one.
            progress = [dict(word.split("=", 1) for word in line.split()[1:])
                        for line in log if line.startswith("HSTREAM_PROGRESS processed_ns=")]
            assert len(progress) == frames, (case, len(progress), frames)
            for record in progress:
                assert list(record) == PROGRESS_FIELDS, (case, record)
                assert (record["stage"], record["instance"], record["instances"]) == ("0", "aggregate", "1"), (
                    case, record)
            if completed:
                # A run that its seek put at the recording's end completes with no pair.
                assert (frames > 0 or seek) and ("frames=" + str(frames) + " ") in completed[0], (
                    case, frames, completed)
        if published:
            assert frames > 0, (case, "no completed frames")
            if case == "limit_one":
                assert frames == 1, (case, frames)
            if archives:
                for kind, (filename, codec) in archives.items():
                    observed = verify_clip(filename, frames)
                    assert observed["codec_name"] == codec, (kind, observed["codec_name"], codec)
                    # Each file has the size the launch asked for.
                    assert (int(observed["width"]), int(observed["height"])) == archive_sizes[kind], (kind, observed)
                    # A copy shows Program's picture, frame for frame, whichever codec, size and bitrate it has.
                    if filename != path:
                        same_picture(filename, path, frames)
            else:
                video = verify_clip(path, frames, audio=not video_only)
                assert (int(video["width"]), int(video["height"])) == sizes["program"], (case, video, sizes)
            if case == "archive_controls":
                numerator, denominator = map(int, video["avg_frame_rate"].split("/"))
                # The command sequence must leave the requested 0.6 s intact at this source rate.
                assert 0.6 - 1e-6 <= float(video["duration"]) <= 0.6 + denominator / numerator + 1e-6, video
        if case in ("queued_quit", "queued_end_seek", "clip_queued_quit", "clip_source_eos"):
            assert frames == 0, (case, "consumed a frame", frames)
        if case in ("queued_quit", "clip_queued_quit"):
            assert any("HSTREAM_SEEK status=failed generation=1 reason=local-render-required" in line
                       for line in log), (case, "the archive run did not refuse its queued seek")
        if seek:
            assert seek_ok, "Startup seek was not applied"
            assert not any("HSTREAM_PROCESS_PAUSE status=prepared" in line for line in log), (
                case, "a run at the recording's end took a pause")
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
        # --streaming: the CLI is the opt-in binary, which runs the shared graph for every launch and reads its
        # own structural file. --request-streaming: the CLI is the standard one, asked for the shared graph by
        # HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it. --shared-graph: the CLI is the standard one
        # and the game sends its launches to the shared graph by itself, as a game saved with a post-stitch
        # rotation does; nothing is asked for in the environment, so the launches hold that the game selects
        # the runner. The cases and what they expect are the streaming runner's in all three; the structural
        # file is the one the CLI reads by itself.
        modes = ("--streaming", "--request-streaming", "--shared-graph")
        opt_in = "--streaming" in sys.argv[2:]
        by_game = "--shared-graph" in sys.argv[2:]
        streaming = opt_in or by_game or "--request-streaming" in sys.argv[2:]
        if streaming and not opt_in and not by_game:
            os.environ["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        else:
            # Every other suite runs the runner its CLI selects by itself, whatever the caller's environment asks.
            os.environ.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        application = "amd_streaming_archive.yaml" if opt_in else "ds_hockey_app_config.yaml"
        # The opt-in binary's structural file names the stitched archive's scaling filter, and the standard
        # CLI's does not: a launch of the standard CLI has to.
        stitched_filter = [] if opt_in else ["--options=pipeline.sink5.interpolation-method=default"]
        # --stitched-playback: the cases are the stitched playback's, into the sink that discards.
        # --launcher=PATH: the CLI is the one application (hstream-cli-one), PATH the AMD launcher it is held
        # to; the cases are the stitched playback's too, the launch the one application plays on AMD.
        launcher = next((os.path.abspath(arg[11:]) for arg in sys.argv[2:] if arg.startswith("--launcher=")), None)
        # --program-fake: the cases are Program's into the sink that discards (unit 25): with --launcher the
        # one application's, held to the launcher; without it the launcher's own.
        program_fake = "--program-fake" in sys.argv[2:]
        requested = [arg for arg in sys.argv[2:]
                     if arg not in modes and arg not in ("--stitched-playback", "--program-fake") and
                     not arg.startswith("--launcher=")]
        if program_fake and not requested:
            # The one application has two cases more: a launch a side would refuse, which is refused before
            # the game is claimed, and a game its configurator invalidates, whose calibration then ends behind
            # the claim.
            requested = list(PROGRAM_FAKE_CASES) + (["program_fake_refused", "program_fake_stale"] if launcher else [])
        if (launcher or "--stitched-playback" in sys.argv[2:]) and not requested:
            # The one application has one case more: a game its configurator invalidates, whose calibration
            # then ends behind the claim.
            requested = list(STITCHED_PLAYBACK_CASES) + (["stitched_playback_stale"] if launcher else [])
        if streaming and not requested:
            requested = ["queued_end_seek", "limit_one", "quit_one", "desktop_quit", "sigint", "paused_quit",
                         "paused_desktop_quit",
                         "clip_boundary", "clip_settings_overlay", "clip_interrupted", "clip_source_eos",
                         "clip_queued_quit", "seek_discard", "seek_clip", "preview_protocol", "preview_realtime",
                         "preview_rink_map", "preview_start", "preview_window",
                         "paused_sigint", "paused_long", "sigterm", "abort_then_stop", "paused_eof", "queued_quit",
                         "paced_audio",
                         "archive_controls", "clip_drain_abort",
                         "archive_codecs", "archives_abort", "discard", "source_eos", "video_only",
                         "scoreboard_saved", "scoreboard_camera", "scoreboard_readings", "scoreboard_select",
                         "scoreboard_reselect", "scoreboard_faults", "telemetry", "telemetry_abort",
                         "stitched", "stitched_only", "stitched_abort", "rink_map", "rink_framing",
                         "player_drawing", "runtime_controls", "seek_camera", "detector_interval",
                         "progress_screen", "runner_variable"]
        for case in requested or [
            "queued_end_seek", "limit_one", "quit_one", "desktop_quit", "sigint", "paused_quit", "paused_desktop_quit",
            "paced_audio",
            "clip_boundary", "clip_settings_overlay", "clip_interrupted", "clip_source_eos", "clip_queued_quit",
            "seek_clip", "paused_sigint", "paused_long", "sigterm", "abort_then_stop", "paused_eof", "queued_quit",
            "archive_codecs", "scoreboard_readings", "rink_map", "preview_protocol", "preview_realtime", "telemetry", "telemetry_abort",
            "runner_variable", "scoreboard_select", "scoreboard_faults",
        ]:
            if case in STITCHED_PLAYBACK_CASES:
                stitched_playback_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, launcher)
            elif case == "stitched_playback_stale" and launcher:
                stitched_playback_stale_case(os.path.abspath(sys.argv[1]), game, start, Path(directory))
            elif case in PROGRAM_FAKE_CASES:
                program_fake_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, launcher)
            elif case == "program_fake_refused" and launcher:
                program_fake_refused_case(os.path.abspath(sys.argv[1]), game, start, Path(directory))
            elif case == "program_fake_stale" and launcher:
                stitched_playback_stale_case(
                    os.path.abspath(sys.argv[1]), game, start, Path(directory), case, stage=(),
                    extra=(PROGRAM_FAKE_DETECTOR,
                           "--options=runtime.amd.model_cache.directory=" + str(program_fake_cache(Path(directory)))))
            elif launcher:
                raise SystemExit(f"{case}: the one application is held to the stitched playback's cases and to "
                                 "Program's into the sink that discards alone")
            elif case == "runner_variable":
                runner_variable_case(
                    os.path.abspath(sys.argv[1]), game, start, Path(directory), case, opt_in, by_game)
            elif case == "scoreboard_readings":
                scoreboard_reading_case(os.path.abspath(sys.argv[1]), game, start, Path(directory))
            elif case in ("scoreboard_select", "scoreboard_reselect", "scoreboard_faults"):
                scoreboard_selection_case(
                    os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
            elif case.startswith("scoreboard_"):
                scoreboard_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case.startswith("telemetry"):
                telemetry_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, application)
            elif case.startswith("stitched"):
                stitched_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, stitched_filter)
            elif case == "rink_framing":
                rink_framing_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "player_drawing":
                player_drawing_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "runtime_controls":
                runtime_controls_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "paced_audio":
                paced_audio_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "seek_camera":
                seek_camera_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "detector_interval":
                detector_interval_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "progress_screen":
                progress_screen_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
            elif case == "seek_discard":
                seek_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case == "seek_clip":
                seek_clip_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case)
            elif case.startswith("preview_"):
                preview_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
            elif case == "rink_map":
                rink_map_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming,
                              stitched_filter)
            else:
                run_case(os.path.abspath(sys.argv[1]), game, start, Path(directory), case, streaming)
