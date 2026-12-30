#!/usr/bin/env python3
"""Runs the built hstream-shifts on MP4s written by hand (//src/libs/media:synthetic_mp4_file).

`cut` end to end, each exit status the command can give with the line it says, what stops it (a line `q` or
`quit`, the end of its standard input under --follow-stdin, SIGINT, SIGTERM) and what it leaves behind: one
file when it ends well, nothing when it is stopped or fails before that file has its name, and the file
when its commit fails after. No encoder and no decoder is needed: whether a cut holds its
source's pictures is //src/libs/media:mp4_splice_test's to say.

What a cut does where its output is slow, as on a network share: the line it says every second while its
commit or the removal of its temporary waits, how it hands its output to the file system as it writes, and
what it makes of a write the file system did not take. slow_file_shim.so, preloaded, makes those calls wait
or fail and records them; a local file system answers them at once.
"""

import errno
import fcntl
import os
from pathlib import Path
import re
import resource
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import traceback

DONE, FAILED, USAGE, REFUSED, MISSING, STOPPED = 0, 1, 64, 65, 69, 130

SYNOPSIS = "Usage: hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture] [--follow-stdin]\n"
SUMMARY = "Copies the time ranges RANGES.txt lists out of SOURCE.mp4 into the new file OUT.mp4, without decoding.\n"
ALL = ("Usage: hstream-shifts COMMAND ... [--follow-stdin]\n"
       "  hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]\n"
       "      " + SUMMARY +
       "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
       "and at the end of its standard input.\n"
       "Exit statuses: 0 done, 1 failed, 64 a command line the tool does not take, 65 an input refused,\n"
       "69 something needed is not there, 130 stopped.\n")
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


def main(tool, maker):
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
    # After `--` a word is a file: a switch of the command, a switch of the tool, a second `--`, a help.
    for word in ("--any-key-picture", "--follow-stdin", "--", "--help", "-h"):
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


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
