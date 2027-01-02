#!/usr/bin/env python3
"""Runs the built hstream-shifts on MP4s written by hand (//src/libs/media:synthetic_mp4_file) and on made-up games.

`cut` end to end, each exit status the command can give with the line it says, what stops it (a line `q` or
`quit`, the end of its standard input under --follow-stdin, SIGINT, SIGTERM) and what it leaves behind: one
file when it ends well, nothing when it is stopped or fails before that file has its name, and the file
when its commit fails after. No encoder and no decoder is needed: whether a cut holds its
source's pictures is //src/libs/media:mp4_splice_test's to say.

What a cut does where its output is slow, as on a network share: the line it says every second while its
commit or the removal of its temporary waits, how it hands its output to the file system as it writes, and
what it makes of a write the file system did not take. slow_file_shim.so, preloaded, makes those calls wait
or fail and records them; a local file system answers them at once. `video` stages its file the same way and
is held to the same, and to what it says where a step fails after a video has its name.

`import` and `list` on games made here: a table, one player's times and a detector's document become lists
under `_hockeymon/shifts/`, the game's inventory names them with the producer `shifts`, the game's root gains
no file, and each exit status the two commands can give is given. A game's id and an archive's name that are
not UTF-8 are refused before a list is written. What `list` prints is its result: it fails where that cannot
be written, and it stops, before it prints and while its output waits. Every game, player and number is made
up; SOMEBODY stands where a sheet holds a person's name.

`video` on games with an archive written by hand and an imported list: a video a player and its sidecar under
the game's `shifts/`, which the inventory does not list; the game's root gains that directory and no file; a
second run writes nothing, and neither does `--dry-run`, whose plan is its result as the text of `list` is and
which refuses five things the cut refuses before it stages a video; which shifts a video holds, which archive it
is cut from, what a person's statements take out of it, and each exit status the command can give.
"""

import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import select
import signal
import sqlite3
import stat
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import traceback
import types

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130

SYNOPSIS = ("Usage: hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]"
            " [--no-wait] [--follow-stdin]\n")
SUMMARY = "Copies the time ranges RANGES.txt lists out of SOURCE.mp4 into the new file OUT.mp4, without decoding.\n"
IMPORT = ("import GAME --name NAME FILE --format table|times|list [--player SIDE:NUMBER]\n"
          "      (--clock game | --clock archive --archive FILE [--archive-start TIME]) [--bounds stay|clip]\n"
          "      [--teams TEAM=SIDE,TEAM=SIDE] [--game-id ID]")
IMPORT_SUMMARY = ("Makes the game's list imported-NAME from a table of shifts, a player's list of times or a detector's "
                  "document.\n")
LIST = "list GAME [--shifts NAME | --run N] [--json]"
LIST_SUMMARY = ("Prints who has how many shifts in a list of the game, on the ice and in play, and what was left "
                "unnamed.\n")
VIDEO = ("video GAME (--player SIDE:NUMBER ... | --team SIDE) [--shifts NAME | --run N] [--route KIND | --archive FILE]\n"
         "      [--include-uncertain | --only-uncertain] [--no-trim] [--dry-run] [--game-id ID]")
VIDEO_SUMMARY = "Cuts one video a player out of an archive of the game: the clips of his shifts, into GAME/shifts/.\n"
ALL = ("Usage: hstream-shifts COMMAND ... [--no-wait] [--follow-stdin]\n"
       "  hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]\n"
       "      " + SUMMARY +
       "  hstream-shifts " + IMPORT + "\n      " + IMPORT_SUMMARY +
       "  hstream-shifts " + LIST + "\n      " + LIST_SUMMARY +
       "  hstream-shifts " + VIDEO + "\n      " + VIDEO_SUMMARY +
       "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
       "and at the end of its standard input. A command that changes a game waits while another shift\n"
       "command changes the same game; with --no-wait it ends with status 75 instead.\n"
       "Exit statuses: 0 done, 1 failed, 64 a command line the tool does not take, 65 an input refused,\n"
       "69 something needed is not there, 75 try again later, 78 a baseline key is missing or malformed,\n"
       "130 stopped.\n")
NOT_A_RANGE = " is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55"
STOPPED_LINE = "hstream-shifts cut: stopped; no file was written\n"

# Makes the calls on a cut's output wait or fail, and records them: see SlowFileShim.c.
SHIM = Path(os.environ.get("HSTREAM_SLOW_FILE_SHIM", "src/apps/hstream-shifts/slow_file_shim.so")).resolve()
# What a cut hands to the file system at a time. The hand-made files' samples lie a few kilobytes
# together, so the splice writes them in pieces far smaller than this more.
STRIDE, PIECE = 16 << 20, 1 << 16
# sync_file_range's flags: start writing the stretch; and wait for what is being written, before and after.
START, START_AND_WAIT = 2, 7


def written(maker, kind, path, *words):
    """Four seconds at 30 pictures a second with sound, a key picture every ten, the index first.

    `kind` is h264, hevc (an IDR picture first, CRA pictures after it), reordered (the H.264 file with its
    pictures presented in another order than they are decoded) or hevc-reordering (an IDR picture every 15
    pictures, times in the samples' order, and a parameter set that lets a decoder hold a picture back, as
    the masters of an older pipeline are). `words` are the maker's other words:
    silent, other-track (a third track that is neither pictures nor sound), late (pictures that begin half
    a second into the movie).
    """
    subprocess.run([str(maker), kind, str(path), "120", "index-first", *words], check=True, timeout=60)
    return path


def boxes(path):
    """The names of a file's top-level boxes."""
    names, data, at = [], path.read_bytes(), 0
    while at + 8 <= len(data):
        size, name = struct.unpack(">I4s", data[at:at + 8])
        if size == 1:
            size = struct.unpack(">Q", data[at + 8:at + 16])[0]
        names.append(name.decode())
        at += size
    assert at == len(data), (path, at, len(data))
    return names


def chapters(path):
    """Where each chapter of a cut begins, in units of 100 ns, and its title, in the list's order."""
    data = path.read_bytes()
    at = data.index(b"chpl") + 4 + 8
    count, at, found = data[at], at + 1, []
    for _ in range(count):
        length = data[at + 8]
        found.append((struct.unpack(">Q", data[at:at + 8])[0], data[at + 9:at + 9 + length].decode()))
        at += 9 + length
    return found


def first_chapter(path):
    """Where a cut's first chapter begins, in units of 100 ns, and its title."""
    return chapters(path)[0]


def publish_line(size, seconds=0):
    """What a cut says when every byte is written and the file is synchronized and given its name."""
    return f"HSTREAM_SHIFTS stage=publish done={size} total={size} seconds={seconds}\n"


def slow(case, **settings):
    """The environment of a cut whose output is slow: the shim, for the files of the case's directory.

    fsync=N, close=N and stride=N are milliseconds each fsync, close and sync_file_range waits; log=FILE
    records the cut's sync_file_range calls; error="E:K" fails the K-th of them with errno E;
    directory_error=E fails the flush of the case's directory itself with errno E.
    """
    assert SHIM.is_file(), f"{SHIM} is not built: the test's data names it"
    names = {"fsync": "HSTREAM_SLOW_FSYNC_MS", "close": "HSTREAM_SLOW_CLOSE_MS",
             "stride": "HSTREAM_SLOW_SYNC_RANGE_MS", "log": "HSTREAM_SYNC_RANGE_LOG",
             "error": "HSTREAM_SYNC_RANGE_ERROR", "directory_error": "HSTREAM_DIRECTORY_FSYNC_ERROR"}
    environment = {**os.environ, "LD_PRELOAD": str(SHIM),
                   "HSTREAM_SLOW_FILES_IN": os.path.realpath(case.directory)}
    environment.update({names[name]: str(value) for name, value in settings.items()})
    return environment


def seconds_said(lines, stage):
    """The seconds of a stage's lines, in the order they were said."""
    return [int(line.rsplit("seconds=", 1)[1]) for line in lines if line.startswith(f"HSTREAM_SHIFTS stage={stage} ")]


# A line a cut repeats while it waits: how far the copy is, before its last byte; that the commit, or the
# removal of a temporary, has taken another second.
REPEATED = re.compile(r"HSTREAM_SHIFTS stage=(cut done=(\d+) total=(?!\2\n)\d+"
                      r"|(publish|discard) done=\d+ total=\d+ seconds=[1-9]\d*)\n")


def steady(text):
    """What a cut says without the lines it repeats while it waits.

    Any disk can make a commit wait a second when the host is busy, and the cut then says so: what a case
    holds a cut's output to is the rest. `waits` holds the repeated lines themselves, where the shim makes
    the wait.
    """
    return "".join(line for line in text.splitlines(keepends=True) if not REPEATED.fullmatch(line))


def full_pipe():
    """A pipe that takes no more: whoever writes to it waits until the other end is read."""
    read_end, write_end = os.pipe()
    os.set_blocking(write_end, False)
    for piece in (b"x" * 65536, b"x"):
        try:
            while True:
                os.write(write_end, piece)
        except BlockingIOError:
            pass
    os.set_blocking(write_end, True)
    return read_end, write_end


def drain(read_end):
    while os.read(read_end, 1 << 16):
        pass
    os.close(read_end)


def wait_until(holds, what):
    for _ in range(6000):
        if holds():
            return
        time.sleep(0.005)
    raise AssertionError(f"waited half a minute for {what}")


def closing(numbers):
    """What a child does just before it becomes the tool, which then starts with those descriptors closed."""
    def close():
        for number in numbers:
            os.close(number)
    return close


def handles(pid, number):
    """Whether a process has a handler for a signal, as the kernel tells it."""
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("SigCgt:"):
            return bool(int(line.split()[1], 16) & (1 << (number - 1)))
    return False


def sleeps(pid):
    """Whether a process waits in a call that a signal ends, as the kernel tells it."""
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] == "S"
    except OSError:
        return False


def standard_descriptors(pid):
    """What a process's standard input, output and error are open on, as the kernel tells it: None for a closed one."""
    found = []
    for number in range(3):
        try:
            found.append(os.readlink(f"/proc/{pid}/fd/{number}"))
        except OSError:
            found.append(None)
    return found


def descriptors_of(pid, path):
    """How many descriptors of a process are open on a path itself."""
    wanted, count = os.path.realpath(path), 0
    for descriptor in os.listdir(f"/proc/{pid}/fd"):
        try:
            count += os.readlink(f"/proc/{pid}/fd/{descriptor}") == wanted
        except OSError:
            pass
    return count


def holds_file_in(pid, directory):
    """Whether a process has a file of a directory open, named or not."""
    prefixes = {str(directory) + "/", os.path.realpath(directory) + "/"}
    try:
        for descriptor in os.listdir(f"/proc/{pid}/fd"):
            try:
                target = os.readlink(f"/proc/{pid}/fd/{descriptor}")
            except OSError:
                continue
            if any(target.startswith(prefix) for prefix in prefixes):
                return True
    except OSError:
        pass
    return False


class Case:
    """One run of the tool into a directory of its own, so that what it leaves can be listed."""
    count = 0

    def __init__(self, tool, root):
        Case.count += 1
        self.tool = tool
        self.directory = root / f"out-{Case.count}"
        self.directory.mkdir()
        self.out = self.directory / "cut.mp4"

    def run(self, *arguments, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        options.setdefault("stdout", subprocess.PIPE)
        options.setdefault("stderr", subprocess.PIPE)
        return subprocess.run([str(self.tool), *map(str, arguments)], text=True, timeout=60, **options)

    def start(self, *arguments, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        options.setdefault("stderr", subprocess.PIPE)
        return subprocess.Popen([str(self.tool), *map(str, arguments)], text=True, **options)

    def left(self):
        return sorted(os.listdir(self.directory))


def main(tool, maker, baseline, schema):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    # Under Bazel the scratch is the test's own directory.
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        root = Path(directory)
        source = written(maker, "h264", root / "source.mp4")
        ranges = root / "ranges.txt"
        # The format the owner's tool writes, with what else a list may hold: a comment, blank lines, a
        # tab, a fraction, minutes without hours, seconds alone, a line end from another system.
        ranges.write_text("00:00:01 00:00:02\n# the second shift\n\n  \t\n00:02.5\t00:00:03\r\n3.25 3.5\n")

        cut_end_to_end(tool, root, source, ranges)
        chapters_of_ranges(tool, root, source, written(maker, "hevc", root / "one-idr.mp4"))
        other_sources(tool, root, maker)
        usage(tool, root, source, ranges)
        refusals(tool, root, source, ranges, written(maker, "reordered", root / "reordered.mp4"))
        failures(tool, root, source, ranges)
        stops(tool, root, source, ranges)
        long = written(maker, "h264", root / "long.mp4", "6000")
        waits(tool, root, source, ranges, long)
        writeback(tool, root, long)
        hevc(tool, root, ranges, written(maker, "hevc", root / "hevc.mp4"))
        whole_groups(tool, root, written(maker, "hevc-reordering", root / "master.mp4"))

        games = Games(tool, root, baseline, schema)
        import_a_table(games)
        import_times(games)
        import_a_document(games)
        lists(games)
        list_output(games)
        other_encodings(games)
        import_usage(games)
        import_refusals(games)
        import_edges(games)
        waits_and_owners(games)
        changed_source(tool, root, source)
        configuration(games)

        videos(games, maker)
        video_choices(games, maker)
        video_reports(games, maker)
        video_usage(games, maker)
        video_refusals(games, maker)
        video_dry_run_refusals(games, maker)
        video_dry_run_output(games, maker)
        video_stops(games, maker)
        video_waits(games, maker)
        video_after_the_name(games, maker)
        video_configuration(games, maker)


def cut_end_to_end(tool, root, source, ranges):
    case = Case(tool, root)
    done = case.run("cut", source, case.out, ranges)
    assert done.returncode == DONE, done
    assert done.stderr == "", done.stderr
    size = case.out.stat().st_size
    # Where each range begins: on the key picture at or before its start, and one after the other in the cut.
    assert steady(done.stdout) == (
        "range 1: 00:00:01.000 to 00:00:02.000 begins 0.000 s early, at 00:00:00.000 of the cut\n"
        "range 2: 00:00:02.500 to 00:00:03.000 begins 0.166 s early, at 00:00:01.000 of the cut\n"
        "range 3: 00:00:03.250 to 00:00:03.500 begins 0.250 s early, at 00:00:01.666 of the cut\n"
        f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n"
        + publish_line(size) +
        f"cut 3 ranges into {case.out}: 00:00:02.166 of video, {size} bytes; the sound ends 0.009 s after the video\n"
    ), done.stdout
    assert boxes(case.out) == ["ftyp", "moov", "mdat"], boxes(case.out)
    assert case.left() == ["cut.mp4"], case.left()
    # One chapter a range, where its wanted start lands.
    assert first_chapter(case.out) == (0, "Range 1 of 3, from 00:00:01.000"), first_chapter(case.out)
    # A new file as any other of this user's: not the private mode of the temporary it was written through.
    mask = os.umask(0)
    os.umask(mask)
    assert stat.S_IMODE(case.out.stat().st_mode) == 0o666 & ~mask, oct(case.out.stat().st_mode)

    # The switch is taken for an H.264 source too, where it does not change the cut, and so are words
    # after `--`, which are files whatever they look like.
    plain = case.out.read_bytes()
    for arguments in (("--any-key-picture", source, "OUT", ranges),
                      ("--", source, "OUT", ranges),
                      (source, "--any-key-picture", "OUT", "--", ranges)):
        again = Case(tool, root)
        result = again.run("cut", *[again.out if word == "OUT" else word for word in arguments])
        assert result.returncode == DONE and again.out.read_bytes() == plain, (arguments, result)
    # A cut waits for nobody: the switch every command takes changes nothing of it.
    hurried = Case(tool, root)
    result = hurried.run("cut", "--no-wait", source, hurried.out, ranges)
    assert result.returncode == DONE and hurried.out.read_bytes() == plain, result
    # After `--` a word is a file: a switch of the command, a switch of the tool, a second `--`, a help.
    for word in ("--any-key-picture", "--follow-stdin", "--no-wait", "--", "--help", "-h"):
        dashed = Case(tool, root)
        result = dashed.run("cut", "--", source, dashed.out, word)
        assert result.returncode == MISSING, (word, result)
        assert result.stderr == f"hstream-shifts cut: {word} is not there\n" and result.stdout == "", (word, result)
        assert dashed.left() == [], (word, dashed.left())
    # A lone `-` is a file too, before `--` as after it.
    dashed = Case(tool, root)
    result = dashed.run("cut", source, dashed.out, "-")
    assert result.returncode == MISSING and result.stderr == "hstream-shifts cut: - is not there\n", result

    # Whoever reads the tool's output may go away: the cut is made all the same.
    deaf = Case(tool, root)
    read_end, write_end = os.pipe()
    os.close(read_end)
    result = deaf.run("cut", source, deaf.out, ranges, stdout=write_end)
    os.close(write_end)
    assert result.returncode == DONE and deaf.out.read_bytes() == plain, result
    # Started with standard descriptors closed, the tool opens /dev/null in the place of each before it
    # opens a file, so no file of the cut gets one of their numbers and the cut is made. A file gets the
    # lowest free number: with the input and the output closed the cut's own file would be the output,
    # and the ranges' lines would be written into it.
    for numbers in ((0,), (1,), (2,), (0, 1), (0, 2), (1, 2), (0, 1, 2)):
        closed = Case(tool, root)
        result = closed.run("cut", source, closed.out, ranges, preexec_fn=closing(numbers))
        assert result.returncode == DONE and closed.out.read_bytes() == plain, (numbers, result)
        assert result.stderr == "" and closed.left() == ["cut.mp4"], (numbers, result.stderr, closed.left())

    # More ranges than a chapter list holds are cut without one, and the tool says so.
    many = root / "many.txt"
    many.write_text("00:00:01 00:00:01.1\n" * 256)
    crowded = Case(tool, root)
    result = crowded.run("cut", source, crowded.out, many)
    assert result.returncode == DONE, result
    assert result.stderr == "hstream-shifts cut: more than 255 ranges, so the cut has no chapter list\n", result.stderr
    assert b"chpl" not in crowded.out.read_bytes() and b"chpl" in plain
    many.write_text("00:00:01 00:00:01.1\n" * 255)
    listed = Case(tool, root)
    result = listed.run("cut", source, listed.out, many)
    assert result.returncode == DONE and result.stderr == "" and b"chpl" in listed.out.read_bytes(), result
    assert b"Range 255 of 255, from 00:00:01.000" in listed.out.read_bytes()

    # How the sound's end is told: before the video's, and at it. 31 pictures are 48.4 frames of sound, and
    # the cut gets 48; 16 pictures are 25 frames to the tick.
    for text, length, pictures, sound in (("1 2.03\n", "00:00:01.033", 31, "0.009 s before"),
                                          ("1 1.52\n", "00:00:00.533", 16, "0.000 s after")):
        listing = root / "sound.txt"
        listing.write_text(text)
        case = Case(tool, root)
        result = case.run("cut", source, case.out, listing)
        size = case.out.stat().st_size
        assert result.returncode == DONE and result.stdout.splitlines()[-1] == (
            f"cut 1 range into {case.out}: {length} of video, {size} bytes; the sound ends {sound} the video"), result
        # A range ends with the last picture that begins before its end, which here ends after it: that is
        # not a range that ends late.
        assert result.stdout.splitlines()[0] == (
            f"range 1: 00:00:01.000 to 00:00:0{text.split()[1]}0 begins 0.000 s early, "
            "at 00:00:00.000 of the cut"), result.stdout


def chapters_of_ranges(tool, root, source, one_idr):
    """The chapter of each range stands in that range, where its wanted start lands.

    `source` has a key picture every third of a second; `one_idr` is an HEVC file whose only IDR picture
    is its first, so each of its ranges begins at the file's start.
    """
    def cut(video, text):
        listing = root / "chapters.txt"
        listing.write_text(text)
        case = Case(tool, root)
        result = case.run("cut", video, case.out, listing)
        assert result.returncode == DONE and result.stderr == "", result
        return chapters(case.out)

    second = 10 ** 7
    # Ranges that overlap: the second's start is in the first too, a second before the first's end.
    assert cut(source, "1 3\n2 4\n") == [(0, "Range 1 of 2, from 00:00:01.000"),
                                          (2 * second, "Range 2 of 2, from 00:00:02.000")]
    # A range asked for twice, and three times.
    assert cut(source, "1 2\n1 2\n") == [(0, "Range 1 of 2, from 00:00:01.000"),
                                          (second, "Range 2 of 2, from 00:00:01.000")]
    assert [at for at, _ in cut(source, "1 2\n1 2\n1 2\n")] == [0, second, 2 * second]
    # Ranges that touch inside a picture: the picture on the screen at 2.010 s ends the first range and,
    # being a key picture, begins the second, whose start lies 10 ms into it.
    assert cut(source, "1 2.01\n2.01 3\n") == [(0, "Range 1 of 2, from 00:00:01.000"),
                                                (10433333, "Range 2 of 2, from 00:00:02.010")]
    # Ranges that touch at a picture's start share nothing.
    assert [at for at, _ in cut(source, "1 2\n2 3\n")] == [0, second]
    # Against the source's order. Where each range begins on a key picture of its own the chapters follow
    # the ranges; where the first range's lead-in holds the second's start, they still do.
    assert cut(source, "3 3.5\n1 2\n") == [(0, "Range 1 of 2, from 00:00:03.000"),
                                            (second // 2, "Range 2 of 2, from 00:00:01.000")]
    assert cut(one_idr, "3 3.5\n1 2\n") == [(3 * second, "Range 1 of 2, from 00:00:03.000"),
                                             (45 * second // 10, "Range 2 of 2, from 00:00:01.000")]
    # Every range of that file begins with the same pictures: each chapter stands after its own range's.
    assert [at for at, _ in cut(one_idr, "1 2\n1 2\n0.5 1\n")] == [second, 3 * second, 45 * second // 10]


def other_sources(tool, root, maker):
    """Sources of other shapes: without sound, with a third track, with pictures that begin late."""
    listing = root / "first-second.txt"
    listing.write_text("0 1\n")

    case = Case(tool, root)
    result = case.run("cut", written(maker, "h264", root / "silent.mp4", "silent"), case.out, listing)
    size = case.out.stat().st_size
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout.splitlines()[-1] == f"cut 1 range into {case.out}: 00:00:01.000 of video, {size} bytes", result

    case = Case(tool, root)
    result = case.run("cut", written(maker, "h264", root / "other.mp4", "other-track"), case.out, listing)
    assert result.returncode == DONE, result
    assert result.stderr == ("hstream-shifts cut: the source's tracks that are neither its video nor its sound "
                             "are not copied (1)\n"), result.stderr
    assert case.left() == ["cut.mp4"], case.left()

    # Pictures that begin half a second into the movie: a range from the start begins late, with the first
    # picture, and its chapter stands where that picture lands.
    case = Case(tool, root)
    result = case.run("cut", written(maker, "h264", root / "late.mp4", "late"), case.out, listing)
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout.splitlines()[0] == (
        "range 1: 00:00:00.000 to 00:00:01.000 begins 0.500 s late, at 00:00:00.000 of the cut"), result.stdout
    assert first_chapter(case.out) == (0, "Range 1 of 1, from 00:00:00.000"), first_chapter(case.out)


def usage(tool, root, source, ranges):
    case = Case(tool, root)
    takes = "hstream-shifts cut: cut takes a source, an output and a list of ranges\n" + SYNOPSIS
    unknown = "hstream-shifts: unknown command\n" + ALL
    for arguments, said in (((), ALL),
                            (("slice",), unknown),
                            (("--follow-stdin",), unknown),
                            (("cut",), takes),
                            (("cut", source, case.out), takes),
                            (("cut", source, case.out, ranges, ranges), takes),
                            (("cut", "--follow-stdin"), takes),
                            (("cut", source, case.out, ranges, "--fast"),
                             "hstream-shifts cut: unknown option --fast\n" + SYNOPSIS),
                            # Two switches of an earlier day: a range begins on an IDR picture without being
                            # asked to, and there is no cut without the unit that closes a range.
                            (("cut", source, case.out, ranges, "--idr-only"),
                             "hstream-shifts cut: unknown option --idr-only\n" + SYNOPSIS),
                            (("cut", source, case.out, ranges, "--no-end-of-sequence"),
                             "hstream-shifts cut: unknown option --no-end-of-sequence\n" + SYNOPSIS),
                            (("cut", source, case.out, ranges, "-x"),
                             "hstream-shifts cut: unknown option -x\n" + SYNOPSIS)):
        result = case.run(*arguments)
        assert result.returncode == USAGE, (arguments, result)
        assert result.stderr == said and result.stdout == "", (arguments, result)
        assert case.left() == [], (arguments, case.left())
    for arguments, said in ((("--help",), ALL), (("-h",), ALL), (("cut", "--help"), SYNOPSIS + SUMMARY),
                            (("cut", source, "-h", case.out), SYNOPSIS + SUMMARY)):
        result = case.run(*arguments)
        assert result.returncode == DONE and result.stderr == "", (arguments, result)
        assert result.stdout == said, (arguments, result.stdout)
    assert case.left() == [], case.left()


def refusals(tool, root, source, ranges, reordered):
    def refused(name, text, said, status=REFUSED):
        case = Case(tool, root)
        listing = root / f"{name}.txt"
        listing.write_text(text)
        result = case.run("cut", source, case.out, listing)
        assert result.returncode == status, (name, result)
        # What the tool says of a list begins with the list's name; what the splice says of a range does not.
        line = f"hstream-shifts cut: {listing if said[0] == ' ' else ''}{said}\n"
        assert result.stderr == line, (name, result.stderr)
        assert result.stdout == "" and case.left() == [], (name, result.stdout, case.left())

    # A row that cannot be read is named by its line, and its text is not repeated: such lists come from
    # sheets whose cells hold more than times.
    refused("words", "00:00:01 00:00:02\n\nSOMEBODY 00:00:03\n", " line 3" + NOT_A_RANGE)
    refused("three-fields", "00:00:01 00:00:02 00:00:01.5\n", " line 1" + NOT_A_RANGE)
    refused("one-field", "# first\n00:00:01\n", " line 2" + NOT_A_RANGE)
    refused("comment-after", "00:00:01 00:00:02 # shift 1\n", " line 1" + NOT_A_RANGE)
    refused("reversed", "00:00:01 00:00:02\n00:00:03 00:00:02\n", " line 2 ends at or before its start")
    refused("no-length", "1 1\n", " line 1 ends at or before its start")
    refused("no-length-at-the-start", "0 0\n", " line 1 ends at or before its start")
    refused("nothing", "# no ranges\n\n", " holds no range")
    refused("empty", "", " holds no range")
    refused("too-large", "# " + "x" * (1 << 20) + "\n00:00:01 00:00:02\n",
            " is larger than a list of ranges (1 MiB at most)")
    past = "holds no picture: the video runs from 00:00:00.000 to 00:00:04.000"
    refused("past-the-end", "00:00:01 00:00:02\n00:00:04 00:00:05\n", f"Range 2 (00:00:04.000 to 00:00:05.000) {past}")
    # Minutes and hours are read as such: what the tool read is in what the splice says of the range.
    refused("minutes", "1:15 1:02:03.5\n", f"Range 1 (00:01:15.000 to 01:02:03.500) {past}")
    refused("hours", "100:00:00 123456:59:59.999\n", f"Range 1 (100:00:00.000 to 123456:59:59.999) {past}")
    refused("fractions", "5.1 5.12\n", f"Range 1 (00:00:05.100 to 00:00:05.120) {past}")
    refused("thousandths", "5.123 6.007\n", f"Range 1 (00:00:05.123 to 00:00:06.007) {past}")
    # The largest list that is taken: a megabyte to the byte.
    case = Case(tool, root)
    largest = root / "largest.txt"
    row = "00:00:01 00:00:02\n"
    largest.write_text("#" + "x" * ((1 << 20) - len(row) - 2) + "\n" + row)
    assert largest.stat().st_size == 1 << 20
    assert case.run("cut", source, case.out, largest).returncode == DONE

    # Times: what is one and what is not, as a start and as an end.
    for good in ("0 1", "00:00:00.000 0:00:01", "59.999 60", "1:00 1:00.5", "000001 2", "0:59:59 1:00:00"):
        case = Case(tool, root)
        listing = root / "time.txt"
        listing.write_text(good + "\n")
        result = case.run("cut", source, case.out, listing)
        # Read as a time: the only refusal left is a range past the four seconds of the source.
        assert result.returncode == DONE or "holds no picture" in result.stderr, (good, result)
    for bad in ("1:", ":01", "1:2", "0:60", "1:00:00:00", "1.0005", "1.", "-1", "1,5", "0000001", "1e0", "+1",
                "1:60:00", "01:1", "1.5s", "1./", "1.+5", "/1", "x", "1:0x", "1 :2"):
        refused("bad-start", f"{bad} 3\n", " line 1" + NOT_A_RANGE)
        refused("bad-end", f"0 {bad}\n", " line 1" + NOT_A_RANGE)

    # A source the splice does not take is refused by what it is; one that is damaged is a failure.
    case = Case(tool, root)
    result = case.run("cut", reordered, case.out, ranges)
    assert result.returncode == REFUSED, result
    assert result.stderr == (
        f"hstream-shifts cut: {reordered} presents its pictures in another order than it decodes them (B frames), "
        "which the splice does not take\n"), result.stderr
    assert result.stdout == "" and case.left() == [], (result.stdout, case.left())

    # An output that exists is refused and stays as it is.
    case = Case(tool, root)
    case.out.write_text("kept")
    exists = f"hstream-shifts cut: {case.out} exists, and cut does not replace a file\n"
    result = case.run("cut", source, case.out, ranges)
    assert result.returncode == REFUSED and result.stderr == exists and result.stdout == "", result
    assert case.out.read_text() == "kept" and case.left() == ["cut.mp4"], case.left()
    # So is a name that leads nowhere, and the source itself.
    case = Case(tool, root)
    case.out.symlink_to(case.directory / "nowhere.mp4")
    result = case.run("cut", source, case.out, ranges)
    assert result.returncode == REFUSED and case.left() == ["cut.mp4"] and case.out.is_symlink(), (result, case.left())
    result = case.run("cut", source, source, ranges)
    assert result.returncode == REFUSED, result
    assert result.stderr == f"hstream-shifts cut: {source} exists, and cut does not replace a file\n", result.stderr
    # An output that appears while the cut is made is not replaced either. The tool's output goes into a pipe
    # that takes no more, so the tool waits where it says what it will cut: its temporary file is made, and
    # the cut is not written.
    case = Case(tool, root)
    read_end, write_end = full_pipe()
    process = case.start("cut", source, case.out, ranges, stdout=write_end)
    os.close(write_end)
    wait_until(lambda: holds_file_in(process.pid, case.directory), "the tool to make its temporary file")
    case.out.write_text("theirs")
    drain(read_end)
    errors = process.stderr.read()
    assert process.wait(timeout=60) == REFUSED, (process.returncode, errors)
    assert errors == f"hstream-shifts cut: {case.out} exists, and cut does not replace a file\n", errors
    assert case.out.read_text() == "theirs" and case.left() == ["cut.mp4"], case.left()

    # What is not there is not the same as what is refused.
    case = Case(tool, root)
    for absent in (root / "absent.mp4", source / "below-a-file.mp4"):
        result = case.run("cut", absent, case.out, ranges)
        assert result.returncode == MISSING and result.stderr == f"hstream-shifts cut: {absent} is not there\n", result
    for absent in (root / "absent.txt", ranges / "below-a-file.txt"):
        result = case.run("cut", source, case.out, absent)
        assert result.returncode == MISSING and result.stderr == f"hstream-shifts cut: {absent} is not there\n", result
    assert case.left() == [], case.left()


def failures(tool, root, source, ranges):
    case = Case(tool, root)
    damaged = root / "damaged.mp4"
    damaged.write_bytes(source.read_bytes()[:200])
    result = case.run("cut", damaged, case.out, ranges)
    assert result.returncode == FAILED, result
    assert result.stderr == f"hstream-shifts cut: {damaged} ends inside its moov box\n", result.stderr
    # An output that cannot be made is said in the tool's words: a directory that is not there or is a
    # file, a name that is a directory's, no name at all.
    nowhere = case.directory / "no-such-directory" / "cut.mp4"
    below = source / "cut.mp4"
    for out, said in ((nowhere, f"cannot open its directory {nowhere.parent}: No such file or directory"),
                      (below, f"cannot open its directory {source}: Not a directory"),
                      (f"{case.directory}/", "it names a directory, not a file"),
                      (f"{case.directory}/.", "it names a directory, not a file"),
                      (f"{case.directory}/..", "it names a directory, not a file"),
                      (".", "it names a directory, not a file"),
                      ("..", "it names a directory, not a file")):
        result = case.run("cut", source, out, ranges)
        assert result.returncode == FAILED and result.stdout == "", (out, result)
        assert result.stderr == f"hstream-shifts cut: cannot create {out}: {said}\n", (out, result.stderr)
    result = case.run("cut", source, "", ranges)
    assert result.returncode == FAILED and result.stdout == "", result
    assert result.stderr == "hstream-shifts cut: cannot create the output: its name is empty\n", result.stderr
    # A name without a directory is a file of the directory the tool runs in.
    result = case.run("cut", source, "here.mp4", ranges, cwd=case.directory)
    assert result.returncode == DONE and case.left() == ["here.mp4"], (result, case.left())
    (case.directory / "here.mp4").unlink()
    # A source that is no MP4 is said to be none, and no bytes of it are shown as the name of a box.
    result = case.run("cut", ranges, case.out, ranges)
    assert result.returncode == FAILED and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts cut: {ranges} is not an MP4: it holds neither a file type box nor a "
                             "movie box\n"), result.stderr
    # A list that is a directory can be opened and not read; one without permission cannot be opened.
    result = case.run("cut", source, case.out, case.directory)
    assert result.returncode == FAILED, result
    assert result.stderr == f"hstream-shifts cut: cannot read {case.directory}: Is a directory\n", result.stderr
    if os.geteuid() != 0:
        locked = root / "locked.txt"
        locked.write_text(ranges.read_text())
        locked.chmod(0)
        result = case.run("cut", source, case.out, locked)
        assert result.returncode == FAILED, result
        assert result.stderr == f"hstream-shifts cut: cannot open {locked}: Permission denied\n", result.stderr
    assert case.left() == [], case.left()

    # A write that fails part of the way, here at a size limit of one page: no file, and nothing left.
    def limited():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

    result = case.run("cut", source, case.out, ranges, preexec_fn=limited)
    assert result.returncode == FAILED, result
    assert result.stderr == "hstream-shifts cut: Cannot write the cut file: File too large\n", result.stderr
    assert case.left() == [], case.left()

    # A commit gives the file its name with one call and flushes the directory after it. Where that
    # flush fails, the cut is whole and under its name, and it stays: the tool says so in its own line
    # and fails. What stays is the file a commit that does not fail leaves, and nothing else. The same
    # command again is refused: the file is not the tool's to replace.
    plain = Case(tool, root)
    whole = plain.run("cut", source, plain.out, ranges)
    assert whole.returncode == DONE, whole
    case = Case(tool, root)
    result = case.run("cut", source, case.out, ranges, env=slow(case, directory_error=errno.EIO))
    assert result.returncode == FAILED, result
    assert result.stderr == (
        f"hstream-shifts cut: {case.out} holds the whole cut and has its name, but the commit failed after that: "
        "Program output is published but directory flush failed: Input/output error. "
        "The file is left as it is\n"), result.stderr
    # Every line of a cut that ends well but its last, which says that the cut was made.
    assert steady(result.stdout) == "".join(steady(whole.stdout).splitlines(keepends=True)[:-1]), result.stdout
    assert case.left() == ["cut.mp4"] and case.out.read_bytes() == plain.out.read_bytes(), case.left()
    result = case.run("cut", source, case.out, ranges)
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr == f"hstream-shifts cut: {case.out} exists, and cut does not replace a file\n", result.stderr
    assert case.left() == ["cut.mp4"] and case.out.read_bytes() == plain.out.read_bytes(), case.left()
    # The tool's line about such a file goes to its error output and into no file. Started with its error
    # and one other standard descriptor closed, the cut's own file would get the error's number and the line
    # would be written into the cut: the tool opens /dev/null in their place before it opens a file.
    for numbers in ((1, 2), (0, 2)):
        case = Case(tool, root)
        result = case.run("cut", source, case.out, ranges, env=slow(case, directory_error=errno.EIO),
                          preexec_fn=closing(numbers))
        assert result.returncode == FAILED and result.stderr == "", (numbers, result)
        assert case.left() == ["cut.mp4"] and case.out.read_bytes() == plain.out.read_bytes(), (numbers, case.left())


def stops(tool, root, source, ranges):
    def stopped(result, case):
        assert result.returncode == STOPPED, result
        assert result.stderr == STOPPED_LINE, result.stderr
        assert "HSTREAM_SHIFTS" not in steady(result.stdout) and case.left() == [], (result.stdout, case.left())

    # A line `q` or `quit` on standard input, with the input still open, stops a cut started with --follow-stdin.
    for line in (b"q\n", b"quit\n", b"q\r\n", b"quit\r\n", b"wait\nq\n",
                 b"a line that is far longer than any command\nq\n"):
        case = Case(tool, root)
        read_end, write_end = os.pipe()
        os.write(write_end, line)
        result = case.run("cut", source, case.out, ranges, "--follow-stdin", stdin=read_end)
        os.close(read_end)
        os.close(write_end)
        stopped(result, case)
    # So does the end of that input: whoever started the cut is gone.
    for place in (1, 2, 4):
        case = Case(tool, root)
        arguments = ["cut", source, case.out, ranges]
        arguments.insert(place, "--follow-stdin")
        stopped(case.run(*arguments), case)
    case = Case(tool, root)
    read_end, write_end = os.pipe()
    os.write(write_end, b"a line without its end")
    os.close(write_end)
    stopped(case.run("cut", source, case.out, ranges, "--follow-stdin", stdin=read_end), case)
    os.close(read_end)
    # Lines that are no command, with the input still open, stop nothing.
    for line in (b"", b"x\nqq\nQ\nquit now\n q\nq \n\rq\nq\r\r\nquitq\n", b"q", b"quit", b"x"):
        case = Case(tool, root)
        read_end, write_end = os.pipe()
        os.write(write_end, line)
        result = case.run("cut", source, case.out, ranges, "--follow-stdin", stdin=read_end)
        os.close(read_end)
        os.close(write_end)
        assert result.returncode == DONE and case.left() == ["cut.mp4"], (line, result)
    # Without the flag neither the end of the input nor a `q` on it stops the cut: under nohup, or with
    # its input closed, a long command has to run on.
    case = Case(tool, root)
    assert case.run("cut", source, case.out, ranges).returncode == DONE and case.left() == ["cut.mp4"]
    case = Case(tool, root)
    read_end, write_end = os.pipe()
    os.write(write_end, b"q\n")
    os.close(write_end)
    result = case.run("cut", source, case.out, ranges, stdin=read_end)
    os.close(read_end)
    assert result.returncode == DONE and case.left() == ["cut.mp4"], result

    # A signal. The list of ranges comes through a pipe, so the test knows when the tool has started and
    # set its handlers; the tool's output goes into a pipe that takes no more, so it cannot finish before
    # the signal is sent.
    for number in (signal.SIGINT, signal.SIGTERM):
        case = Case(tool, root)
        listing = root / f"ranges-{int(number)}.fifo"
        os.mkfifo(listing)
        read_end, write_end = full_pipe()
        process = case.start("cut", source, case.out, listing, stdout=write_end)
        os.close(write_end)
        with open(listing, "w") as pipe:
            pipe.write(ranges.read_text())
        process.send_signal(number)
        drain(read_end)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED, (number, process.returncode, errors)
        assert errors == STOPPED_LINE and case.left() == [], (errors, case.left())

    # A signal while the tool waits for its list: the wait ends. First while it waits for the list's
    # first byte, with the pipe's other end held open; then while it waits to open a pipe that nobody
    # writes, once the kernel says its handlers are set. The signal is sent until the tool is gone, because
    # one that arrives between two of the tool's steps interrupts nothing.
    def signalled(process):
        for _ in range(3000):
            process.send_signal(signal.SIGTERM)
            try:
                process.wait(timeout=0.01)
                break
            except subprocess.TimeoutExpired:
                pass
        errors = process.stderr.read()
        process.stdout.close()
        process.stderr.close()
        return process.returncode, errors

    case = Case(tool, root)
    listing = root / "ranges-never.fifo"
    os.mkfifo(listing)
    process = case.start("cut", source, case.out, listing, stdout=subprocess.PIPE)
    with open(listing, "w"):
        assert signalled(process) == (STOPPED, STOPPED_LINE) and case.left() == [], case.left()
    case = Case(tool, root)
    listing = root / "ranges-unwritten.fifo"
    os.mkfifo(listing)
    process = case.start("cut", source, case.out, listing, stdout=subprocess.PIPE)
    wait_until(lambda: handles(process.pid, signal.SIGTERM), "the tool to set its handlers")
    assert signalled(process) == (STOPPED, STOPPED_LINE) and case.left() == [], case.left()
    # Started with its three standard descriptors closed, the tool waits for such a list with /dev/null in
    # the place of each: the list is the first file a cut opens, so no file of it can get one of their
    # numbers. A stop ends the wait as before, and is said to nobody.
    case = Case(tool, root)
    listing = root / "ranges-closed.fifo"
    os.mkfifo(listing)
    process = case.start("cut", source, case.out, listing, stdout=subprocess.PIPE, preexec_fn=closing((0, 1, 2)))

    def reopened():
        return handles(process.pid, signal.SIGTERM) and standard_descriptors(process.pid) == ["/dev/null"] * 3

    wait_until(reopened, "the tool to open /dev/null in the place of its standard descriptors")
    assert signalled(process) == (STOPPED, "") and case.left() == [], case.left()


def together(*cases):
    """Runs cases side by side that spend their time waiting: each of them sleeps for seconds in the shim."""
    failed = []

    def run(case):
        try:
            case()
        except Exception:  # pylint: disable=broad-except
            failed.append(traceback.format_exc())

    threads = [threading.Thread(target=run, args=(case,)) for case in cases]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    assert not failed, "\n".join(failed)


def waits(tool, root, source, ranges, long):
    """What a cut says while one call on its output waits, as on a network share, and how it is stopped then.

    `long` is a source of 200 seconds, 2.7 MB: twenty-one ranges of all of it are three strides and a rest.
    """
    plain = Case(tool, root)
    said = steady(plain.run("cut", source, plain.out, ranges).stdout).splitlines(keepends=True)
    size = plain.out.stat().st_size
    assert said[3:5] == [f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n", publish_line(size)], said

    def lines(case, text):
        return [line.replace(str(case.out), str(plain.out)) for line in text.splitlines(keepends=True)]

    def repeated(case, text, stage, most):
        """The lines of a cut without those it repeats, after holding a stage's to a count from one upward.

        The shim's wait is half a second longer than the last line it leaves time for. A host too busy to
        wake a thread in that half second leaves that line out, and one whose disk makes the cut wait
        longer adds lines; neither changes that the count begins with one and misses none.
        """
        counted = [second for second in seconds_said(text.splitlines(), stage) if second > 0]
        assert counted == list(range(1, len(counted) + 1)) and len(counted) >= most - 1, (stage, counted, text)
        return lines(case, steady(text))

    def slow_commit(case):
        # The commit waits two and a half seconds for its synchronization: the cut says at once that the
        # commit has begun, and again after each second of it. The file is the one a commit that does
        # not wait leaves.
        began = time.monotonic()
        result = case.run("cut", source, case.out, ranges, env=slow(case, fsync=2500))
        assert result.returncode == DONE and result.stderr == "", result
        assert time.monotonic() - began >= 2.5, "the commit did not wait: is the shim loaded?"
        assert repeated(case, result.stdout, "publish", 2) == said, (result.stdout, said)
        assert case.out.read_bytes() == plain.out.read_bytes() and case.left() == ["cut.mp4"], case.left()

    def stopped_in_commit(case, number):
        # A stop that arrives while the commit waits is taken when the wait ends: no file, and nothing
        # left. The lines go on meanwhile, so whoever asked for the stop sees that the cut is at work.
        # The stop is sent a second into the wait, on the line that says so: sent on the commit's first
        # line it can reach the cut before the commit has asked whether to begin.
        process = case.start("cut", source, case.out, ranges, stdout=subprocess.PIPE, env=slow(case, fsync=2500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publish_line(size):
                # While it waits the cut holds its output's directory open once: what looked at the
                # output's name beforehand has let go.
                assert descriptors_of(process.pid, case.directory) == 1, os.listdir(f"/proc/{process.pid}/fd")
            if line == publish_line(size, 1):
                process.send_signal(number)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == STOPPED_LINE, (number, process.returncode, errors)
        assert repeated(case, "".join(heard), "publish", 2) == said[:5], (heard, said)
        assert case.left() == [], case.left()

    def stopped_then_slow_to_discard(case):
        # The seconds of a step count from that step: a commit that waited two seconds and was stopped
        # is followed by a removal whose first line comes a second into it and says one.
        process = case.start("cut", source, case.out, ranges, stdout=subprocess.PIPE,
                             env=slow(case, fsync=2100, close=1500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publish_line(size, 1):
                process.send_signal(signal.SIGTERM)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == STOPPED_LINE, (process.returncode, errors)
        text = "".join(heard)
        assert repeated(case, text, "publish", 2) == said[:5] and repeated(case, text, "discard", 2) == said[:5], text
        assert f"HSTREAM_SHIFTS stage=discard done={size} total={size} seconds=1\n" in text, text
        assert case.left() == [], case.left()

    def quit_in_commit(case):
        # So is a line `q`: the commit asks once more when its synchronization is done.
        process = case.start("cut", source, case.out, ranges, "--follow-stdin", stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, env=slow(case, fsync=1500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publish_line(size, 1):
                process.stdin.write("q\n")
                process.stdin.flush()
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == STOPPED_LINE, (process.returncode, errors)
        process.stdin.close()
        assert repeated(case, "".join(heard), "publish", 2) == said[:5] and case.left() == [], (heard, case.left())

    def slow_discard(case):
        # A cut that is stopped gives up its temporary, and closing that waits where the file system
        # has not yet been sent what was written. Nothing is said of a removal that takes no time; one
        # that takes two and a half seconds is said after each second. The cut is stopped before its
        # first byte here.
        result = case.run("cut", source, case.out, ranges, "--follow-stdin", env=slow(case, close=2500))
        assert result.returncode == STOPPED and result.stderr == STOPPED_LINE, result
        assert repeated(case, result.stdout, "discard", 2) == said[:3], (result.stdout, said)
        assert f"HSTREAM_SHIFTS stage=discard done=0 total={size} seconds=1\n" in result.stdout, result.stdout
        assert case.left() == [], case.left()

    def failed_discard(case):
        # A cut that fails gives its temporary up in the same way: here its output appears while it is
        # written, as in `refusals`.
        read_end, write_end = full_pipe()
        process = case.start("cut", source, case.out, ranges, stdout=write_end, env=slow(case, close=2500))
        os.close(write_end)
        wait_until(lambda: holds_file_in(process.pid, case.directory), "the tool to make its temporary file")
        case.out.write_text("theirs")
        heard = b""
        while True:
            piece = os.read(read_end, 1 << 16)
            if not piece:
                break
            heard += piece
        os.close(read_end)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == REFUSED, (process.returncode, errors)
        assert errors == f"hstream-shifts cut: {case.out} exists, and cut does not replace a file\n", errors
        text = heard.decode()
        assert repeated(case, text[text.index("range 1:"):], "discard", 2) == said[:5], (text, said)
        assert f"HSTREAM_SHIFTS stage=discard done={size} total={size} seconds=1\n" in text, text
        assert case.out.read_text() == "theirs" and case.left() == ["cut.mp4"], case.left()

    def reader_gone(case):
        # A reader that has stopped reading is not waited for by the thread that repeats: a stop still
        # ends the cut. The cut's output is a pipe of one page that the lines up to the commit's first
        # fill to the byte, so the line that is due a second later has no room.
        read_end, write_end = os.pipe()
        room = fcntl.fcntl(write_end, fcntl.F_SETPIPE_SZ, 4096)
        first = "".join(said[:5]).encode()
        assert os.write(write_end, b"x" * (room - len(first))) == room - len(first)
        process = case.start("cut", source, case.out, ranges, stdout=write_end, env=slow(case, fsync=2500))
        os.close(write_end)
        # The commit has begun once the pipe holds the tool's lines: then it takes no more. The stop is
        # sent after the second at which the thread that repeats has its first line to say.
        wait_until(lambda: fcntl.ioctl(read_end, termios.FIONREAD, bytes(4)) == struct.pack("i", room),
                   "the cut's first lines")
        time.sleep(1.3)
        process.send_signal(signal.SIGTERM)
        try:
            status = process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            raise AssertionError("a cut whose reader does not read was not stopped by SIGTERM") from None
        assert status == STOPPED and process.stderr.read() == STOPPED_LINE, status
        assert os.read(read_end, room + 1) == b"x" * (room - len(first)) + first
        os.close(read_end)
        assert case.left() == [], case.left()

    def reader_late(case):
        # A reader that reads late hears each line once. The cut's output is a pipe of one page that
        # the ranges' lines fill to the byte, so the copy's last line waits for the reader, past the
        # second after which the thread that repeats has a line to say.
        read_end, write_end = os.pipe()
        room = fcntl.fcntl(write_end, fcntl.F_SETPIPE_SZ, 4096)
        first = "".join(said[:3]).encode()
        assert os.write(write_end, b"x" * (room - len(first))) == room - len(first)
        process = case.start("cut", source, case.out, ranges, stdout=write_end)
        os.close(write_end)
        wait_until(lambda: fcntl.ioctl(read_end, termios.FIONREAD, bytes(4)) == struct.pack("i", room),
                   "the ranges' lines")
        time.sleep(1.5)
        heard = b""
        while True:
            piece = os.read(read_end, 1 << 16)
            if not piece:
                break
            heard += piece
        os.close(read_end)
        assert process.wait(timeout=60) == DONE and process.stderr.read() == "", process.returncode
        assert lines(case, steady(heard[room - len(first):].decode())) == said, (heard, said)

    def copied_of(text):
        """The counts of a cut's copy lines, in the order they were said."""
        return [int(line.split()[2].split("=")[1]) for line in text.splitlines() if "stage=cut " in line]

    def slow_copy(case):
        # While the copy waits for the file system the cut says how far it is, after each second: here
        # each of the five calls that hand a stride over waits 700 ms. What is said is the count the
        # copy had reached before the write that waits, less than one piece short of a stride at least,
        # and never the last byte, which the working thread says.
        listing = root / "slow-copy.txt"
        listing.write_text("0 200\n" * 21)
        began = time.monotonic()
        result = case.run("cut", long, case.out, listing, env=slow(case, stride=700, fsync=1500))
        took = time.monotonic() - began
        assert result.returncode == DONE and result.stderr == "" and took >= 5, (took, result)
        whole = case.out.stat().st_size
        copied = copied_of(result.stdout)
        assert copied[-1] == whole and copied == sorted(copied), copied
        assert 2 <= len(copied) - 1 <= int(took), (took, copied)
        assert all(STRIDE - PIECE < done < whole for done in copied[:-1]), copied
        # The commit that follows is said once when it begins, and then after each second of its own:
        # the time of the copy's next line, half a second into the commit, is the copy's and is given up.
        waited = seconds_said(result.stdout.splitlines(), "publish")
        assert waited[:1] == [0] and waited == list(range(len(waited))), (waited, result.stdout)

    def slow_last_stride(case):
        # The copy's last write can be the one that completes a stride, and its hand-over waits as any
        # other does: here two and a half seconds. The cut says how far the copy is after each second of
        # that wait too, and the last byte when the wait is over. Six ranges of everything and one of
        # 46.333 s are a stride and 112 bytes, and the last write brings more than those: the one call
        # the shim records hands over the whole file.
        listing = root / "last-stride.txt"
        listing.write_text("0 200\n" * 6 + "0 46.333\n")
        record = root / "last-stride-calls.txt"
        began = time.monotonic()
        result = case.run("cut", long, case.out, listing, env=slow(case, stride=2500, log=record))
        took = time.monotonic() - began
        assert result.returncode == DONE and result.stderr == "" and took >= 2.5, (took, result)
        whole = case.out.stat().st_size
        assert whole - STRIDE < PIECE and record.read_text() == f"0 {whole} {START}\n", (whole, record.read_text())
        copied = copied_of(result.stdout)
        assert copied[-1] == whole and 1 <= len(copied) - 1 <= int(took), (took, copied)
        assert all(STRIDE - PIECE < done < STRIDE for done in copied[:-1]), copied

    cases = [Case(tool, root) for _ in range(11)]
    together(lambda: slow_copy(cases[9]),
             lambda: slow_last_stride(cases[10]),
             lambda: slow_commit(cases[0]),
             lambda: stopped_in_commit(cases[1], signal.SIGINT),
             lambda: stopped_in_commit(cases[2], signal.SIGTERM),
             lambda: stopped_then_slow_to_discard(cases[3]),
             lambda: quit_in_commit(cases[4]),
             lambda: slow_discard(cases[5]),
             lambda: failed_discard(cases[6]),
             lambda: reader_gone(cases[7]),
             lambda: reader_late(cases[8]))

    # The thread that repeats is told when the cut is over: a cut does not wait out that thread's
    # second. The commit waits 1.3 s, so that the thread has said a line and sleeps toward its next,
    # 0.7 s away; five cuts, so that a busy host has to delay each of them to hide it. Their outputs
    # lie in memory, where the commit's own synchronization takes no time: on a busy disk it took the
    # half second that tells the two apart, for all five at once.
    took = []

    def timed(case):
        began = time.monotonic()
        assert case.run("cut", source, case.out, ranges, env=slow(case, fsync=1300)).returncode == DONE
        took.append(time.monotonic() - began)

    if os.access("/dev/shm", os.W_OK | os.X_OK):
        with tempfile.TemporaryDirectory(dir="/dev/shm") as memory:
            cases = [Case(tool, Path(memory)) for _ in range(5)]
            together(*[lambda case=case: timed(case) for case in cases])
        assert 1.3 <= min(took) < 1.8, f"five cuts whose commit waits 1.3 s took {sorted(took)} s"

    # The lines that are repeated come from a second thread. A process that may start none cuts all the
    # same and says what the working thread says: that the commit has begun, and nothing while it waits.
    if os.geteuid() != 0:
        def no_more_threads():
            resource.setrlimit(resource.RLIMIT_NPROC, (1, 1))

        case = Case(tool, root)
        result = case.run("cut", source, case.out, ranges, env=slow(case, fsync=1500), preexec_fn=no_more_threads)
        assert result.returncode == DONE and result.stderr == "", result
        assert lines(case, result.stdout) == said and case.out.read_bytes() == plain.out.read_bytes(), result.stdout


def writeback(tool, root, source):
    """How a cut hands its output to the file system while it writes: a stride at a time.

    `source` is 200 seconds, 2.7 MB. The shim records the cut's calls and fails one where a case says so.
    """
    def cut(ranges, **settings):
        listing = root / "strides.txt"
        listing.write_text("0 200\n" * ranges)
        case = Case(tool, root)
        record = root / f"calls-{Case.count}.txt"
        result = case.run("cut", source, case.out, listing, env=slow(case, log=record, **settings))
        calls = [tuple(map(int, line.split())) for line in record.read_text().splitlines()] if record.exists() else []
        return case, result, calls

    # Twenty-one ranges are three strides and a rest. The stretch just written is started on its way,
    # then the one before it is waited for. The stretches follow one another from the file's first
    # byte, each a stride and less than one piece more; the rest, less than a stride, is the commit's.
    began = time.monotonic()
    case, result, calls = cut(21)
    took = time.monotonic() - began
    assert result.returncode == DONE and result.stderr == "", result
    size = case.out.stat().st_size
    assert size > 3 * STRIDE, size
    # The copy is said after each second of it and at its last byte: not at its start, and not at every
    # write, of which there are thousands.
    assert f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n" in result.stdout, result.stdout
    assert result.stdout.count("stage=cut ") <= 1 + int(took), (took, result.stdout)
    starts = [call for call in calls if call[2] == START]
    assert len(starts) == 3 and all(STRIDE <= count < STRIDE + PIECE for _, count, _ in starts), calls
    at, expected = 0, []
    for number, (offset, count, _) in enumerate(starts):
        assert offset == at, calls
        expected.append((offset, count, START))
        if number > 0:
            expected.append(starts[number - 1][:2] + (START_AND_WAIT,))
        at += count
    assert calls == expected and size - at < STRIDE, (calls, size)

    # Any answer but "not here" is a write that failed: the cut fails with it and leaves nothing. The
    # kernel says such an error once, so the commit's own synchronization would not hear of it again.
    for number, which, text in ((errno.EIO, 1, "Input/output error"),
                                (errno.ENOSPC, 2, "No space left on device"),
                                (errno.EIO, 3, "Input/output error")):
        case, result, calls = cut(21, error=f"{number}:{which}")
        assert result.returncode == FAILED, (number, which, result)
        assert result.stderr == f"hstream-shifts cut: cannot write {case.out}: {text}\n", result.stderr
        assert calls == expected[:which] and case.left() == [], (calls, case.left())
        # The copy ends there: it is not written to its last byte first, and nothing is published.
        assert f"done={size} " not in result.stdout and "stage=publish" not in result.stdout, result.stdout

    # A file system without the call, or an output that is no file, is written as before the call was
    # there: the cut is made, the same bytes, and the call is not tried again. Seven ranges are one
    # stride and a rest.
    case, result, calls = cut(7)
    assert result.returncode == DONE and len(calls) == 1 and calls[0][0::2] == (0, START), (result, calls)
    whole = case.out.read_bytes()
    for number in (errno.ESPIPE, errno.EINVAL, errno.ENOSYS):
        case, result, again = cut(7, error=f"{number}:1")
        assert result.returncode == DONE and result.stderr == "", (number, result)
        assert again == calls and case.out.read_bytes() == whole and case.left() == ["cut.mp4"], (number, again)
    # Fourteen ranges are two strides: with the first call not taken, the second stride asks nothing.
    case, result, calls = cut(14)
    assert result.returncode == DONE and len(calls) == 3, (result, calls)
    case, result, again = cut(14, error=f"{errno.ESPIPE}:1")
    assert result.returncode == DONE and again == calls[:1], (result, again)


def media(path):
    """The bytes of a cut's samples: what its last box, the media, holds."""
    data, at = path.read_bytes(), 0
    while at + 8 <= len(data):
        size, name = struct.unpack(">I4s", data[at:at + 8])
        header = 8
        if size == 1:
            size, header = struct.unpack(">Q", data[at + 8:at + 16])[0], 16
        if name == b"mdat":
            return data[at + header:at + size]
        at += size
    raise AssertionError(f"{path} has no media box")


# The unit that closes an HEVC range: a length of two, then the end of sequence. No sample of the
# hand-made files holds a zero byte but in its lengths, so in a cut's media these six bytes are that unit.
END_OF_SEQUENCE = bytes((0, 0, 0, 2, 0x48, 1))


def hevc(tool, root, ranges, source):
    """A range of an HEVC source begins on an IDR picture; --any-key-picture reaches the splice and changes that."""
    for name, flags in (("idr", ()), ("any", ("--any-key-picture",))):
        case = Case(tool, root)
        result = case.run("cut", source, case.out, ranges, *flags)
        assert result.returncode == DONE and result.stderr == "", (name, result)
        early = [line.split(" begins ")[1].split(" s early")[0] for line in result.stdout.splitlines()[:3]]
        # The source's one IDR picture is its first: every range goes back to it, unless any key picture
        # may start one.
        assert early == (["1.000", "2.500", "3.250"] if name == "idr" else ["0.000", "0.166", "0.250"]), (name, early)
        assert " late" not in result.stdout, (name, result.stdout)
        # One unit closes each of the three ranges, whichever picture it began on.
        assert media(case.out).count(END_OF_SEQUENCE) == 3, (name, media(case.out).count(END_OF_SEQUENCE))


def whole_groups(tool, root, source):
    """A source whose parameter set lets a decoder hold a picture back is cut in whole groups, and the tool says so.

    Four seconds with an IDR picture every half second. The first range lies inside a group, the second is
    two groups to the picture, the third begins in a group and ends in the stream's last.
    """
    listing = root / "groups.txt"
    listing.write_text("0.6 0.7\n1 2\n3.2 3.9\n")
    outputs = set()
    for flags in ((), ("--any-key-picture",)):
        case = Case(tool, root)
        result = case.run("cut", source, case.out, listing, *flags)
        assert result.returncode == DONE, result
        assert result.stderr == ("hstream-shifts cut: the source may show its pictures in another order than it stores "
                                 "them, so each range ends with a whole group of pictures\n"), result.stderr
        size = case.out.stat().st_size
        assert steady(result.stdout) == (
            "range 1: 00:00:00.600 to 00:00:00.700 begins 0.100 s early and ends 0.300 s late, "
            "at 00:00:00.000 of the cut\n"
            "range 2: 00:00:01.000 to 00:00:02.000 begins 0.000 s early, at 00:00:00.500 of the cut\n"
            "range 3: 00:00:03.200 to 00:00:03.900 begins 0.200 s early and ends 0.100 s late, "
            "at 00:00:01.500 of the cut\n"
            f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n"
            + publish_line(size) +
            f"cut 3 ranges into {case.out}: 00:00:02.500 of video, {size} bytes; "
            "the sound ends 0.004 s before the video\n"), result.stdout
        assert media(case.out).count(END_OF_SEQUENCE) == 3, media(case.out).count(END_OF_SEQUENCE)
        outputs.add(case.out.read_bytes())
    # Which key pictures may start a range is not asked of such a source: the two cuts are one.
    assert len(outputs) == 1
    # A range that runs past the stream's end ends there, and is not said to end late. One that ends a
    # millisecond before its group does is.
    listing.write_text("3.6 9\n0.6 0.999\n")
    case = Case(tool, root)
    result = case.run("cut", source, case.out, listing)
    assert result.returncode == DONE, result
    assert result.stdout.splitlines()[:2] == [
        "range 1: 00:00:03.600 to 00:00:09.000 begins 0.100 s early, at 00:00:00.000 of the cut",
        "range 2: 00:00:00.600 to 00:00:00.999 begins 0.100 s early and ends 0.001 s late, "
        "at 00:00:00.500 of the cut"], result.stdout


# A table as a sheet exports it: a column of names that is not read, a quoted cell that holds a comma.
TABLE = ('Player,Side,Number,Start,End,Confidence\n'
         '"SOMEBODY, A.",home,17,812.5,00:14:31,0.93\n'
         'SOMEBODY B,away,07,5,1:05\n'
         'SOMEBODY C,home,17,0:18:22,0:19:20.500,0.41\n')
ARCHIVE = "game-a-program_4k_output-with-audio-3.mp4"
# The document a detector writes: teams called A and B, times in seconds of the archive.
DOCUMENT = {
    "game": "a-game-of-some-name", "clock": "archive_seconds", "solver": "made-up-1.0",
    "teams": {
        "A": {"told_apart_by": "a made-up rule", "skaters": ["5", "17"], "goalies_not_predicted": ["31"],
              "discovered_not_on_roster": [{"number": "21", "stock_looks": 37, "segments_with_two_looks": 9,
                                            "explained_by_listed": 0.12}],
              "listed_but_replaced": ["75"], "never_read": ["99"]},
        "B": {"told_apart_by": "a made-up rule", "skaters": ["8"], "goalies_not_predicted": [],
              "discovered_not_on_roster": [], "listed_but_replaced": [], "never_read": []},
    },
    "players": [
        {"team": "B", "number": "8", "shifts": [], "candidates": []},
        {"team": "A", "number": "17",
         "shifts": [{"start": 512.0, "end": 571.0, "confidence": 0.93, "inferred": False, "reads": 7, "review": False,
                     "votes": 2.8, "posterior": 0.91},
                    {"start": 242.0, "end": 317.0, "confidence": 0.657, "inferred": True, "reads": 0, "review": True,
                     "votes": 2.0, "posterior": 0.866}],
         "candidates": [{"start": 600.0, "end": 612.0, "decoder": "presence", "confidence": 0.349, "reads": 0,
                         "posterior": 0.775},
                        {"start": 184.0, "end": 242.0, "decoder": "paths", "confidence": 0.339, "reads": 1,
                         "posterior": 0.188}]},
        {"team": "A", "number": "5",
         "shifts": [{"start": 0.0, "end": 58.0, "confidence": 0.976, "inferred": False, "reads": 15}], "candidates": []},
    ],
    "unnamed": [{"team": "A", "start": 7.0, "end": 26.0, "slots": 1}, {"team": "B", "start": 40.0, "end": 70.0, "slots": 2},
                {"number": "11", "start": 100.0, "end": 160.0, "reads": 6}],
    "play": [[7.01, 70.47], [100.1, 181.38]],
    "periods": [[7.01, 994.39], [1086.89, 2436.13]],
    "notes": "a note of SOMEBODY's that is not kept",
}


class Games:
    """Made-up game directories, and the tool run on them with a baseline of the test's choosing."""

    def __init__(self, tool, root, baseline, schema):
        self.tool = tool
        self.root = root / "games"
        self.root.mkdir()
        self.shipped = baseline.parent
        self.schema = schema.read_text()
        self.count = 0
        self.table = self.root / "table.csv"
        self.table.write_text(TABLE)

    def new(self, name="game-a"):
        """A game directory that holds one file of its own and no state."""
        self.count += 1
        game = self.root / f"root-{self.count}" / name
        game.mkdir(parents=True)
        (game / "notes.txt").write_text("a file of the game's own")
        return game

    def config(self, text):
        """A configuration root whose baseline is this text."""
        self.count += 1
        directory = self.root / f"config-{self.count}"
        directory.mkdir()
        (directory / "baseline.yaml").write_text(text)
        return directory

    def file(self, name, text):
        self.count += 1
        path = self.root / f"file-{self.count}-{name}"
        path.write_text(text)
        return path

    def environment(self, config):
        return {**os.environ, "HM_CONFIG_ROOT": str(config or self.shipped)}

    def run(self, *arguments, config=None, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(self.tool), *map(str, arguments)], env=self.environment(config), text=True,
                              capture_output=True, timeout=60, **options)

    def start(self, *arguments, config=None):
        return subprocess.Popen([str(self.tool), *map(str, arguments)], env=self.environment(config), text=True,
                                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def record(self, game, name, start_ns, run="run-a", game_id="game-a"):
        """A recording as a run leaves one: the shipped schema, one completed run, the launch it archived."""
        database = sqlite3.connect(game / name)
        if not database.execute("SELECT count(*) FROM sqlite_master").fetchone()[0]:
            database.executescript(self.schema)
        database.execute("INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,"
                         "completed,sample_count) VALUES(?,?,'2026-12-01T01:25:00Z','hstream','','',1,300000)",
                         (run, game_id))
        database.execute("INSERT INTO config_events VALUES(?,1,0,'run-configuration','','','run.yaml',?)",
                         (run, f"launch: {{start-time-ns: {start_ns}}}\n"))
        database.commit()
        database.close()


def tree(directory):
    """Every path below a directory, sorted."""
    return sorted(str(path.relative_to(directory)) for path in directory.rglob("*"))


def other_filesystem(beside):
    """A new directory on another filesystem than a path's, which the caller removes; None where this host gives
    the test none it can write to."""
    here = os.stat(beside).st_dev
    for root in ("/dev/shm", "/tmp", "/var/tmp"):
        try:
            if os.stat(root).st_dev != here:
                return Path(tempfile.mkdtemp(prefix="shifts-tool-", dir=root))
        except OSError:
            continue
    return None


def inventory(game):
    """The rows of a game's inventory for its shift directory: path, kind, role and producer."""
    listed = json.loads((game / "_hockeymon" / "manifest.json").read_text())
    return [(entry["path"], entry["kind"], entry["role"], entry["producer"]) for entry in listed["files"]
            if entry["path"].startswith("_hockeymon/shifts")]


def shifts_of(document):
    """A list's players with their shifts as (start, end) in milliseconds."""
    return [(player["side"], player["number"], [(shift["start_ms"], shift["end_ms"]) for shift in player["shifts"]])
            for player in document["players"]]


def import_a_table(games):
    game = games.new()
    result = games.run("import", game, "--name", "first", games.table, "--format", "table", "--clock", "game")
    assert result.returncode == DONE and result.stderr == "", result
    path = game / "_hockeymon" / "shifts" / "imported-first.json"
    assert result.stdout == f"imported 3 shifts of 2 players as imported-first: {path}\n", result.stdout
    # The game's root gains its state directory and no file; the state directory holds the inventory and
    # the shift directory, and the shift directory the lock, the list and the work directory, which is empty.
    assert sorted(os.listdir(game)) == ["_hockeymon", "notes.txt"], os.listdir(game)
    assert tree(game / "_hockeymon") == [".manifest.lock", "manifest.json", "shifts", "shifts/.lock",
                                         "shifts/imported-first.json", "shifts/work"], tree(game / "_hockeymon")
    # The inventory names each by the role it gives every game's state, with this producer.
    rows = [("_hockeymon/shifts", "directory", "saved-state", "shifts"),
            ("_hockeymon/shifts/.lock", "file", "recovery", "shifts"),
            ("_hockeymon/shifts/imported-first.json", "file", "saved-state", "shifts"),
            ("_hockeymon/shifts/work", "directory", "temporary", "shifts")]
    assert inventory(game) == rows, inventory(game)
    # The list: game time in whole milliseconds, a player a side and a number, and no name anywhere.
    text = path.read_text()
    document = json.loads(text)
    assert set(document) == {"schema", "created_utc", "game_id", "bounds", "source", "players"}, sorted(document)
    assert (document["schema"], document["game_id"], document["bounds"]) == ("hstream-shifts-v1", "game-a", "stay")
    assert document["source"] == {"kind": "imported", "format": "table",
                                  "sha256": hashlib.sha256(TABLE.encode()).hexdigest()}, document["source"]
    assert document["players"] == [
        {"side": "home", "number": "17", "shifts": [
            {"start_ms": 812500, "end_ms": 871000, "confidence": 0.93, "inferred": False},
            {"start_ms": 1102000, "end_ms": 1160500, "confidence": 0.41, "inferred": False}]},
        {"side": "away", "number": "07", "shifts": [
            {"start_ms": 5000, "end_ms": 65000, "confidence": 1.0, "inferred": False}]}], document["players"]
    assert "SOMEBODY" not in text and "Player" not in text
    # A confidence stands with three decimals as the nearest double; an integer never as a real.
    assert '"confidence" : 0.93000000000000005' in text and '"start_ms" : 812500,' in text, text
    assert stat.S_IMODE(path.stat().st_mode) == 0o600, oct(path.stat().st_mode)
    made = time.strptime(document["created_utc"], "%Y-%m-%dT%H:%M:%SZ")
    assert abs(time.mktime(time.gmtime()) - time.mktime(made)) < 600, document["created_utc"]

    # `list` reads it: a player a line, the length on the ice under that name.
    listed = games.run("list", game)
    assert listed.returncode == DONE and listed.stderr == "", listed
    assert listed.stdout == (f"imported-first: game game-a, imported from a table, made {document['created_utc']}\n"
                             "an interval is a stay on the ice\n"
                             "home\n"
                             "  17  2 shifts, on ice 00:01:57.000\n"
                             "away\n"
                             "  07  1 shift, on ice 00:01:00.000\n"), listed.stdout
    summary = games.run("list", game, "--json")
    assert summary.returncode == DONE and summary.stderr == "", summary
    assert json.loads(summary.stdout) == {
        "schema": "hstream-shifts-summary-v1", "list": "imported-first", "game_id": "game-a",
        "created_utc": document["created_utc"], "source": "imported", "bounds": "stay",
        "players": [{"side": "home", "number": "17", "shifts": 2, "on_ice_ms": 117000, "inferred": 0, "candidates": 0},
                    {"side": "away", "number": "07", "shifts": 1, "on_ice_ms": 60000, "inferred": 0, "candidates": 0}],
        "unnamed": [], "warnings": []}, summary.stdout
    # A reader changes nothing: the look for a list takes no lock and writes no file.
    assert tree(game / "_hockeymon") == [".manifest.lock", "manifest.json", "shifts", "shifts/.lock",
                                         "shifts/imported-first.json", "shifts/work"], tree(game / "_hockeymon")

    # A second import of the name replaces the list; one of another name stands beside it. A game that has
    # state is asked whether an operation owns it, which leaves the admission's lock file.
    again = games.file("again.tsv", "side\tnumber\tstart\tend\nhome\t4\t10\t20\n")
    result = games.run("import", game, "--name=first", "--format=table", "--clock=game", "--bounds=clip", again)
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout == f"imported 1 shift of 1 player as imported-first: {path}\n", result.stdout
    replaced = json.loads(path.read_text())
    assert shifts_of(replaced) == [("home", "4", [(10000, 20000)])] and replaced["bounds"] == "clip", replaced
    # What an interval is can be said either way for either kind of file.
    for words, bounds in ((("--format", "table", "--bounds", "stay"), "stay"),
                          (("--format", "times", "--player", "home:4", "--bounds", "stay"), "stay"),
                          (("--format", "times", "--player", "home:4", "--bounds", "clip"), "clip"),
                          (("--format", "times", "--player", "home:4"), "clip"), (("--format", "table"), "stay")):
        source = games.file("rows", "0:10 0:20\n" if "times" in words else "side,number,start,end\nhome,4,10,20\n")
        other = games.new()
        result = games.run("import", other, "--name", "bounds", "--clock", "game", source, *words)
        assert result.returncode == DONE, (words, result)
        made = json.loads((other / "_hockeymon" / "shifts" / "imported-bounds.json").read_text())
        assert made["bounds"] == bounds, (words, made["bounds"])
    result = games.run("import", game, "--name", "second", games.table, "--format", "table", "--clock", "game")
    assert result.returncode == DONE, result
    assert tree(game / "_hockeymon") == [".game-operation.lock", ".manifest.lock", "manifest.json", "shifts",
                                         "shifts/.lock", "shifts/imported-first.json", "shifts/imported-second.json",
                                         "shifts/work"], tree(game / "_hockeymon")
    assert inventory(game) == rows[:3] + [("_hockeymon/shifts/imported-second.json", "file", "saved-state", "shifts"),
                                          rows[3]], inventory(game)
    assert sorted(os.listdir(game)) == ["_hockeymon", "notes.txt"], os.listdir(game)
    assert (game / "notes.txt").read_text() == "a file of the game's own"

    # The game's id is its directory's name, however the directory is written, unless the command says otherwise.
    for arguments, game_id in (((f"{game}/",), "game-a"), ((game.parent / "." / "game-a",), "game-a"),
                               ((game, "--game-id", "game-of-another-name"), "game-of-another-name")):
        result = games.run("import", *arguments, "--name", "named", games.table, "--format", "table", "--clock", "game")
        assert result.returncode == DONE, result
        named = json.loads((game / "_hockeymon" / "shifts" / "imported-named.json").read_text())
        assert named["game_id"] == game_id, (arguments, named["game_id"])
    # A file can come through a pipe.
    result = games.run("import", game, "--name", "piped", "/dev/stdin", "--format", "table", "--clock", "game",
                       stdin=None, input=TABLE)
    assert result.returncode == DONE, result
    assert shifts_of(json.loads((game / "_hockeymon" / "shifts" / "imported-piped.json").read_text())) == shifts_of(
        document)


def import_times(games):
    """One player's list of times, as positions in an archive whose start is found, never assumed."""
    game = games.new()
    times = games.file("times.txt", "00:00:01 00:00:02\n# the second shift\n\n00:02.5\t00:00:03\r\n3.25 3.5\n")
    (game / ARCHIVE).write_text("video")
    path = game / "_hockeymon" / "shifts" / "imported-seventeen.json"
    base = ("import", game, "--name", "seventeen", times, "--format", "times", "--player", "home:17", "--clock",
            "archive", "--archive")

    def imported(*more, archive=ARCHIVE):
        result = games.run(*base, archive, *more)
        return result.returncode, result.stdout, result.stderr

    # Nothing says where the archive begins: it is not imported, and nothing is written.
    not_recorded = (f"hstream-shifts import: the game time at which {ARCHIVE} begins is not recorded: no completed "
                    "receipt names it, no database of its run states a start and it has no sidecar that does. No "
                    "start is assumed: give it with --archive-start\n")
    assert imported() == (REFUSED, "", not_recorded), imported()
    assert sorted(os.listdir(game)) == [ARCHIVE, "notes.txt"], os.listdir(game)
    # The person's word, where nothing is recorded.
    begins = f"its times were positions in {ARCHIVE}, which begins at "
    wrote = f"imported 3 shifts of 1 player as imported-seventeen: {path}\n" + begins
    assert imported("--archive-start", "5:02") == (DONE, wrote + "00:05:02.000 of the game (person)\n", ""), imported(
        "--archive-start", "5:02")
    document = json.loads(path.read_text())
    assert document["bounds"] == "clip" and document["clock"] == {"origin_ns": 302000000000, "origin_source": "person"}
    assert document["source"]["archive"] == {"name": ARCHIVE, "route": "program_4k", "size": 5,
                                             "start_time_ms": 302000}, document["source"]
    assert shifts_of(document) == [("home", "17", [(303000, 304000), (304500, 305000), (305250, 305500)])], document
    # What `list` says of it: whose times they were, that an interval is a clip, and where the archive begins.
    listed = games.run("list", game)
    assert (listed.returncode, listed.stderr) == (DONE, ""), listed
    assert listed.stdout == (
        f"imported-seventeen: game game-a, imported from a player's times, made {document['created_utc']}\n"
        "an interval is a clip, cut as it stands\n"
        f"the archive {ARCHIVE} begins at 00:05:02.000 of the game (person)\n"
        "home\n"
        "  17  3 shifts, clips 00:00:01.750\n"), listed.stdout
    # The archive's sidecar states its start; and a word that agrees with it changes nothing.
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    assert imported() == (DONE, wrote + "00:05:00.000 of the game (sidecar)\n", ""), imported()
    assert imported("--archive-start=00:05:00") == (DONE, wrote + "00:05:00.000 of the game (sidecar)\n", "")
    document = json.loads(path.read_text())
    assert document["clock"] == {"origin_ns": 300000000000, "origin_source": "sidecar"}, document["clock"]
    assert shifts_of(document) == [("home", "17", [(301000, 302000), (302500, 303000), (303250, 303500)])], document
    # The database of the archive's run comes before the sidecar: the start its launch recorded.
    games.record(game, "game-a_telemetry-3.db", 301000000000)
    assert imported() == (DONE, wrote + "00:05:01.000 of the game (launch.start-time-ns)\n", ""), imported()
    document = json.loads(path.read_text())
    assert document["clock"] == {"origin_ns": 301000000000, "origin_source": "launch.start-time-ns"}, document["clock"]
    # A word against what is recorded is refused with both, and the list stays as it was.
    before = path.read_text()
    assert imported("--archive-start", "0:05:02") == (
        REFUSED, "", f"hstream-shifts import: the start given for {ARCHIVE}, 00:05:02.000, is not its recorded start, "
        "00:05:01.000 (launch.start-time-ns)\n"), imported("--archive-start", "0:05:02")
    assert path.read_text() == before
    # An archive that is named and not there: its start is the person's, and the tool says that it is not there.
    absent = "game-a-stitched_output-with-audio-9.mp4"
    assert imported("--archive-start", "10:00", archive=absent) == (
        DONE, f"imported 3 shifts of 1 player as imported-seventeen: {path}\nits times were positions in {absent}, "
        "which begins at 00:10:00.000 of the game (person)\n",
        f"hstream-shifts import: {absent} is not in the game directory now: the list names it and its start\n")
    document = json.loads(path.read_text())
    assert document["source"]["archive"] == {"name": absent, "route": "stitched", "start_time_ms": 600000}
    # A file that is no archive of the game is of no run, whatever its name ends in: a reel as Highlights names
    # one, the third made of Program 7, is not run 3's, whose database stands in the game. No start is assumed
    # for it, and the person's word is its start.
    reel = "game-a-highlights-program-7-3.mp4"
    before = path.read_text()
    assert imported(archive=reel) == (
        REFUSED, "", f"hstream-shifts import: the game time at which {reel} begins is not recorded: no completed "
        "receipt names it and it has no sidecar that states a start; its name is not that of an archive of the game "
        "game-a, so no run's database is asked. No start is assumed: give it with --archive-start\n"), imported(
            archive=reel)
    assert path.read_text() == before
    assert imported("--archive-start", "0", archive=reel) == (
        DONE, f"imported 3 shifts of 1 player as imported-seventeen: {path}\nits times were positions in {reel}, "
        "which begins at 00:00:00.000 of the game (person)\n",
        f"hstream-shifts import: {reel} is not in the game directory now: the list names it and its start\n")
    document = json.loads(path.read_text())
    assert document["clock"] == {"origin_ns": 0, "origin_source": "person"}, document["clock"]
    assert document["source"]["archive"] == {"name": reel, "start_time_ms": 0}, document["source"]
    # An archive is a file of the game directory, named there or by a path that leads there.
    assert imported(archive=game / ARCHIVE)[0] == DONE
    outside = games.file("elsewhere.mp4", "video")
    assert imported("--archive-start", "0", archive=outside) == (
        REFUSED, "", f"hstream-shifts import: {outside} is not a file of the game directory: an archive is named by "
        "its file name there\n"), imported("--archive-start", "0", archive=outside)
    # The game's root gained no file through all of it.
    assert sorted(os.listdir(game)) == sorted([ARCHIVE, ARCHIVE + ".hstream-archive.json", "_hockeymon",
                                               "game-a_telemetry-3.db", "notes.txt"]), os.listdir(game)


def import_a_document(games):
    """A detector's document: its teams given their sides by the person, its seconds made game time exactly."""
    game = games.new()
    (game / ARCHIVE).write_text("video")
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    source = games.file("pred.json", json.dumps(DOCUMENT))
    base = ("import", game, "--name", "detected", source, "--format", "list", "--clock", "archive", "--archive", ARCHIVE)
    # Without the teams' sides nothing is imported: which team is which is not guessed.
    result = games.run(*base)
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts import: {source}: players[0].team names a team the import was given no "
                             "side for\n"), result.stderr
    assert not (game / "_hockeymon").exists()
    result = games.run(*base, "--teams", "A=home,B=away")
    assert result.returncode == DONE and result.stderr == "", result
    path = game / "_hockeymon" / "shifts" / "imported-detected.json"
    assert result.stdout == (f"imported 3 shifts of 4 players as imported-detected: {path}\nits times were positions "
                             f"in {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"), result.stdout
    text = path.read_text()
    document = json.loads(text)
    assert shifts_of(document) == [("home", "5", [(300000, 358000)]),
                                   ("home", "17", [(542000, 617000), (812000, 871000)]),
                                   ("home", "31", []), ("away", "8", [])], shifts_of(document)
    assert document["players"][2]["role"] == "goalie" and "role" not in document["players"][0]
    seventeen = document["players"][1]
    assert seventeen["shifts"][0] == {"start_ms": 542000, "end_ms": 617000, "confidence": 0.657, "inferred": True,
                                      "reads": 0, "votes": 2.0, "posterior": 0.866}, seventeen["shifts"][0]
    assert seventeen["candidates"] == [
        {"start_ms": 484000, "end_ms": 542000, "decoder": "paths", "confidence": 0.339, "reads": 1, "posterior": 0.188},
        {"start_ms": 900000, "end_ms": 912000, "decoder": "presence", "confidence": 0.349, "reads": 0,
         "posterior": 0.775}], seventeen["candidates"]
    assert document["unnamed"] == [{"side": "home", "start_ms": 307000, "end_ms": 326000, "slots": 1},
                                   {"side": "away", "start_ms": 340000, "end_ms": 370000, "slots": 2},
                                   {"number": "11", "start_ms": 400000, "end_ms": 460000, "reads": 6}], document["unnamed"]
    assert document["play"] == [[307010, 370470], [400100, 481380]] and document["play_source"] == "imported"
    assert document["periods"] == [{"number": 1, "start_ms": 307010, "end_ms": 1294390},
                                   {"number": 2, "start_ms": 1386890, "end_ms": 2736130}], document["periods"]
    assert document["teams"] == {
        "home": {"decided_by": "a made-up rule",
                 "discovered": [{"number": "21", "looks": 37, "segments": 9, "explained": 0.12}],
                 "replaced": ["75"], "never_read": ["99"]},
        "away": {"decided_by": "a made-up rule"}}, document["teams"]
    assert document["source"] == {"kind": "imported", "format": "list",
                                  "sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
                                  "archive": {"name": ARCHIVE, "route": "program_4k", "size": 5,
                                              "start_time_ms": 300000}}, document["source"]
    # The detector's name for the game, its note and what it calls its teams are not kept.
    for word in ("SOMEBODY", "a-game-of-some-name", "made-up-1.0", "review", '"A"', '"B"', "notes"):
        assert word not in text, word

    # `list` of it: on the ice and in play are two lengths under two names; what was not named; the periods,
    # said to be estimates; what the detector found of the roster.
    listed = games.run("list", game)
    assert listed.returncode == DONE and listed.stderr == "", listed
    assert listed.stdout == (
        f"imported-detected: game game-a, imported from a detector's list, made {document['created_utc']}\n"
        "an interval is a stay on the ice\n"
        f"the archive {ARCHIVE} begins at 00:05:00.000 of the game (sidecar)\n"
        "home\n"
        "  5   1 shift, on ice 00:00:58.000, in play 00:00:50.990\n"
        "  17  2 shifts, on ice 00:02:14.000, in play 00:00:00.000, 1 without a read, 2 candidates\n"
        "  31  goalie, no shifts\n"
        "away\n"
        "  8   no shifts\n"
        "unnamed, home: 1 stretch over 00:00:19.000\n"
        "unnamed, away: 1 stretch over 00:00:30.000\n"
        "unnamed, of a number both sides wear: 1 stretch over 00:01:00.000\n"
        "periods estimated from the play (imported): 1 from 00:05:07.010 to 00:21:34.390; 2 from 00:23:06.890 to "
        "00:45:36.130\n"
        "home, found and not on the roster: 21\n"
        "home, on the roster and replaced: 75\n"
        "home, on the roster and never read: 99\n"), listed.stdout
    summary = json.loads(games.run("list", game, "--json").stdout)
    assert summary["players"] == [
        {"side": "home", "number": "5", "shifts": 1, "on_ice_ms": 58000, "in_play_ms": 50990, "inferred": 0,
         "candidates": 0},
        {"side": "home", "number": "17", "shifts": 2, "on_ice_ms": 134000, "in_play_ms": 0, "inferred": 1,
         "candidates": 2},
        {"side": "home", "number": "31", "role": "goalie", "shifts": 0, "on_ice_ms": 0, "in_play_ms": 0, "inferred": 0,
         "candidates": 0},
        {"side": "away", "number": "8", "shifts": 0, "on_ice_ms": 0, "in_play_ms": 0, "inferred": 0, "candidates": 0}
    ], summary["players"]
    assert summary["unnamed"] == [{"side": "home", "stretches": 1, "length_ms": 19000},
                                  {"side": "away", "stretches": 1, "length_ms": 30000},
                                  {"stretches": 1, "length_ms": 60000}], summary["unnamed"]
    assert {key: value for key, value in summary.items() if key not in ("players", "unnamed")} == {
        "schema": "hstream-shifts-summary-v1", "list": "imported-detected", "game_id": "game-a",
        "created_utc": document["created_utc"], "source": "imported", "bounds": "stay", "warnings": []}, summary
    assert list(summary) == ["schema", "list", "game_id", "created_utc", "source", "bounds", "players", "unnamed",
                             "warnings"], list(summary)

    # The other way round the same players are the other side's; and the clock the document declares has to be
    # the clock the command states.
    result = games.run(*base, "--teams=B=home,A=away")
    assert result.returncode == DONE, result
    swapped = json.loads(path.read_text())
    assert [(player["side"], player["number"]) for player in swapped["players"]] == [
        ("home", "8"), ("away", "5"), ("away", "17"), ("away", "31")], swapped["players"]
    # What the detector found of the roster is said under the side it was given.
    listed = games.run("list", game).stdout.splitlines()
    assert listed[-3:] == ["away, found and not on the roster: 21", "away, on the roster and replaced: 75",
                           "away, on the roster and never read: 99"], listed
    # One candidate is a candidate and two are candidates; two stretches nobody was named for are counted as two
    # and timed once where they overlap; two numbers are joined.
    other = json.loads(json.dumps(DOCUMENT))
    del other["players"][1]["candidates"][0]
    other["unnamed"].insert(1, {"team": "A", "start": 20.0, "end": 30.0, "slots": 2})
    other["teams"]["A"]["never_read"] = ["99", "98"]
    result = games.run("import", game, "--name", "other", games.file("other.json", json.dumps(other)), "--format",
                       "list", "--clock", "archive", "--archive", ARCHIVE, "--teams", "A=home,B=away")
    assert result.returncode == DONE, result
    listed = games.run("list", game, "--shifts", "imported-other").stdout.splitlines()
    assert listed[5] == "  17  2 shifts, on ice 00:02:14.000, in play 00:00:00.000, 1 without a read, 1 candidate", listed[5]
    assert listed[9] == "unnamed, home: 2 stretches over 00:00:23.000", listed[9]
    assert listed[-1] == "home, on the roster and never read: 99, 98", listed[-1]
    summary = json.loads(games.run("list", game, "--shifts", "imported-other", "--json").stdout)
    assert summary["unnamed"][0] == {"side": "home", "stretches": 2, "length_ms": 23000}, summary["unnamed"]
    assert summary["players"][1]["candidates"] == 1, summary["players"][1]
    (game / "_hockeymon" / "shifts" / "imported-other.json").unlink()
    result = games.run("import", game, "--name", "detected", source, "--format", "list", "--clock", "game", "--teams",
                       "A=home,B=away")
    assert result.returncode == REFUSED, result
    assert result.stderr == (f"hstream-shifts import: {source}: clock: the document's times are archive_seconds, and "
                             "the import was told --clock game\n"), result.stderr
    # A time that is finer than a millisecond is not rounded: it is refused by its member.
    fine = json.loads(json.dumps(DOCUMENT))
    fine["players"][1]["shifts"][0]["end"] = 571.0004
    result = games.run(*base[:4], games.file("fine.json", json.dumps(fine)), *base[5:], "--teams", "A=home,B=away")
    assert result.returncode == REFUSED and result.stderr.endswith(
        ": players[1].shifts[0].end is not a time in seconds, to the millisecond\n"), result
    # Times of clips: what an interval is can be said for a list of times too.
    clips = games.file("clips.txt", "0:10 0:20\n")
    result = games.run("import", game, "--name", "clips", clips, "--format", "times", "--player", "away:u1", "--clock",
                       "game")
    assert result.returncode == DONE, result
    listed = games.run("list", game, "--shifts", "imported-clips")
    assert listed.stdout.splitlines()[1:] == ["an interval is a clip, cut as it stands", "away",
                                              "  u1  1 shift, clips 00:00:10.000"], listed.stdout
    assert json.loads(games.run("list", game, "--shifts=imported-clips", "--json").stdout)["players"] == [
        {"side": "away", "number": "u1", "shifts": 1, "clips_ms": 10000, "inferred": 0, "candidates": 0}]


def lists(games):
    """Which list `list` reads, and what it says of a game that has none or of a list it cannot read."""
    game = games.new()
    shifts = game / "_hockeymon" / "shifts"

    def listed(*arguments):
        result = games.run("list", game, *arguments)
        return result.returncode, result.stdout[:result.stdout.find(":")] if result.returncode == DONE else result.stderr

    assert listed() == (MISSING, "hstream-shifts list: the game has no shift list\n"), listed()
    # A look for a list makes nothing: the game still has no state.
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    for name in ("a", "b"):
        assert games.run("import", game, "--name", name, games.table, "--format", "table", "--clock",
                         "game").returncode == DONE
    # Two imports and none named: the choice is the person's, and the names are said.
    assert listed() == (REFUSED, "hstream-shifts list: the game has 2 imported lists and no detected one: name one of "
                        "imported-a, imported-b\n"), listed()
    assert listed("--shifts", "imported-b") == (DONE, "imported-b") and listed("--shifts=imported-a") == (
        DONE, "imported-a"), listed("--shifts", "imported-b")
    assert listed("--shifts", "imported-c") == (MISSING, "hstream-shifts list: the game has no list imported-c\n")
    assert listed("--run", "3") == (MISSING, "hstream-shifts list: the game has no list of run 3\n"), listed("--run", "3")
    assert listed("--run", "123456789012345678") == (
        MISSING, "hstream-shifts list: the game has no list of run 123456789012345678\n"), listed("--run", "1" * 18)
    assert listed("--run", "0") == (MISSING, "hstream-shifts list: the game has no list of run 0\n")
    assert listed("--run", "9") == (MISSING, "hstream-shifts list: the game has no list of run 9\n")
    assert listed("--shifts", "../../notes") == (
        REFUSED, "hstream-shifts list: a list is named imported-NAME, or shifts with its run's label and number, such "
        "as shifts-3; what was given is neither\n"), listed("--shifts", "../../notes")
    # A detection's list comes before every import, and is found by its run's number. The tool reads any list
    # that keeps the format, whoever wrote it.
    detected = json.loads((shifts / "imported-a.json").read_text())
    detected["source"] = {"kind": "detected", "database": "game-a_telemetry-3.db", "run_id": "run-a",
                          "sample_count": 300000}
    detected["clock"] = {"origin_ns": 300000000000, "origin_source": "launch.start-time-ns"}
    detected["warnings"] = ["key frames once a second: fewer looks than the reader was measured with"]
    detected["off_roster"] = [{"number": "23", "side": "away", "reads": 41}, {"number": "4", "reads": 12}]
    (shifts / "shifts-3.json").write_text(json.dumps(detected))
    result = games.run("list", game)
    assert result.returncode == DONE and result.stdout == (
        f"shifts-3: game game-a, detected in run run-a of game-a_telemetry-3.db, made {detected['created_utc']}\n"
        "an interval is a stay on the ice\n"
        "the run begins at 00:05:00.000 of the game (launch.start-time-ns)\n"
        "home\n"
        "  17  2 shifts, on ice 00:01:57.000\n"
        "away\n"
        "  07  1 shift, on ice 00:01:00.000\n"
        "read often and on no roster: 23 (away), 4\n"
        "warning: key frames once a second: fewer looks than the reader was measured with\n"), result.stdout
    summary = json.loads(games.run("list", game, "--json").stdout)
    assert summary["warnings"] == detected["warnings"] and summary["source"] == "detected" and (
        summary["list"] == "shifts-3"), summary
    assert listed("--run", "3") == (DONE, "shifts-3") and listed("--run=3") == (DONE, "shifts-3")
    assert listed("--shifts", "shifts-3") == (DONE, "shifts-3") and listed("--shifts", "imported-a") == (DONE, "imported-a")

    # A document of another schema is refused by the schema's name, and one that is no JSON is damage.
    (shifts / "shifts-4.json").write_text(json.dumps({**detected, "schema": "hstream-shifts-v2"}))
    path = shifts / "shifts-4.json"
    assert listed() == (REFUSED, f"hstream-shifts list: {path}: is not a shift list this build reads: its schema is "
                        "hstream-shifts-v2, and this build reads hstream-shifts-v1\n"), listed()
    path.write_text(json.dumps(detected)[:-20])
    code, said = listed()
    assert code == FAILED and said.startswith(f"hstream-shifts list: {path}: is not JSON: byte "), (code, said)
    broken = dict(detected)
    broken["players"] = [{"side": "home", "number": "17 SOMEBODY", "shifts": []}]
    path.write_text(json.dumps(broken))
    assert listed() == (REFUSED, f"hstream-shifts list: {path}: players[0].number must be a player's number: one or two "
                        "digits, or u1 to u9\n"), listed()
    path.unlink()

    # What `list` does not take.
    usage = f"Usage: hstream-shifts {LIST} [--no-wait] [--follow-stdin]\n"
    for arguments, said in (((), "list takes a game directory"),
                            ((game, game), "list takes a game directory"),
                            ((game, "--run", "3", "--shifts", "shifts-3"),
                             "--shifts names a list and --run a run's: one of the two"),
                            ((game, "--run", "three"), "--run is a run's number"),
                            ((game, "--run", "-3"), "--run is a run's number"),
                            ((game, "--run", ""), "--run is a run's number"),
                            ((game, "--run", "1234567890123456789"), "--run is a run's number"),
                            ((game, "--run", "3/"), "--run is a run's number"),
                            ((game, "--run", ":3"), "--run is a run's number"),
                            ((game, "--run"), "--run needs a value"),
                            ((game, "--shifts"), "--shifts needs a value"),
                            ((game, "--json=yes"), "--json takes no value"),
                            ((game, "--json", "--json"), "--json is given twice"),
                            ((game, "--run", "3", "--run=4"), "--run is given twice"),
                            ((game, "--review"), "unknown option --review"),
                            ((game, "-j"), "unknown option -j")):
        result = games.run("list", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts list: {said}\n" + usage, (arguments, result.stderr)
    result = games.run("list", "--help")
    assert result.returncode == DONE and result.stdout == usage + LIST_SUMMARY and result.stderr == "", result
    # What is not there: the game.
    absent = games.root / "no-such-game"
    result = games.run("list", absent)
    assert result.returncode == MISSING and result.stderr == f"hstream-shifts list: {absent} is not a game directory\n"
    result = games.run("list", games.table)
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts list: {games.table} is not a game directory\n"), result
    # After `--` a word is the game, whatever it looks like.
    result = games.run("list", "--", "--json")
    assert result.returncode == MISSING and result.stderr == "hstream-shifts list: --json is not a game directory\n"


def list_output(games):
    """What `list` prints is its result: it ends well when all of it is written, and it stops as every command does.

    A write that fails is the command's failure. A stop is a signal, and under --follow-stdin a line `q` or the
    end of the input: it is looked for before anything is printed and while the output takes nothing.
    """
    game = games.new()
    shifts = game / "_hockeymon" / "shifts"
    assert games.run("import", game, "--name", "a", games.table, "--format", "table", "--clock",
                     "game").returncode == DONE
    stopped = "hstream-shifts list: stopped before the list was printed to its end\n"

    def not_written(code):
        return f"hstream-shifts list: cannot write the list to the standard output: {os.strerror(code)}\n"

    def run(*words, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(games.tool), "list", str(game), *words], env=games.environment(None),
                              stderr=subprocess.PIPE, timeout=60, **options)

    def start(*words, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.Popen([str(games.tool), "list", str(game), *words], env=games.environment(None),
                                stderr=subprocess.PIPE, **options)

    def ended(process):
        """A started command's status and what it said, or a failed expectation where it does not end."""
        try:
            status = process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise AssertionError("a list that was asked to stop did not end") from None
        errors = process.stderr.read().decode()
        process.stderr.close()
        return status, errors

    def held(read_end):
        """What a pipe holds once nobody writes to it any more."""
        pieces = b""
        while True:
            piece = os.read(read_end, 1 << 16)
            if not piece:
                break
            pieces += piece
        os.close(read_end)
        return pieces

    whole = run(stdout=subprocess.PIPE)
    assert whole.returncode == DONE and whole.stderr == b"" and whole.stdout.startswith(b"imported-a: game game-a, ")

    # An output that takes nothing, as a full disk: nothing is printed, which is said, and the command fails.
    for words in ((), ("--json",)):
        with open("/dev/full", "wb") as full:
            result = run(*words, stdout=full)
        assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.ENOSPC)), (words, result)
    # A reader that is gone: the tool takes no signal for it, and says what the write said.
    read_end, write_end = os.pipe()
    os.close(read_end)
    result = run(stdout=write_end)
    os.close(write_end)
    assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.EPIPE)), result

    # The end of a followed input is a stop, and so is a line `q` on it: both are seen before anything is
    # printed. A line that is no command, with the input still open, stops nothing.
    result = run("--follow-stdin", stdout=subprocess.PIPE)
    assert (result.returncode, result.stdout, result.stderr.decode()) == (STOPPED, b"", stopped), result
    for line, status, printed, said in ((b"q\n", STOPPED, b"", stopped), (b"quit\r\n", STOPPED, b"", stopped),
                                        (b"x\nqq\n", DONE, whole.stdout, "")):
        read_end, write_end = os.pipe()
        os.write(write_end, line)
        result = run("--follow-stdin", stdin=read_end, stdout=subprocess.PIPE)
        os.close(read_end)
        os.close(write_end)
        assert (result.returncode, result.stdout, result.stderr.decode()) == (status, printed, said), (line, result)

    # A signal while the output waits: it goes into a pipe that takes no more, and the tool is asleep there
    # when the signal is sent. The command stops, and the pipe has none of its text.
    for number in (signal.SIGINT, signal.SIGTERM):
        read_end, write_end = full_pipe()
        process = start(stdout=write_end)
        os.close(write_end)
        wait_until(lambda: handles(process.pid, number) and sleeps(process.pid), "list to wait for its output")
        process.send_signal(number)
        assert ended(process) == (STOPPED, stopped), number
        assert held(read_end).strip(b"x") == b"", number
    # A line `q` in that state, where no signal wakes the tool: it looks for a stop while it waits.
    read_end, write_end = full_pipe()
    input_read, input_write = os.pipe()
    process = start("--follow-stdin", stdin=input_read, stdout=write_end)
    os.close(write_end)
    os.close(input_read)
    wait_until(lambda: handles(process.pid, signal.SIGTERM) and sleeps(process.pid), "list to wait for its output")
    os.write(input_write, b"q\n")
    assert ended(process) == (STOPPED, stopped)
    os.close(input_write)
    assert held(read_end).strip(b"x") == b""

    # A list of more than one piece of output: 128 players and 64 warnings. The tool reads any list that keeps
    # the format, whoever wrote it.
    long = json.loads((shifts / "imported-a.json").read_text())
    long["players"] = [{"side": side, "number": str(number),
                        "shifts": [{"start_ms": 1000 * number, "end_ms": 1000 * number + 500, "confidence": 1.0,
                                    "inferred": True}]} for side in ("home", "away") for number in range(64)]
    long["warnings"] = [f"warning {number} of a long list: " + "w" * 160 for number in range(64)]
    (shifts / "imported-long.json").write_text(json.dumps(long))
    named = ("--shifts", "imported-long")
    expected = (f"imported-long: game game-a, imported from a table, made {long['created_utc']}\n"
                "an interval is a stay on the ice\n")
    for side in ("home", "away"):
        expected += side + "\n" + "".join(f"  {number:<4}1 shift, on ice 00:00:00.500, 1 without a read\n"
                                          for number in range(64))
    expected += "".join(f"warning: {warning}\n" for warning in long["warnings"])
    assert len(expected) > 3 * 4096, len(expected)
    # Every byte of it is printed, through a pipe and into a file, and as JSON it is one whole document.
    reference = run(*named, stdout=subprocess.PIPE)
    assert (reference.returncode, reference.stderr) == (DONE, b"") and reference.stdout.decode() == expected, reference
    into = games.root / "long-list.txt"
    with open(into, "wb") as file:
        assert run(*named, stdout=file).returncode == DONE
    assert into.read_bytes() == reference.stdout
    summary = run(*named, "--json", stdout=subprocess.PIPE)
    assert summary.returncode == DONE and len(summary.stdout) > 3 * 4096, len(summary.stdout)
    assert len(json.loads(summary.stdout)["players"]) == 128 and summary.stdout.endswith(b"}\n")
    # A stop in the middle of it. The output is a pipe of one buffer, which the first piece fills: the tool
    # waits to print the second, a line `q` stops it, and the pipe holds the list's first piece and no more.
    read_end, write_end = os.pipe()
    fcntl.fcntl(write_end, fcntl.F_SETPIPE_SZ, 4096)
    input_read, input_write = os.pipe()
    process = start(*named, "--follow-stdin", stdin=input_read, stdout=write_end)
    os.close(write_end)
    os.close(input_read)
    wait_until(lambda: fcntl.ioctl(read_end, termios.FIONREAD, bytes(4)) == struct.pack("i", 4096)
               and sleeps(process.pid), "the list's first piece")
    os.write(input_write, b"q\n")
    assert ended(process) == (STOPPED, stopped)
    os.close(input_write)
    assert held(read_end) == reference.stdout[:4096]
    # A reader that reads late hears all of it: the tool waited, and nothing stopped it.
    read_end, write_end = os.pipe()
    fcntl.fcntl(write_end, fcntl.F_SETPIPE_SZ, 4096)
    process = start(*named, stdout=write_end)
    os.close(write_end)
    wait_until(lambda: fcntl.ioctl(read_end, termios.FIONREAD, bytes(4)) == struct.pack("i", 4096)
               and sleeps(process.pid), "the list's first piece")
    assert held(read_end) == reference.stdout
    assert ended(process) == (DONE, "")


def other_encodings(games):
    """A game's id and an archive's name are bytes: a directory's name, a word of a command line.

    A list is JSON, and a reader of JSON takes UTF-8 alone. So a list holds such a name only where it is
    UTF-8; any other is refused by the member it would be, before anything is written, because a list that
    held it would be a document no command reads.
    """
    table = os.fsencode(games.table)
    base = (b"--name", b"a", table, b"--format", b"table", b"--clock", b"game")
    archived = (b"--name", b"a", table, b"--format", b"table", b"--clock", b"archive", b"--archive-start", b"10",
                b"--archive")

    def run(*arguments):
        """The tool's status, output and errors as bytes: what it says can hold a name that is no text."""
        result = subprocess.run([os.fsencode(games.tool), *map(os.fsencode, arguments)],
                                env=games.environment(None), stdin=subprocess.DEVNULL, capture_output=True,
                                timeout=60)
        return result.returncode, result.stdout, result.stderr

    def not_utf8(member):
        return REFUSED, b"", b"hstream-shifts import: " + table + b": " + member + b" must be UTF-8\n"

    game = games.new()
    # One letter in two encodings: as the one byte of Latin-1, which is no UTF-8, and as the two bytes of UTF-8.
    latin, utf8 = (os.fsencode(game.parent) + b"/game-" + letter for letter in (b"\xe9", b"\xc3\xa9"))
    os.mkdir(latin)
    os.mkdir(utf8)
    # A directory whose name is not UTF-8: the name cannot be the game's id.
    refused = run(b"import", latin, *base)
    assert refused == not_utf8(b"game_id"), refused
    assert os.listdir(latin) == [], os.listdir(latin)
    # An id given on the command line, and an archive named there, are held to the same.
    refused = run(b"import", game, *base, b"--game-id", b"g\xc3")
    assert refused == not_utf8(b"game_id"), refused
    refused = run(b"import", game, *archived, b"x\xff.mp4")
    assert refused == not_utf8(b"source.archive.name"), refused
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # Such a directory is a game all the same: told an id that is text, the import writes its list, and
    # `list` reads it.
    path = latin + b"/_hockeymon/shifts/imported-a.json"
    written = run(b"import", latin, *base, b"--game-id", b"game-e")
    assert written == (DONE, b"imported 3 shifts of 2 players as imported-a: " + path + b"\n", b""), written
    code, out, errors = run(b"list", latin)
    assert (code, errors) == (DONE, b"") and out.startswith(b"imported-a: game game-e, imported from a table, "), out
    # The letter in UTF-8 is part of a game's id and of an archive's name like any other, in the list and in
    # what `list` says of it.
    name = b"game-\xc3\xa9-program_4k_output-with-audio-3.mp4"
    code, out, errors = run(b"import", utf8, *archived, name)
    assert code == DONE and errors == (b"hstream-shifts import: " + name + b" is not in the game directory now: the "
                                       b"list names it and its start\n"), (code, errors)
    with open(utf8 + b"/_hockeymon/shifts/imported-a.json", "rb") as file:
        document = json.loads(file.read())
    assert document["game_id"] == "game-\u00e9", document["game_id"]
    assert document["source"]["archive"]["name"] == "game-\u00e9-program_4k_output-with-audio-3.mp4", document
    code, out, errors = run(b"list", utf8)
    assert (code, errors) == (DONE, b""), (code, errors)
    assert out.startswith(b"imported-a: game game-\xc3\xa9, imported from a table, "), out
    assert b"\nthe archive " + name + b" begins at 00:00:10.000 of the game (person)\n" in out, out


def import_usage(games):
    game = games.new()
    usage = f"Usage: hstream-shifts {IMPORT} [--no-wait] [--follow-stdin]\n"
    base = (game, "--name", "a", games.table)
    table = base + ("--format", "table")
    name = ("--name names the import: a small letter or a digit, then up to 31 small letters, digits, underscores and "
            "hyphens")
    clock = "--clock says what the file's times are: game, or archive with --archive FILE"

    def listed(word):
        return (f"--name holds `{word}`: the game's inventory lists a file with that in its name as recovery state, "
                "not as a shift document. Give the import another name")

    for arguments, said in (
            ((), "import takes a game directory and the file to import"),
            ((game,), "import takes a game directory and the file to import"),
            ((game, games.table, games.table, "--name", "a"), "import takes a game directory and the file to import"),
            ((game, games.table), name),
            ((game, games.table, "--name", "A"), name),
            ((game, games.table, "--name", "SOMEBODY"), name),
            ((game, games.table, "--name", "-a"), name),
            ((game, games.table, "--name", "a/b"), name),
            ((game, games.table, "--name", "a" * 33), name),
            ((game, games.table, "--name="), name),
            # A name the game's inventory would list as something else than a shift document, with the word.
            ((game, games.table, "--name", "journal"), listed("journal")),
            ((game, games.table, "--name", "2026-journal-b", "--format", "table"), listed("journal")),
            ((game, games.table, "--name", "recovery"), listed("recovery")),
            ((game, games.table, "--name", "a_recovery_journal"), listed("journal")),
            ((game, games.table, "--name", "hstream-finalize-1"), listed("hstream-finalize-")),
            (base, "--format is table, times or list"),
            (base + ("--format", "sheet"), "--format is table, times or list"),
            (table, clock),
            (table + ("--clock", "wall"), clock),
            (table + ("--clock", "archive"), "--clock archive and --archive FILE go together"),
            (table + ("--clock", "game", "--archive", ARCHIVE), "--clock archive and --archive FILE go together"),
            (table + ("--clock", "game", "--archive-start", "5:00"), "--archive-start goes with --archive"),
            (table + ("--clock", "archive", "--archive", ARCHIVE, "--archive-start", "soon"),
             "--archive-start is a time of the game: [[H:]MM:]SS[.mmm]"),
            (table + ("--clock", "archive", "--archive", ARCHIVE, "--archive-start", "24:00:00.001"),
             "--archive-start is a time of the game: [[H:]MM:]SS[.mmm]"),
            (table + ("--clock", "game", "--bounds", "stays"), "--bounds is stay or clip"),
            (table + ("--clock", "game", "--player", "home:17"),
             "--player goes with --format times: the other formats name their players themselves"),
            (table + ("--clock", "game", "--teams", "A=home,B=away"), "--teams goes with --format list"),
            (base + ("--format", "times", "--clock", "game"),
             "--format times needs --player SIDE:NUMBER: whose shifts the times are"),
            (base + ("--format", "times", "--clock", "game", "--player", "17"),
             "--player is SIDE:NUMBER, such as home:17"),
            (base + ("--format", "times", "--clock", "game", "--player", "home:117"),
             "--player is SIDE:NUMBER, such as home:17"),
            (base + ("--format", "times", "--clock", "game", "--player", "left:17"),
             "--player is SIDE:NUMBER, such as home:17"),
            (base + ("--format", "list", "--clock", "game", "--teams", "A:home"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", "A=home,B=left"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", "A=home,"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", "=home"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", "home"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", "A=home,away"),
             "--teams gives each team of the document its side: A=home,B=away"),
            (base + ("--format", "list", "--clock", "game", "--teams", ""),
             "--teams gives each team of the document its side: A=home,B=away"),
            (table + ("--clock",), "--clock needs a value"),
            (table + ("--clock", "game", "--clock=game"), "--clock is given twice"),
            (table + ("--clock", "game", "--force"), "unknown option --force"),
            (table + ("--clock", "game", "-n"), "unknown option -n"),
            (("/", "--name", "a", games.table, "--format", "table", "--clock", "game"),
             "the game's id cannot be read from its directory: give --game-id")):
        result = games.run("import", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts import: {said}\n" + usage, (arguments, result.stderr)
    # Nothing of the game was touched, and what is said repeats nothing a person typed for a list's name but
    # the word the inventory knows.
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # A name that only comes near such a word is a list's, and the inventory lists it as one.
    near = games.new()
    for word in ("journa", "recover", "hstream-finalize", "lock"):
        result = games.run("import", near, games.table, "--name", word, "--format", "table", "--clock", "game")
        assert result.returncode == DONE and result.stderr == "", (word, result)
    assert [row for row in inventory(near) if "imported-" in row[0]] == [
        (f"_hockeymon/shifts/imported-{word}.json", "file", "saved-state", "shifts")
        for word in ("hstream-finalize", "journa", "lock", "recover")], inventory(near)
    result = games.run("import", "--help")
    assert result.returncode == DONE and result.stdout == usage + IMPORT_SUMMARY and result.stderr == "", result
    result = games.run("import", game, "-h", "--name")
    assert result.returncode == DONE and result.stdout == usage + IMPORT_SUMMARY, result


def import_refusals(games):
    """What `import` refuses, what it finds missing and what fails: nothing is written for any of them."""
    game = games.new()
    base = ("--name", "a", "--format", "table", "--clock", "game")

    def imported(text, *more):
        source = games.file("rows.csv", text)
        result = games.run("import", game, source, *(more or base))
        assert result.stdout == "", result
        return result.returncode, result.stderr.replace(f"hstream-shifts import: {source}", "FILE")

    header = "side,number,start,end\n"
    # A row that cannot be read is named by its line, and what stands there is not repeated: such tables hold
    # a person's name in the cell beside the number.
    assert imported(header + "home,17,10,20\nhome,17 SOMEBODY,30,40\n") == (
        REFUSED, "FILE: line 3: the number is not a player's number: one or two digits, or u1 to u9\n")
    assert imported(header + "SOMEBODY,17,10,20\n") == (REFUSED, "FILE: line 2: the side is not home or away\n")
    assert imported(header + "home,17,20,10\n") == (REFUSED, "FILE: line 2 ends at or before its start\n")
    assert imported(header + "home,17,SOMEBODY,10\n") == (
        REFUSED, "FILE: line 2: the start is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond\n")
    assert imported("Player,start,end\nSOMEBODY,10,20\n") == (
        REFUSED, "FILE: line 1 names no column side: a table's header names side, number, start and end\n")
    assert imported(header) == (REFUSED, "FILE: holds no shift\n")
    assert imported("") == (REFUSED, "FILE: holds no header: a table names its columns in its first line\n")
    times = ("--name", "a", "--format", "times", "--player", "home:17", "--clock", "game")
    assert imported("00:00:01 00:00:02\nSOMEBODY 00:00:03\n", *times) == (
        REFUSED, "FILE: line 2 is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55\n")
    document = ("--name", "a", "--format", "list", "--clock", "game")
    assert imported('{"clock": "game_seconds", "players": [SOMEBODY]}', *document) == (
        REFUSED, "FILE: is not JSON: byte 39: a value is expected here\n")
    assert imported('{"clock": "game_seconds", "players": [{"team": "home", "number": "SOMEBODY", "shifts": []}]}',
                    *document) == (
        REFUSED, "FILE: players[0].number is not a player's number: one or two digits, or u1 to u9\n")
    # A file of more than four megabytes is not a file of shifts.
    code, said = imported(header + "home,17,10,20\n#" + "x" * (4 << 20))
    assert (code, said) == (REFUSED, "FILE is larger than a file of shifts (4194304 bytes at most)\n"), (code, said)
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)

    # What is not there is not the same as what is refused: the file, the game.
    absent = games.root / "no-such-file.csv"
    result = games.run("import", game, absent, *base)
    assert result.returncode == MISSING and result.stderr == f"hstream-shifts import: {absent} is not there\n", result
    result = games.run("import", games.root / "no-such-game", games.table, *base)
    assert result.returncode == MISSING, result
    assert result.stderr == f"hstream-shifts import: {games.root / 'no-such-game'} is not a game directory\n"
    assert not (games.root / "no-such-game").exists()
    result = games.run("import", games.table, games.table, *base)
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts import: {games.table} is not a game directory\n"), result
    # A file that cannot be read is a failure.
    result = games.run("import", game, game, *base)
    assert result.returncode == FAILED and result.stderr == (
        f"hstream-shifts import: cannot read {game}: Is a directory\n"), result
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # A shift directory that is not the game's own is refused, and nothing is written through it.
    linked = games.new()
    (linked / "_hockeymon").mkdir()
    elsewhere = games.root / "elsewhere"
    elsewhere.mkdir()
    (linked / "_hockeymon" / "shifts").symlink_to(elsewhere)
    result = games.run("import", linked, games.table, *base)
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr.startswith(
        f"hstream-shifts import: {linked}/_hockeymon/shifts is not a directory of the game: "), result.stderr
    assert os.listdir(elsewhere) == [], os.listdir(elsewhere)
    # A game is its directory, not its private state.
    result = games.run("import", linked / "_hockeymon", games.table, *base)
    assert result.returncode == REFUSED and "Expected a game root, not its own state directory" in result.stderr, result

    # End of input under --follow-stdin stops the import before it writes: whoever started it is gone.
    result = games.run("import", game, games.table, *base, "--follow-stdin")
    assert result.returncode == STOPPED and result.stdout == "", result
    assert result.stderr == "hstream-shifts import: stopped; nothing was imported\n", result.stderr
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # Without the flag the end of the input stops nothing.
    assert games.run("import", game, games.table, *base).returncode == DONE

    # A file below a file is not there; a file that may not be opened is a failure, said with the system's word.
    result = games.run("import", game, games.table / "rows.csv", *base)
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts import: {games.table / 'rows.csv'} is not there\n"), result
    if os.geteuid() != 0:
        closed = games.file("closed.csv", TABLE)
        closed.chmod(0)
        result = games.run("import", game, closed, *base)
        closed.chmod(0o600)
        assert result.returncode == FAILED and result.stderr == (
            f"hstream-shifts import: cannot open {closed}: Permission denied\n"), result

    # A file that comes through a pipe can keep the import waiting, for its writer and then for its bytes. A
    # signal ends either wait: the import stops, and nothing is imported.
    fresh = games.new()
    pipe = games.root / "rows.pipe"
    os.mkfifo(pipe)
    for writer in (False, True):
        held = os.open(pipe, os.O_RDWR) if writer else None
        process = games.start("import", fresh, pipe, *base)
        time.sleep(0.3)
        deadline = time.monotonic() + 30
        while process.poll() is None and time.monotonic() < deadline:
            process.send_signal(signal.SIGTERM if writer else signal.SIGINT)
            time.sleep(0.05)
        out, errors = process.communicate(timeout=30)
        if held is not None:
            os.close(held)
        assert (process.returncode, out, errors) == (
            STOPPED, "", "hstream-shifts import: stopped; nothing was imported\n"), (writer, process.returncode, errors)
    assert sorted(os.listdir(fresh)) == ["notes.txt"], os.listdir(fresh)


def import_edges(games):
    """What an import records of its archive and of its game where they are not the usual."""
    usage = f"Usage: hstream-shifts {IMPORT} [--no-wait] [--follow-stdin]\n"
    times = games.file("times.txt", "0:10 0:20\n")
    base = ("--name", "a", times, "--format", "times", "--player", "home:4")

    def archived(game):
        return json.loads((game / "_hockeymon" / "shifts" / "imported-a.json").read_text())

    # A game named by a point has no id to read: the id is given, or the import is not taken.
    game = games.new()
    for place, where in ((".", game), ("..", game / "_hockeymon")):
        (game / "_hockeymon").mkdir(exist_ok=True)
        result = games.run("import", place, *base, "--clock", "game", cwd=where)
        assert result.returncode == USAGE and result.stderr == (
            "hstream-shifts import: the game's id cannot be read from its directory: give --game-id\n" + usage), result
    result = games.run("import", ".", *base, "--clock", "game", "--game-id", "game-z", cwd=game)
    assert result.returncode == DONE and archived(game)["game_id"] == "game-z", result
    assert games.run("import", str(game) + "/", *base, "--clock", "game").returncode == DONE
    assert archived(game)["game_id"] == "game-a", archived(game)["game_id"]

    # An archive is named by a file's name: a directory's is none.
    result = games.run("import", game, *base, "--clock", "archive", "--archive", str(game) + "/", "--archive-start", "0")
    assert result.returncode == REFUSED and result.stderr == (
        f"hstream-shifts import: {game}/ is not a file of the game directory: an archive is named by its file name "
        "there\n"), result
    # A file that is no published archive has a name and a start and no route; a directory of an archive's name
    # is not the archive, and the list records no size for it.
    result = games.run("import", game, *base, "--clock", "archive", "--archive", "reel.mp4", "--archive-start", "0")
    assert result.returncode == DONE and result.stderr == (
        "hstream-shifts import: reel.mp4 is not in the game directory now: the list names it and its start\n"), result
    assert archived(game)["source"]["archive"] == {"name": "reel.mp4", "start_time_ms": 0}, archived(game)["source"]
    folder = "game-a-stitched_output-with-audio-4.mp4"
    (game / folder).mkdir()
    result = games.run("import", game, *base, "--clock", "archive", "--archive", folder, "--archive-start", "0")
    assert result.returncode == DONE and result.stderr == (
        f"hstream-shifts import: {folder} is not in the game directory now: the list names it and its start\n"), result
    assert archived(game)["source"]["archive"] == {"name": folder, "route": "stitched", "start_time_ms": 0}

    # What a source of the archive's start said and could not be used is said beside the import.
    (game / ARCHIVE).write_text("video")
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 86400001}\n')
    result = games.run("import", game, *base, "--clock", "archive", "--archive", ARCHIVE, "--archive-start", "5:00")
    assert result.returncode == DONE and result.stderr == (
        "hstream-shifts import: the archive's sidecar states a start past a day of game time: it is not used\n"), result
    assert archived(game)["clock"] == {"origin_ns": 300000000000, "origin_source": "person"}, archived(game)["clock"]
    result = games.run("import", game, *base, "--clock", "archive", "--archive", ARCHIVE)
    assert result.returncode == REFUSED and result.stderr.endswith(
        "No start is assumed; the archive's sidecar states a start past a day of game time: it is not used: give it "
        "with --archive-start\n"), result.stderr
    # A run's start is kept to the nanosecond in the list's clock; the times move by its milliseconds.
    games.record(game, "game-a_telemetry-3.db", 300016683333)
    result = games.run("import", game, *base, "--clock", "archive", "--archive", ARCHIVE)
    assert result.returncode == DONE, result
    assert archived(game)["clock"] == {"origin_ns": 300016683333, "origin_source": "launch.start-time-ns"}
    assert shifts_of(archived(game)) == [("home", "4", [(310016, 320016)])], shifts_of(archived(game))

    # A table can be small and its list too large to be one: the list is not written, and the one before stays.
    before = (game / "_hockeymon" / "shifts" / "imported-a.json").read_text()
    rows = ["side,number,start,end,confidence,reads"]
    for side in ("home", "away"):
        for number in range(64):
            rows += [f"{side},{number},{shift * 10},{shift * 10 + 5},0.93,7" for shift in range(256)]
    large = games.file("large.csv", "\n".join(rows) + "\n")
    assert large.stat().st_size < (4 << 20), large.stat().st_size
    result = games.run("import", game, "--name", "a", large, "--format", "table", "--clock", "game")
    assert result.returncode == REFUSED and result.stdout == "" and result.stderr == (
        f"hstream-shifts import: {large}: the list is larger than a shift list may be (4194304 bytes at most)\n"), (
            result.returncode, result.stderr[:300])
    assert (game / "_hockeymon" / "shifts" / "imported-a.json").read_text() == before


def waits_and_owners(games):
    """What makes `import` wait and what makes it give up: another shift command, a busy admission, an owner."""
    game = games.new()
    base = ("import", game, "--name", "a", games.table, "--format", "table", "--clock", "game")
    assert games.run(*base).returncode == DONE
    shifts = game / "_hockeymon" / "shifts"
    before = (shifts / "imported-a.json").read_text()
    quick = games.config("workflow: {poll_interval_ms: 300}\n")
    second = base[:3] + ("b",) + base[4:]

    # Another shift command holds the game's shift lock: with --no-wait the import gives up at once and writes
    # nothing; without it the import waits, says once a second that it does, and imports when the lock is free.
    lock = os.open(shifts / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    result = games.run(*second, "--no-wait")
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts import: another shift command holds this game's shift lock, "
                             f"{shifts}/.lock\n"), result.stderr
    assert not (shifts / "imported-b.json").exists()
    waiting = games.start(*second)
    time.sleep(1.5)
    assert waiting.poll() is None, "an import must wait for the shift lock"
    fcntl.flock(lock, fcntl.LOCK_UN)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and (shifts / "imported-b.json").exists(), (waiting.returncode, errors)
    assert errors.splitlines() and set(errors.splitlines()) == {
        "hstream-shifts import: waiting for another shift command that changes this game"}, errors
    # A signal ends the wait, and nothing is imported.
    fcntl.flock(lock, fcntl.LOCK_EX)
    third = base[:3] + ("c",) + base[4:]
    for number in (signal.SIGINT, signal.SIGTERM):
        waiting = games.start(*third)
        wait_until(lambda: handles(waiting.pid, number), "the tool to set its handlers")
        time.sleep(0.3)
        waiting.send_signal(number)
        out, errors = waiting.communicate(timeout=60)
        assert waiting.returncode == STOPPED and out == "", (number, waiting.returncode, errors)
        assert errors.splitlines()[-1] == "hstream-shifts import: stopped; nothing was imported", errors
    os.close(lock)
    assert not (shifts / "imported-c.json").exists() and sorted(os.listdir(shifts / "work")) == []

    # Something holds the game's admission, as a save of its settings does for a moment: the import asks
    # again for the baseline's poll interval and then gives up.
    admission = os.open(game / "_hockeymon" / ".game-operation.lock", os.O_RDWR)
    fcntl.flock(admission, fcntl.LOCK_EX)
    began = time.monotonic()
    result = games.run(*third, config=quick)
    took = time.monotonic() - began
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts import: the game's admission stayed busy for 300 ms: something is "
                             "changing the game's settings. Try again\n"), result.stderr
    assert 0.3 <= took < 30, took
    # Let go inside that time, the import goes on.
    waiting = games.start(*third, config=games.config("workflow: {poll_interval_ms: 30000}\n"))
    time.sleep(0.5)
    assert waiting.poll() is None, "an import must ask a busy admission again"
    os.close(admission)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and errors == "" and (shifts / "imported-c.json").exists(), (errors, out)

    # An operation owns the game: the import gives up at once with the owner's record and where it is released.
    # The record outlives a run that died, so it is said how to release it. The owner's token is not said.
    (game / "_hockeymon" / "game-operation.yaml").write_text(
        "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
        "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
        "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n")
    fourth = base[:3] + ("d",) + base[4:]
    result = games.run(*fourth)
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts import: an operation owns this game: pipeline made-up-run on host-a, "
                             "process 4242, since 2026-12-29T00:00:00Z. Try again when it has ended; if it has died, "
                             "the desktop's Review ownership releases the game\n"), result.stderr
    assert not (shifts / "imported-d.json").exists() and (shifts / "imported-a.json").read_text() == before
    # A reader is not stopped by an owner: it changes nothing.
    assert games.run("list", game, "--shifts", "imported-a").returncode == DONE
    (game / "_hockeymon" / "game-operation.yaml").unlink()
    assert games.run(*fourth).returncode == DONE


def changed_source(tool, root, source):
    """`cut` has one "try again later" of its own: a source that changed after the cut had read its index.

    A cut reads its source's index, plans, opens its output and says where its ranges begin before it copies a
    byte. Into a pipe that takes no more it waits there, so the test knows when the index is read and the copy
    has not begun. The copy then finds a file of another size than its index states.
    """
    case = Case(tool, root)
    changing = root / "changing.mp4"
    changing.write_bytes(source.read_bytes())
    ranges = root / "changing.txt"
    ranges.write_text("1 2\n")
    read_end, write_end = full_pipe()
    process = case.start("cut", changing, case.out, ranges, stdout=write_end)
    os.close(write_end)
    wait_until(lambda: holds_file_in(process.pid, case.directory), "the cut to open its output")
    # One empty box more: the file is an MP4 still, and it is not the file whose index was read.
    with open(changing, "ab") as more:
        more.write(struct.pack(">I4s", 8, b"free"))
    drain(read_end)
    errors = process.stderr.read()
    assert process.wait(timeout=60) == TRY_LATER, (process.returncode, errors)
    assert errors == f"hstream-shifts cut: {changing} changed since its index was read\n", errors
    assert case.left() == [], case.left()


def configuration(games):
    """The one value `import` reads from the baseline has no fallback in the tool."""
    game = games.new()
    base = ("import", game, "--name", "a", games.table, "--format", "table", "--clock", "game")
    for text in ("workflow: {command_timeout_seconds: 30}\n", "shifts: {}\n", "workflow: {poll_interval_ms: soon}\n",
                 "workflow: {poll_interval_ms: 0}\n", "workflow: {poll_interval_ms: 60001}\n",
                 "workflow: {poll_interval_ms: -5}\n", "workflow: {poll_interval_ms: 1.5}\n",
                 "workflow: {poll_interval_ms: [1000]}\n", "workflow: {poll_interval_ms: }\n", "workflow: 1000\n",
                 "workflow: {poll_interval_ms: '060000'}\n", "workflow: {poll_interval_ms: '000001'}\n",
                 "workflow: {poll_interval_ms: '1:'}\n", "workflow: {poll_interval_ms: 1a}\n",
                 "workflow: {poll_interval_ms: '/1'}\n", "workflow: {poll_interval_ms: ''}\n",
                 "workflow: {poll_interval_ms: {ms: 1000}}\n", "workflow: [poll_interval_ms, 1000]\n"):
        config = games.config(text)
        result = games.run(*base, config=config)
        assert result.returncode == CONFIGURATION and result.stdout == "", (text, result)
        assert result.stderr == (f"hstream-shifts import: workflow.poll_interval_ms of the baseline "
                                 f"({config}/baseline.yaml) must be a whole number of milliseconds from 1 to 60000\n"), (
            text, result.stderr)
    # A configuration root without a baseline, and a baseline that is no YAML map.
    empty = games.root / "no-baseline"
    empty.mkdir()
    result = games.run(*base, config=empty)
    assert result.returncode == CONFIGURATION and result.stderr.startswith(
        "hstream-shifts import: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    result = games.run(*base, config=games.config("- a list\n"))
    assert result.returncode == CONFIGURATION and result.stderr.startswith(
        "hstream-shifts import: Baseline config must be a YAML map: "), result
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # The edges of what the key may be, and the shipped baseline, which has it.
    for text in ("workflow: {poll_interval_ms: 1}\n", "workflow: {poll_interval_ms: 60000}\n"):
        assert games.run(*base, config=games.config(text)).returncode == DONE, text
    assert games.run(*base).returncode == DONE
    # A reader reads no baseline: `list` works where `import` would not.
    assert games.run("list", game, config=empty).returncode == DONE
    # The usage is said before the baseline is read.
    assert games.run("import", game, config=empty).returncode == USAGE


# What `video` is tested on: positions in an archive of one minute that begins five minutes into the game. The
# archive is H.264 at 30 pictures a second with an IDR picture every third of a second, so a range begins where
# it is asked to.
VIDEO_TABLE = ("side,number,start,end,confidence\n"
               "home,17,10,25,0.9\n"
               "home,17,40,45,0.4\n"
               "home,17,56,58,\n"
               "home,4,12,30,\n"
               "home,22,20,28,0.2\n"
               "away,9,5,50,\n")
INTRODUCED = f"list imported-first, archive {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"
# The baseline's `shifts` section as it ships, key by key, with the one other key the tool reads.
SHIFT_KEYS = {"video": (("trim_to_play", "true"), ("lead_in_seconds", "3"), ("tail_seconds", "5"),
                        ("maximum_stoppage_seconds", "60"), ("merge_gap_seconds", "30"), ("include_inferred", "false"),
                        ("routes", "[program_4k, program, program_mobile, stitched]"), ("minimum_confidence", "0.5")),
              "correct": (("drop_share", "0.5"), ("minimum_piece_seconds", "6"))}


def shift_baseline(without=None, changed=None):
    """A baseline that holds what the tool reads, without one key or with one key given another value."""
    text = "workflow: {poll_interval_ms: 1000}\nshifts:\n"
    for block, keys in SHIFT_KEYS.items():
        text += f"  {block}:\n"
        for key, value in keys:
            if (block, key) == without:
                continue
            if changed and changed[0] == (block, key):
                value = changed[1]
            text += f"    {key}: {value}\n"
    return text


def video_game(games, maker, table=VIDEO_TABLE):
    """A game with a minute of archive and a list imported from a table of positions in it."""
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    result = games.run("import", game, "--name", "first", games.file("shifts.csv", table), "--format", "table",
                       "--clock", "archive", "--archive", ARCHIVE)
    assert result.returncode == DONE, result
    return game


PROGRESS = re.compile(r"HSTREAM_SHIFTS stage=video player=(\S+) done=(\d+) total=(\d+)\n")
# What `video` says once a video's last byte is written, while the video is synchronized and given its name; and
# while a staged video that is given up is removed.
AFTER_COPY = re.compile(r"HSTREAM_SHIFTS stage=(publish|discard) player=(\S+) done=(\d+) total=(\d+) "
                        r"seconds=(\d+)\n")
# A line `video` repeats while it waits, as REPEATED has them for `cut`: how far the copy is, before its last
# byte; that the publication, or the removal of what was staged, has taken another second.
VIDEO_REPEATED = re.compile(r"HSTREAM_SHIFTS stage=(video player=\S+ done=(\d+) total=(?!\2\n)\d+"
                            r"|(publish|discard) player=\S+ done=\d+ total=\d+ seconds=[1-9]\d*)\n")


def said_and_progress(stdout):
    """What `video` printed without its progress lines, and the copy's lines as (player, done, total).

    The lines of the publication and of a removal are held to their form and passed over: `video_waits` holds
    them.
    """
    said, progress = "", []
    for line in stdout.splitlines(keepends=True):
        if line.startswith("HSTREAM_SHIFTS "):
            read = PROGRESS.fullmatch(line)
            assert read or AFTER_COPY.fullmatch(line), line
            if read:
                progress.append((read.group(1), int(read.group(2)), int(read.group(3))))
        else:
            said += line
    return said, progress


def steady_video(text):
    """What `video` says without the lines it repeats while it waits: `steady`, for the lines of a video."""
    return "".join(line for line in text.splitlines(keepends=True) if not VIDEO_REPEATED.fullmatch(line))


# How a line that names a video ends where every range begins on the very picture that was asked for: the
# test's archive has an IDR picture every third of a second, and its shifts begin on whole seconds.
EARLY = "; its ranges begin 0.000 s early on average and 0.000 s at most"


def video_name(player, version=1, route="program_4k-3", form=""):
    return f"game-a-shifts-home-{player}-{route}{form}-v{version}.mp4"


def videos(games, maker):
    """One player's video, end to end; then the team's."""
    game = video_game(games, maker)
    shifts = game / "shifts"
    first = shifts / video_name(17)
    before, root_before, inventory_before = tree(game), sorted(os.listdir(game)), inventory(game)
    manifest_before = (game / "_hockeymon" / "manifest.json").stat().st_ino

    # --dry-run prints the plan and writes nothing: the clips, their lengths, the file's size, the free space.
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    lines = result.stdout.splitlines(keepends=True)
    assert "".join(lines[:4]) == (
        INTRODUCED +
        "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
        "  shift 1: on the ice 00:05:10.000 to 00:05:25.000, shown from 00:05:07.000 for 00:00:23.000, at "
        "00:00:00.000 of the video, imported\n"
        "  shift 3: on the ice 00:05:56.000 to 00:05:58.000, shown from 00:05:53.000 for 00:00:07.000, at "
        "00:00:23.000 of the video, imported\n"), result.stdout
    start = f"home:17: would write {first}: 00:00:30.000 of video in 2 ranges, "
    assert len(lines) == 5 and lines[4].startswith(start) and lines[4].endswith(" bytes are free\n"), result.stdout
    planned_bytes, early, free_bytes = lines[4][len(start):-len(" bytes are free\n")].split("; ")
    assert planned_bytes.endswith(" bytes") and early == EARLY[2:], lines[4]
    planned_bytes, free_bytes = int(planned_bytes[:-len(" bytes")]), int(free_bytes)
    assert free_bytes > planned_bytes > 100000, lines[4]
    assert tree(game) == before, "a dry run writes nothing"
    # Nor is the game's inventory written again by a command that wrote no video: it is the file it was.
    manifest = game / "_hockeymon" / "manifest.json"
    assert manifest.stat().st_ino == manifest_before, "a dry run leaves the inventory alone"

    # The video: the clips of the two shifts that are sure enough, version 1, with its sidecar beside it. The
    # last clip is cut off where the archive ends.
    began = time.monotonic()
    result = games.run("video", game, "--player", "home:17")
    took = time.monotonic() - began
    assert result.returncode == DONE and result.stderr == "", result
    said, progress = said_and_progress(result.stdout)
    assert said == (INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
                    f"home:17: wrote {first}: 00:00:30.000 of video in 2 ranges, {planned_bytes} bytes{EARLY}\n"), said
    assert progress and progress[-1] == ("home:17", planned_bytes, planned_bytes), progress
    assert all(player == "home:17" and done <= total == planned_bytes for player, done, total in progress), progress
    # The copy is said once a second and at its last byte, not at every write, of which there are several.
    assert len(progress) <= 1 + int(took), (took, progress)
    # Then, once, that the video is being synchronized and given its name; then the file.
    assert steady_video(result.stdout).splitlines(keepends=True)[-3:] == [
        f"HSTREAM_SHIFTS stage=video player=home:17 done={planned_bytes} total={planned_bytes}\n",
        f"HSTREAM_SHIFTS stage=publish player=home:17 done={planned_bytes} total={planned_bytes} seconds=0\n",
        f"home:17: wrote {first}: 00:00:30.000 of video in 2 ranges, {planned_bytes} bytes{EARLY}\n"], result.stdout
    assert first.stat().st_size == planned_bytes, "the video is as large as the plan said"
    assert boxes(first) == ["ftyp", "moov", "mdat"], boxes(first)
    assert first_chapter(first) == (0, "Shift 1 of 3"), first_chapter(first)
    sidecar = json.loads((shifts / (first.name + ".hstream-shift-video.json")).read_text())
    created = sidecar.pop("created_utc")
    assert time.strptime(created, "%Y-%m-%dT%H:%M:%SZ"), created
    plan_hash = sidecar.pop("plan_sha256")
    assert len(plan_hash) == 64 and set(plan_hash) <= set("0123456789abcdef"), plan_hash
    list_file = game / "_hockeymon" / "shifts" / "imported-first.json"
    assert sidecar == {
        "schema": "hstream-shift-video-v1", "side": "home", "number": "17", "form": "copy", "duration_ms": 30000,
        "archive": {"name": ARCHIVE, "size": (game / ARCHIVE).stat().st_size, "frames": 1800, "start_time_ms": 300000},
        "list": {"name": "imported-first.json", "sha256": hashlib.sha256(list_file.read_bytes()).hexdigest()},
        "corrections_revision": 0,
        "ranges": [{"start_ms": 307000, "end_ms": 330000, "at_ms": 0},
                   {"start_ms": 353000, "end_ms": 360000, "at_ms": 23000}],
        "clips": [{"shift": 1, "id": "shift:home:17:310", "stay_ms": [310000, 325000], "range": 0, "at_ms": 0,
                   "title": "Shift 1 of 3"},
                  {"shift": 3, "id": "shift:home:17:356", "stay_ms": [356000, 358000], "range": 1, "at_ms": 23000,
                   "title": "Shift 3 of 3"}]}, sidecar
    # What the game gained: the directory `shifts` with the two files, and the lock of the look for an owner.
    # Its root gained no file, and the staging under work/ is gone.
    assert sorted(os.listdir(game)) == sorted(root_before + ["shifts"]), os.listdir(game)
    assert tree(game) == sorted(before + ["_hockeymon/.game-operation.lock", "shifts", f"shifts/{first.name}",
                                          f"shifts/{first.name}.hstream-shift-video.json"]), tree(game)
    # No inventory row names a video: nothing under GAME/shifts is registered.
    assert inventory(game) == inventory_before, inventory(game)
    listed = json.loads((game / "_hockeymon" / "manifest.json").read_text())
    assert not [entry["path"] for entry in listed["files"] if entry["path"].startswith("shifts")], listed["files"]
    assert first.name not in manifest.read_text()
    # The inventory was refreshed once the video was written, under the tool's own name.
    refreshed = manifest.stat().st_ino
    assert refreshed != manifest_before and listed["updated_by"] == "shifts", listed["updated_by"]

    # A second run writes nothing: the newest video is this plan's.
    after, written_at = tree(game), first.stat().st_mtime_ns
    result = games.run("video", game, "--player=home:17")
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout == (INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
                             f"home:17: current: {first}\n"), result.stdout
    assert tree(game) == after and first.stat().st_mtime_ns == written_at, "a second run writes nothing"
    assert manifest.stat().st_ino == refreshed, "a run that finds its video current leaves the inventory alone"
    # And a dry run says that it is current.
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and f"home:17: current: {first}: 00:00:30.000 of video in 2 ranges, " in result.stdout

    # A team: every player of the side that has a shift. One is cut, one is current, one has nothing to cut.
    four = shifts / video_name(4)
    result = games.run("video", game, "--team", "home")
    assert result.returncode == DONE and result.stderr == "", result
    said, progress = said_and_progress(result.stdout)
    size = four.stat().st_size
    assert said == (INTRODUCED + "home:4: 1 of 1 shift\n"
                    f"home:4: wrote {four}: 00:00:26.000 of video in 1 range, {size} bytes{EARLY}\n"
                    "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
                    f"home:17: current: {first}\n"
                    "home:22 has no shift to cut: of 1 shift, 1 left out as uncertain, which --include-uncertain "
                    "takes\n"
                    "1 video written, 1 current, 1 player with nothing to cut\n"), said
    assert {player for player, _, _ in progress} == {"home:4"} and progress[-1][1:] == (size, size), progress
    assert sorted(os.listdir(shifts)) == sorted([first.name, first.name + ".hstream-shift-video.json", four.name,
                                                 four.name + ".hstream-shift-video.json"]), os.listdir(shifts)
    # A dry run of a team prints each player's plan and no line that sums up.
    result = games.run("video", game, "--team", "home", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout.count(": current: ") == 2 and " with nothing to cut\n" not in result.stdout, result.stdout
    assert result.stdout.endswith("home:22 has no shift to cut: of 1 shift, 1 left out as uncertain, which "
                                  "--include-uncertain takes\n"), result.stdout
    # Two players who both have their video: the line that sums up counts what it has none of in the plural.
    result = games.run("video", game, "--player", "home:4", "--player", "home:17")
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout.endswith(f"home:17: current: {first}\n"
                                  "0 videos written, 2 current, 0 players with nothing to cut\n"), result.stdout
    # The other side is another team.
    nine = shifts / "game-a-shifts-away-9-program_4k-3-v1.mp4"
    result = games.run("video", game, "--team", "away")
    assert result.returncode == DONE and nine.is_file(), result
    assert said_and_progress(result.stdout)[0] == (
        INTRODUCED + "away:9: 1 of 1 shift\n"
        f"away:9: wrote {nine}: 00:00:53.000 of video in 1 range, {nine.stat().st_size} bytes{EARLY}\n"), result.stdout

    # Several players are named with --player once each. One the list does not hold is said, the others are
    # still cut, and the status says that something was missing.
    result = games.run("video", game, "--player", "home:99", "--player", "home:17", "--player", "home:22")
    assert result.returncode == MISSING, result
    assert result.stderr == "hstream-shifts video: the list imported-first holds no player home:99\n", result.stderr
    assert result.stdout == (INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
                             f"home:17: current: {first}\n"
                             "home:22 has no shift to cut: of 1 shift, 1 left out as uncertain, which "
                             "--include-uncertain takes\n"
                             "0 videos written, 1 current, 1 player with nothing to cut\n"), result.stdout
    # A player who is named and has nothing to cut is a refusal.
    result = games.run("video", game, "--player", "home:22")
    assert result.returncode == REFUSED and result.stderr == "", result
    assert result.stdout == (INTRODUCED + "home:22 has no shift to cut: of 1 shift, 1 left out as uncertain, which "
                             "--include-uncertain takes\n"), result.stdout
    # The status is of the first thing that went otherwise than asked: a refusal, then a player who is missing.
    result = games.run("video", game, "--player", "home:22", "--player", "home:99")
    assert result.returncode == REFUSED, result
    assert result.stderr == "hstream-shifts video: the list imported-first holds no player home:99\n", result.stderr
    assert tree(game) == sorted(after + [f"shifts/{name}" for name in (
        four.name, four.name + ".hstream-shift-video.json", nine.name, nine.name + ".hstream-shift-video.json")])


def video_choices(games, maker):
    """Which shifts a video holds, what a person's statements take out, and which archive it is cut from."""
    game = video_game(games, maker)
    shifts = game / "shifts"
    assert games.run("video", game, "--player", "home:17").returncode == DONE

    # --only-uncertain: a review file of the shifts a player's video leaves out, with versions of its own and
    # titles that say where to look.
    review = shifts / video_name(17, form="-review")
    result = games.run("video", game, "--player", "home:17", "--only-uncertain")
    assert result.returncode == DONE and result.stderr == "", result
    assert said_and_progress(result.stdout)[0] == (
        INTRODUCED + "home:17: 1 of 3 shifts: 2 in the player's video\n"
        f"home:17: wrote {review}: 00:00:13.000 of video in 1 range, {review.stat().st_size} bytes"
        f"{EARLY}\n"), result.stdout
    assert first_chapter(review) == (0, "Shift 2 of 3 \u00b7 00:00:37 \u00b7 0.40"), first_chapter(review)
    assert json.loads((shifts / (review.name + ".hstream-shift-video.json")).read_text())["form"] == "review"
    # --include-uncertain: all three, which lie so close that they are one range; it is the next version of the
    # player's video.
    second = shifts / video_name(17, 2)
    result = games.run("video", game, "--player", "home:17", "--include-uncertain")
    assert result.returncode == DONE and result.stderr == "", result
    assert said_and_progress(result.stdout)[0] == (
        INTRODUCED + "home:17: 3 of 3 shifts\n"
        f"home:17: wrote {second}: 00:00:53.000 of video in 1 range, {second.stat().st_size} bytes"
        f"{EARLY}\n"), result.stdout
    assert (shifts / video_name(17)).is_file(), "the first version stays"

    # A person's statement: the first shift is not his. The video that follows does not hold it, and its
    # sidecar says which corrections it was cut with.
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    corrections.write_text(json.dumps({
        "schema": "hstream-shift-corrections-v1", "revision": 1,
        "statements": [{"action": 1, "kind": "off", "scope": "shift", "side": "home", "number": "17",
                        "start_ms": 310000, "end_ms": 325000, "created_utc": "2026-12-29T18:04:11Z"}]}))
    third = shifts / video_name(17, 3)
    trust = ("hstream-shifts video: the game's corrections and the list imported-first state nothing of their clocks "
             "that can be compared: that they are on one clock is taken on trust\n")
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == DONE and result.stderr == trust, result
    assert said_and_progress(result.stdout)[0] == (
        INTRODUCED + "home:17: 1 of 3 shifts: 1 left out as uncertain, 1 dropped\n"
        f"home:17: wrote {third}: 00:00:07.000 of video in 1 range, {third.stat().st_size} bytes"
        f"{EARLY}\n"), result.stdout
    sidecar = json.loads((shifts / (third.name + ".hstream-shift-video.json")).read_text())
    assert sidecar["corrections_revision"] == 1 and sidecar["ranges"] == [
        {"start_ms": 353000, "end_ms": 360000, "at_ms": 0}], sidecar
    # The dropped shift keeps its number: the video goes from none to "Shift 3".
    assert first_chapter(third) == (0, "Shift 3 of 3"), first_chapter(third)
    # A statement of a kind this build does not know refuses the whole file: nothing is cut from it.
    corrections.write_text(json.dumps({
        "schema": "hstream-shift-corrections-v1", "revision": 2,
        "statements": [{"action": 1, "kind": "box", "side": "home", "number": "17", "start_ms": 310000,
                        "end_ms": 325000, "created_utc": "2026-12-29T18:04:11Z"}]}))
    left = sorted(os.listdir(shifts))
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts video: {corrections}: statements[0].kind is \"box\", a kind of "
                             "statement this build does not know: it knows on and off. A statement that is passed "
                             "over could put back what a person removed, so none of the file is applied\n"), result.stderr
    assert sorted(os.listdir(shifts)) == left
    corrections.unlink()

    # Another kind of archive of the list's run, by its kind; and the order of the baseline's routes.
    stitched = "game-a-stitched_output-with-audio-3.mp4"
    (game / stitched).write_bytes((game / ARCHIVE).read_bytes())
    result = games.run("video", game, "--player", "home:4", "--route", "stitched")
    name = video_name(4, route="stitched-3")
    assert result.returncode == DONE and result.stderr == "", result
    assert said_and_progress(result.stdout)[0] == (
        f"list imported-first, archive {stitched}, which begins at 00:05:00.000 of the game (sidecar)\n"
        "home:4: 1 of 1 shift\n"
        f"home:4: wrote {shifts / name}: 00:00:26.000 of video in 1 range, {(shifts / name).stat().st_size} bytes"
        f"{EARLY}\n")
    result = games.run("video", game, "--player", "home:4", "--dry-run",
                       config=games.config(shift_baseline(changed=(("video", "routes"), "[stitched, program_4k]"))))
    assert result.returncode == DONE and f"home:4: current: {shifts / name}: " in result.stdout, result
    result = games.run("video", game, "--player", "home:4", "--route", "program_mobile")
    assert result.returncode == MISSING and result.stdout == "", result
    assert result.stderr == ("hstream-shifts video: the run of the list imported-first has no program_mobile archive "
                             "in the game directory\n"), result.stderr

    # An archive of another run is cut only where it is named, and where its start is recorded.
    other = "game-a-program_4k_output-with-audio-4.mp4"
    (game / other).write_bytes((game / ARCHIVE).read_bytes())
    result = games.run("video", game, "--player", "home:4", "--archive", other)
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr == (
        f"hstream-shifts video: the game time at which {other} begins is not recorded: no completed receipt names it, "
        "no database of its run states a start and it has no sidecar that does. No start is assumed: a video is cut "
        "only from an archive whose start is known\n"), result.stderr
    # It began ten seconds before the list's own archive: the same shift lies ten seconds later in it.
    (game / (other + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 290000}\n')
    result = games.run("video", game, "--player", "home:4", "--archive", game / other)
    name = video_name(4, route="program_4k-4")
    assert result.returncode == DONE, result
    assert result.stderr == (f"hstream-shifts video: {other} is not an archive of the list's own run: it is taken to "
                             "be on the list's clock\n"), result.stderr
    assert said_and_progress(result.stdout)[0] == (
        f"list imported-first, archive {other}, which begins at 00:04:50.000 of the game (sidecar)\n"
        "home:4: 1 of 1 shift\n"
        f"home:4: wrote {shifts / name}: 00:00:26.000 of video in 1 range, {(shifts / name).stat().st_size} bytes"
        f"{EARLY}\n")
    assert json.loads((shifts / (name + ".hstream-shift-video.json")).read_text())["ranges"] == [
        {"start_ms": 309000, "end_ms": 335000, "at_ms": 0}]

    # A range begins on the IDR picture before what was asked, and the line that names a video says by how much:
    # here an IDR picture every third of a second, and ranges asked from 7.15 s and from 49.3 s.
    result = games.run("import", game, "--name", "odd",
                       games.file("odd.csv", "side,number,start,end\nhome,17,10.15,20\nhome,17,52.3,58\n"),
                       "--format", "table", "--clock", "archive", "--archive", ARCHIVE)
    assert result.returncode == DONE, result
    result = games.run("video", game, "--shifts", "imported-odd", "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    assert ("  shift 1: on the ice 00:05:10.150 to 00:05:20.000, shown from 00:05:07.150 for 00:00:17.850, at "
            "00:00:00.150 of the video, imported\n"
            "  shift 2: on the ice 00:05:52.300 to 00:05:58.000, shown from 00:05:49.300 for 00:00:10.700, at "
            "00:00:18.300 of the video, imported\n") in result.stdout, result.stdout
    assert (" 00:00:29.000 of video in 2 ranges, " in result.stdout and
            " bytes; its ranges begin 0.225 s early on average and 0.300 s at most; " in result.stdout), result.stdout

    # Another run's archive whose start its run's database states: the database is found by the game's id. A
    # database that archived two launch configurations states none: the archive's sidecar does, and what the
    # database could not say is said with it.
    fifth = "game-a-program_4k_output-with-audio-5.mp4"
    (game / fifth).write_bytes((game / ARCHIVE).read_bytes())
    games.record(game, "game-a_telemetry-5.db", 290_000_000_000)
    result = games.run("video", game, "--shifts", "imported-first", "--player", "home:4", "--archive", fifth,
                       "--dry-run")
    foreign = f"hstream-shifts video: {fifth} is not an archive of the list's own run: it is taken to be on the list's clock\n"
    assert result.returncode == DONE and result.stderr == foreign, result
    assert result.stdout.startswith(
        f"list imported-first, archive {fifth}, which begins at 00:04:50.000 of the game (launch.start-time-ns)\n"), result
    database = sqlite3.connect(game / "game-a_telemetry-5.db")
    database.execute("INSERT INTO config_events VALUES('run-a',2,0,'run-configuration','','','run.yaml',?)",
                     ("launch: {start-time-ns: 295000000000}\n",))
    database.commit()
    database.close()
    result = games.run("video", game, "--shifts", "imported-first", "--player", "home:4", "--archive", fifth,
                       "--dry-run")
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr.startswith("hstream-shifts video: the game time at which") and result.stderr.endswith(
        "the run archived more than one launch configuration: none of them is used: a video is cut only from an "
        "archive whose start is known\n"), result.stderr
    (game / (fifth + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 280000}\n')
    result = games.run("video", game, "--shifts", "imported-first", "--player", "home:4", "--archive", fifth,
                       "--dry-run")
    assert result.returncode == DONE, result
    assert result.stderr == ("hstream-shifts video: the run archived more than one launch configuration: none of "
                             "them is used\n" + foreign), result.stderr
    assert result.stdout.startswith(
        f"list imported-first, archive {fifth}, which begins at 00:04:40.000 of the game (sidecar)\n"), result

    # A list that carries play: a stay is trimmed to the play, and --no-trim cuts it as it stands.
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    document = dict(DOCUMENT)
    document["players"] = [
        {"team": "B", "number": "8", "shifts": [], "candidates": []},
        {"team": "A", "number": "17", "candidates": [],
         "shifts": [{"start": 8.0, "end": 31.0, "confidence": 0.93, "inferred": False, "reads": 7}]},
        {"team": "A", "number": "5", "shifts": [], "candidates": []}]
    document["unnamed"], document["play"], document["periods"] = [], [[12.0, 25.0], [40.0, 50.0]], [[12.0, 55.0]]
    result = games.run("import", game, "--name", "detected", games.file("pred.json", json.dumps(document)),
                       "--format", "list", "--clock", "archive", "--archive", ARCHIVE, "--teams", "A=home,B=away")
    assert result.returncode == DONE, result
    shifts = game / "shifts"
    introduced = f"list imported-detected, archive {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"
    # A team is its skaters that have a shift: neither the goalie nor a player without one.
    result = games.run("video", game, "--team", "home")
    trimmed = shifts / video_name(17)
    assert result.returncode == DONE and result.stderr == "", result
    assert said_and_progress(result.stdout)[0] == (
        introduced + "home:17: 1 of 1 shift\n"
        f"home:17: wrote {trimmed}: 00:00:21.000 of video in 1 range, {trimmed.stat().st_size} bytes"
        f"{EARLY}\n"), result.stdout
    assert first_chapter(trimmed) == (0, "Shift 1 of 1 \u00b7 Period 1"), first_chapter(trimmed)
    assert json.loads((shifts / (trimmed.name + ".hstream-shift-video.json")).read_text())["clips"] == [
        {"shift": 1, "id": "shift:home:17:308", "period": 1, "stay_ms": [308000, 331000], "range": 0, "at_ms": 0,
         "title": "Shift 1 of 1 \u00b7 Period 1"}]
    untrimmed = shifts / video_name(17, 2)
    result = games.run("video", game, "--player", "home:17", "--no-trim")
    assert result.returncode == DONE and result.stderr == "", result
    assert said_and_progress(result.stdout)[0] == (
        introduced + "home:17: 1 of 1 shift\n"
        f"home:17: wrote {untrimmed}: 00:00:31.000 of video in 1 range, {untrimmed.stat().st_size} bytes{EARLY}\n")
    result = games.run("video", game, "--team", "away")
    assert result.returncode == MISSING and result.stdout == introduced, result
    assert result.stderr == "hstream-shifts video: the list imported-detected holds no shift of a away player\n"
    # A goalie whom a statement gives a shift is no player of a team's videos all the same; named, he is cut.
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    corrections.write_text(json.dumps({
        "schema": "hstream-shift-corrections-v1", "revision": 1,
        "statements": [{"action": 1, "kind": "on", "side": "home", "number": "31", "start_ms": 310000,
                        "end_ms": 330000, "created_utc": "2026-12-29T18:04:11Z"}]}))
    result = games.run("video", game, "--team", "home", "--no-trim", "--dry-run")
    assert result.returncode == DONE and "home:31" not in result.stdout, result
    assert result.stdout.startswith(introduced + "home:17: 1 of 1 shift\n"), result.stdout
    result = games.run("video", game, "--player", "home:31", "--dry-run")
    assert result.returncode == DONE and "home:31: 1 of 1 shift\n" in result.stdout, result
    corrections.unlink()
    # A directory that is named otherwise than the game: the list's own archive is found by the name the list
    # holds, and what kind of archive it is can be read from that name only with the game's id. A video is named
    # for the directory, cleaned: what a file's name cannot hold becomes `_`.
    renamed = game.parent / "another name"
    game.rename(renamed)
    result = games.run("video", renamed, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    assert f"home:17: would write {renamed / 'shifts' / 'another_name-shifts-home-17-archive-v1.mp4'}: " in (
        result.stdout), result.stdout
    result = games.run("video", renamed, "--player", "home:17", "--dry-run", "--route", "program_4k")
    assert result.returncode == MISSING and result.stdout == "", result
    assert result.stderr == ("hstream-shifts video: the run of the list imported-detected has no program_4k archive "
                             "in the game directory\n"), result.stderr
    result = games.run("video", renamed, "--player", "home:17", "--dry-run", "--game-id", "game-a")
    assert result.returncode == DONE and result.stderr == "", result
    assert f"home:17: would write {renamed / 'shifts' / 'another_name-shifts-home-17-program_4k-3-v1.mp4'}: " in (
        result.stdout), result.stdout
    # A game named by a point, by its parent or with a slash behind it is named for its directory all the same.
    for place, where in ((".", renamed), ("..", renamed / "_hockeymon"), (str(renamed) + "/", None),
                         (str(renamed / "_hockeymon" / ".."), None)):
        result = games.run("video", place, "--player", "home:17", "--dry-run", "--game-id", "game-a", cwd=where)
        assert result.returncode == DONE and result.stderr == "", (place, result)
        assert "/shifts/another_name-shifts-home-17-program_4k-3-v1.mp4: " in result.stdout, (place, result.stdout)


def video_game_of(games, maker, kind, table):
    """A game whose minute of archive is of another kind: see `written`."""
    game = games.new()
    subprocess.run([str(maker), kind, str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    result = games.run("import", game, "--name", "first", games.file("shifts.csv", table), "--format", "table",
                       "--clock", "archive", "--archive", ARCHIVE)
    assert result.returncode == DONE, result
    return game


def off(start_ms, end_ms, scope):
    """Corrections of one statement: home:17 was not on the ice in a span, or the shift there is not his."""
    return json.dumps({
        "schema": "hstream-shift-corrections-v1", "revision": 1,
        "statements": [{"action": 1, "kind": "off", "scope": scope, "side": "home", "number": "17",
                        "start_ms": start_ms, "end_ms": end_ms, "created_utc": "2026-12-29T18:04:11Z"}]})


def video_reports(games, maker):
    """What `video` says of the shifts it leaves out, of where its ranges begin and of the archive it cuts."""
    # Shifts that lie after the archive's last picture are counted, and are no clip.
    game = video_game_of(games, maker, "h264", "side,number,start,end\nhome,17,10,25\nhome,17,70,80\nhome,17,100,130\n")
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout.startswith(INTRODUCED + "home:17: 1 of 3 shifts: 2 outside the archive\n"), result.stdout

    # An archive with one IDR picture, its first: every range begins there, so the two shifts are one range, the
    # whole minute, and the line says how early that is, in seconds. The same number on the other side is another
    # player.
    game = video_game_of(games, maker, "hevc",
                         "side,number,start,end\nhome,17,10,25\nhome,17,40,58\naway,17,5,20\n")
    shifts = game / "shifts"
    result = games.run("video", game, "--player", "home:17", "--player", "away:17", "--dry-run")
    assert result.returncode == DONE and result.stderr == "", result
    lines = result.stdout.splitlines(keepends=True)
    assert lines[1] == "home:17: 2 of 2 shifts\n" and lines[5] == "away:17: 1 of 1 shift\n", result.stdout
    assert lines[4].startswith(f"home:17: would write {shifts / video_name(17)}: 00:01:00.000 of video in 1 range, ")
    assert "; its ranges begin 7.000 s early on average and 7.000 s at most; " in lines[4], lines[4]
    assert "; its ranges begin 2.000 s early on average and 2.000 s at most; " in lines[7], lines[7]
    # A person says that the player was off the ice between his two shifts. A range for the second would begin
    # on the archive's first picture and show that time, and no later picture is one a cut can begin on: the
    # second shift is counted and not cut.
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    corrections.write_text(off(330000, 335000, "span"))
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE, result
    lines = result.stdout.splitlines(keepends=True)
    assert lines[1] == "home:17: 1 of 2 shifts: 1 with no picture in the archive that a cut can begin on\n", lines
    assert lines[2].startswith("  shift 1: ") and lines[3].startswith("home:17: would write "), result.stdout
    assert ": 00:00:30.000 of video in 1 range, " in lines[3], lines[3]

    # An archive whose pictures may be shown in another order than they are stored: said once a player, with
    # his name.
    game = video_game_of(games, maker, "hevc-reordering", "side,number,start,end\nhome,17,10,25\n")
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and "home:17: 1 of 1 shift\n" in result.stdout, result
    assert result.stderr == ("hstream-shifts video: home:17: the archive may show its pictures in another order "
                             "than it stores them, so each range ends with a whole group of pictures\n"), result.stderr

    # The baseline's `shifts.correct` decides what a statement does. One that is said of a shift and covers less
    # than half of it cuts its time out and leaves the shift; one that leaves pieces shorter than six seconds
    # takes them along.
    game = video_game_of(games, maker, "h264", "side,number,start,end\nhome,17,10,25\nhome,17,40,58\n")
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    corrections.write_text(off(310000, 314000, "shift"))
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE, result
    assert "home:17: 2 of 2 shifts\n  shift 1: on the ice 00:05:14.000 to 00:05:25.000, " in result.stdout, result.stdout
    corrections.write_text(off(313000, 322000, "span"))
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE, result
    assert "home:17: 1 of 1 shift\n  shift 1: on the ice 00:05:40.000 to 00:05:58.000, " in result.stdout, result.stdout
    # Other values, other shifts: a share of a quarter drops the first shift, and pieces of three seconds stay.
    corrections.write_text(off(310000, 314000, "shift"))
    quarter = games.config(shift_baseline(changed=(("correct", "drop_share"), "0.25")))
    result = games.run("video", game, "--player", "home:17", "--dry-run", config=quarter)
    assert result.returncode == DONE and "home:17: 1 of 2 shifts: 1 dropped\n" in result.stdout, result
    corrections.write_text(off(313000, 322000, "span"))
    short = games.config(shift_baseline(changed=(("correct", "minimum_piece_seconds"), "3")))
    result = games.run("video", game, "--player", "home:17", "--dry-run", config=short)
    assert result.returncode == DONE and "home:17: 3 of 3 shifts\n" in result.stdout, result


def video_usage(games, maker):
    game = video_game(games, maker)
    usage = f"Usage: hstream-shifts {VIDEO} [--no-wait] [--follow-stdin]\n"
    whose = "video takes whose videos to cut: --player SIDE:NUMBER, once a player, or --team SIDE"
    player = "--player is SIDE:NUMBER, such as home:17"
    before = tree(game)
    for arguments, said in (
            ((), "video takes a game directory"),
            (("--player", "home:17"), "video takes a game directory"),
            ((game, game, "--player", "home:17"), "video takes a game directory"),
            ((game,), whose),
            ((game, "--player", "home:17", "--team", "home"), whose),
            ((game, "--dry-run"), whose),
            ((game, "--player", "seventeen"), player),
            ((game, "--player", "home:117"), player),
            ((game, "--player", "guest:17"), player),
            ((game, "--player=17"), player),
            ((game, "--player", "home:17", "--player", "SOMEBODY"), player),
            ((game, "--player", "home:17", "--player", "away:9", "--player=home:17"), "--player names home:17 twice"),
            ((game, "--player"), "--player needs a value"),
            ((game, "--team", "guests"), "--team is home or away"),
            ((game, "--team", "home", "--team", "away"), "--team is given twice"),
            ((game, "--team"), "--team needs a value"),
            ((game, "--player", "home:17", "--shifts", "imported-first", "--run", "3"),
             "--shifts names a list and --run a run's: one of the two"),
            ((game, "--player", "home:17", "--run", "three"), "--run is a run's number"),
            ((game, "--player", "home:17", "--route", "stitched", "--archive", ARCHIVE),
             "--route names a kind of archive and --archive a file: one of the two"),
            ((game, "--player", "home:17", "--route", "tracking"),
             "--route is program_4k, program, program_mobile or stitched"),
            ((game, "--player", "home:17", "--route", ""), "--route is program_4k, program, program_mobile or stitched"),
            ((game, "--player", "home:17", "--archive", ""), "--archive names a file of the game directory"),
            ((game, "--player", "home:17", "--include-uncertain", "--only-uncertain"),
             "--include-uncertain and --only-uncertain: one of the two"),
            ((game, "--player", "home:17", "--fast"), "unknown option --fast"),
            ((game, "--player", "home:17", "--own"), "unknown option --own"),
            ((game, "--player", "home:17", "--archive-start", "0"), "unknown option --archive-start"),
            ((game, "--player", "home:17", "--dry-run=1"), "--dry-run takes no value"),
            ((game, "--player", "home:17", "--no-trim", "--no-trim"), "--no-trim is given twice"),
            # After `--` a word is no option, --player neither: the words are places, and one place is taken.
            (("--", game, "--player", "home:17"), "video takes a game directory"),
            (("--", game, "--player=home:17"), "video takes a game directory"),
            (("/", "--player", "home:17"), "the game's id cannot be read from its directory: give --game-id")):
        result = games.run("video", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts video: {said}\n{usage}", (arguments, result.stderr)
    assert tree(game) == before
    for arguments in (("video", "--help"), ("video", game, "-h", "--player", "home:17")):
        result = games.run(*arguments)
        assert result.returncode == DONE and result.stderr == "", result
        assert result.stdout == usage + VIDEO_SUMMARY, result.stdout
    # After `--` a word is no option: a game directory may be named like one.
    result = games.run("video", "--player", "home:17", "--dry-run", "--", game)
    assert result.returncode == DONE and "home:17: would write " in result.stdout, result


def video_refusals(games, maker):
    """What `video` is refused for and what it does not find, each with its status, and nothing written."""
    game = video_game(games, maker)
    before = tree(game)
    base = ("video", game, "--player", "home:17")

    def ends(result, status, said):
        assert result.returncode == status and result.stdout == "", result
        assert result.stderr == f"hstream-shifts video: {said}\n", result.stderr

    ends(games.run("video", game / "no-such-game", "--player", "home:17"), MISSING,
         f"{game / 'no-such-game'} is not a game directory")
    ends(games.run("video", game / ARCHIVE, "--player", "home:17"), MISSING, f"{game / ARCHIVE} is not a game directory")
    ends(games.run(*base, "--shifts", "imported-other"), MISSING, "the game has no list imported-other")
    ends(games.run(*base, "--shifts", "Other"), REFUSED,
         "a list is named imported-NAME, or shifts with its run's label and number, such as shifts-3; what was given "
         "is neither")
    ends(games.run(*base, "--run", "3"), MISSING, "the game has no list of run 3")
    ends(games.run(*base, "--archive", "no-such-archive.mp4"), MISSING,
         "no-such-archive.mp4 is not in the game directory")
    ends(games.run(*base, "--archive", game.parent / ARCHIVE), REFUSED,
         f"{game.parent / ARCHIVE} is not a file of the game directory: an archive is named by its file name there")
    empty = games.new()
    ends(games.run("video", empty, "--player", "home:17"), MISSING, "the game has no shift list")
    assert sorted(os.listdir(empty)) == ["notes.txt"], "a game without a list is left as it is"
    assert tree(game) == before, "none of these writes anything"

    # The list's archive is another file than the one the list knew: nothing is cut from it.
    size = (game / ARCHIVE).stat().st_size
    with open(game / ARCHIVE, "ab") as archive:
        archive.write(b"more")
    ends(games.run(*base), REFUSED,
         f"{game / ARCHIVE} has {size + 4} bytes and had {size} when the list was made: it is another file")
    os.truncate(game / ARCHIVE, size)
    # An archive the cut does not take, by what it is.
    reordered = game / "game-a-stitched_output-with-audio-3.mp4"
    subprocess.run([str(maker), "reordered", str(reordered), "1800", "index-first"], check=True, timeout=60)
    result = games.run(*base, "--route", "stitched")
    assert result.returncode == REFUSED and result.stdout == "" and "hstream-shifts video: " in result.stderr, result
    reordered.unlink()
    assert tree(game) == before

    # GAME/shifts has to be a directory of the game itself: a link elsewhere, or a file, is refused by name.
    elsewhere = games.root / "videos-elsewhere"
    elsewhere.mkdir()
    os.symlink(elsewhere, game / "shifts")
    result = games.run(*base)
    assert result.returncode == REFUSED and result.stdout.endswith("home:17: 2 of 3 shifts: 1 left out as uncertain\n")
    assert result.stderr == (f"hstream-shifts video: {game / 'shifts'} is a symbolic link or no directory: players' "
                             "videos are written into a directory of the game itself\n"), result.stderr
    assert os.listdir(elsewhere) == [], "nothing is written through the link"
    (game / "shifts").unlink()
    (game / "shifts").write_text("a file")
    result = games.run(*base)
    assert result.returncode == REFUSED and "is a symbolic link or no directory" in result.stderr, result
    (game / "shifts").unlink()

    # A game directory nothing can be made in: the cut fails, and says what failed.
    if os.geteuid() != 0:
        os.chmod(game, 0o555)
        result = games.run(*base)
        os.chmod(game, 0o755)
        assert result.returncode == FAILED, result
        assert result.stderr == f"hstream-shifts video: cannot make {game / 'shifts'}: Permission denied\n", result.stderr
    assert sorted(os.listdir(game / "_hockeymon" / "shifts" / "work")) == []
    assert not (game / "shifts").exists()


def video_dry_run_refusals(games, maker):
    """Of what the cut refuses before it stages a video, a dry run refuses five things, in the cut's words and status.

    Here a `shifts` that is no directory of the game, a name that has no version left, and an archive whose name
    is not UTF-8, which a video's sidecar cannot name; `shift_videos_test` has a video larger than the free space.
    The plan of such a video is not printed, and nothing is written. What only a write can tell, a dry run does
    not ask: with a `work` directory that is a file or a link, wherever the link leads, and in a game directory in
    which `shifts` cannot be made, it prints its plan, and the cut says what it could not do.
    """
    game = video_game(games, maker)
    before = tree(game)
    # GAME/shifts has to be a directory of the game itself: a link elsewhere, or a file.
    no_directory = (f"hstream-shifts video: {game / 'shifts'} is a symbolic link or no directory: players' videos "
                    "are written into a directory of the game itself\n")
    elsewhere = games.root / "dry-videos-elsewhere"
    elsewhere.mkdir()
    os.symlink(elsewhere, game / "shifts")
    result = games.run("video", game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (REFUSED, no_directory), result
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert (result.returncode, result.stdout, result.stderr) == (REFUSED, INTRODUCED, no_directory), result
    (game / "shifts").unlink()
    (game / "shifts").write_text("a file")
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert (result.returncode, result.stdout, result.stderr) == (REFUSED, INTRODUCED, no_directory), result
    (game / "shifts").unlink()
    assert os.listdir(elsewhere) == [], "nothing is written through the link"
    # A name that has no version left: an entry of GAME/shifts carries version 999999999, the last a name has.
    # The cut refuses before it stages anything, and the dry run in the same words.
    no_version = (f"hstream-shifts video: {game / 'shifts'} holds version 999999999 of "
                  "game-a-shifts-home-17-program_4k-3, the highest a video's name carries: no later version can be "
                  "named\n")
    (game / "shifts").mkdir()
    last = game / "shifts" / "game-a-shifts-home-17-program_4k-3-v999999999.txt"
    last.write_text("a note somebody left\n")
    result = games.run("video", game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (REFUSED, no_version), result
    assert "home:17: wrote" not in result.stdout and os.listdir(game / "shifts") == [last.name], result
    assert os.listdir(game / "_hockeymon" / "shifts" / "work") == [], "nothing was staged"
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert (result.returncode, result.stdout, result.stderr) == (REFUSED, INTRODUCED, no_version), result
    last.unlink()
    (game / "shifts").rmdir()
    # An archive whose name is not UTF-8. A video's sidecar names its archive, and a sidecar is text: the cut
    # refuses when it makes the sidecar, before anything is staged, and so does the dry run.
    archive = os.fsencode(game) + b"/game-\xe9-program.mp4"
    with open(archive, "wb") as copy:
        copy.write((game / ARCHIVE).read_bytes())
    with open(archive + b".hstream-archive.json", "w") as sidecar:
        sidecar.write('{"schema": 1, "start_time_ms": 300000}\n')
    named = [os.fsencode(games.tool), b"video", os.fsencode(game), b"--player", b"home:17", b"--archive",
             b"game-\xe9-program.mp4"]
    statuses = []
    for words in ((), (b"--dry-run",)):
        result = subprocess.run([*named, *words], env=games.environment(None), capture_output=True, timeout=60,
                                stdin=subprocess.DEVNULL)
        statuses.append((result.returncode, result.stderr.splitlines()[-1:]))
        assert b"would write" not in result.stdout and b"home:17: wrote" not in result.stdout, (words, result)
    assert statuses == [(REFUSED, [b"hstream-shifts video: archive.name must be UTF-8"])] * 2, statuses
    os.unlink(archive)
    os.unlink(archive + b".hstream-archive.json")
    assert not (game / "shifts").exists()
    # The cuts that were refused asked who owns the game, which leaves that look's lock; no dry run did.
    assert tree(game) == sorted(before + ["_hockeymon/.game-operation.lock"]), tree(game)
    # What a dry run does not ask is what only a write can tell. A `work` directory that is a file, which the cut
    # finds when it has the shift lock, and a game directory in which `shifts` cannot be made: the dry run prints
    # its plan, and the cut says what it could not do.
    work = game / "_hockeymon" / "shifts" / "work"
    work.rmdir()
    work.write_text("a file")
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and "home:17: would write " in result.stdout and result.stderr == "", result
    result = games.run("video", game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (
        REFUSED, f"hstream-shifts video: {work} is not a directory of the game: Not a directory\n"), result
    work.unlink()
    work.mkdir(mode=0o700)
    # Nor does a dry run follow a link that stands in the place of `work`, wherever it leads: to a directory of
    # the game's filesystem, to nothing, or to another filesystem. What is linked is not where the cut would
    # stage, so such a link is no `shifts` on another filesystem than the game's private state: the dry run
    # prints its plan, and the cut refuses the link when it has the shift lock.
    no_work = f"hstream-shifts video: {work} is not a directory of the game: Not a directory\n"
    other = other_filesystem(game)
    if other is None:
        print("SKIP: this host gives the test no second filesystem to link a work directory to")
    try:
        for target in (elsewhere, games.root / "no-such-directory", other):
            if target is None:
                continue
            work.rmdir()
            os.symlink(target, work)
            result = games.run("video", game, "--player", "home:17", "--dry-run")
            assert result.returncode == DONE and "home:17: would write " in result.stdout and result.stderr == "", (
                target, result)
            result = games.run("video", game, "--player", "home:17")
            assert (result.returncode, result.stderr) == (REFUSED, no_work), (target, result)
            work.unlink()
            work.mkdir(mode=0o700)
        assert os.listdir(elsewhere) == [], "nothing is written through a link"
        assert other is None or os.listdir(other) == [], "nothing is written through a link to another filesystem"
    finally:
        # The directory on the other filesystem is outside the test's own: it goes whatever happened.
        if other is not None:
            for left in sorted(other.rglob("*"), reverse=True):
                left.rmdir() if left.is_dir() and not left.is_symlink() else left.unlink()
            other.rmdir()
    if os.geteuid() != 0:
        os.chmod(game, 0o555)
        dry = games.run("video", game, "--player", "home:17", "--dry-run")
        result = games.run("video", game, "--player", "home:17")
        os.chmod(game, 0o755)
        assert dry.returncode == DONE and "home:17: would write " in dry.stdout and dry.stderr == "", dry
        assert (result.returncode, result.stderr) == (
            FAILED, f"hstream-shifts video: cannot make {game / 'shifts'}: Permission denied\n"), result
    assert not (game / "shifts").exists()
    # A video that is current is no plan to refuse: the cut writes nothing for it, whatever stands in its way.
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    written = tree(game)
    result = games.run("video", game, "--player", "home:17", "--dry-run")
    assert result.returncode == DONE and ": current: " in result.stdout and tree(game) == written, result


def video_dry_run_output(games, maker):
    """What a dry run prints is its result: it ends well when all of it is written, and it is stopped as `list` is.

    A write that fails is the command's failure, at whichever piece of the plan. A stop is a signal, and under
    --follow-stdin a line `q` or the end of the input: it is looked for before anything is printed and while
    the output takes nothing. A cut prints its lines for whoever reads them and goes on where nobody does. And
    a synopsis that was asked for is a result as a plan is. A usage that goes to the standard error is none, and
    where nobody reads it the tool ends with its status, not by a signal.
    """
    game = video_game(games, maker)
    before = tree(game)
    command = [str(games.tool), "video", str(game), "--player", "home:17", "--dry-run"]
    stopped = "hstream-shifts video: stopped before the plan was printed to its end\n"

    def not_written(code):
        return f"hstream-shifts video: cannot write the plan to the standard output: {os.strerror(code)}\n"

    def run(*words, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([*command, *words], env=games.environment(None), stderr=subprocess.PIPE, timeout=60,
                              **options)

    def plan(text):
        """A plan without the free space its last line names, which any process of the host changes."""
        return re.sub(rb"; \d+ bytes are free\n", b"; some bytes are free\n", text)

    whole = run(stdout=subprocess.PIPE)
    assert whole.returncode == DONE and whole.stderr == b"", whole
    assert whole.stdout.decode().startswith(INTRODUCED) and b"home:17: would write " in whole.stdout, whole.stdout
    assert plan(whole.stdout).endswith(b"; some bytes are free\n"), whole.stdout

    # An output that takes nothing, as a full disk: the plan is not printed, which is said, and the command fails.
    with open("/dev/full", "wb") as full:
        result = run(stdout=full)
    assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.ENOSPC)), result
    # An output that takes the plan's first line and no more, as a disk that fills while the plan is printed:
    # the command fails at the piece that is not taken. The file the plan goes into may be as long as that line.

    def as_long_as_the_first_line():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (len(INTRODUCED), len(INTRODUCED)))

    into = games.root / "dry-run-plan.txt"
    with open(into, "wb") as file:
        result = run(stdout=file, preexec_fn=as_long_as_the_first_line)
    assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.EFBIG)), result
    assert into.read_text() == INTRODUCED, into.read_text()
    # A reader that is gone: the tool takes no signal for it, and says what the write said.
    read_end, write_end = os.pipe()
    os.close(read_end)
    result = run(stdout=write_end)
    os.close(write_end)
    assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.EPIPE)), result
    # A player with nothing to cut is a line of the plan like any other.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(games.tool), "video", str(game), "--player", "home:22", "--dry-run"], stdout=full,
                                env=games.environment(None), stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
                                timeout=60)
    assert (result.returncode, result.stderr.decode()) == (FAILED, not_written(errno.ENOSPC)), result

    # The end of a followed input is a stop, and so is a line `q` on it: both are seen before anything is
    # printed. A line that is no command, with the input still open, stops nothing.
    result = run("--follow-stdin", stdout=subprocess.PIPE)
    assert (result.returncode, result.stdout, result.stderr.decode()) == (STOPPED, b"", stopped), result
    for line, status, printed, said in ((b"q\n", STOPPED, b"", stopped), (b"quit\r\n", STOPPED, b"", stopped),
                                        (b"x\nqq\n", DONE, plan(whole.stdout), "")):
        read_end, write_end = os.pipe()
        os.write(write_end, line)
        result = run("--follow-stdin", stdin=read_end, stdout=subprocess.PIPE)
        os.close(read_end)
        os.close(write_end)
        assert (result.returncode, plan(result.stdout), result.stderr.decode()) == (status, printed, said), (line, result)
    # A line `q` while the output waits, where no signal wakes the tool: it looks for a stop while it waits,
    # and the pipe has none of its text.
    read_end, write_end = full_pipe()
    input_read, input_write = os.pipe()
    process = subprocess.Popen([*command, "--follow-stdin"], env=games.environment(None), stdin=input_read,
                               stdout=write_end, stderr=subprocess.PIPE)
    os.close(write_end)
    os.close(input_read)
    wait_until(lambda: handles(process.pid, signal.SIGTERM) and sleeps(process.pid),
               "the dry run to wait for its output")
    os.write(input_write, b"q\n")
    try:
        status = process.wait(timeout=30)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        raise AssertionError("a dry run that was asked to stop did not end") from None
    assert (status, process.stderr.read().decode()) == (STOPPED, stopped)
    process.stderr.close()
    os.close(input_write)
    held = b""
    while piece := os.read(read_end, 1 << 16):
        held += piece
    os.close(read_end)
    assert held.strip(b"x") == b"", held[-400:]
    assert tree(game) == before, "none of these dry runs wrote anything"

    # The cut itself goes on where nobody takes its lines: its result is the video.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(games.tool), "video", str(game), "--player", "home:4"], stdout=full,
                                env=games.environment(None), stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
                                timeout=60)
    assert (result.returncode, result.stderr) == (DONE, b"") and (game / "shifts" / video_name(4)).is_file(), result

    # A synopsis that was asked for is what the command is for: it fails where it cannot be written, on a full
    # disk and where whoever asked is gone. The tool takes no signal for a reader that is gone here either.
    for words, what in ((("--help",), "hstream-shifts"), (("-h",), "hstream-shifts"),
                        (("video", "--help"), "hstream-shifts video"),
                        (("list", str(game), "-h"), "hstream-shifts list"), (("cut", "--help"), "hstream-shifts cut")):
        with open("/dev/full", "wb") as full:
            result = subprocess.run([str(games.tool), *words], stdout=full, env=games.environment(None),
                                    stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, timeout=60)
        said = f"{what}: cannot write the usage to the standard output: {os.strerror(errno.ENOSPC)}\n"
        assert (result.returncode, result.stderr.decode()) == (FAILED, said), (words, result)
        read_end, write_end = os.pipe()
        os.close(read_end)
        result = subprocess.run([str(games.tool), *words], stdout=write_end, env=games.environment(None),
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, timeout=60)
        os.close(write_end)
        said = f"{what}: cannot write the usage to the standard output: {os.strerror(errno.EPIPE)}\n"
        assert (result.returncode, result.stderr.decode()) == (FAILED, said), (words, result)
    # The usage that answers a call without words, and an unknown command, goes to the standard error. Where
    # nobody reads that, the tool takes no signal for it either: it ends with the status of such a command line.
    for words in ((), ("no-such-command",)):
        read_end, write_end = os.pipe()
        os.close(read_end)
        result = subprocess.run([str(games.tool), *words], stdout=subprocess.DEVNULL, stderr=write_end,
                                env=games.environment(None), stdin=subprocess.DEVNULL, timeout=60)
        os.close(write_end)
        assert result.returncode == USAGE, (words, result)


def video_stops(games, maker):
    """What makes `video` wait and what stops it: another shift command, an owner, a signal, a line on its input."""
    game = video_game(games, maker)
    base = ("video", game, "--player", "home:17")
    state = game / "_hockeymon"
    waiting_line = "hstream-shifts video: waiting for another shift command that changes this game\n"
    stopped_line = "hstream-shifts video: stopped; the video in work was not written\n"
    held = (INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n")

    # Another shift command holds the lock: with --no-wait the video is not cut; without it the command waits,
    # says so once a second, and cuts when the lock is free.
    lock = os.open(state / "shifts" / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    result = games.run(*base, "--no-wait")
    assert result.returncode == TRY_LATER and result.stdout == held, result
    assert result.stderr == ("hstream-shifts video: another shift command holds this game's shift lock, "
                             f"{state / 'shifts' / '.lock'}\n"), result.stderr
    assert not (game / "shifts").exists()
    # A signal ends the wait, and so does a line `q` under --follow-stdin: nothing is written.
    for number in (signal.SIGINT, signal.SIGTERM):
        waiting = games.start(*base)
        wait_until(lambda: handles(waiting.pid, number), "the tool to set its handlers")
        time.sleep(0.3)
        waiting.send_signal(number)
        out, errors = waiting.communicate(timeout=60)
        assert waiting.returncode == STOPPED and out == held, (number, waiting.returncode, out, errors)
        assert errors.replace(waiting_line, "") == stopped_line, errors
    waiting = subprocess.Popen([str(games.tool), *map(str, base), "--follow-stdin"], env=games.environment(None),
                               text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    time.sleep(0.3)
    out, errors = waiting.communicate("q\n", timeout=60)
    assert waiting.returncode == STOPPED and errors.replace(waiting_line, "") == stopped_line, (waiting.returncode, errors)
    assert not (game / "shifts").exists()
    waiting = games.start(*base)
    time.sleep(1.5)
    assert waiting.poll() is None, "a video waits for the shift lock"
    fcntl.flock(lock, fcntl.LOCK_UN)
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and (game / "shifts" / video_name(17)).is_file(), (waiting.returncode, errors)
    assert errors.splitlines(keepends=True) and set(errors.splitlines(keepends=True)) == {waiting_line}, errors
    # A dry run, which waits for nothing, is stopped where it prints: here the command cannot say its first line
    # before the stop is on its way, so it says none, and what it says it was stopped before is its plan.
    read_end, write_end = full_pipe()
    stopping = subprocess.Popen([str(games.tool), "video", str(game), "--player", "home:4", "--dry-run"],
                                env=games.environment(None), text=True, stdin=subprocess.DEVNULL, stdout=write_end,
                                stderr=subprocess.PIPE)
    os.close(write_end)
    wait_until(lambda: handles(stopping.pid, signal.SIGINT), "the tool to set its handlers")
    stopping.send_signal(signal.SIGINT)
    said = b""
    while piece := os.read(read_end, 1 << 16):
        said += piece
    os.close(read_end)
    errors = stopping.stderr.read()
    assert stopping.wait(timeout=60) == STOPPED, (stopping.returncode, errors)
    assert errors == "hstream-shifts video: stopped before the plan was printed to its end\n", errors
    assert said.strip(b"x") == b"", said[-400:]
    # The archive changes between the command's reading of it and a player's plan: the plan is refused, and
    # that ends the command with the refusal's own status, not as a player who is missing. Held the same way:
    # once the command has said what it found of the game's corrections it has read the archive, and it cannot
    # say its next line yet.
    grown = video_game(games, maker)
    (grown / "_hockeymon" / "shifts" / "corrections.json").write_text(off(310000, 314000, "span"))
    trust = ("hstream-shifts video: the game's corrections and the list imported-first state nothing of their clocks "
             "that can be compared: that they are on one clock is taken on trust\n")
    read_end, write_end = full_pipe()
    planning = subprocess.Popen([str(games.tool), "video", str(grown), "--player", "home:99", "--player", "home:4",
                                 "--dry-run"], env=games.environment(None), text=True, stdin=subprocess.DEVNULL,
                                stdout=write_end, stderr=subprocess.PIPE)
    os.close(write_end)
    assert planning.stderr.readline() == trust
    with open(grown / ARCHIVE, "ab") as archive:
        archive.write(b"\0")
    said = b""
    while piece := os.read(read_end, 1 << 16):
        said += piece
    os.close(read_end)
    errors = planning.stderr.read()
    assert planning.wait(timeout=60) == TRY_LATER, (planning.returncode, errors)
    assert errors == ("hstream-shifts video: the list imported-first holds no player home:99\n"
                      f"hstream-shifts video: {grown / ARCHIVE} changed since its index was read\n"), errors
    assert said.lstrip(b"x").decode() == INTRODUCED, said[-400:]

    # An operation owns the game: no video is cut into it, and the owner's record is said.
    (state / "game-operation.yaml").write_text(
        "schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
        "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
        "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n")
    left = tree(game)
    result = games.run("video", game, "--player", "home:4")
    assert result.returncode == TRY_LATER and result.stdout == INTRODUCED + "home:4: 1 of 1 shift\n", result
    assert result.stderr == ("hstream-shifts video: an operation owns this game: pipeline made-up-run on host-a, "
                             "process 4242, since 2026-12-29T00:00:00Z. Try again when it has ended; if it has died, "
                             "the desktop's Review ownership releases the game\n"), result.stderr
    assert tree(game) == left
    # A reader is not stopped by an owner: a dry run and a video that is current write nothing.
    assert games.run("video", game, "--player", "home:4", "--dry-run").returncode == DONE
    assert games.run(*base).returncode == DONE
    # A team stops at the first player it cannot write: the one before is current, the one after is not tried.
    result = games.run("video", game, "--team", "home", "--include-uncertain")
    assert result.returncode == TRY_LATER and "home:4: 1 of 1 shift\n" in result.stdout, result
    assert "home:17" not in result.stdout and tree(game) == left
    (state / "game-operation.yaml").unlink()

    # The game's admission is busy, as during a save of its settings: asked again for the baseline's poll
    # interval, then given up.
    admission = os.open(state / ".game-operation.lock", os.O_RDWR)
    fcntl.flock(admission, fcntl.LOCK_EX)
    quick = games.config(shift_baseline().replace("poll_interval_ms: 1000", "poll_interval_ms: 300"))
    result = games.run("video", game, "--player", "home:4", config=quick)
    assert result.returncode == TRY_LATER, result
    assert result.stderr == ("hstream-shifts video: the game's admission stayed busy for 300 ms: something is "
                             "changing the game's settings. Try again\n"), result.stderr
    os.close(admission)
    assert games.run("video", game, "--player", "home:4").returncode == DONE

    # The list changes while the command waits for the lock: under the lock it finds that its plan is of
    # another list, reads the documents again and cuts what they say now.
    game = video_game(games, maker)
    state = game / "_hockeymon"
    other = video_game(games, maker, table="side,number,start,end\nhome,17,30,40\n")
    changed = (other / "_hockeymon" / "shifts" / "imported-first.json").read_bytes()
    lock = os.open(state / "shifts" / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    waiting = games.start("video", game, "--player", "home:17", "--include-uncertain")
    time.sleep(1.5)
    assert waiting.poll() is None, "the command waits for the shift lock"
    (state / "shifts" / "imported-first.json").write_bytes(changed)
    fcntl.flock(lock, fcntl.LOCK_UN)
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    again = game / "shifts" / video_name(17)
    assert waiting.returncode == DONE, (waiting.returncode, out, errors)
    assert errors.replace(waiting_line, "") == (
        "hstream-shifts video: the game's shift documents changed: reading them again\n"), errors
    assert said_and_progress(out)[0] == (
        INTRODUCED + "home:17: 3 of 3 shifts\n" + INTRODUCED + "home:17: 1 of 1 shift\n"
        f"home:17: wrote {again}: 00:00:18.000 of video in 1 range, {again.stat().st_size} bytes{EARLY}\n"), out
    sidecar = json.loads((again.parent / (again.name + ".hstream-shift-video.json")).read_text())
    assert sidecar["list"]["sha256"] == hashlib.sha256(changed).hexdigest(), sidecar["list"]
    assert sidecar["ranges"] == [{"start_ms": 327000, "end_ms": 345000, "at_ms": 0}], sidecar["ranges"]

    # The list changes again and again, each time between the command's plan and its look under the lock. Three
    # times the command reads it again and then cuts what it says; the fourth time it gives up, to be run again.
    changed_line = "hstream-shifts video: the game's shift documents changed: reading them again\n"
    versions = []
    for end in range(41, 45):
        other = video_game(games, maker, table=f"side,number,start,end\nhome,17,30,40\naway,9,5,{end}\n")
        versions.append((other / "_hockeymon" / "shifts" / "imported-first.json").read_bytes())

    def changing(contents):
        """A video of home:17 in a new game whose list becomes each of `contents` in turn while the command waits.

        The command says that it reads the documents again right after it has let go of the lock, and reads
        them once it has said so. Its lines to stderr go through a pipe that is full whenever the test does
        not hold the lock, so it cannot say that line, and cannot read on, before the test has the lock again
        and listens. None where a line came through all the same before the test listened (a second without
        the processor): the command then cut the list it had planned with, which is right and is not what
        the case asks.
        """
        game = video_game(games, maker)
        list_file = game / "_hockeymon" / "shifts" / "imported-first.json"
        said = games.file("said.txt", "")
        lock = os.open(list_file.parent / ".lock", os.O_RDWR)
        fcntl.flock(lock, fcntl.LOCK_EX)
        read_end, write_end = os.pipe()
        os.set_blocking(read_end, False)
        # The test fills the pipe through an opening of its own: the command's end has to stay one that waits.
        filler = os.open(f"/proc/self/fd/{write_end}", os.O_WRONLY | os.O_NONBLOCK)
        heard = b""

        def fill():
            for piece in (b"\0" * 65536, b"\0" * 4096, b"\0"):
                try:
                    while True:
                        os.write(filler, piece)
                except BlockingIOError:
                    pass

        def listen(seconds, before=None):
            """What the command has said, without what fills the pipe and without the lines it says while it
            waits: read until it says more than `before`, for so many seconds at most."""
            nonlocal heard
            deadline = time.monotonic() + seconds
            while True:
                try:
                    piece = os.read(read_end, 1 << 16)
                except BlockingIOError:
                    piece = None
                if piece:
                    heard += piece
                    continue
                text = heard.replace(b"\0", b"").decode().replace(waiting_line, "")
                left = deadline - time.monotonic()
                if piece == b"" or (text != before and text.endswith("\n")) or left <= 0:
                    return text
                select.select([read_end], [], [], left)

        lost = False
        with open(said, "w") as out:
            command = subprocess.Popen([str(games.tool), "video", str(game), "--player", "home:17",
                                        "--include-uncertain"], env=games.environment(None), text=True,
                                       stdin=subprocess.DEVNULL, stdout=out, stderr=write_end)
            for number, content in enumerate(contents, 1):
                # The command has planned with the list as it stands, and waits for the lock or is about to.
                wait_until(lambda: said.read_text().count("home:17: ") >= number or command.poll() is not None,
                           "the command to plan")
                before = listen(0)
                list_file.write_bytes(content)
                answer = ""
                while not answer and command.poll() is None:
                    # The lock is let go for a moment, with the pipe full. If the command took it meanwhile, it
                    # has found its plan stale, let go and waits to say so: with the lock back, the test listens.
                    fill()
                    fcntl.flock(lock, fcntl.LOCK_UN)
                    time.sleep(0.1)
                    fcntl.flock(lock, fcntl.LOCK_EX)
                    answer = listen(0.3, before)[len(before):]
                lost = not answer
                if answer != changed_line:
                    break
            os.close(lock)
            os.close(write_end)
            os.close(filler)
            os.set_blocking(read_end, True)
            while piece := os.read(read_end, 1 << 16):
                heard += piece
            os.close(read_end)
            status = command.wait(timeout=60)
        errors = heard.replace(b"\0", b"").decode().replace(waiting_line, "")
        return None if lost else (status, said.read_text(), errors, game)

    def settled(contents):
        for _ in range(8):
            ended = changing(contents)
            if ended:
                return ended
        raise AssertionError("eight times in a row the command read the list before the test changed it")

    status, out, errors, game = settled(versions[:3])
    again = game / "shifts" / video_name(17)
    assert status == DONE and errors == changed_line * 3, (status, errors)
    assert said_and_progress(out)[0] == (
        INTRODUCED + "home:17: 3 of 3 shifts\n" + (INTRODUCED + "home:17: 1 of 1 shift\n") * 3 +
        f"home:17: wrote {again}: 00:00:18.000 of video in 1 range, {again.stat().st_size} bytes{EARLY}\n"), out
    sidecar = json.loads((again.parent / (again.name + ".hstream-shift-video.json")).read_text())
    assert sidecar["list"]["sha256"] == hashlib.sha256(versions[2]).hexdigest(), sidecar["list"]
    status, out, errors, game = settled(versions)
    assert status == TRY_LATER and not (game / "shifts").exists(), (status, out, errors)
    assert errors == changed_line * 3 + ("hstream-shifts video: the game's shift documents changed 4 times while the "
                                         "video of home:17 was planned: try again\n"), errors
    assert out == INTRODUCED + "home:17: 3 of 3 shifts\n" + (INTRODUCED + "home:17: 1 of 1 shift\n") * 3, out
    # What the list has become is no list: the command says so and ends there.
    status, out, errors, game = settled([b"no list"])
    list_file = game / "_hockeymon" / "shifts" / "imported-first.json"
    assert status == FAILED and not (game / "shifts").exists(), (status, out, errors)
    assert errors.startswith(changed_line + f"hstream-shifts video: {list_file}: is not JSON: "), errors
    assert out == INTRODUCED + "home:17: 3 of 3 shifts\n", out


    # Another export wrote this very video while the command waited for the lock: under the lock it finds the
    # video current and writes nothing.
    game = video_game(games, maker)
    twin = video_game(games, maker)
    assert games.run("video", twin, "--player", "home:17").returncode == DONE
    made = twin / "shifts" / video_name(17)
    lock = os.open(game / "_hockeymon" / "shifts" / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    waiting = games.start("video", game, "--player", "home:17")
    time.sleep(1.5)
    assert waiting.poll() is None, "the command waits for the shift lock"
    (game / "shifts").mkdir()
    for suffix in ("", ".hstream-shift-video.json"):
        (game / "shifts" / (made.name + suffix)).write_bytes((twin / "shifts" / (made.name + suffix)).read_bytes())
    fcntl.flock(lock, fcntl.LOCK_UN)
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and errors.replace(waiting_line, "") == "", (waiting.returncode, errors)
    assert out == (INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
                   f"home:17: current: {game / 'shifts' / made.name}\n"), out
    assert sorted(os.listdir(game / "shifts")) == [made.name, made.name + ".hstream-shift-video.json"]

    # The videos are written and the game's inventory cannot be refreshed after them: said, and the status is a
    # failure, with the videos where they are.
    game = video_game(games, maker)
    (game / "_hockeymon" / ".manifest.lock").unlink()
    (game / "_hockeymon" / ".manifest.lock").mkdir()
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == FAILED and (game / "shifts" / video_name(17)).is_file(), result
    assert result.stderr.startswith("hstream-shifts video: the videos are written, but the game's inventory could not "
                                    "be refreshed: "), result.stderr
    assert f"home:17: wrote {game / 'shifts' / video_name(17)}: " in result.stdout, result.stdout
    # A status the command already had stays: a player who was missing is still what it ends with.
    result = games.run("video", game, "--player", "home:99", "--player", "home:4")
    assert result.returncode == MISSING and (game / "shifts" / video_name(4)).is_file(), result
    assert result.stderr.startswith(
        "hstream-shifts video: the list imported-first holds no player home:99\n"
        "hstream-shifts video: the videos are written, but the game's inventory could not be refreshed: "), result.stderr


def slow_video(games, game, fsync_error=None, **settings):
    """The environment of a `video` whose staged file is slow, as on a network share: `slow`, for what is staged
    below the game's work/, in a directory of a random name.

    directory_error=E fails the flush of the game's `shifts` directory itself with errno E: the step that comes
    after a video and its sidecar have their names. fsync_error="E:K" fails the K-th synchronization of a staged
    file with errno E: the video's is the first, its sidecar's the second.
    """
    environment = slow(types.SimpleNamespace(directory=game / "shifts"), **settings)
    environment["HM_CONFIG_ROOT"] = games.environment(None)["HM_CONFIG_ROOT"]
    environment["HSTREAM_SLOW_FILES_BELOW"] = os.path.realpath(game / "_hockeymon" / "shifts" / "work")
    if fsync_error:
        environment["HSTREAM_FSYNC_ERROR"] = fsync_error
    return environment


def video_left(game):
    """What a game's `shifts` directory holds, None where it is not there, and what stands under its work/."""
    videos = game / "shifts"
    return (sorted(os.listdir(videos)) if videos.is_dir() else None), tree(game / "_hockeymon" / "shifts" / "work")


def video_waits(games, maker):
    """What `video` says while a call on its staged file waits, as on a network share, how it is stopped then,
    how it hands that file to the file system while it writes, and what it makes of a write the file system did
    not take: what `waits` and `writeback` hold for `cut`, for a player's video.
    """
    stopped_line = "hstream-shifts video: stopped; the video in work was not written\n"
    held = INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
    name = video_name(17)
    published = [name, name + ".hstream-shift-video.json"]

    def run(game, *arguments, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(games.tool), "video", str(game), "--player", "home:17", *arguments], text=True,
                              capture_output=True, timeout=120, **options)

    def start(game, *arguments, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.Popen([str(games.tool), "video", str(game), "--player", "home:17", *arguments], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, **options)

    plain = video_game(games, maker)
    result = run(plain, env=games.environment(None))
    assert result.returncode == DONE and result.stderr == "", result
    whole = (plain / "shifts" / name).read_bytes()
    size = len(whole)
    copied = f"HSTREAM_SHIFTS stage=video player=home:17 done={size} total={size}\n"

    def publishing(seconds=0):
        return f"HSTREAM_SHIFTS stage=publish player=home:17 done={size} total={size} seconds={seconds}\n"

    said = steady_video(result.stdout)
    assert said.startswith(held + copied + publishing() + f"home:17: wrote {plain / 'shifts' / name}: "), said

    def steady_of(game, text):
        return steady_video(text).replace(str(game), str(plain))

    def counted(text, stage, most):
        """The seconds a stage's lines count, held to a count from one upward: `repeated` of `waits`."""
        seconds = [second for second in seconds_said(text.splitlines(), stage) if second > 0]
        assert seconds == list(range(1, len(seconds) + 1)) and len(seconds) >= most - 1, (stage, seconds, text)

    def slow_publish(game):
        # The synchronization of the video and of its sidecar wait 1.2 s each: the command says at once that
        # the publication has begun, and again after each second of it. The video is the one a publication
        # that does not wait leaves.
        began = time.monotonic()
        result = run(game, env=slow_video(games, game, fsync=1200))
        assert result.returncode == DONE and result.stderr == "", result
        assert time.monotonic() - began >= 2.4, "the video and its sidecar did not both wait: is the shim loaded?"
        counted(result.stdout, "publish", 2)
        assert steady_of(game, result.stdout) == said, (result.stdout, said)
        assert (game / "shifts" / name).read_bytes() == whole and video_left(game) == (published, []), video_left(game)

    def stopped_in_publish(game, number):
        # A stop that arrives while the synchronization waits is taken when the wait ends: no video, and
        # nothing left under work/. The lines go on meanwhile. The stop is sent a second into the wait.
        process = start(game, env=slow_video(games, game, fsync=2500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publishing():
                # While it waits the whole video is staged, in a directory of the export's own, and has no name.
                staged = tree(game / "_hockeymon" / "shifts" / "work")
                assert len(staged) == 2 and staged[1] == staged[0] + "/video.mp4", staged
                assert (game / "_hockeymon" / "shifts" / "work" / staged[1]).stat().st_size == size, staged
                assert os.listdir(game / "shifts") == [], os.listdir(game / "shifts")
            if line == publishing(1):
                process.send_signal(number)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == stopped_line, (number, process.returncode, errors)
        counted("".join(heard), "publish", 2)
        assert steady_video("".join(heard)) == held + copied + publishing(), heard
        assert video_left(game) == ([], []), video_left(game)

    def stopped_then_slow_to_discard(game):
        # What was staged is then closed and removed, and closing waits where the file system has not yet
        # been sent what was written: said after each second, counted from that step's own beginning.
        process = start(game, env=slow_video(games, game, fsync=2100, close=1500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publishing(1):
                process.send_signal(signal.SIGTERM)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == stopped_line, (process.returncode, errors)
        text = "".join(heard)
        counted(text, "publish", 2)
        counted(text, "discard", 2)
        assert f"HSTREAM_SHIFTS stage=discard player=home:17 done={size} total={size} seconds=1\n" in text, text
        assert steady_video(text) == held + copied + publishing(), text
        assert video_left(game) == ([], []), video_left(game)

    def quit_in_publish(game):
        # So is a line `q`: the export asks once more when its synchronization is done.
        process = start(game, "--follow-stdin", stdin=subprocess.PIPE, env=slow_video(games, game, fsync=1500))
        heard = []
        for line in process.stdout:
            heard.append(line)
            if line == publishing(1):
                process.stdin.write("q\n")
                process.stdin.flush()
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == stopped_line, (process.returncode, errors)
        process.stdin.close()
        assert steady_video("".join(heard)) == held + copied + publishing(), heard
        assert video_left(game) == ([], []), video_left(game)

    small = [video_game(games, maker) for _ in range(5)]
    together(lambda: slow_publish(small[0]),
             lambda: stopped_in_publish(small[1], signal.SIGINT),
             lambda: stopped_in_publish(small[2], signal.SIGTERM),
             lambda: stopped_then_slow_to_discard(small[3]),
             lambda: quit_in_publish(small[4]))

    # A team: between the line that says how many of a player's shifts his video holds and the line that names
    # the file stand that video's lines and no other's, each with his name: the copy's, then the publication's.
    game = video_game(games, maker)
    result = subprocess.run([str(games.tool), "video", str(game), "--team", "home"], text=True, capture_output=True,
                            timeout=120, stdin=subprocess.DEVNULL, env=slow_video(games, game, fsync=600))
    assert result.returncode == DONE and result.stderr == "", result
    lines = result.stdout.splitlines(keepends=True)
    for player, holds in (("home:4", "home:4: 1 of 1 shift\n"), ("home:17", held.splitlines(keepends=True)[1])):
        first = lines.index(holds)
        last = next(index for index, line in enumerate(lines) if line.startswith(f"{player}: wrote "))
        between = lines[first + 1:last]
        stages = [line.split()[1] for line in between]
        assert all(AFTER_COPY.fullmatch(line) or PROGRESS.fullmatch(line) for line in between), between
        assert all(f" player={player} " in line for line in between), between
        assert stages[:1] == ["stage=video"] and stages[-1:] == ["stage=publish"], stages
        assert stages == sorted(stages, reverse=True), stages
        assert seconds_said(between, "publish") == list(range(stages.count("stage=publish"))), between

    # A video of three strides and a rest: an archive of 125,000 pictures is 56 MB, and one shift holds nearly
    # all of it. The archive is one file in every game here.
    archive = games.root / "long-archive.mp4"
    subprocess.run([str(maker), "h264", str(archive), "125000", "index-first"], check=True, timeout=120)

    def long_game(shift="10,4150"):
        game = games.new()
        os.link(archive, game / ARCHIVE)
        (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
        table = games.file("shifts.csv", f"side,number,start,end\nhome,17,{shift}\n")
        result = games.run("import", game, "--name", "first", table, "--format", "table", "--clock", "archive",
                           "--archive", ARCHIVE)
        assert result.returncode == DONE, result
        return game

    def cut_with(game, **settings):
        record = games.file("calls.txt", "")
        record.unlink()
        began = time.monotonic()
        result = run(game, env=slow_video(games, game, log=record, **settings))
        calls = [tuple(map(int, line.split())) for line in record.read_text().splitlines()] if record.exists() else []
        return result, calls, time.monotonic() - began

    def copied_of(text):
        """The counts of a video's copy lines, in the order they were said."""
        return [done for _, done, _ in said_and_progress(text)[1]]

    # The stretch just written is started on its way, then the one before it is waited for, as `cut` hands
    # its output over: `writeback` has the pattern. The rest, less than a stride, is the synchronization's.
    game = long_game()
    result, calls, _ = cut_with(game)
    assert result.returncode == DONE and result.stderr == "", result
    long_whole = (game / "shifts" / name).read_bytes()
    long_size = len(long_whole)
    assert long_size > 3 * STRIDE and video_left(game) == (published, []), (long_size, video_left(game))
    starts = [call for call in calls if call[2] == START]
    assert len(starts) == 3 and all(STRIDE <= count < STRIDE + PIECE for _, count, _ in starts), calls
    at, expected = 0, []
    for number, (offset, count, _) in enumerate(starts):
        assert offset == at, calls
        expected.append((offset, count, START))
        if number > 0:
            expected.append(starts[number - 1][:2] + (START_AND_WAIT,))
        at += count
    assert calls == expected and long_size - at < STRIDE, (calls, long_size)
    # Where each stride ends: the count the copy has when its hand-over begins.
    strides = [offset + count for offset, count, _ in starts]

    def slow_copy(game):
        # While the copy waits for the file system the command says how far it is, after each second: here
        # each of the five calls that hand a stride over waits 700 ms, the second and the third stride's two
        # for 1.4 s together. The hand-over comes before the count is told, so what is said while one waits
        # is the count before the write that completed the stride, less than one piece short of where the
        # stride ends: each of those two waits is heard with such a count. Never the last byte, which the
        # working thread says. (A line that falls between two hand-overs, on a host whose disk makes a write
        # wait, says whatever count the copy has then, the count a stride ended at among them.) The video
        # is the one a copy that does not wait leaves.
        result, calls, took = cut_with(game, stride=700, fsync=800)
        assert result.returncode == DONE and result.stderr == "" and took >= 3.5, (took, result)
        assert calls == expected and (game / "shifts" / name).read_bytes() == long_whole, calls
        done = copied_of(result.stdout)
        assert done[-1] == long_size and done == sorted(done) and 2 <= len(done) - 1 <= int(took), (took, done)
        waiting = [count for count in done[:-1] if any(end - PIECE < count < end for end in strides)]
        assert len(waiting) >= 2, (done, strides)
        # The publication that follows is said once when it begins, and then after each second of its own.
        waited = seconds_said(result.stdout.splitlines(), "publish")
        assert waited[:1] == [0] and waited == list(range(len(waited))), (waited, result.stdout)

    def slow_last_stride(game):
        # The copy's last write can be the one that completes a stride, and its hand-over waits as any other
        # does: here two and a half seconds. The command says how far the copy is after each second of that
        # wait too, and the last byte when the wait is over. The shift is cut to a video of one stride and
        # 575 bytes, and the last write brings more than those: the one call hands over the whole file.
        result, calls, took = cut_with(game, stride=2500)
        assert result.returncode == DONE and result.stderr == "" and took >= 2.5, (took, result)
        whole = (game / "shifts" / name).stat().st_size
        assert 0 <= whole - STRIDE < PIECE and calls == [(0, whole, START)], (whole, calls)
        done = copied_of(result.stdout)
        assert done[-1] == whole and 1 <= len(done) - 1 <= int(took), (took, done)
        assert all(count < STRIDE for count in done[:-1]) and STRIDE - PIECE < done[-2], done

    def failed_stride(game, number, which, text):
        # Any answer but "not here" is a write that failed: the video fails with it, and nothing is left.
        # The copy ends there: it is not written to its last byte first, and nothing is published.
        result, calls, _ = cut_with(game, error=f"{number}:{which}")
        assert result.returncode == FAILED, (number, which, result)
        assert result.stderr == f"hstream-shifts video: cannot write the staged video: {text}\n", result.stderr
        assert calls == expected[:which] and video_left(game) == ([], []), (calls, video_left(game))
        assert f"done={long_size} " not in result.stdout and "stage=publish" not in result.stdout, result.stdout

    def unpaced(game):
        # A file system without the call is written as before the call was there: the same video, and the
        # call is not tried again.
        result, calls, _ = cut_with(game, error=f"{errno.ENOSYS}:1")
        assert result.returncode == DONE and result.stderr == "", result
        assert calls == expected[:1] and (game / "shifts" / name).read_bytes() == long_whole, calls

    def stopped_in_copy(game):
        # A stop that arrives while a hand-over waits is taken when the wait ends, between two pieces of the
        # copy: the copy is not written to its end, nothing is published, and what was staged is closed and
        # removed, which is said where it takes a second.
        process = start(game, env=slow_video(games, game, stride=1500, close=1500))
        heard, sent = [], False
        for line in process.stdout:
            heard.append(line)
            if not sent and PROGRESS.fullmatch(line):
                process.send_signal(signal.SIGTERM)
                sent = True
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED and errors == stopped_line, (process.returncode, errors)
        text = "".join(heard)
        assert sent and f"done={long_size} " not in text and "stage=publish" not in text, text
        counted(text, "discard", 2)
        assert video_left(game) == ([], []), video_left(game)

    long = [long_game() for _ in range(6)] + [long_game("10,1248.25")]
    together(lambda: slow_copy(long[0]),
             lambda: failed_stride(long[1], errno.EIO, 1, "Input/output error"),
             lambda: failed_stride(long[2], errno.ENOSPC, 2, "No space left on device"),
             lambda: failed_stride(long[3], errno.EIO, 3, "Input/output error"),
             lambda: unpaced(long[4]),
             lambda: stopped_in_copy(long[5]),
             lambda: slow_last_stride(long[6]))


def video_after_the_name(games, maker):
    """What `video` does where a step fails after a video and its sidecar have their names, and that it writes
    what it says into no file of the game, whichever of its standard descriptors it is started without.
    """
    name = video_name(17)
    published = [name, name + ".hstream-shift-video.json"]
    held = INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"

    def run(game, **options):
        return subprocess.run([str(games.tool), "video", str(game), "--player", "home:17"], text=True,
                              capture_output=True, timeout=120, stdin=subprocess.DEVNULL, **options)

    def spoken(game):
        """The files of a game that hold a line the tool says."""
        lines = (b"HSTREAM_SHIFTS", b"hstream-shifts video", b"home:17: ", b"list imported-first, archive")
        return [str(path.relative_to(game)) for path in sorted(game.rglob("*"))
                if path.is_file() and any(line in path.read_bytes() for line in lines)]

    plain = video_game(games, maker)
    whole_run = run(plain, env=games.environment(None))
    assert whole_run.returncode == DONE and whole_run.stderr == "" and spoken(plain) == [], (whole_run, spoken(plain))
    whole = (plain / "shifts" / name).read_bytes()
    said = steady_video(whole_run.stdout)

    # The video and its sidecar get their names by one call each, and the flush of their directory comes after.
    # Where that flush fails both are there, whole, and they stay: the command says so and fails. What stays is
    # what a publication that does not fail leaves, and nothing under work/.
    game = video_game(games, maker)
    video = game / "shifts" / name
    result = run(game, env=slow_video(games, game, directory_error=errno.EIO))
    assert result.returncode == FAILED, result
    assert result.stderr == (
        f"hstream-shifts video: the video is published as {video}, and its sidecar beside it, but a step after "
        f"that failed: cannot synchronize {game / 'shifts'}: Input/output error. The two files are left as they "
        "are\n"), result.stderr
    # Every line of a video that is written but its last, which says that it was.
    assert steady_video(result.stdout).replace(str(game), str(plain)) == "".join(said.splitlines(True)[:-1]), result
    assert video_left(game) == (published, []) and video.read_bytes() == whole, video_left(game)
    sidecar = json.loads((game / "shifts" / published[1]).read_text())
    assert sidecar["side"] == "home" and sidecar["number"] == "17" and len(sidecar["clips"]) == 2, sidecar
    # The same command again finds the video there with its sidecar: it is current, and nothing is cut.
    result = run(game, env=games.environment(None))
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout == held + f"home:17: current: {video}\n" and video_left(game) == (published, []), result

    # A synchronization that fails. The staged video's, before the video has its name: the command says what
    # failed and leaves nothing, in the game's videos or under its work/. The publication had begun, and what
    # was staged is given up. The staged sidecar's, after the video has its name: the video stays without a
    # sidecar, and the command says that it is published and its sidecar is not. Such a video is no plan's:
    # the same command again cuts the next version, with its sidecar.
    size = len(whole)
    lines = (held + f"HSTREAM_SHIFTS stage=video player=home:17 done={size} total={size}\n"
             f"HSTREAM_SHIFTS stage=publish player=home:17 done={size} total={size} seconds=0\n")
    game = video_game(games, maker)
    result = run(game, env=slow_video(games, game, fsync_error=f"{errno.EIO}:1"))
    assert result.returncode == FAILED and steady_video(result.stdout) == lines, result
    assert result.stderr == "hstream-shifts video: cannot synchronize the staged video: Input/output error\n", result
    assert video_left(game) == ([], []), video_left(game)
    game = video_game(games, maker)
    video = game / "shifts" / name
    result = run(game, env=slow_video(games, game, fsync_error=f"{errno.EIO}:2"))
    assert result.returncode == FAILED and steady_video(result.stdout) == lines, result
    assert result.stderr == (f"hstream-shifts video: the video is published as {video}, but its sidecar is not: cannot "
                             "synchronize the staged sidecar: Input/output error\n"), result.stderr
    assert video_left(game) == ([name], []) and video.read_bytes() == whole, video_left(game)
    second = video_name(17, version=2)
    result = run(game, env=games.environment(None))
    assert result.returncode == DONE and result.stderr == "", result
    assert f"home:17: wrote {game / 'shifts' / second}: " in result.stdout, result.stdout
    assert video_left(game) == ([name, second, second + ".hstream-shift-video.json"], []), video_left(game)
    assert (game / "shifts" / second).read_bytes() == whole, "the next version is the same cut"

    # Started without some of its standard descriptors, the command writes the same video and no line of its
    # own into a file of the game: the tool opens /dev/null in the place of each before a command opens a file.
    # What it says on a descriptor it has is what it says otherwise.
    for numbers in ((0,), (1,), (2,), (0, 1), (0, 2), (1, 2), (0, 1, 2)):
        game = video_game(games, maker)
        result = run(game, env=games.environment(None), preexec_fn=closing(numbers))
        assert result.returncode == DONE and result.stderr == "", (numbers, result)
        assert steady_video(result.stdout).replace(str(game), str(plain)) == ("" if 1 in numbers else said), result
        assert video_left(game) == (published, []) and (game / "shifts" / name).read_bytes() == whole, numbers
        assert spoken(game) == [] and tree(game) == tree(plain), (numbers, spoken(game), tree(game))
    # Which file a line would be written into depends on what a command opens in which order. Here it is the
    # game's shift lock: started with all three closed, the lock file would be the third file the command
    # opens and get the error output's number, and a command that waits for the lock says so there, once a
    # second. With /dev/null in the descriptor's place the lock file stays empty.
    game = video_game(games, maker)
    lock_file = game / "_hockeymon" / "shifts" / ".lock"
    lock = os.open(lock_file, os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    waiting = subprocess.Popen([str(games.tool), "video", str(game), "--player", "home:17"],
                               env=games.environment(None), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, preexec_fn=closing((0, 1, 2)))
    time.sleep(2.5)
    assert waiting.poll() is None, "a video waits for the shift lock"
    opened = standard_descriptors(waiting.pid)
    fcntl.flock(lock, fcntl.LOCK_UN)
    os.close(lock)
    assert waiting.wait(timeout=60) == DONE, waiting.returncode
    assert lock_file.read_bytes() == b"" and spoken(game) == [], (lock_file.read_bytes(), spoken(game))
    assert opened == ["/dev/null"] * 3, opened
    assert video_left(game) == (published, []) and (game / "shifts" / name).read_bytes() == whole, video_left(game)
    # So with the line about a flush that failed: with the error output and one other closed it is said to
    # nobody, and the video and its sidecar are the ones a run that says it leaves.
    for numbers in ((1, 2), (0, 2)):
        game = video_game(games, maker)
        result = run(game, env=slow_video(games, game, directory_error=errno.EIO), preexec_fn=closing(numbers))
        assert result.returncode == FAILED and result.stderr == "", (numbers, result)
        assert video_left(game) == (published, []) and (game / "shifts" / name).read_bytes() == whole, numbers
        assert spoken(game) == [], (numbers, spoken(game))


def video_configuration(games, maker):
    """Every value `video` uses is the baseline's: a key that is missing or malformed is refused by its name."""
    game = video_game(games, maker)
    before = tree(game)
    base = ("video", game, "--player", "home:17", "--dry-run")
    assert games.run(*base, config=games.config(shift_baseline())).returncode == DONE
    for block, keys in SHIFT_KEYS.items():
        for key, _ in keys:
            config = games.config(shift_baseline(without=(block, key)))
            result = games.run(*base, config=config)
            assert result.returncode == CONFIGURATION and result.stdout == "", (key, result)
            assert result.stderr == (f"hstream-shifts video: shifts.{block}.{key} is missing (the baseline is "
                                     f"{config}/baseline.yaml)\n"), (key, result.stderr)
    for (block, key), value, must in (
            (("video", "trim_to_play"), "yes", "must be true or false"),
            (("video", "lead_in_seconds"), "soon", "must be a number of seconds from 0 to 60"),
            (("video", "lead_in_seconds"), "1:30", "must be a number of seconds from 0 to 60"),
            (("video", "tail_seconds"), "61", "must be a number of seconds from 0 to 60"),
            (("video", "maximum_stoppage_seconds"), "0", "must be a number of seconds above 0 and at most 86400"),
            (("video", "merge_gap_seconds"), "-1", "must be a number of seconds from 0 to 3600"),
            (("video", "include_inferred"), "0", "must be true or false"),
            (("video", "minimum_confidence"), "1.5", "must be a number from 0 to 1"),
            (("video", "routes"), "[program_8k]",
             "must be a list of the kinds of archive a video is cut from, the first that is there: one or more of "
             "program_4k, program, program_mobile and stitched, each once"),
            (("correct", "drop_share"), "0", "must be a number above 0 and at most 1"),
            (("correct", "minimum_piece_seconds"), "[6]", "must be a number of seconds from 0 to 3600")):
        config = games.config(shift_baseline(changed=((block, key), value)))
        result = games.run(*base, config=config)
        assert result.returncode == CONFIGURATION and result.stdout == "", (key, value, result)
        assert result.stderr == (f"hstream-shifts video: shifts.{block}.{key} {must} (the baseline is "
                                 f"{config}/baseline.yaml)\n"), (key, value, result.stderr)
    # The one other key: how long a busy admission is asked again.
    config = games.config(shift_baseline().replace("workflow: {poll_interval_ms: 1000}\n", ""))
    result = games.run(*base, config=config)
    assert result.returncode == CONFIGURATION and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts video: workflow.poll_interval_ms of the baseline ({config}/baseline.yaml) "
                             "must be a whole number of milliseconds from 1 to 60000\n"), result.stderr
    empty = games.root / "no-baseline-for-video"
    empty.mkdir()
    result = games.run(*base, config=empty)
    assert result.returncode == CONFIGURATION and result.stderr.startswith(
        "hstream-shifts video: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    assert tree(game) == before
    # A key's value is what the video is cut with: a lead-in of one second, a tail of two.
    config = games.config(shift_baseline(changed=(("video", "lead_in_seconds"), "1")).replace(
        "tail_seconds: 5", "tail_seconds: 2"))
    result = games.run(*base, config=config)
    assert result.returncode == DONE and (
        "  shift 1: on the ice 00:05:10.000 to 00:05:25.000, shown from 00:05:09.000 for 00:00:18.000, at "
        "00:00:00.000 of the video, imported\n") in result.stdout, result.stdout
    # The shipped baseline has every key, and the usage is said before a baseline is read.
    assert games.run(*base).returncode == DONE
    assert games.run("video", game, config=empty).returncode == USAGE


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:5]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
