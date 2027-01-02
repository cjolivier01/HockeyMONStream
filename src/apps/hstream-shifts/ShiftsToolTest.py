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
which refuses what the cut refuses before it stages a video; which shifts a video holds, which archive it is cut
from, what a person's statements take out of it, and each exit status the command can give.

What `import`, `roster` and `correct` say and leave where the flush of the shift directory fails, which comes
after a document has its name and which the shim fails; and that a `roster` or a `correct` that is refused
leaves a game without private state as it was.

`roster`, `correct` and the views of `list` on the same made-up games: a roster typed, shown and copied, the
roster that is shown being a result as the text of `list` is; one
correction of each verb through the list and through a video's sidecar, what `list` then shows, and every word
undone until `list` prints its first bytes again; the shifts and candidates to review, a review file with its
candidates, and the videos of the roster's own side; each exit status the commands can give.

`scan` on a made-up run: a telemetry database written from the shipped schema, an archive that this host's
ffmpeg encodes from pictures drawn here, in which one standing player's sweater shows three stripes, and a
graph of three nodes that stands in for the reader's model and reads those stripes as a number
(//src/libs/shifts:number_reader_stand_ins). What `scan` takes and refuses, its evidence file table by table,
a scan stopped in its middle and gone on with, and what keeps a finished scan out of the game; a run whose
names no shift list can state is refused where the scan starts. The scans that
read pictures say SKIPPED on a host whose ffmpeg encodes no H.264, and on a build that decodes none in
software, where `scan` refuses every archive by name; what a scan refuses before it reads a picture is held
on every host.

The scan is a program of its own, hstream-shifts-scan, which the tool starts from beside its own file. Every
scan here is started through the tool. Held beside that: the libraries the built tool names as needed, read
from its file, hold neither the decoder nor the number reader's runtime; the program by itself is the
command; the tool without the program refuses `scan` by the program's name; a stop sent to the tool alone
reaches the program and the tool ends with the program's status, and one that reaches the tool before it
starts the program starts none; a tool that is killed takes its scan with
it.
And what `scan` says and leaves where the flush of the shift directory fails after its evidence has its name.
"""

import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import resource
import select
import shutil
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
LIST = ("list GAME [--shifts NAME | --run N] [--player SIDE:NUMBER | --review N | --json]\n"
        "      [--format times|chapters --player SIDE:NUMBER [--archive FILE] [--game-id ID]]")
LIST_SUMMARY = ("Prints a list of the game with its corrections applied: each player's shifts, what to check, what to "
                "review.\n")
VIDEO = ("video GAME (--player SIDE:NUMBER ... | --own | --team SIDE) [--shifts NAME | --run N]\n"
         "      [--route KIND | --archive FILE] [--include-uncertain | --only-uncertain] [--no-trim] [--dry-run]\n"
         "      [--game-id ID]")
VIDEO_SUMMARY = "Cuts one video a player out of an archive of the game: the clips of his shifts, into GAME/shifts/.\n"
ROSTER = "roster GAME [--set SIDE=LIST ...] [--own SIDE] [--copy-from OTHER_GAME] [--show]"
ROSTER_SUMMARY = "Types, copies or shows the game's roster: the numbers each side wore, and which side is the owner's.\n"
CORRECT = ("correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | --drop K | --give K --to SIDE:NUMBER |\n"
           "      --on A-B | --off A-B | --same-as SIDE:NUMBER) [--clock game] [--shifts NAME | --run N]\n"
           "  hstream-shifts correct GAME (--undo | --redo) [--shifts NAME | --run N]")
CORRECT_SUMMARY = ("Says of a shift that it is the player's, is not, or is another's, or when he was on the ice; or "
                   "takes that back.\n")
SCAN = ("scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture]\n"
        "      [--restart] [--work-dir DIR] [--game-start TIME] [--game-id ID]")
SCAN_SUMMARY = ("Reads the sweater numbers of a finished run from its Program archive and its telemetry into the "
                "game's evidence file.\n")
ALL = ("Usage: hstream-shifts COMMAND ... [--no-wait] [--follow-stdin]\n"
       "  hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]\n"
       "      " + SUMMARY +
       "  hstream-shifts " + IMPORT + "\n      " + IMPORT_SUMMARY +
       "  hstream-shifts " + LIST + "\n      " + LIST_SUMMARY +
       "  hstream-shifts " + VIDEO + "\n      " + VIDEO_SUMMARY +
       "  hstream-shifts " + ROSTER + "\n      " + ROSTER_SUMMARY +
       "  hstream-shifts " + CORRECT + "\n      " + CORRECT_SUMMARY +
       "  hstream-shifts " + SCAN + "\n      " + SCAN_SUMMARY +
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


# The cases are two tests of one source, so that each ends sooner and a change to `roster`, `correct` or what
# `list` shows for review is told without the waits of the cuts: `cut-import-video` and
# `roster-correct-review`.
PARTS = ("cut-import-video", "roster-correct-review")


def main(tool, maker, baseline, schema, table, part):
    assert part in PARTS, part
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    # Under Bazel the scratch is the test's own directory.
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        root = Path(directory)
        if part == "roster-correct-review":
            games = Games(tool, root, baseline, schema)
            rosters(games)
            corrections(games)
            through_videos(games, maker)
            review_files(games, maker)
            own_team(games, maker)
            video_states(games, maker)
            correction_corners(games, maker)
            roster_corners(games)
            roster_output(games)
            list_corners(games, maker)
            list_views(games, maker)
            list_checks(games)
            return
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
        import_after_the_name(games)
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

        scans(games, maker, table)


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


def inventory(game):
    """The rows of a game's inventory for its shift directory: path, kind, role and producer."""
    listed = json.loads((game / "_hockeymon" / "manifest.json").read_text())
    return [(entry["path"], entry["kind"], entry["role"], entry["producer"]) for entry in listed["files"]
            if entry["path"].startswith("_hockeymon/shifts")]


def shifts_of(document):
    """A list's players with their shifts as (start, end) in milliseconds."""
    return [(player["side"], player["number"], [(shift["start_ms"], shift["end_ms"]) for shift in player["shifts"]])
            for player in document["players"]]


def unflushed(games, game, *arguments):
    """Runs the tool where a game's shift directory cannot be synchronized: the shim fails the flush of
    `_hockeymon/shifts` itself, which is the step of a save that comes after a document has its name. Every
    file is written as without it."""
    environment = slow(types.SimpleNamespace(directory=game / "_hockeymon" / "shifts"), directory_error=errno.EIO)
    environment["HM_CONFIG_ROOT"] = games.environment(None)["HM_CONFIG_ROOT"]
    return subprocess.run([str(games.tool), *map(str, arguments)], env=environment, text=True, capture_output=True,
                          timeout=60, stdin=subprocess.DEVNULL)


def left_unflushed(document):
    """What a command says of a document that has its name where the flush of its directory failed."""
    return (f"{document} holds the whole document and has its name, but a step after that failed: cannot "
            f"synchronize {document.parent}: Input/output error. The file is left as it is")


def usage_of(synopsis):
    """A command's usage: its synopsis with the two switches every command takes, after each of its forms."""
    switches = " [--no-wait] [--follow-stdin]"
    return ("Usage: hstream-shifts " + synopsis.replace("\n  hstream-shifts ", switches + "\n  hstream-shifts ") +
            switches + "\n")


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
                             "  17  2 shifts, on ice 00:01:57.000, video holds 1: 1 uncertain, 1 to review\n"
                             "away\n"
                             "  07  1 shift, on ice 00:01:00.000\n"), listed.stdout
    summary = games.run("list", game, "--json")
    assert summary.returncode == DONE and summary.stderr == "", summary
    assert json.loads(summary.stdout) == {
        "schema": "hstream-shifts-summary-v1", "list": "imported-first", "game_id": "game-a",
        "created_utc": document["created_utc"], "source": "imported", "bounds": "stay",
        "players": [{"side": "home", "number": "17", "shifts": 2, "on_ice_ms": 117000, "read_ms": 117000, "inferred": 0,
                     "in_video": 1, "uncertain": 1, "dropped": 0, "to_review": 1, "candidates": 0},
                    {"side": "away", "number": "07", "shifts": 1, "on_ice_ms": 60000, "read_ms": 60000, "inferred": 0,
                     "in_video": 1, "uncertain": 0, "dropped": 0, "to_review": 0, "candidates": 0}],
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
        "  17  3 shifts, clips 00:00:01.750\n"
        # Three clips a second apart: the list asks whether they are one stay.
        f"to check (times are positions in {ARCHIVE})\n"
        "  home:17: shifts 1 and 2 are 0.500 s apart\n"
        "  home:17: shifts 2 and 3 are 0.250 s apart\n"), listed.stdout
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
        "  17  2 shifts, on ice 00:02:14.000, in play 00:00:00.000, read 44%, 1 without a read, video holds 1: 1 "
        "uncertain, 1 to review, 2 candidates\n"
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
        {"side": "home", "number": "5", "shifts": 1, "on_ice_ms": 58000, "in_play_ms": 50990, "read_ms": 58000,
         "inferred": 0, "in_video": 1, "uncertain": 0, "dropped": 0, "to_review": 0, "candidates": 0},
        {"side": "home", "number": "17", "shifts": 2, "on_ice_ms": 134000, "in_play_ms": 0, "read_ms": 59000,
         "inferred": 1, "in_video": 1, "uncertain": 1, "dropped": 0, "to_review": 1, "candidates": 2},
        {"side": "home", "number": "31", "role": "goalie", "shifts": 0, "on_ice_ms": 0, "in_play_ms": 0, "read_ms": 0,
         "inferred": 0, "in_video": 0, "uncertain": 0, "dropped": 0, "to_review": 0, "candidates": 0},
        {"side": "away", "number": "8", "shifts": 0, "on_ice_ms": 0, "in_play_ms": 0, "read_ms": 0, "inferred": 0,
         "in_video": 0, "uncertain": 0, "dropped": 0, "to_review": 0, "candidates": 0}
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
    assert listed[5] == ("  17  2 shifts, on ice 00:02:14.000, in play 00:00:00.000, read 44%, 1 without a read, video "
                         "holds 1: 1 uncertain, 1 to review, 1 candidate"), listed[5]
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
        {"side": "away", "number": "u1", "shifts": 1, "clips_ms": 10000, "read_ms": 10000, "inferred": 0, "in_video": 1,
         "uncertain": 0, "dropped": 0, "to_review": 0, "candidates": 0}]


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
        "  17  2 shifts, on ice 00:01:57.000, video holds 1: 1 uncertain, 1 to review\n"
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
                            ((game, "--review"), "--review needs a value"),
                            ((game, "--sheet"), "unknown option --sheet"),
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
    words = "1 shift, on ice 00:00:00.500, read 0%, 1 without a read, video holds 0: 1 uncertain, 1 to review"
    for side in ("home", "away"):
        expected += side + "\n" + "".join(f"  {number:<4}{words}\n" for number in range(64))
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


def import_after_the_name(games):
    """What `import` says and leaves where a step fails after its list has its name: the flush of the shift
    directory, which is what makes the name last through a power cut."""
    words = ("--name", "a", games.table, "--format", "table", "--clock", "game")
    plain = games.new()
    assert games.run("import", plain, *words).returncode == DONE
    written = json.loads((plain / "_hockeymon" / "shifts" / "imported-a.json").read_text())

    # The list is there, whole, and the game's inventory lists it: the command says so, and fails. What it
    # leaves is what an import that does not fail leaves.
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "imported-a.json"
    result = unflushed(games, game, "import", game, *words)
    assert result.returncode == FAILED and result.stdout == "", result
    assert result.stderr == f"hstream-shifts import: {left_unflushed(path)}\n", result.stderr
    document = json.loads(path.read_text())
    assert {**document, "created_utc": ""} == {**written, "created_utc": ""}, document
    assert tree(game) == tree(plain) and inventory(game) == inventory(plain), (tree(game), inventory(game))
    assert ("_hockeymon/shifts/imported-a.json", "file", "saved-state", "shifts") in inventory(game), inventory(game)
    # `list` reads it, and the same import again replaces it and ends well.
    listed = games.run("list", game)
    assert listed.returncode == DONE and listed.stdout.startswith("imported-a: game game-a, imported from a table, "), (
        listed)
    result = games.run("import", game, *words)
    assert (result.returncode, result.stderr) == (DONE, ""), result

    # Where the inventory cannot be refreshed either, both are said, in one line: the list is there all the same.
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "imported-a.json"
    (game / "_hockeymon" / ".manifest.lock").mkdir(parents=True)
    result = unflushed(games, game, "import", game, *words)
    assert result.returncode == FAILED and result.stdout == "", result
    assert result.stderr.startswith(f"hstream-shifts import: {left_unflushed(path)}. And the game's inventory could "
                                    "not be refreshed: "), result.stderr
    assert result.stderr.count("\n") == 1 and shifts_of(json.loads(path.read_text())) == shifts_of(written), result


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
    # `list` reads the baseline too, for what a video holds and what is for review, but not the one key a
    # command that writes into a game reads.
    result = games.run("list", game, config=empty)
    assert result.returncode == CONFIGURATION and result.stdout == "" and result.stderr.startswith(
        "hstream-shifts list: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    assert games.run("list", game, config=games.config(shift_baseline().replace(
        "workflow: {poll_interval_ms: 1000}\n", ""))).returncode == DONE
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
# What `video`, `list` and `correct` read of the baseline's `shifts` section, as it ships, key by key, with the one
# other key the tool reads.
SHIFT_KEYS = {"video": (("trim_to_play", "true"), ("lead_in_seconds", "3"), ("tail_seconds", "5"),
                        ("maximum_stoppage_seconds", "60"), ("merge_gap_seconds", "30"), ("include_inferred", "false"),
                        ("routes", "[program_4k, program, program_mobile, stitched]"), ("minimum_confidence", "0.5")),
              "correct": (("drop_share", "0.5"), ("minimum_piece_seconds", "6")),
              "review": (("below", "0.8"), ("long_shift_seconds", "300"))}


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
        INTRODUCED + "home:17: 1 of 3 shifts: 2 not for review\n"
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
    whose = "video takes whose videos to cut: --player SIDE:NUMBER, once a player, --own or --team SIDE"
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
            ((game, "--player", "home:17", "--own"), whose),
            ((game, "--team", "home", "--own"), whose),
            ((game, "--own", "--own"), "--own is given twice"),
            ((game, "--own=home"), "--own takes no value"),
            ((game, "--player", "home:17", "--sheet"), "unknown option --sheet"),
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
    """A dry run refuses what the cut refuses before it stages a video, in the cut's words and with its status.

    A `shifts` that is no directory of the game, and an archive whose name is not UTF-8, which a video's sidecar
    cannot name. The plan of such a video is not printed, and nothing is written.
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
    a synopsis that was asked for is a result as a plan is.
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

    # A synopsis that was asked for is what the command is for: it fails where it cannot be written.
    for words, what in ((("--help",), "hstream-shifts"), (("-h",), "hstream-shifts"),
                        (("video", "--help"), "hstream-shifts video"),
                        (("list", str(game), "-h"), "hstream-shifts list"), (("cut", "--help"), "hstream-shifts cut")):
        with open("/dev/full", "wb") as full:
            result = subprocess.run([str(games.tool), *words], stdout=full, env=games.environment(None),
                                    stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, timeout=60)
        said = f"{what}: cannot write the usage to the standard output: {os.strerror(errno.ENOSPC)}\n"
        assert (result.returncode, result.stderr.decode()) == (FAILED, said), (words, result)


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
            (("correct", "minimum_piece_seconds"), "[6]", "must be a number of seconds from 0 to 3600"),
            (("review", "below"), "80%", "must be a number from 0 to 1"),
            (("review", "long_shift_seconds"), "0", "must be a number of seconds above 0 and at most 86400")):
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


OWNER = ("schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
         "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
         "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n")
OWNED = (" an operation owns this game: pipeline made-up-run on host-a, process 4242, since 2026-12-29T00:00:00Z. Try "
         "again when it has ended; if it has died, the desktop's Review ownership releases the game\n")
HOW_A_SIDE_IS_WRITTEN = ("a side is written as numbers with commas between them, 64 at most, each one or two digits or "
                         "u1 to u9 and each once, g before a goalie's and x before the number of a player who is not "
                         "dressed: 4,8,17,22,g31,u1,x9")


def rosters(games):
    """`roster`: a game's roster typed a side at a time, shown, and taken from another game."""
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "roster.json"
    result = games.run("roster", game)
    assert result.returncode == MISSING and result.stdout == "", result
    assert result.stderr == ("hstream-shifts roster: the game has no roster: `hstream-shifts roster GAME --set "
                             "SIDE=LIST` types a side of one\n"), result.stderr
    assert games.run("roster", game, "--show").returncode == MISSING
    # A look for a roster makes nothing: the game still has no state.
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)

    # The first side makes the roster, and with it the game's state.
    result = games.run("roster", game, "--set", "home=4,8,17,22,g31,u1,x9", "--own", "home")
    assert result.returncode == DONE and result.stderr == "", result
    assert result.stdout == f"saved the roster as revision 1: {path}\n", result.stdout
    assert json.loads(path.read_text()) == {
        "schema": "hstream-shift-roster-v1", "revision": 1, "own": "home",
        "teams": {"home": {"players": [{"number": "4"}, {"number": "8"}, {"number": "17"}, {"number": "22"},
                                       {"number": "31", "role": "goalie"}, {"number": "u1"},
                                       {"number": "9", "dressed": False}]}}}, path.read_text()
    assert list(json.loads(path.read_text())) == ["schema", "revision", "own", "teams"], path.read_text()
    assert stat.S_IMODE(path.stat().st_mode) == 0o600, oct(path.stat().st_mode)
    assert sorted(os.listdir(game)) == ["_hockeymon", "notes.txt"], os.listdir(game)
    assert tree(game / "_hockeymon") == [".manifest.lock", "manifest.json", "shifts", "shifts/.lock",
                                         "shifts/roster.json", "shifts/work"], tree(game / "_hockeymon")
    assert ("_hockeymon/shifts/roster.json", "file", "saved-state", "shifts") in inventory(game), inventory(game)
    shown = ("roster revision 1, own side home\n"
             "home: 4,8,17,22,g31,u1,x9\n"
             "away:\n")
    for arguments in ((), ("--show",)):
        result = games.run("roster", game, *arguments)
        assert (result.returncode, result.stdout, result.stderr) == (DONE, shown, ""), result
    # The other side, shown as it is saved; both sides in one command; a side typed empty.
    result = games.run("roster", game, "--set", "away=12,27,g35", "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (f"saved the roster as revision 2: {path}\n"
                             "roster revision 2, own side home\n"
                             "home: 4,8,17,22,g31,u1,x9\n"
                             "away: 12,27,g35\n"), result.stdout
    second = path.read_text()
    # What the roster says already is not written again: the revision stays.
    for arguments in (("--set", "away=12,27,g35"), ("--own", "home"),
                      ("--set=home=4,8,17,22,g31,u1,x9", "--own=home", "--set", "away=12,27,g35")):
        result = games.run("roster", game, *arguments)
        assert (result.returncode, result.stderr) == (DONE, ""), result
        assert result.stdout == "the roster says that already: nothing is written\n", result.stdout
        assert path.read_text() == second, arguments
    result = games.run("roster", game, "--own", "home", "--show")
    assert result.stdout == ("the roster says that already: nothing is written\n"
                             "roster revision 2, own side home\n"
                             "home: 4,8,17,22,g31,u1,x9\n"
                             "away: 12,27,g35\n"), result.stdout
    # A side in another order is another roster: the order is the person's.
    result = games.run("roster", game, "--set", "away=27,12,xg35", "--set", "home=", "--own", "away", "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (f"saved the roster as revision 3: {path}\n"
                             "roster revision 3, own side away\n"
                             "home:\n"
                             "away: 27,12,xg35\n"), result.stdout
    assert json.loads(path.read_text())["teams"] == {
        "home": {"players": []},
        "away": {"players": [{"number": "27"}, {"number": "12"},
                             {"number": "35", "role": "goalie", "dressed": False}]}}, path.read_text()

    # What another source calls a player, and a member a later build wrote, stay where a side is typed again;
    # the first is shown.
    path.write_text(json.dumps({
        "schema": "hstream-shift-roster-v1", "revision": 7, "own": "home", "later": {"kept": True},
        "teams": {"home": {"players": [{"number": "22", "known_as": {"scoresheet": "52"}, "later": 1},
                                       {"number": "31", "role": "goalie", "known_as": {"analyst": "1"}},
                                       {"number": "8", "known_as": {"scoresheet": "9", "analyst": "08"}}]},
                  "away": {"players": []}}}))
    result = games.run("roster", game)
    assert result.stdout == ("roster revision 7, own side home\n"
                             "home: 22,g31,8\n"
                             "away:\n"
                             "home, known as: 22 is 52 on the scoresheet, 31 is 1 in the analyst's table, 8 is 9 on "
                             "the scoresheet, 8 is 08 in the analyst's table\n"), result.stdout
    result = games.run("roster", game, "--set", "home=31,5,22")
    assert result.returncode == DONE and result.stdout == f"saved the roster as revision 8: {path}\n", result
    assert json.loads(path.read_text()) == {
        "schema": "hstream-shift-roster-v1", "revision": 8, "own": "home", "later": {"kept": True},
        "teams": {"home": {"players": [{"number": "31", "known_as": {"analyst": "1"}}, {"number": "5"},
                                       {"number": "22", "known_as": {"scoresheet": "52"}, "later": 1}]},
                  "away": {"players": []}}}, path.read_text()

    # The own players of another game's roster, whichever side they are on there, to this game's own side.
    other = games.new("game-b")
    assert games.run("roster", other, "--set", "away=7,g30,x44", "--set", "home=90", "--own", "away").returncode == DONE
    result = games.run("roster", game, "--copy-from", other, "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (f"saved the roster as revision 9: {path}\n"
                             "roster revision 9, own side home\n"
                             "home: 7,g30,x44\n"
                             "away:\n"), result.stdout
    # Into a game without a roster, with the side said in the same command; a side typed with it is typed last.
    third = games.new("game-c")
    result = games.run("roster", third, f"--copy-from={other}", "--own", "home", "--set", "away=1,2", "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout.splitlines()[1:] == ["roster revision 1, own side home", "home: 7,g30,x44", "away: 1,2"], result
    result = games.run("roster", third, "--copy-from", other, "--set", "home=5")
    assert result.returncode == DONE and games.run("roster", third).stdout.splitlines()[1] == "home: 5", result
    # What a copy needs: the other game, its roster, its own side, and this game's own side.
    absent = games.root / "no-such-game"
    for arguments, status, said in (
            (("--copy-from", absent), MISSING, f"{absent} is not a game directory"),
            (("--copy-from", games.new("game-d")), MISSING, None),
            (("--copy-from", third, "--own", "away"), DONE, None)):
        result = games.run("roster", game, *arguments)
        assert result.returncode == status, (arguments, result)
        if said:
            assert result.stderr == f"hstream-shifts roster: {said}\n", result.stderr
    assert games.run("roster", game).stdout.splitlines()[:3] == [
        "roster revision 10, own side away", "home: 7,g30,x44", "away: 5"], games.run("roster", game).stdout
    empty = games.new("game-e")
    result = games.run("roster", game, "--copy-from", empty)
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts roster: {empty} has no roster to copy from\n"), result
    assert games.run("roster", empty, "--set", "home=5").returncode == DONE
    result = games.run("roster", game, "--copy-from", empty)
    assert result.returncode == REFUSED and result.stderr == (
        f"hstream-shifts roster: {empty}: the roster to copy from says no own side, so it does not say which of its "
        "players are the owner's\n"), result
    fresh = games.new("game-f")
    result = games.run("roster", fresh, "--copy-from", other)
    assert result.returncode == REFUSED and result.stderr == (
        "hstream-shifts roster: this game's roster says no own side to copy the other game's own players to: say it "
        "with --own SIDE\n"), result
    # A copy that is refused leaves a game without private state as it was: the edit is tried before the shift
    # lock is taken, which makes that state. So where the other roster is the one that says no own side.
    assert tree(fresh) == ["notes.txt"], tree(fresh)
    result = games.run("roster", fresh, "--copy-from", empty, "--own", "home")
    assert result.returncode == REFUSED and result.stdout == "" and result.stderr == (
        f"hstream-shifts roster: {empty}: the roster to copy from says no own side, so it does not say which of its "
        "players are the owner's\n"), result
    assert tree(fresh) == ["notes.txt"], tree(fresh)

    # What `roster` does not take.
    usage = usage_of(ROSTER)
    set_is = "--set is SIDE=LIST, such as home=4,8,17,22,g31,u1,x9"
    before = path.read_text()
    for arguments, said in (((), "roster takes a game directory"),
                            ((game, game), "roster takes a game directory"),
                            ((game, "--set"), "--set needs a value"),
                            ((game, "--set", "home"), set_is),
                            ((game, "--set", "guests=4"), set_is),
                            ((game, "--set", "=4"), set_is),
                            ((game, "--set", "Home=4"), set_is),
                            ((game, "--set", "home=4,4"), "--set: " + HOW_A_SIDE_IS_WRITTEN),
                            ((game, "--set", "home=4, 8"), "--set: " + HOW_A_SIDE_IS_WRITTEN),
                            ((game, "--set", "home=SOMEBODY"), "--set: " + HOW_A_SIDE_IS_WRITTEN),
                            ((game, "--set", "home=117"), "--set: " + HOW_A_SIDE_IS_WRITTEN),
                            ((game, "--set=home=4,"), "--set: " + HOW_A_SIDE_IS_WRITTEN),
                            ((game, "--set", "home=1", "--set", "home=2"), "--set names home twice"),
                            ((game, "--set", "away=1", "--set=away=1"), "--set names away twice"),
                            ((game, "--own", "guests"), "--own is home or away"),
                            ((game, "--own", ""), "--own is home or away"),
                            ((game, "--own"), "--own needs a value"),
                            ((game, "--own", "home", "--own", "away"), "--own is given twice"),
                            ((game, "--copy-from", ""), "--copy-from names another game's directory"),
                            ((game, "--copy-from"), "--copy-from needs a value"),
                            ((game, "--show=yes"), "--show takes no value"),
                            ((game, "--show", "--show"), "--show is given twice"),
                            ((game, "--suggest"), "unknown option --suggest"),
                            ((game, "--known-as", "scoresheet"), "unknown option --known-as")):
        result = games.run("roster", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts roster: {said}\n" + usage, (arguments, result.stderr)
    assert path.read_text() == before
    result = games.run("roster", "--help")
    assert result.returncode == DONE and result.stdout == usage + ROSTER_SUMMARY and result.stderr == "", result
    # After `--` a word is the game, and what is not there is said.
    result = games.run("roster", "--", "--show")
    assert result.returncode == MISSING and result.stderr == "hstream-shifts roster: --show is not a game directory\n"
    result = games.run("roster", absent, "--set", "home=4")
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts roster: {absent} is not a game directory\n"), result

    # A roster this build does not read is refused by its schema's name, and one that is no JSON is damage;
    # neither is written over.
    for text, status, said in (
            (json.dumps({"schema": "hstream-shift-roster-v2", "revision": 1, "teams": {}}), REFUSED,
             f"{path}: is not a game's roster this build reads: its schema is hstream-shift-roster-v2, and this build "
             "reads hstream-shift-roster-v1"),
            (json.dumps({"schema": "hstream-shift-roster-v1", "revision": 1,
                         "teams": {"home": {"players": [{"number": "17 SOMEBODY"}]}}}), REFUSED,
             f"{path}: teams.home.players[0].number must be a player's number: one or two digits, or u1 to u9"),
            ("{", FAILED, None)):
        path.write_text(text)
        for arguments in ((), ("--set", "home=4")):
            result = games.run("roster", game, *arguments)
            assert result.returncode == status and result.stdout == "", (arguments, result)
            if said:
                assert result.stderr == f"hstream-shifts roster: {said}\n", result.stderr
            else:
                assert result.stderr.startswith(f"hstream-shifts roster: {path}: is not JSON: byte "), result.stderr
            assert path.read_text() == text
    path.write_text(before)

    # Another shift command holds the game's lock: with --no-wait the roster is not waited for.
    lock = os.open(game / "_hockeymon" / "shifts" / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    result = games.run("roster", game, "--set", "home=4", "--no-wait")
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts roster: another shift command holds this game's shift lock, "
                             f"{game}/_hockeymon/shifts/.lock\n"), result.stderr
    # A reader takes no lock.
    assert games.run("roster", game).returncode == DONE
    waiting = games.start("roster", game, "--set", "home=4")
    time.sleep(1.5)
    assert waiting.poll() is None, "a roster must wait for the shift lock"
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and out == f"saved the roster as revision 11: {path}\n", (out, errors)
    assert set(errors.splitlines()) == {
        "hstream-shifts roster: waiting for another shift command that changes this game"}, errors
    # An operation owns the game: nothing is written, and a reader still reads.
    before = path.read_text()
    (game / "_hockeymon" / "game-operation.yaml").write_text(OWNER)
    result = games.run("roster", game, "--set", "home=5")
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == "hstream-shifts roster:" + OWNED, result.stderr
    assert path.read_text() == before and games.run("roster", game).returncode == DONE
    (game / "_hockeymon" / "game-operation.yaml").unlink()
    # A stop before the save: under --follow-stdin the end of the input is one.
    result = games.run("roster", game, "--set", "home=5", "--follow-stdin")
    assert result.returncode == STOPPED and result.stdout == "", result
    assert result.stderr == "hstream-shifts roster: stopped; the roster was not changed\n", result.stderr
    assert path.read_text() == before and sorted(os.listdir(game / "_hockeymon" / "shifts" / "work")) == []
    # The one key a command that writes into a game reads has no fallback; a reader does not read it.
    config = games.config("shifts: {}\n")
    result = games.run("roster", game, "--set", "home=5", config=config)
    assert result.returncode == CONFIGURATION and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts roster: workflow.poll_interval_ms of the baseline ({config}/baseline.yaml) "
                             "must be a whole number of milliseconds from 1 to 60000\n"), result.stderr
    assert games.run("roster", game, config=config).returncode == DONE
    missing = games.root / "no-baseline-for-roster"
    missing.mkdir()
    result = games.run("roster", game, "--own", "away", config=missing)
    assert result.returncode == CONFIGURATION and result.stderr.startswith(
        "hstream-shifts roster: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    assert path.read_text() == before
    # The usage is said before a baseline is read.
    assert games.run("roster", game, "--own", "guests", config=missing).returncode == USAGE


# A table of positions on the game's clock, with what a detector says of each shift.
CORRECT_TABLE = ("side,number,start,end,confidence,inferred\n"
                 "home,17,10,25,0.9,false\n"
                 "home,17,40,45,0.4,false\n"
                 "home,17,100,160,0.7,false\n"
                 "home,17,170,200,0.95,true\n"
                 "home,4,12,30,,\n"
                 "home,22,20,28,0.2,\n"
                 "away,9,5,50,,\n")
TRUST = (" the game's corrections and the list imported-first state nothing of their clocks that can be compared: that "
         "they are on one clock is taken on trust\n")


def corrections(games):
    """`correct` through the list: each verb appends statements, `list` shows what they leave, and they are undone."""
    game = games.new()
    shifts = game / "_hockeymon" / "shifts"
    path = shifts / "corrections.json"
    assert games.run("import", game, "--name", "first", games.file("shifts.csv", CORRECT_TABLE), "--format", "table",
                     "--clock", "game").returncode == DONE
    first = games.run("list", game)
    assert (first.returncode, first.stderr) == (DONE, ""), first
    made = json.loads((shifts / "imported-first.json").read_text())["created_utc"]
    head = (f"imported-first: game game-a, imported from a table, made {made}\n"
            "an interval is a stay on the ice\n")
    assert first.stdout == (
        head +
        "home\n"
        "  4   1 shift, on ice 00:00:18.000\n"
        "  17  4 shifts, on ice 00:01:50.000, read 72%, 1 without a read, video holds 2: 2 uncertain, 3 to review\n"
        "  22  1 shift, on ice 00:00:08.000, video holds 0: 1 uncertain, 1 to review\n"
        "away\n"
        "  9   1 shift, on ice 00:00:45.000\n"
        "to check (times are game time)\n"
        "  home:17: shifts 1 and 2 are 15.000 s apart\n"
        "  home:17: shifts 3 and 4 are 10.000 s apart\n"), first.stdout
    first_player = games.run("list", game, "--player", "home:17")
    assert first_player.stdout == (
        "home:17 in imported-first: 4 shifts, on ice 00:01:50.000, read 72%, 1 without a read, video holds 2: 2 "
        "uncertain, 3 to review\n"
        "     1  00:00:10.000  00:00:15.000  0.90            imported\n"
        "     2  00:00:40.000  00:00:05.000  0.40            imported, not in the video, for review\n"
        "     3  00:01:40.000  00:01:00.000  0.70            imported, for review\n"
        "     4  00:02:50.000  00:00:30.000  0.95  no read   imported, not in the video, for review\n"
        "times are game time\n"), first_player.stdout

    def correct(*arguments):
        result = games.run("correct", game, *arguments)
        return result.returncode, result.stdout, result.stderr

    # It is him: an on over shift 2 of the list as it stands. The first word makes the game's corrections.
    assert correct("--player", "home:17", "--confirm", "2") == (
        DONE,
        "shift 2 of home:17 in the list imported-first: from 00:00:40.000 to 00:00:45.000 of the game, 5.000 s, "
        "confidence 0.40: confirmed\n"
        "home:17: 4 shifts, on ice 00:01:50.000, read 72%, 1 without a read, video holds 3: 1 uncertain, 2 to review\n",
        ""), correct("--player", "home:17", "--confirm", "2")
    document = json.loads(path.read_text())
    stamp = document["statements"][0]["created_utc"]
    assert document == {"schema": "hstream-shift-corrections-v1", "revision": 1, "redo": [], "statements": [
        {"action": 1, "kind": "on", "side": "home", "number": "17", "start_ms": 40000, "end_ms": 45000,
         "created_utc": stamp}]}, document
    assert list(document) == ["schema", "revision", "redo", "statements"], list(document)
    assert abs(time.mktime(time.gmtime()) - time.mktime(time.strptime(stamp, "%Y-%m-%dT%H:%M:%SZ"))) < 600, stamp
    assert stat.S_IMODE(path.stat().st_mode) == 0o600, oct(path.stat().st_mode)
    assert ("_hockeymon/shifts/corrections.json", "file", "saved-state", "shifts") in inventory(game), inventory(game)
    assert sorted(os.listdir(shifts)) == [".lock", "corrections.json", "imported-first.json", "work"], os.listdir(shifts)
    assert sorted(os.listdir(shifts / "work")) == [] and sorted(os.listdir(game)) == ["_hockeymon", "notes.txt"]
    # The same word again changes nothing in the list, and is not written.
    before = path.read_text()
    assert correct("--player=home:17", "--confirm=2") == (
        DONE,
        "shift 2 of home:17 in the list imported-first: from 00:00:40.000 to 00:00:45.000 of the game, 5.000 s, "
        "confidence 0.40: confirmed\n"
        "the list imported-first says that already: nothing is written\n",
        "hstream-shifts correct:" + TRUST), correct("--player=home:17", "--confirm=2")
    assert path.read_text() == before
    # It is not him: an off of scope shift. The shift stays in the list, dropped, with its number.
    assert correct("--player", "home:17", "--drop", "4")[:2] == (
        DONE,
        "shift 4 of home:17 in the list imported-first: from 00:02:50.000 to 00:03:20.000 of the game, 30.000 s, "
        "confidence 0.95: dropped\n"
        "home:17: 4 shifts, on ice 00:01:20.000, video holds 3: 1 dropped, 1 to review\n")
    # It is another player: off for the one, on for the other, in one action.
    assert correct("--player", "home:22", "--give", "1", "--to", "home:4")[:2] == (
        DONE,
        "shift 1 of home:22 in the list imported-first: from 00:00:20.000 to 00:00:28.000 of the game, 8.000 s, "
        "confidence 0.20: given to home:4\n"
        "home:22: 1 shift, on ice 00:00:00.000, video holds 0: 1 dropped\n"
        "home:4: 1 shift, on ice 00:00:18.000\n")
    # A shift nobody found, for a player the list does not hold. This list names no archive, so its times are
    # game time and have to be said to be.
    assert correct("--player", "home:9", "--on", "00:01:00-00:01:30") == (
        REFUSED, "",
        "hstream-shifts correct:" + TRUST +
        "hstream-shifts correct: the list imported-first names no archive whose positions the times could be: give "
        "game time with --clock game\n")
    assert correct("--player", "home:9", "--on", "00:01:00-00:01:30", "--clock", "game")[:2] == (
        DONE,
        "home:9 on the ice from 00:01:00.000 to 00:01:30.000 of the game, 30.000 s\n"
        "home:9: 1 shift, on ice 00:00:30.000\n")
    # He was not on the ice in the middle of a shift: two shifts are left of it.
    assert correct("--player", "home:17", "--off", "110-130", "--clock=game")[:2] == (
        DONE,
        "home:17 not on the ice from 00:01:50.000 to 00:02:10.000 of the game, 20.000 s\n"
        "home:17: 5 shifts, on ice 00:01:00.000, video holds 4: 1 dropped, 2 to review\n")
    # The same shifts as a line-mate: an on for each shift a video of his holds.
    assert correct("--player", "away:12", "--same-as", "away:9")[:2] == (
        DONE,
        "away:12 on the ice for the 1 shift a video of away:9 holds\n"
        "away:12: 1 shift, on ice 00:00:45.000\n")
    document = json.loads(path.read_text())
    assert document["revision"] == 6 and document["redo"] == [], document
    assert [(row["action"], row["kind"], row.get("scope"), row["side"], row["number"], row["start_ms"], row["end_ms"])
            for row in document["statements"]] == [
        (1, "on", None, "home", "17", 40000, 45000), (2, "off", "shift", "home", "17", 170000, 200000),
        (3, "off", "shift", "home", "22", 20000, 28000), (3, "on", None, "home", "4", 20000, 28000),
        (4, "on", None, "home", "9", 60000, 90000), (5, "off", "span", "home", "17", 110000, 130000),
        (6, "on", None, "away", "12", 5000, 50000)], document["statements"]
    assert all("void" not in row for row in document["statements"]) and "clock" not in document, document

    # `list` never shows a list without them: who has what now, how many statements apply, what to check.
    corrected = games.run("list", game)
    assert corrected.returncode == DONE and corrected.stderr == "hstream-shifts list:" + TRUST, corrected
    assert corrected.stdout == (
        head +
        "corrections: 7 statements apply, 2 of them to what this list says already\n"
        "home\n"
        "  4   1 shift, on ice 00:00:18.000\n"
        "  17  5 shifts, on ice 00:01:00.000, video holds 4: 1 dropped, 2 to review\n"
        "  22  1 shift, on ice 00:00:00.000, video holds 0: 1 dropped\n"
        "  9   1 shift, on ice 00:00:30.000\n"
        "away\n"
        "  9   1 shift, on ice 00:00:45.000\n"
        "  12  1 shift, on ice 00:00:45.000\n"
        "to check (times are game time)\n"
        "  home:17: shifts 1 and 2 are 15.000 s apart\n"
        "  home:17: shifts 3 and 4 are 20.000 s apart\n"), corrected.stdout
    corrected_player = games.run("list", game, "--player", "home:17")
    assert corrected_player.stdout == (
        "home:17 in imported-first: 5 shifts, on ice 00:01:00.000, video holds 4: 1 dropped, 2 to review\n"
        "     1  00:00:10.000  00:00:15.000  0.90            imported\n"
        "     2  00:00:40.000  00:00:05.000  0.40            confirmed\n"
        "     3  00:01:40.000  00:00:10.000  0.70            edited, for review\n"
        "     4  00:02:10.000  00:00:30.000  0.70            edited, for review\n"
        "     5  00:02:50.000  00:00:30.000  0.95  no read   dropped\n"
        "times are game time\n"), corrected_player.stdout
    summary = json.loads(games.run("list", game, "--json").stdout)["players"]
    assert summary[1] == {"side": "home", "number": "17", "shifts": 5, "on_ice_ms": 60000, "read_ms": 60000,
                          "inferred": 0, "in_video": 4, "uncertain": 0, "dropped": 1, "to_review": 2,
                          "candidates": 0}, summary[1]
    assert [(row["side"], row["number"]) for row in summary] == [
        ("home", "4"), ("home", "17"), ("home", "22"), ("away", "9"), ("home", "9"), ("away", "12")], summary
    # A player only statements name is one of the list.
    assert games.run("list", game, "--player", "home:9").stdout == (
        "home:9 in imported-first: 1 shift, on ice 00:00:30.000\n"
        "     1  00:01:00.000  00:00:30.000  1.00            added\n"
        "times are game time\n")

    # Undo takes back the newest action whose statements apply, and says what it took back.
    assert correct("--undo")[:2] == (
        DONE,
        "took back action 6, 1 statement:\n"
        "  away:12 on the ice from 00:00:05.000 to 00:00:50.000\n"
        "away:12: no shifts\n")
    assert correct("--undo")[:2] == (
        DONE,
        "took back action 5, 1 statement:\n"
        "  home:17 not on the ice from 00:01:50.000 to 00:02:10.000\n"
        "home:17: 4 shifts, on ice 00:01:20.000, video holds 3: 1 dropped, 1 to review\n")
    assert correct("--undo")[1].startswith("took back action 4, 1 statement:\n  home:9 on the ice from ")
    assert correct("--undo")[:2] == (
        DONE,
        "took back action 3, 2 statements:\n"
        "  home:22: the shift found from 00:00:20.000 to 00:00:28.000 is not his\n"
        "  home:4 on the ice from 00:00:20.000 to 00:00:28.000\n"
        "home:22: 1 shift, on ice 00:00:08.000, video holds 0: 1 uncertain, 1 to review\n"
        "home:4: 1 shift, on ice 00:00:18.000\n")
    assert correct("--undo")[1].startswith("took back action 2, 1 statement:\n")
    assert correct("--undo")[1].startswith("took back action 1, 1 statement:\n")
    document = json.loads(path.read_text())
    assert document["revision"] == 12 and document["redo"] == [6, 5, 4, 3, 2, 1], document
    assert len(document["statements"]) == 7 and all(row["void"] is True for row in document["statements"]), document
    # Every word undone: the list prints its first bytes, whichever view is asked.
    again = games.run("list", game)
    assert again.stdout == first.stdout and again.stderr == "hstream-shifts list:" + TRUST, again
    assert games.run("list", game, "--player", "home:17").stdout == first_player.stdout
    assert correct("--undo") == (
        MISSING, "",
        "hstream-shifts correct:" + TRUST +
        "hstream-shifts correct: the game's corrections hold no statement that is applied: there is nothing to undo\n")
    assert json.loads(path.read_text())["revision"] == 12
    # Redo brings back what was undone last, in the order it was undone.
    assert correct("--redo")[:2] == (
        DONE,
        "brought back action 1, 1 statement:\n"
        "  home:17 on the ice from 00:00:40.000 to 00:00:45.000\n"
        "home:17: 4 shifts, on ice 00:01:50.000, read 72%, 1 without a read, video holds 3: 1 uncertain, 2 to review\n")
    for action in (2, 3, 4, 5, 6):
        assert correct("--redo")[1].startswith(f"brought back action {action}, "), action
    assert games.run("list", game).stdout == corrected.stdout
    assert games.run("list", game, "--player", "home:17").stdout == corrected_player.stdout
    document = json.loads(path.read_text())
    assert document["revision"] == 18 and document["redo"] == [], document
    assert all("void" not in row for row in document["statements"]), document
    assert correct("--redo") == (
        MISSING, "",
        "hstream-shifts correct:" + TRUST +
        "hstream-shifts correct: the game's corrections hold no action that was undone and can be brought back: there "
        "is nothing to redo\n")
    # A new word after an undo: what was undone can no longer be brought back, and the new word is the next
    # action.
    assert correct("--undo")[1].startswith("took back action 6, ")
    assert correct("--player", "away:9", "--drop", "1")[0] == DONE
    document = json.loads(path.read_text())
    assert document["redo"] == [] and document["statements"][-1]["action"] == 7, document
    assert document["statements"][-2]["void"] is True and document["statements"][-2]["action"] == 6, document
    assert correct("--redo")[0] == MISSING

    # What the list does not hold, by what it holds.
    for arguments, status, said in (
            (("--player", "home:17", "--drop", "9"), REFUSED,
             "home:17 has no shift 9 in the list imported-first: he has 5 shifts"),
            (("--player", "home:17", "--confirm", "c1"), REFUSED,
             "home:17 has no candidate c1 in the list imported-first: he has 0 candidates"),
            (("--player", "home:44", "--drop", "1"), MISSING, "the list imported-first holds no player home:44"),
            (("--player", "home:4", "--give", "1", "--to", "home:4"), REFUSED,
             "home:4 is the player the shift 1 is of already"),
            (("--player", "home:9", "--same-as", "home:9"), REFUSED, "home:9 has his own shifts already"),
            (("--player", "home:9", "--same-as", "home:44"), MISSING, "the list imported-first holds no player home:44"),
            (("--player", "home:9", "--same-as", "home:22"), REFUSED,
             "home:22 has no shift a video of his holds: there is nothing to take over"),
            (("--player", "home:9", "--on", "86400-86401", "--clock", "game"), REFUSED,
             "24:00:01.000 of the game lies past the day a game's time is held to"),
            (("--player", "home:9", "--drop", "1", "--shifts", "imported-second"), MISSING,
             "the game has no list imported-second"),
            (("--video", "no-such-video.mp4", "--drop", "1"), MISSING,
             f"{game}/shifts/no-such-video.mp4.hstream-shift-video.json is not there: a video is corrected through the "
             "sidecar that was written beside it")):
        before = path.read_text()
        code, out, errors = correct(*arguments)
        assert (code, out) == (status, ""), (arguments, code, out, errors)
        assert errors == "hstream-shifts correct:" + TRUST + f"hstream-shifts correct: {said}\n" or errors == (
            f"hstream-shifts correct: {said}\n"), (arguments, errors)
        assert path.read_text() == before, arguments

    # What `correct` does not take.
    # Each of the command's two forms is shown with the two switches every command takes.
    usage = usage_of(CORRECT)
    assert usage == (
        "Usage: hstream-shifts correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | --drop K | --give K "
        "--to SIDE:NUMBER |\n"
        "      --on A-B | --off A-B | --same-as SIDE:NUMBER) [--clock game] [--shifts NAME | --run N] [--no-wait] "
        "[--follow-stdin]\n"
        "  hstream-shifts correct GAME (--undo | --redo) [--shifts NAME | --run N] [--no-wait] [--follow-stdin]\n"), usage
    one = "correct takes one of --confirm, --drop, --give, --on, --off and --same-as, or --undo, or --redo"
    whose = "correct takes whose shifts: --video FILE, a video of his, or --player SIDE:NUMBER"
    whole = " takes back or brings back a whole command: it names no video, no player and no time"
    numbered = " takes a shift's number, such as 5, or a candidate's, such as c3"
    timed = " takes A-B: two times written [[H:]MM:]SS[.mmm], the second after the first"
    who = ("--player", "home:17")
    before = path.read_text()
    for arguments, said in (
            ((), "correct takes a game directory"),
            ((game, game, "--undo"), "correct takes a game directory"),
            ((game,), one),
            ((game, *who), one),
            ((game, *who, "--confirm", "1", "--drop", "1"), one),
            ((game, "--undo", "--redo"), one),
            ((game, *who, "--confirm", "1", "--undo"), one),
            ((game, "--confirm", "1"), whose),
            ((game, "--video", "a.mp4", *who, "--confirm", "1"), whose),
            ((game, "--video", "", "--confirm", "1"), "--video names a video of the game's shifts directory"),
            ((game, "--player", "17", "--confirm", "1"), "--player is SIDE:NUMBER, such as home:17"),
            ((game, "--player", "guests:17", "--confirm", "1"), "--player is SIDE:NUMBER, such as home:17"),
            ((game, *who, "--confirm", "0"), "--confirm" + numbered),
            ((game, *who, "--confirm", "two"), "--confirm" + numbered),
            ((game, *who, "--drop", "-1"), "--drop" + numbered),
            ((game, *who, "--drop", "c"), "--drop" + numbered),
            ((game, *who, "--give", "1.5", "--to", "home:4"), "--give" + numbered),
            ((game, *who, "--on", "10"), "--on" + timed),
            ((game, *who, "--on", "20-10"), "--on" + timed),
            ((game, *who, "--off", "10-10"), "--off" + timed),
            ((game, *who, "--off", "a-b"), "--off" + timed),
            ((game, *who, "--give", "1"), "--give K --to SIDE:NUMBER gives a shift to another player: the two go together"),
            ((game, *who, "--drop", "1", "--to", "home:4"),
             "--give K --to SIDE:NUMBER gives a shift to another player: the two go together"),
            ((game, *who, "--give", "1", "--to", "4"), "--to is SIDE:NUMBER, such as home:71"),
            ((game, *who, "--same-as", "17"), "--same-as is SIDE:NUMBER, such as home:71"),
            ((game, *who, "--on", "10-20", "--clock", "archive"), "--clock is game: the two times are game time"),
            ((game, *who, "--confirm", "1", "--clock", "game"), "--clock goes with --on and --off"),
            ((game, "--undo", *who), "--undo" + whole),
            ((game, "--redo", "--video", "a.mp4"), "--redo" + whole),
            ((game, "--undo", "--clock", "game"), "--undo" + whole),
            ((game, "--redo", "--to", "home:4"), "--redo" + whole),
            ((game, "--undo", "--shifts", "imported-first", "--run", "3"),
             "--shifts names a list and --run a run's: one of the two"),
            ((game, "--undo", "--run", "three"), "--run is a run's number"),
            ((game, "--undo=yes"), "--undo takes no value"),
            ((game, "--undo", "--undo"), "--undo is given twice"),
            ((game, *who, "--confirm"), "--confirm needs a value"),
            ((game, *who, "--confirm", "1", "--confirm", "2"), "--confirm is given twice"),
            ((game, *who, "--sheet", "a.csv"), "unknown option --sheet")):
        result = games.run("correct", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts correct: {said}\n" + usage, (arguments, result.stderr)
    assert path.read_text() == before
    result = games.run("correct", "--help")
    assert result.returncode == DONE and result.stdout == usage + CORRECT_SUMMARY and result.stderr == "", result
    absent = games.root / "no-such-game"
    result = games.run("correct", absent, "--undo")
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts correct: {absent} is not a game directory\n"), result
    # A game without a list has nothing to correct. It gains no corrections, and where it had no private state
    # it stays without: the list is asked for before the shift lock is taken, which makes that state.
    bare = games.new()
    for words in ((*who, "--confirm", "1"), ("--undo",), ("--redo",), (*who, "--drop", "1", "--shifts", "imported-a"),
                  ("--undo", "--run", "3")):
        result = games.run("correct", bare, *words)
        assert result.returncode == MISSING and result.stdout == "", (words, result)
        assert result.stderr.startswith("hstream-shifts correct: the game has no "), (words, result.stderr)
        assert tree(bare) == ["notes.txt"], (words, tree(bare))
    result = games.run("correct", bare, *who, "--confirm", "1")
    assert result.returncode == MISSING and result.stderr == "hstream-shifts correct: the game has no shift list\n"
    assert not (bare / "_hockeymon" / "shifts" / "corrections.json").exists()

    # Another shift command holds the game's lock; an operation owns the game; the command is stopped.
    lock = os.open(shifts / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    result = games.run("correct", game, "--undo", "--no-wait")
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts correct: another shift command holds this game's shift lock, "
                             f"{shifts}/.lock\n"), result.stderr
    waiting = games.start("correct", game, "--undo")
    time.sleep(1.5)
    assert waiting.poll() is None, "a correction must wait for the shift lock"
    # A reader waits for nobody.
    assert games.run("list", game).returncode == DONE
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and out.startswith("took back action 7, 1 statement:\n"), (out, errors)
    assert "hstream-shifts correct: waiting for another shift command that changes this game" in errors.splitlines()
    before = path.read_text()
    (game / "_hockeymon" / "game-operation.yaml").write_text(OWNER)
    result = games.run("correct", game, "--redo")
    assert result.returncode == TRY_LATER and result.stdout == "" and result.stderr == (
        "hstream-shifts correct:" + OWNED), result
    (game / "_hockeymon" / "game-operation.yaml").unlink()
    result = games.run("correct", game, "--redo", "--follow-stdin")
    assert result.returncode == STOPPED and result.stdout == "", result
    assert result.stderr.endswith("hstream-shifts correct: stopped; nothing was written\n"), result.stderr
    assert path.read_text() == before and sorted(os.listdir(shifts / "work")) == []

    # Every value is the baseline's: a missing key is refused by its name, for `correct` and for `list`.
    for command in (("correct", game, "--redo"), ("list", game), ("list", game, "--player", "home:17"),
                    ("list", game, "--review", "5"), ("list", game, "--json")):
        for block, keys in SHIFT_KEYS.items():
            for key, _ in keys:
                config = games.config(shift_baseline(without=(block, key)))
                result = games.run(*command, config=config)
                assert result.returncode == CONFIGURATION and result.stdout == "", (command, key, result)
                assert result.stderr == (f"hstream-shifts {command[0]}: shifts.{block}.{key} is missing (the baseline "
                                         f"is {config}/baseline.yaml)\n"), (command, key, result.stderr)
        assert path.read_text() == before
    config = games.config(shift_baseline().replace("workflow: {poll_interval_ms: 1000}\n", ""))
    result = games.run("correct", game, "--redo", config=config)
    assert result.returncode == CONFIGURATION and result.stderr == (
        f"hstream-shifts correct: workflow.poll_interval_ms of the baseline ({config}/baseline.yaml) must be a whole "
        "number of milliseconds from 1 to 60000\n"), result
    config = games.config(shift_baseline(changed=(("review", "below"), "soon")))
    result = games.run("list", game, config=config)
    assert result.returncode == CONFIGURATION and result.stderr == (
        f"hstream-shifts list: shifts.review.below must be a number from 0 to 1 (the baseline is {config}/"
        "baseline.yaml)\n"), result
    # The values are what is shown: under a bar of 0.95 another shift is for review, and with a least
    # confidence of 0.3 a video holds one more.
    config = games.config(shift_baseline(changed=(("review", "below"), "0.95")))
    assert "  17  5 shifts, on ice 00:01:00.000, video holds 4: 1 dropped, 3 to review\n" in games.run(
        "list", game, config=config).stdout
    assert path.read_text() == before

    # Corrections that were made on another clock are not applied to a list, and nothing is shown or written.
    clocked = games.new()
    other = clocked / "_hockeymon" / "shifts"
    assert games.run("import", clocked, "--name", "first", games.file("shifts.csv", CORRECT_TABLE), "--format",
                     "table", "--clock", "game").returncode == DONE
    detected = json.loads((other / "imported-first.json").read_text())
    detected["source"] = {"kind": "detected", "database": "game-a_telemetry-3.db", "run_id": "run-a",
                          "sample_count": 300000}
    detected["clock"] = {"origin_ns": 300000000000, "origin_source": "launch.start-time-ns", "frame_rate": [60000, 1001],
                         "left_offset_ns": 0, "right_offset_ns": 12345678, "first_chapters": ["a.MP4", "b.MP4"]}
    (other / "shifts-3.json").write_text(json.dumps(detected))
    # The first word takes the clock from the list in use, without the origin, which is a run's.
    result = games.run("correct", clocked, "--player", "home:17", "--drop", "1", "--run", "3")
    assert result.returncode == DONE and result.stderr == "", result
    saved = json.loads((other / "corrections.json").read_text())
    assert saved["clock"] == {"frame_rate": [60000, 1001], "left_offset_ns": 0, "right_offset_ns": 12345678,
                              "first_chapters": ["a.MP4", "b.MP4"]}, saved
    assert list(saved) == ["schema", "revision", "clock", "redo", "statements"], list(saved)
    # In a list that names its archive's start a typed time is a position in the archive.
    result = games.run("correct", clocked, "--player", "home:8", "--on", "5:12-5:42", "--run=3")
    assert result.returncode == DONE and result.stdout == (
        "home:8 on the ice from 00:10:12.000 to 00:10:42.000 of the game, 30.000 s\n"
        "home:8: 1 shift, on ice 00:00:30.000\n"), result
    # The same list after another synchronization, half a second off: the corrections are not its.
    detected["clock"]["right_offset_ns"] = 512345678
    (other / "shifts-4.json").write_text(json.dumps(detected))
    apart = ("the list is on another clock than the game's corrections were made on: right_offset_ns is 512345678 in "
             "the list and 12345678 in the corrections, 500.000 ms apart, more than one frame of 16.683 ms. The "
             "corrections are not applied to it\n")
    before = (other / "corrections.json").read_text()
    for command in (("correct", clocked, "--undo"), ("correct", clocked, "--player", "home:17", "--drop", "2"),
                    ("list", clocked), ("list", clocked, "--review", "3")):
        result = games.run(*command)
        assert result.returncode == REFUSED and result.stdout == "", (command, result)
        assert result.stderr == f"hstream-shifts {command[0]}: " + apart, (command, result.stderr)
    assert (other / "corrections.json").read_text() == before
    # The list they were made on is still corrected, and still shown.
    assert games.run("list", clocked, "--run", "3").returncode == DONE
    assert games.run("correct", clocked, "--undo", "--shifts", "shifts-3").returncode == DONE


def sidecar_of(video):
    return json.loads(Path(str(video) + ".hstream-shift-video.json").read_text())


def through_videos(games, maker):
    """A number is taken through the video a person watched; `list` says which videos are current; undone, all
    is as it was."""
    game = video_game(games, maker)
    shifts = game / "shifts"
    path = game / "_hockeymon" / "shifts" / "corrections.json"
    made = json.loads((game / "_hockeymon" / "shifts" / "imported-first.json").read_text())["created_utc"]

    def listing(seventeen, checks=True):
        return (f"imported-first: game game-a, imported from a table, made {made}\n"
                "an interval is a stay on the ice\n"
                f"the archive {ARCHIVE} begins at 00:05:00.000 of the game (sidecar)\n"
                "{corrections}"
                "home\n"
                "  4   1 shift, on ice 00:00:18.000\n"
                f"  17  {seventeen}\n"
                "  22  1 shift, on ice 00:00:08.000, video holds 0: 1 uncertain, 1 to review\n"
                "away\n"
                "  9   1 shift, on ice 00:00:45.000\n" +
                (f"to check (times are positions in {ARCHIVE})\n"
                 "  home:17: shifts 1 and 2 are 15.000 s apart\n"
                 "  home:17: shifts 2 and 3 are 11.000 s apart\n" if checks else ""))

    def listed():
        result = games.run("list", game)
        assert result.returncode == DONE, result
        return result.stdout

    def correct(*arguments):
        result = games.run("correct", game, *arguments)
        return result.returncode, result.stdout, result.stderr

    uncertain = "3 shifts, on ice 00:00:22.000, video holds 2: 1 uncertain, 1 to review"
    assert listed() == listing(uncertain).format(corrections=""), listed()
    # A player's video and a review file of him: `list` says that his video is current, and names both.
    first, review = shifts / video_name(17), shifts / video_name(17, form="-review")
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    assert games.run("video", game, "--player", "home:17", "--only-uncertain").returncode == DONE
    with_video = listed()
    assert with_video == listing(uncertain + ", video current").format(corrections=""), with_video
    result = games.run("list", game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    lines = result.stdout.splitlines()
    assert lines[:5] == [
        "home:17 in imported-first: " + uncertain,
        "     1  00:00:10.000  00:00:15.000  0.90            imported",
        "     2  00:00:40.000  00:00:05.000  0.40            imported, not in the video, for review",
        "     3  00:00:56.000  00:00:02.000  1.00            imported",
        f"times are positions in {ARCHIVE}"], lines
    assert sorted(lines[5:]) == [f"{review.name}: current", f"{first.name}: current"], lines
    # A video's index as a host's description takes it: the first chapter at the video's start.
    result = games.run("list", game, "--format", "chapters", "--player", "home:17")
    assert (result.returncode, result.stdout) == (DONE, "0:00 Shift 1 of 3\n0:23 Shift 3 of 3\n"), result
    assert result.stderr == f"hstream-shifts list: the chapters of {first.name}\n", result.stderr
    # A player's clips as the times a clipper takes: positions in the archive, in whole seconds.
    result = games.run("list", game, "--format=times", "--player=home:17")
    assert (result.returncode, result.stdout) == (DONE, "00:00:07 00:00:30\n00:00:53 00:01:00\n"), result
    assert result.stderr == (f"hstream-shifts list: the clips of home:17 in the list imported-first as positions in "
                             f"{ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"), result.stderr
    assert games.run("list", game, "--format", "times", "--player", "home:17", "--archive", ARCHIVE,
                     "--game-id", "game-a").stdout == "00:00:07 00:00:30\n00:00:53 00:01:00\n"

    # It is him: shift 2 of the review file, taken from the file's sidecar. The file is named by its name under
    # the game's shifts directory. Both of his videos are out of date now.
    code, out, errors = correct("--video", review.name, "--confirm", "2")
    assert (code, errors) == (DONE, ""), (code, out, errors)
    lines = out.splitlines()
    assert lines[:2] == [
        f"shift 2 of {review.name}: home:17 from 00:05:40.000 to 00:05:45.000 of the game, 5.000 s, confidence 0.40: "
        "confirmed", "home:17: 3 shifts, on ice 00:00:22.000"], out
    assert sorted(lines[2:]) == [f"out of date: {review.name}", f"out of date: {first.name}"], out
    assert json.loads(path.read_text())["statements"][0]["start_ms"] == 340000 and "clock" not in json.loads(
        path.read_text()), path.read_text()
    confirmed = "{corrections}".join(listing("3 shifts, on ice 00:00:22.000, video out of date").split("{corrections}"))
    assert listed() == confirmed.format(
        corrections="corrections: 1 statement applies, 1 of them to what this list says already\n"), listed()
    result = games.run("list", game, "--player", "home:17")
    assert sorted(result.stdout.splitlines()[5:]) == [f"{review.name}: out of date", f"{first.name}: out of date"], result
    # Cut again, his video holds the confirmed shift and is current; the review file has nothing left to show.
    second = shifts / video_name(17, 2)
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == DONE and f"home:17: 3 of 3 shifts\nhome:17: wrote {second}: 00:00:53.000 of video in 1 range, " in (
        said_and_progress(result.stdout)[0]), result
    assert sidecar_of(second)["corrections_revision"] == 1, sidecar_of(second)
    assert "  17  3 shifts, on ice 00:00:22.000, video current\n" in listed(), listed()
    result = games.run("video", game, "--player", "home:17", "--only-uncertain")
    assert result.returncode == REFUSED and result.stdout.endswith(
        "home:17 has no shift to cut: of 3 shifts, 3 not for review, which a review file leaves out\n"), result

    # It is not him: shift 3 of the new video, which is named by its path this time.
    assert correct("--video", second, "--drop", "3")[:2] == (
        DONE,
        f"shift 3 of {second.name}: home:17 from 00:05:56.000 to 00:05:58.000 of the game, 2.000 s, confidence 1.00: "
        "dropped\n"
        "home:17: 3 shifts, on ice 00:00:20.000, video holds 2: 1 dropped\n"
        f"out of date: {second.name}\n")
    # He left earlier: a time typed with a video is a position in it. Ten seconds into this video is game time
    # 00:05:17. What is left of the shift after the cut is under six seconds, and goes with it. The video's
    # sidecar is named as well as the video.
    assert correct("--video", str(second) + ".hstream-shift-video.json", "--off", "0:10-0:15")[:2] == (
        DONE,
        "home:17 not on the ice from 00:05:17.000 to 00:05:22.000 of the game, 5.000 s\n"
        "home:17: 3 shifts, on ice 00:00:12.000, video holds 2: 1 dropped\n")
    assert [(row["kind"], row.get("scope"), row["start_ms"], row["end_ms"]) for row in json.loads(
        path.read_text())["statements"]] == [("on", None, 340000, 345000), ("off", "shift", 356000, 358000),
                                             ("off", "span", 317000, 322000)], path.read_text()
    # What the video does not have: a position past its end, a span over nothing, a shift it does not hold.
    before = path.read_text()
    for arguments, said in (
            (("--video", second.name, "--on", "60-70"),
             f"00:01:00.000 is no position in {second.name}, which is 00:00:53.000 long"),
            (("--video", second.name, "--on", "50-60"),
             f"00:00:50.000 and 00:01:00.000 lie in two ranges of {second.name}, which shows other time between them: "
             "say a span inside one range, 00:00:00.000 to 00:00:53.000, or give game time with --clock game"),
            (("--video", review.name, "--drop", "1"), f"{review.name} holds no shift 1: it holds shift 2"),
            (("--video", review.name, "--confirm", "c1"), f"{review.name} holds no candidate c1: it holds no candidate"),
            # Through the list the number is the list's as it stands, and the newest video of his that holds a
            # shift 1 shows another: the list changed under the number a person read.
            (("--player", "home:17", "--drop", "1"),
             "shift 1 of home:17 is from 00:05:10.000 to 00:05:17.000 of the game in the list imported-first and from "
             f"00:05:10.000 to 00:05:25.000 in {second.name}, the newest video of his that holds a shift 1: the list "
             "changed since that video was cut. Name the video you watched with --video, or cut it again")):
        code, out, errors = correct(*arguments)
        assert (code, out) == (REFUSED, ""), (arguments, code, out, errors)
        assert errors == "hstream-shifts correct:" + TRUST + f"hstream-shifts correct: {said}\n", (arguments, errors)
    assert path.read_text() == before
    # A sidecar that does not read is said, and one of a video that was moved away with its sidecar is read
    # where it is.
    broken = shifts / "broken-v1.mp4.hstream-shift-video.json"
    broken.write_text("{")
    code, out, errors = correct("--video", "broken-v1.mp4", "--drop", "1")
    assert code == FAILED and out == "" and errors.startswith(f"hstream-shifts correct: {broken}: is not JSON: byte "), errors
    result = games.run("list", game)
    assert result.returncode == DONE and result.stderr == (
        "hstream-shifts list:" + TRUST +
        "hstream-shifts list: broken-v1.mp4.hstream-shift-video.json does not read as a video's sidecar and is passed "
        "over\n"), result.stderr
    broken.unlink()
    elsewhere = games.root / "moved-away"
    elsewhere.mkdir()
    moved = elsewhere / second.name
    moved.write_bytes(second.read_bytes())
    Path(str(moved) + ".hstream-shift-video.json").write_text(Path(str(second) + ".hstream-shift-video.json").read_text())
    # Cut again, the number through the list is the newest video's, and the word is taken; so is one through
    # the copy that was moved away, whose shift 2 the list still has.
    third = shifts / video_name(17, 3)
    assert games.run("video", game, "--player", "home:17").returncode == DONE and third.is_file()
    assert correct("--player", "home:17", "--drop", "1")[:2] == (
        DONE,
        "shift 1 of home:17 in the list imported-first: from 00:05:10.000 to 00:05:17.000 of the game, 7.000 s, "
        "confidence 0.90: dropped\n"
        "home:17: 3 shifts, on ice 00:00:05.000, video holds 1: 2 dropped\n"
        f"out of date: {third.name}\n")
    assert correct("--video", moved, "--drop", "2")[:2] == (
        DONE,
        f"shift 2 of {moved.name}: home:17 from 00:05:40.000 to 00:05:45.000 of the game, 5.000 s, confidence 0.40: "
        "dropped\n"
        "home:17: 3 shifts, on ice 00:00:00.000, video holds 0: 3 dropped\n")

    # Every word undone: the list is what it was before the first, the video that is cut then is the first
    # video's bytes under the next version, and `list` prints the bytes it printed when that one was current.
    for action in (5, 4, 3, 2, 1):
        assert correct("--undo")[1].startswith(f"took back action {action}, "), action
    assert listed() == listing(uncertain + ", video out of date").format(corrections=""), listed()
    fourth = shifts / video_name(17, 4)
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == DONE and fourth.is_file(), result
    assert fourth.read_bytes() == first.read_bytes(), "the video of the list as it was is the first video again"
    assert sidecar_of(fourth)["plan_sha256"] == sidecar_of(first)["plan_sha256"], sidecar_of(fourth)
    assert sidecar_of(fourth)["corrections_revision"] == 10 and sidecar_of(first)["corrections_revision"] == 0
    assert listed() == with_video, listed()
    # The chapters are the newest video's; of one archive, where that is asked.
    assert games.run("list", game, "--format", "chapters", "--player", "home:17", "--archive", ARCHIVE).stdout == (
        "0:00 Shift 1 of 3\n0:23 Shift 3 of 3\n")
    result = games.run("list", game, "--format", "chapters", "--player", "home:17", "--archive", "another.mp4")
    assert result.returncode == MISSING and result.stdout == "" and result.stderr == (
        f"hstream-shifts list: home:17 has no video in {shifts} that was cut from another.mp4: `hstream-shifts video` "
        "cuts one\n"), result
    result = games.run("list", game, "--format", "chapters", "--player", "home:4")
    assert result.returncode == MISSING and result.stderr == (
        f"hstream-shifts list: home:4 has no video in {shifts}: `hstream-shifts video` cuts one\n"), result
    # Times of a player no video would hold a shift of, and of one the list does not hold.
    result = games.run("list", game, "--format", "times", "--player", "home:22")
    assert result.returncode == REFUSED and result.stdout == "" and result.stderr.endswith(
        "hstream-shifts list: home:22 has no shift a video of his holds\n"), result
    result = games.run("list", game, "--format", "times", "--player", "home:44")
    assert result.returncode == MISSING and result.stderr.endswith(
        "hstream-shifts list: the list imported-first holds no player home:44\n"), result
    result = games.run("list", game, "--player", "home:44")
    assert result.returncode == MISSING and result.stdout == "" and result.stderr.endswith(
        "hstream-shifts list: the list imported-first holds no player home:44\n"), result
    result = games.run("list", game, "--format", "times", "--player", "home:17", "--archive", "another.mp4")
    assert result.returncode == MISSING and result.stderr.endswith(
        "hstream-shifts list: another.mp4 is not in the game directory\n"), result

    # What the new views of `list` do not take.
    usage = f"Usage: hstream-shifts {LIST} [--no-wait] [--follow-stdin]\n"
    for arguments, said in (
            ((game, "--player", "17"), "--player is SIDE:NUMBER, such as home:17"),
            ((game, "--player", "home:17", "--player", "home:4"), "--player is given twice"),
            ((game, "--review", "0"), "--review is how many shifts to show: a number from 1 to 999999"),
            ((game, "--review", "ten"), "--review is how many shifts to show: a number from 1 to 999999"),
            ((game, "--review", "-5"), "--review is how many shifts to show: a number from 1 to 999999"),
            ((game, "--review", "1000000"), "--review is how many shifts to show: a number from 1 to 999999"),
            ((game, "--review", ""), "--review is how many shifts to show: a number from 1 to 999999"),
            ((game, "--review", "5", "--player", "home:17"),
             "--review shows the game's shifts to look at: it goes with neither --player nor --json"),
            ((game, "--review", "5", "--json"),
             "--review shows the game's shifts to look at: it goes with neither --player nor --json"),
            ((game, "--json", "--player", "home:17"), "--json prints the whole list's summary: it goes without --player"),
            ((game, "--format", "csv", "--player", "home:17"), "--format is times or chapters"),
            ((game, "--format", "times"),
             "--format prints one player's clips or chapters: name him with --player SIDE:NUMBER"),
            ((game, "--archive", ARCHIVE), "--archive goes with --format"),
            ((game, "--player", "home:17", "--archive", ARCHIVE), "--archive goes with --format"),
            ((game, "--format", "times", "--player", "home:17", "--archive", ""),
             "--archive names a file of the game directory"),
            ((game, "--game-id", "game-a"), "--game-id goes with --format times"),
            ((game, "--format", "chapters", "--player", "home:17", "--game-id", "game-a"),
             "--game-id goes with --format times")):
        result = games.run("list", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts list: {said}\n" + usage, (arguments, result.stderr)
    assert games.run("list", game, "--review", "999999").returncode == DONE


# A detector's document of the minute `video` is tested on: one player with a sure shift, a shift under the
# bar and two candidates.
REVIEW_DOCUMENT = {
    "game": "a-game-of-some-name", "clock": "archive_seconds", "solver": "made-up-1.0",
    "teams": {"A": {"told_apart_by": "a made-up rule", "skaters": ["5", "17"], "goalies_not_predicted": ["31"],
                    "discovered_not_on_roster": [], "listed_but_replaced": [], "never_read": []},
              "B": {"told_apart_by": "a made-up rule", "skaters": ["8"], "goalies_not_predicted": [],
                    "discovered_not_on_roster": [], "listed_but_replaced": [], "never_read": []}},
    "players": [
        {"team": "A", "number": "17",
         "shifts": [{"start": 10.0, "end": 25.0, "confidence": 0.93, "inferred": False, "reads": 7, "review": False,
                     "votes": 2.8, "posterior": 0.91},
                    {"start": 30.0, "end": 36.0, "confidence": 0.6, "inferred": False, "reads": 2, "review": True,
                     "votes": 2.0, "posterior": 0.7}],
         "candidates": [{"start": 44.0, "end": 50.0, "decoder": "presence", "confidence": 0.38, "reads": 0,
                         "posterior": 0.6},
                        {"start": 2.0, "end": 6.0, "decoder": "paths", "confidence": 0.2, "reads": 1,
                         "posterior": 0.2}]},
        {"team": "A", "number": "5",
         "shifts": [{"start": 0.0, "end": 58.0, "confidence": 0.976, "inferred": False, "reads": 15}], "candidates": []},
        {"team": "B", "number": "8", "shifts": [], "candidates": []},
    ],
    "unnamed": [], "play": [[0.0, 60.0]], "periods": [[0.0, 60.0]],
}


def review_files(games, maker):
    """What a person is shown to look at: `list --review`, and a review file with the candidates beside the
    shifts; a candidate is answered by its number."""
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    result = games.run("import", game, "--name", "detected", games.file("detected.json", json.dumps(REVIEW_DOCUMENT)),
                       "--format", "list", "--clock", "archive", "--archive", ARCHIVE, "--teams", "A=home,B=away")
    assert result.returncode == DONE, result
    shifts = game / "shifts"
    introduced = f"list imported-detected, archive {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"
    times = f"times are positions in {ARCHIVE}\n"

    # The shifts to look at, the least sure first; beside them the candidates, the surest first.
    result = games.run("list", game, "--review", "5")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (
        "imported-detected: 1 of 1 shift for review, the least sure first\n"
        "  home:17     2  period 1  00:00:30.000  00:00:06.000  0.60  2 reads   imported, for review\n"
        "2 of 2 candidates, the surest first: what one decoder shows and the vote drops\n"
        "  home:17    c2  period 1  00:00:44.000  00:00:06.000  0.38  0 reads   shown by presence\n"
        "  home:17    c1  period 1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths\n" + times), result.stdout
    assert games.run("list", game, "--review=1").stdout == (
        "imported-detected: 1 of 1 shift for review, the least sure first\n"
        "  home:17     2  period 1  00:00:30.000  00:00:06.000  0.60  2 reads   imported, for review\n"
        "1 of 2 candidates, the surest first: what one decoder shows and the vote drops\n"
        "  home:17    c2  period 1  00:00:44.000  00:00:06.000  0.38  0 reads   shown by presence\n" + times)
    seventeen = "home:17 in imported-detected: 2 shifts, on ice 00:00:21.000, in play 00:00:21.000, 1 to review"
    assert games.run("list", game, "--player", "home:17").stdout == (
        seventeen + ", 2 candidates\n"
        "     1  period 1  00:00:10.000  00:00:15.000  0.93  7 reads   imported\n"
        "     2  period 1  00:00:30.000  00:00:06.000  0.60  2 reads   imported, for review\n"
        "    c1  period 1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths\n"
        "    c2  period 1  00:00:44.000  00:00:06.000  0.38  0 reads   shown by presence\n" + times)
    assert "  17  2 shifts, on ice 00:00:21.000, in play 00:00:21.000, 1 to review, 2 candidates\n" in games.run(
        "list", game).stdout

    # The review file: the shift under the bar, which his video holds too, and both candidates, each a chapter
    # and a row of the sidecar. A candidate's title says what a correction names it by.
    review = shifts / video_name(17, form="-review")
    result = games.run("video", game, "--player", "home:17", "--only-uncertain", "--dry-run")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout.startswith(
        introduced +
        "home:17: 1 of 2 shifts and 2 of 2 candidates: 1 not for review\n"
        "  candidate c1: one decoder shows him 00:05:02.000 to 00:05:06.000, shown from 00:05:00.000 for 00:00:11.000, "
        "at 00:00:00.000 of the video\n"
        "  shift 2: on the ice 00:05:30.000 to 00:05:36.000, shown from 00:05:27.000 for 00:00:14.000, at 00:00:11.000 "
        "of the video, imported\n"
        "  candidate c2: one decoder shows him 00:05:44.000 to 00:05:50.000, shown from 00:05:41.000 for 00:00:14.000, "
        f"at 00:00:25.000 of the video\nhome:17: would write {review}: 00:00:39.000 of video in 2 ranges, "), result.stdout
    result = games.run("video", game, "--player", "home:17", "--only-uncertain")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert said_and_progress(result.stdout)[0] == (
        introduced + "home:17: 1 of 2 shifts and 2 of 2 candidates: 1 not for review\n"
        f"home:17: wrote {review}: 00:00:39.000 of video in 2 ranges, {review.stat().st_size} bytes{EARLY}\n"), result.stdout
    assert chapters(review) == [(0, "Candidate c1 · Period 1 · 00:00:00 · 0.20"),
                                (110000000, "Shift 2 of 2 · Period 1 · 00:00:27 · 0.60"),
                                (250000000, "Candidate c2 · Period 1 · 00:00:41 · 0.38")], chapters(review)
    sidecar = sidecar_of(review)
    assert (sidecar["form"], sidecar["duration_ms"]) == ("review", 39000), sidecar
    assert sidecar["ranges"] == [{"start_ms": 300000, "end_ms": 311000, "at_ms": 0},
                                 {"start_ms": 327000, "end_ms": 355000, "at_ms": 11000}], sidecar["ranges"]
    assert sidecar["clips"] == [{"shift": 2, "id": "shift:home:17:330", "period": 1, "stay_ms": [330000, 336000],
                                 "range": 1, "at_ms": 11000,
                                 "title": "Shift 2 of 2 · Period 1 · 00:00:27 · 0.60"}], sidecar["clips"]
    assert sidecar["candidates"] == [
        {"candidate": 1, "id": "candidate:home:17:302", "period": 1, "span_ms": [302000, 306000], "range": 0, "at_ms": 0,
         "title": "Candidate c1 · Period 1 · 00:00:00 · 0.20"},
        {"candidate": 2, "id": "candidate:home:17:344", "period": 1, "span_ms": [344000, 350000], "range": 1,
         "at_ms": 25000, "title": "Candidate c2 · Period 1 · 00:00:41 · 0.38"}], sidecar["candidates"]
    assert list(sidecar)[-2:] == ["clips", "candidates"], list(sidecar)
    # A player's video shows no candidate, and its sidecar names none.
    first = shifts / video_name(17)
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    assert "candidates" not in sidecar_of(first) and [clip["shift"] for clip in sidecar_of(first)["clips"]] == [1, 2]
    assert len(chapters(first)) == 2, chapters(first)

    # A candidate is taken through the review file by its number: an on over its span. The review file is out
    # of date, since it shows a candidate that is answered; his video is, since it lacks the new shift.
    result = games.run("correct", game, "--video", review.name, "--confirm", "c2")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    lines = result.stdout.splitlines()
    assert lines[:2] == [
        f"candidate c2 of {review.name}: home:17 from 00:05:44.000 to 00:05:50.000 of the game, 6.000 s, confidence "
        "0.38: confirmed",
        "home:17: 3 shifts, on ice 00:00:27.000, in play 00:00:27.000, 1 to review, 1 candidate"], result.stdout
    assert sorted(lines[2:]) == [f"out of date: {review.name}", f"out of date: {first.name}"], result.stdout
    # The other is refused through the list: an off over its time, which is no shift's. Its number did not move.
    result = games.run("correct", game, "--player", "home:17", "--drop", "c1")
    assert result.returncode == DONE and result.stdout == (
        "candidate c1 of home:17 in the list imported-detected: from 00:05:02.000 to 00:05:06.000 of the game, 4.000 s, "
        "confidence 0.20: not his\n"
        "home:17: 3 shifts, on ice 00:00:27.000, in play 00:00:27.000, 1 to review\n"), result
    document = json.loads((game / "_hockeymon" / "shifts" / "corrections.json").read_text())
    assert [(row["kind"], row.get("scope"), row["start_ms"], row["end_ms"]) for row in document["statements"]] == [
        ("on", None, 344000, 350000), ("off", "span", 302000, 306000)], document
    # Both are answered: neither is shown again, and the new shift is one of his.
    assert games.run("list", game, "--review", "5").stdout == (
        "imported-detected: 1 of 1 shift for review, the least sure first\n"
        "  home:17     2  period 1  00:00:30.000  00:00:06.000  0.60  2 reads   imported, for review\n" + times)
    assert games.run("list", game, "--player", "home:17").stdout.splitlines()[:4] == [
        "home:17 in imported-detected: 3 shifts, on ice 00:00:27.000, in play 00:00:27.000, 1 to review",
        "     1  period 1  00:00:10.000  00:00:15.000  0.93  7 reads   imported",
        "     2  period 1  00:00:30.000  00:00:06.000  0.60  2 reads   imported, for review",
        "     3  period 1  00:00:44.000  00:00:06.000  1.00            added"]
    # The next review file is of the shift alone, and has no candidates in its sidecar.
    second = shifts / video_name(17, 2, form="-review")
    result = games.run("video", game, "--player", "home:17", "--only-uncertain")
    assert result.returncode == DONE and (
        "home:17: 1 of 3 shifts: 2 not for review\n" in result.stdout) and "candidates" not in sidecar_of(second), result
    # A candidate cannot be named in a video that shows none, and the first review file still holds c1.
    result = games.run("correct", game, "--video", second.name, "--confirm", "c1")
    assert result.returncode == REFUSED and result.stderr.endswith(
        f"hstream-shifts correct: {second.name} holds no candidate c1: it holds no candidate\n"), result
    # Under another bar another shift is for review: the value is the baseline's.
    high = games.config(shift_baseline(changed=(("review", "below"), "0.95")))
    assert games.run("list", game, "--review", "5", config=high).stdout.splitlines()[0] == (
        "imported-detected: 2 of 2 shifts for review, the least sure first")
    result = games.run("video", game, "--player", "home:17", "--only-uncertain", "--dry-run", config=high)
    assert result.returncode == DONE and "home:17: 2 of 3 shifts: 1 not for review\n" in result.stdout, result

    # A candidate with no play in it gives nobody time on the ice: in a list that carries play it is shown after
    # the others, however sure it is, and its line says so. Here play ends 40 s in, before the surer candidate.
    idle = games.new()
    document = dict(REVIEW_DOCUMENT, play=[[0.0, 40.0]], periods=[[0.0, 40.0]])
    result = games.run("import", idle, "--name", "detected", games.file("idle.json", json.dumps(document)), "--format",
                       "list", "--clock", "archive", "--archive", ARCHIVE, "--archive-start", "300", "--teams",
                       "A=home,B=away")
    assert result.returncode == DONE, result
    result = games.run("list", idle, "--review", "5")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout.splitlines()[2:] == [
        "2 of 2 candidates, the surest first, the 1 with no play in them last: what one decoder shows and the vote drops",
        "  home:17    c1  period 1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths",
        "  home:17    c2            00:00:44.000  00:00:06.000  0.38  0 reads   shown by presence, no play in it",
        times.rstrip("\n")], result.stdout
    assert games.run("list", idle, "--review", "1").stdout.splitlines()[2:] == [
        "1 of 2 candidates, the surest first, the 1 with no play in them last: what one decoder shows and the vote drops",
        "  home:17    c1  period 1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths",
        times.rstrip("\n")]
    assert games.run("list", idle, "--player", "home:17").stdout.splitlines()[3:5] == [
        "    c1  period 1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths",
        "    c2            00:00:44.000  00:00:06.000  0.38  0 reads   shown by presence, no play in it"]


def own_team(games, maker):
    """`video --own`: every dressed skater of the side the game's roster calls the owner's."""
    game = video_game(games, maker)
    shifts = game / "shifts"
    before = tree(game)
    result = games.run("video", game, "--own")
    assert result.returncode == MISSING and result.stdout == INTRODUCED, result
    assert result.stderr == ("hstream-shifts video: the game has no roster, which says whose videos --own cuts: "
                             "`hstream-shifts roster GAME --set SIDE=LIST --own SIDE` types one\n"), result.stderr
    assert tree(game) == before
    assert games.run("roster", game, "--set", "home=4,17,22,g31,x9,44", "--set", "away=9").returncode == DONE
    result = games.run("video", game, "--own")
    assert result.returncode == MISSING and result.stderr == (
        "hstream-shifts video: the game's roster does not say which side is the owner's: `hstream-shifts roster GAME "
        "--own SIDE` does\n"), result
    assert games.run("roster", game, "--own", "home").returncode == DONE
    # The roster's four dressed skaters: one with a shift, one with two, one whose only shift is uncertain,
    # and one the list does not hold. The goalie and the player who is not dressed are not asked for.
    result = games.run("video", game, "--own", "--dry-run")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    lines = result.stdout.splitlines()
    assert [line for line in lines if not line.startswith("  shift ")][:1] == [INTRODUCED.rstrip("\n")], lines
    said = [line.split(": would write ")[0] for line in lines if not line.startswith("  shift ")]
    assert said == [INTRODUCED.rstrip("\n"), "home:4: 1 of 1 shift", "home:4", "home:17: 2 of 3 shifts: 1 left out as uncertain",
                    "home:17",
                    "home:22 has no shift to cut: of 1 shift, 1 left out as uncertain, which --include-uncertain takes",
                    "home:44 has no shift"], said
    result = games.run("video", game, "--own")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert said_and_progress(result.stdout)[0].splitlines()[-1] == (
        "2 videos written, 0 current, 2 players with nothing to cut"), result.stdout
    assert sorted(os.listdir(shifts)) == sorted(
        [video_name(4), video_name(4) + ".hstream-shift-video.json", video_name(17),
         video_name(17) + ".hstream-shift-video.json"]), os.listdir(shifts)
    # The owner's side is the roster's word: the other side's skater, once it is that.
    assert games.run("roster", game, "--own", "away").returncode == DONE
    result = games.run("video", game, "--own", "--dry-run")
    assert result.returncode == DONE and "away:9: 1 of 1 shift\n" in result.stdout and "home:" not in result.stdout, result
    # With the review file of each: `--own --only-uncertain`.
    assert games.run("roster", game, "--own", "home").returncode == DONE
    result = games.run("video", game, "--own", "--only-uncertain", "--dry-run")
    assert result.returncode == DONE and "home:17: 1 of 3 shifts: 2 not for review\n" in result.stdout and (
        "home:22: 1 of 1 shift\n" in result.stdout), result.stdout
    # `list` checks the list against the roster: who is listed and has no shift, who is marked as not dressed
    # and has one, who has one and is not listed.
    assert games.run("roster", game, "--set", "home=4,22,x17,44").returncode == DONE
    result = games.run("list", game)
    assert result.returncode == DONE, result
    checks = result.stdout[result.stdout.index("to check"):]
    assert checks == (f"to check (times are positions in {ARCHIVE})\n"
                      "  home:44 is on the roster and has no shift\n"
                      "  home:17 is on the roster as not dressed and has a shift\n"
                      "  home:17: shifts 1 and 2 are 15.000 s apart\n"
                      "  home:17: shifts 2 and 3 are 11.000 s apart\n"), checks
    assert games.run("roster", game, "--set", "home=4,17", "--set", "away=").returncode == DONE
    checks = games.run("list", game).stdout
    assert ("  home:22 has a shift and is not on the roster\n" in checks) and "away:9" not in checks, checks
    # A dry run's plan is its result (`video_dry_run_output`), and a roster's skater without a shift is a line of
    # it like any other: two of them, into an output that takes the plan's first line alone.
    assert games.run("roster", game, "--set", "home=44,45").returncode == DONE
    result = games.run("video", game, "--own", "--dry-run")
    assert (result.returncode, result.stdout, result.stderr) == (
        DONE, INTRODUCED + "home:44 has no shift\nhome:45 has no shift\n", ""), result

    def as_long_as_the_first_line():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (len(INTRODUCED), len(INTRODUCED)))

    into = games.root / "own-plan.txt"
    with open(into, "wb") as file:
        result = subprocess.run([str(games.tool), "video", str(game), "--own", "--dry-run"], stdout=file,
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=games.environment(None),
                                timeout=60, preexec_fn=as_long_as_the_first_line, text=True)
    assert (result.returncode, result.stderr) == (
        FAILED, "hstream-shifts video: cannot write the plan to the standard output: File too large\n"), result
    assert into.read_text() == INTRODUCED, into.read_text()
    # A roster whose own side has no dressed skater, and one that does not read.
    assert games.run("roster", game, "--set", "home=g31,x9").returncode == DONE
    result = games.run("video", game, "--own")
    assert result.returncode == MISSING and result.stderr == (
        "hstream-shifts video: the game's roster lists no dressed skater of its own side, home\n"), result
    roster = game / "_hockeymon" / "shifts" / "roster.json"
    roster.write_text("{")
    result = games.run("video", game, "--own")
    assert result.returncode == FAILED and result.stderr.startswith(
        f"hstream-shifts video: {roster}: is not JSON: byte "), result
    # A player's video does not read the roster: one that is damaged stops only what asks it.
    assert games.run("video", game, "--player", "home:4", "--dry-run").returncode == DONE
    # `list` checks against it, and says that it cannot be read.
    result = games.run("list", game)
    assert result.returncode == FAILED and result.stdout == "" and result.stderr.startswith(
        f"hstream-shifts list: {roster}: is not JSON: byte "), result


def video_states(games, maker):
    """A video is current where `video` would write it again as it is: `list` and `correct` ask the cut's own plan."""
    game = video_game(games, maker,
                      "side,number,start,end\nhome,17,10,25\nhome,17,56,58\nhome,4,30,40\naway,17,30,40\n")
    shifts = game / "shifts"
    first = shifts / video_name(17)
    # Once it is imported the list says where its own archive begins: the archive's sidecar is not asked again,
    # by `video` or by what tells a video's state.
    (game / (ARCHIVE + ".hstream-archive.json")).unlink()
    assert games.run("video", game, "--player", "home:17", "--player", "home:4").returncode == DONE
    # The other side's 17 has no video: home:17's says nothing of him.
    shown = games.run("list", game).stdout
    assert ", video current\n" in shown.split("away\n")[0] and "video" not in shown.split("away\n")[1], shown
    assert ".mp4: " not in games.run("list", game, "--player", "away:17").stdout

    def state(player="17"):
        result = games.run("list", game)
        assert result.returncode == DONE, result
        line = next(line for line in result.stdout.splitlines() if line.startswith(f"  {player} "))
        return line.rsplit(", ", 1)[1], result.stderr

    def correct(*arguments):
        result = games.run("correct", game, *arguments)
        return result.returncode, result.stdout, result.stderr

    assert state() == ("video current", "") and state("4") == ("video current", ""), state()
    listed, corrected = "hstream-shifts list:" + TRUST, "hstream-shifts correct:" + TRUST
    # A stay that grows past the archive's last picture is the same cut: the video stays current, `correct`
    # names no video, and `video` writes nothing.
    assert correct("--player", "home:17", "--on", "00:05:58-00:06:30", "--clock", "game") == (
        DONE,
        "home:17 on the ice from 00:05:58.000 to 00:06:30.000 of the game, 32.000 s\n"
        "home:17: 2 shifts, on ice 00:00:49.000\n", ""), correct("--undo")
    assert state() == ("video current", listed), state()
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == DONE and f"home:17: current: {first}\n" in result.stdout, result
    assert games.run("list", game, "--player", "home:17").stdout.endswith(f"{first.name}: current\n")
    # He left earlier, at a time between two pictures: the video is out of date, and the one cut then, which
    # ends with the picture that is on the screen when he leaves, is current as soon as it is cut.
    code, out, errors = correct("--player", "home:17", "--off", "00:05:20.010-00:05:25", "--clock", "game")
    assert (code, errors) == (DONE, corrected) and out.endswith(f"out of date: {first.name}\n"), (code, out, errors)
    assert state() == ("video out of date", listed), state()
    second = shifts / video_name(17, 2)
    result = games.run("video", game, "--player", "home:17")
    assert result.returncode == DONE and f"home:17: wrote {second}: " in result.stdout, result
    # The picture that begins at 00:05:20.000 is the last one before he leaves at 00:05:20.010, and it is on the
    # screen until 00:05:20.033.
    ranges = sidecar_of(second)["ranges"]
    assert ranges[0]["end_ms"] == 320033, ranges
    assert state() == ("video current", listed), state()
    result = games.run("list", game, "--player", "home:17")
    assert result.stdout.splitlines()[-2:] == [f"{first.name}: out of date", f"{second.name}: current"], result
    # A span that leaves pieces too short to stand takes the shift with it: the times a clipper takes are the
    # list's as the corrections leave it, and what is taken on trust is said there too.
    assert games.run("list", game, "--format", "times", "--player", "home:4").stdout == "00:00:27 00:00:45\n"
    code, out, errors = correct("--player", "home:4", "--off", "00:05:32-00:05:38", "--clock", "game")
    assert code == DONE, (code, out, errors)
    result = games.run("list", game, "--format", "times", "--player", "home:4")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr.startswith(listed) and result.stderr.endswith(
        "hstream-shifts list: home:4 has no shift a video of his holds\n"), result.stderr
    assert correct("--undo")[0] == DONE

    # Taken back, the first video is the cut of now again and the second is not; `list` speaks of the newest.
    code, out, errors = correct("--undo")
    assert (code, errors) == (DONE, corrected), (code, out, errors)
    assert out.splitlines()[-2:] == [f"current again: {first.name}", f"out of date: {second.name}"], out
    assert state() == ("video out of date", listed), state()
    # The other player's video was never spoken of.
    assert state("4") == ("video current", listed), state("4")

    # Without the archive a cut cannot be planned: the videos are not checked, and that is said once.
    archive = game / ARCHIVE
    archive.rename(game / "elsewhere.mp4")
    why = (f"hstream-shifts {{}}: whether the videos cut from {ARCHIVE} are current is not checked: {ARCHIVE} is "
           "not in the game directory\n")
    word, errors = state()
    assert (word, errors) == ("video not checked", listed + why.format("list")), (word, errors)
    assert state("4")[0] == "video not checked", state("4")
    result = games.run("list", game, "--player", "home:17")
    assert result.returncode == DONE and result.stdout.splitlines()[-2:] == [
        f"{first.name}: not checked", f"{second.name}: not checked"], result
    assert result.stderr == listed + why.format("list"), result.stderr
    code, out, errors = correct("--redo")
    assert code == DONE and "out of date" not in out and "current again" not in out, (code, out)
    assert errors == corrected + why.format("correct"), errors
    (game / "elsewhere.mp4").rename(archive)
    assert state() == ("video current", listed), state()
    # A video that was cut from another archive of the list's run, which nothing but its name ties to the run:
    # what tells its state knows the game's id as `video` does, and with it where that archive begins.
    mobile = "game-a-program_mobile_output-with-audio-3.mp4"
    subprocess.run([str(maker), "h264", str(game / mobile), "1800", "index-first"], check=True, timeout=60)
    result = games.run("video", game, "--player", "home:4", "--archive", mobile)
    assert result.returncode == DONE and "home:4: wrote " in result.stdout, result
    assert state("4") == ("video current", listed), state("4")
    # Named by a point, a game has no id to read: its videos are not checked, and that is said.
    result = games.run("list", ".", cwd=game)
    assert result.returncode == DONE and result.stdout.count(", video not checked\n") == 2, result
    assert result.stderr == listed + "".join(
        f"hstream-shifts list: whether the videos cut from {name} are current is not checked: the game's id cannot be "
        "read from its directory, and the archives are named by it\n" for name in (mobile, ARCHIVE)), result.stderr
    # A game without a video asks nothing of an archive.
    for video in sorted(shifts.iterdir()):
        video.unlink()
    archive.rename(game / "elsewhere.mp4")
    result = games.run("list", game)
    assert (result.returncode, result.stderr) == (DONE, listed) and "video" not in result.stdout, result


def correction_corners(games, maker):
    """Whom `correct` speaks of and how often, which list it reads through a video, what a video is named by,
    and what ends its wait."""
    game = games.new()
    assert games.run("import", game, "--name", "first", games.file("shifts.csv", CORRECT_TABLE), "--format", "table",
                     "--clock", "game").returncode == DONE

    def correct(*arguments, of=game, **options):
        result = games.run("correct", of, *arguments, **options)
        return result.returncode, result.stdout.splitlines(), result.stderr

    # A command of several statements for one player says what is left of him once, and so does its undo.
    code, out, errors = correct("--player", "home:22", "--same-as", "home:17")
    assert (code, errors) == (DONE, ""), (code, out, errors)
    assert out[0] == "home:22 on the ice for the 2 shifts a video of home:17 holds" and len(out) == 2, out
    assert out[1] == "home:22: 2 shifts, on ice 00:01:18.000", out
    code, out, errors = correct("--undo")
    assert code == DONE and out == [
        "took back action 1, 2 statements:",
        "  home:22 on the ice from 00:00:10.000 to 00:00:25.000",
        "  home:22 on the ice from 00:01:40.000 to 00:02:40.000",
        "home:22: 1 shift, on ice 00:00:08.000, video holds 0: 1 uncertain, 1 to review"], out
    # The same number on the other side is another player: both are spoken of, by the command and by its undo.
    code, out, errors = correct("--player", "home:17", "--give", "1", "--to", "away:17")
    assert code == DONE and len(out) == 3 and out[0].endswith(": given to away:17"), out
    assert out[1].startswith("home:17: 4 shifts, ") and out[2] == "away:17: 1 shift, on ice 00:00:15.000", out
    code, out, errors = correct("--undo")
    assert code == DONE and len(out) == 5 and out[0] == "took back action 2, 2 statements:", out
    assert out[3].startswith("home:17: 4 shifts, ") and out[4] == "away:17: no shifts", out

    # `--review N` shows N shifts of the four that are for review.
    assert games.run("list", game, "--review", "2").stdout.splitlines() == [
        "imported-first: 2 of 4 shifts for review, the least sure first",
        "  home:22     1  00:00:20.000  00:00:08.000  0.20            imported, not in the video, for review",
        "  home:17     2  00:00:40.000  00:00:05.000  0.40            imported, not in the video, for review",
        "times are game time"]
    # What a video of his would not hold is said by kind: the uncertain ones, then the dropped.
    code, out, errors = correct("--player", "home:17", "--drop", "1")
    assert code == DONE and out[1] == ("home:17: 4 shifts, on ice 00:01:35.000, read 68%, 1 without a read, video "
                                       "holds 1: 2 uncertain, 1 dropped, 3 to review"), out
    assert correct("--undo")[0] == DONE

    # A stop ends the wait for another shift command, and nothing is written.
    shifts = game / "_hockeymon" / "shifts"
    before = (shifts / "corrections.json").read_text()
    lock = os.open(shifts / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    try:
        for number in (signal.SIGINT, signal.SIGTERM):
            waiting = games.start("correct", game, "--redo")
            wait_until(lambda: handles(waiting.pid, number), "the tool to set its handlers")
            time.sleep(0.3)
            waiting.send_signal(number)
            try:
                said, errors = waiting.communicate(timeout=20)
            except subprocess.TimeoutExpired:
                waiting.kill()
                raise AssertionError("a stop must end the wait for the shift lock") from None
            assert waiting.returncode == STOPPED and said == "", (number, waiting.returncode, said, errors)
            assert errors.splitlines()[-1] == "hstream-shifts correct: stopped; nothing was written", errors
    finally:
        os.close(lock)
    assert (shifts / "corrections.json").read_text() == before

    # A goalie of the list is said to be one.
    keeper = games.new()
    result = games.run("import", keeper, "--name", "detected", games.file("detected.json", json.dumps(REVIEW_DOCUMENT)),
                       "--format", "list", "--clock", "archive", "--archive", ARCHIVE, "--archive-start", "300",
                       "--teams", "A=home,B=away")
    assert result.returncode == DONE, result
    code, out, errors = correct("--player", "home:31", "--on", "00:05:10-00:05:20", "--clock", "game", of=keeper)
    assert (code, errors) == (DONE, ""), (code, out, errors)
    assert out == ["home:31 on the ice from 00:05:10.000 to 00:05:20.000 of the game, 10.000 s",
                   "home:31: goalie, 1 shift, on ice 00:00:10.000, in play 00:00:10.000"], out
    assert games.run("list", keeper, "--player", "home:31").stdout.splitlines()[0] == (
        "home:31 in imported-detected: goalie, 1 shift, on ice 00:00:10.000, in play 00:00:10.000")

    # Of two keys that are missing in two blocks of the baseline, the first is the one that is said.
    for block, removed in ((("correct", "drop_share"), "    long_shift_seconds: 300\n"),
                           (("video", "tail_seconds"), "    minimum_piece_seconds: 6\n")):
        config = games.config(shift_baseline(without=block).replace(removed, ""))
        result = games.run("list", keeper, config=config)
        assert result.returncode == CONFIGURATION and result.stderr == (
            f"hstream-shifts list: shifts.{block[0]}.{block[1]} is missing (the baseline is {config}/baseline.yaml)\n"
        ), result.stderr
    # Something holds the game's admission: `correct` asks again for the baseline's poll interval, then gives up.
    quick = games.config(shift_baseline().replace("poll_interval_ms: 1000", "poll_interval_ms: 300"))
    admission = os.open(keeper / "_hockeymon" / ".game-operation.lock", os.O_RDWR)
    fcntl.flock(admission, fcntl.LOCK_EX)
    began = time.monotonic()
    result = games.run("correct", keeper, "--undo", config=quick)
    took = time.monotonic() - began
    os.close(admission)
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts correct: the game's admission stayed busy for 300 ms: something is "
                             "changing the game's settings. Try again\n"), result.stderr
    assert 0.3 <= took < 30, took
    # Corrections that do not read are no corrections to apply: `list` and `correct` stop, and the file stays.
    damaged = keeper / "_hockeymon" / "shifts" / "corrections.json"
    kept = damaged.read_bytes()
    damaged.write_text("{")
    for command in (("list", keeper), ("list", keeper, "--player", "home:17"), ("correct", keeper, "--undo")):
        result = games.run(*command)
        assert result.returncode == FAILED and result.stdout == "" and damaged.read_text() == "{", (command, result)
        assert result.stderr.startswith(f"hstream-shifts {command[0]}: ") and str(damaged) in result.stderr, result.stderr
    damaged.write_bytes(kept)

    # A video is named by its name under GAME/shifts or by a path, also one that is relative to where the
    # command runs: a video that was moved away with its sidecar is still a video a person watched.
    game = video_game(games, maker)
    first = game / "shifts" / video_name(17)
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    moved = game.parent / "moved-away"
    moved.mkdir()
    sidecar = first.name + ".hstream-shift-video.json"
    (moved / sidecar).write_bytes((game / "shifts" / sidecar).read_bytes())
    code, out, errors = correct("--video", f"{moved.name}/{first.name}", "--drop", "3", of=game, cwd=game.parent)
    assert (code, errors) == (DONE, ""), (code, out, errors)
    assert out[0].startswith(f"shift 3 of {first.name}: home:17 from 00:05:56.000 to 00:05:58.000") and (
        out[-1] == f"out of date: {first.name}"), out
    code, out, errors = correct("--undo", of=game)
    assert code == DONE and out[-1] == f"current again: {first.name}", out

    # Through a video the list is the one the video was cut from, where the command names none and the game still
    # has it: here the game has two lists, between which nothing else chooses.
    table = games.file("second.csv", "side,number,start,end\nhome,17,12,25\nhome,17,56,58\n")
    assert games.run("import", game, "--name", "second", table, "--format", "table", "--clock", "archive",
                     "--archive", ARCHIVE).returncode == DONE
    assert games.run("list", game).returncode == REFUSED
    trust = "hstream-shifts correct:" + TRUST
    code, out, errors = correct("--video", first.name, "--drop", "1", of=game)
    assert (code, errors) == (DONE, trust) and out[1].startswith("home:17: 3 shifts, "), (code, out, errors)
    # A list the command names is the one it reads, and a run's number is no list's name.
    code, out, errors = correct("--video", first.name, "--drop", "3", "--shifts", "imported-second", of=game)
    assert (code, errors) == (DONE, trust.replace("imported-first", "imported-second")), (code, out, errors)
    assert out[1].startswith("home:17: 2 shifts, "), out
    code, out, errors = correct("--video", first.name, "--confirm", "1", "--run", "3", of=game)
    assert code == MISSING and out == [], (code, out, errors)
    # A command is taken back whichever list it is read through, also one its statement changes nothing in:
    # the second list has no number 22.
    code, out, errors = correct("--player", "home:22", "--drop", "1", "--shifts", "imported-first", of=game)
    assert code == DONE and out[0].endswith(": dropped"), (code, out, errors)
    code, out, errors = correct("--undo", "--shifts", "imported-second", of=game)
    assert code == DONE and out[0].startswith("took back action ") and out[-1] == "home:22: no shifts", (code, out)
    statements = game / "_hockeymon" / "shifts" / "corrections.json"
    assert json.loads(statements.read_text())["statements"][-1]["void"]
    code, out, errors = correct("--redo", "--shifts", "imported-second", of=game)
    assert code == DONE and out[0].startswith("brought back action "), (code, out, errors)
    assert "void" not in json.loads(statements.read_text())["statements"][-1]
    assert correct("--undo", "--shifts", "imported-second", of=game)[0] == DONE
    # A sidecar whose video is gone is no video to cut again: it is not named, by `correct` or by `list`. Number
    # 4's video is current until his shift is dropped, and would be named then if it stood there.
    fourth = game / "shifts" / video_name(4)
    assert games.run("video", game, "--player", "home:4", "--shifts", "imported-first").returncode == DONE
    assert games.run("list", game, "--player", "home:4", "--shifts", "imported-first").stdout.splitlines()[-1] == (
        f"{fourth.name}: current")
    fourth.unlink()
    code, out, errors = correct("--player", "home:4", "--drop", "1", "--shifts", "imported-first", of=game)
    assert code == DONE and out[0].endswith(": dropped") and len(out) == 2, out
    assert fourth.name not in games.run("list", game, "--player", "home:4", "--shifts", "imported-first").stdout
    first.unlink()
    code, out, errors = correct("--video", first.name, "--drop", "1", "--shifts", "imported-first", of=game)
    assert code == DONE and not any("current" in line or "out of date" in line for line in out), out
    assert first.name not in games.run("list", game, "--player", "home:17", "--shifts", "imported-first").stdout
    assert not re.search(", video (current|out of date|not checked)$",
                         games.run("list", game, "--shifts", "imported-first").stdout, re.M)
    # Once the game no longer has the video's list, the game's choice is asked: the one list that is left.
    (game / "_hockeymon" / "shifts" / "imported-first.json").unlink()
    code, out, errors = correct("--video", first.name, "--confirm", "1", of=game)
    assert (code, errors) == (DONE, trust.replace("imported-first", "imported-second")), (code, out, errors)

    # The corrections are saved and the flush of their directory fails after them: the step that makes their
    # name last through a power cut. They are there, whole, and the inventory lists them: the command says so,
    # says what its word did and what is left of the player, and fails.
    path = game / "_hockeymon" / "shifts" / "corrections.json"
    before = json.loads(path.read_text())
    result = unflushed(games, game, "correct", game, "--player", "home:17", "--off", "00:05:20-00:05:22", "--clock",
                       "game")
    out, after = result.stdout.splitlines(), json.loads(path.read_text())
    assert result.returncode == FAILED, result
    assert result.stderr.splitlines()[-1] == f"hstream-shifts correct: {left_unflushed(path)}", result.stderr
    assert out[:1] == ["home:17 not on the ice from 00:05:20.000 to 00:05:22.000 of the game, 2.000 s"], out
    assert len(out) == 2 and out[1].startswith("home:17: "), out
    assert after["revision"] == before["revision"] + 1, (before["revision"], after["revision"])
    assert after["statements"][:-1] == before["statements"] and after["statements"][-1]["start_ms"] == 320000, after
    assert tree(path.parent / "work") == [], tree(path.parent / "work")
    listed = [row for row in inventory(game) if row[0].endswith("/corrections.json")]
    assert listed == [("_hockeymon/shifts/corrections.json", "file", "saved-state", "shifts")], inventory(game)
    # So with an undo: the word is taken back, and the command says which. Told no more than that it failed, a
    # person takes back a second one.
    result = unflushed(games, game, "correct", game, "--undo")
    out = result.stdout.splitlines()
    assert result.returncode == FAILED, result
    assert out[:2] == [f"took back action {after['statements'][-1]['action']}, 1 statement:",
                       "  home:17 not on the ice from 00:05:20.000 to 00:05:22.000"], out
    assert result.stderr.splitlines()[-1] == f"hstream-shifts correct: {left_unflushed(path)}", result.stderr
    undone = json.loads(path.read_text())
    assert undone["statements"][-1]["void"] and undone["revision"] == after["revision"] + 1, undone
    assert [statement.get("void", False) for statement in undone["statements"][:-1]] == [
        statement.get("void", False) for statement in before["statements"]], "one action is taken back"

    # The corrections are saved and the game's inventory cannot be refreshed after them: said, and the status
    # is a failure, with the statement where it is and what is left of the player still printed.
    count = len(json.loads(path.read_text())["statements"])
    (game / "_hockeymon" / ".manifest.lock").unlink()
    (game / "_hockeymon" / ".manifest.lock").mkdir()
    code, out, errors = correct("--player", "home:17", "--off", "00:05:12-00:05:14", "--clock", "game", of=game)
    assert code == FAILED and len(json.loads(path.read_text())["statements"]) == count + 1, (code, out, errors)
    assert errors.splitlines()[-1].startswith("hstream-shifts correct: the corrections are saved, but the game's "
                                              "inventory could not be refreshed: "), errors
    assert out[0] == "home:17 not on the ice from 00:05:12.000 to 00:05:14.000 of the game, 2.000 s", out
    assert out[1].startswith("home:17: "), out
    # Where the flush fails and the inventory cannot be refreshed, both are said, each in its line.
    result = unflushed(games, game, "correct", game, "--player", "home:17", "--off", "00:05:30-00:05:32", "--clock",
                       "game")
    errors = result.stderr.splitlines()
    assert result.returncode == FAILED and len(json.loads(path.read_text())["statements"]) == count + 2, result
    assert errors[-2] == f"hstream-shifts correct: {left_unflushed(path)}", errors
    assert errors[-1].startswith("hstream-shifts correct: the corrections are saved, but the game's inventory could "
                                 "not be refreshed: "), errors
    assert result.stdout.startswith("home:17 not on the ice from 00:05:30.000 to 00:05:32.000 of the game, "), result
    # The corrections cannot be written: a failure, and they are as they were.
    if os.geteuid() != 0:
        before = path.read_bytes()
        os.chmod(path.parent, 0o555)
        try:
            code, out, errors = correct("--undo", of=game)
        finally:
            os.chmod(path.parent, 0o755)
        assert code == FAILED and out == [] and path.read_bytes() == before, (code, out, errors)
        assert errors.splitlines()[-1].startswith("hstream-shifts correct: "), errors


def roster_corners(games):
    """What `roster` shows of a roster typed in parts or written by another hand, where its options end, and what
    a save that fails leaves."""
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "roster.json"
    # The own side alone is a roster: its two sides are to come.
    result = games.run("roster", game, "--own", "away", "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (f"saved the roster as revision 1: {path}\n"
                             "roster revision 1, own side away\nhome:\naway:\n"), result.stdout
    assert json.loads(path.read_text())["teams"] == {}, path.read_text()
    # A roster that says no own side says so, and what another source calls a player stands under the sides.
    other = games.new()
    theirs = other / "_hockeymon" / "shifts" / "roster.json"
    result = games.run("roster", other, "--set", "home=4,g31", "--show")
    assert result.returncode == DONE and result.stdout == (
        f"saved the roster as revision 1: {theirs}\nroster revision 1, no own side\nhome: 4,g31\naway:\n"), result
    document = json.loads(theirs.read_text())
    document["teams"]["home"]["players"][0]["known_as"] = {"analyst": "41"}
    document["teams"]["home"]["players"][1]["known_as"] = {"scoresheet": "1", "analyst": "13"}
    document["teams"]["away"] = {"players": [{"number": "9", "known_as": {"scoresheet": "2"}},
                                             {"number": "12", "known_as": {"scoresheet": "21"}}]}
    theirs.write_text(json.dumps(document))
    result = games.run("roster", other, "--show")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == ("roster revision 1, no own side\nhome: 4,g31\naway: 9,12\n"
                             "home, known as: 4 is 41 in the analyst's table, 31 is 1 on the scoresheet, 31 is 13 in "
                             "the analyst's table\n"
                             "away, known as: 9 is 2 on the scoresheet, 12 is 21 on the scoresheet\n"), result.stdout

    # After `--` every word is a plain one: a second plain word is no game directory, and nothing is typed.
    fresh = games.new()
    for words in ((fresh, "--", "--set"), (fresh, "--", "--set=home=5"), (fresh, "--", "--set", "home=5"),
                  ("--", fresh, "--set", "home=5"), ("--", fresh, "--set=home=5")):
        result = games.run("roster", *words)
        assert result.returncode == USAGE and result.stdout == "", (words, result)
        assert result.stderr.startswith("hstream-shifts roster: roster takes a game directory\n"), (words, result.stderr)
        assert not (fresh / "_hockeymon").exists(), words

    # Another game's roster that does not read is no roster to copy from.
    broken = games.new()
    (broken / "_hockeymon" / "shifts").mkdir(parents=True)
    (broken / "_hockeymon" / "shifts" / "roster.json").write_text("{")
    before = path.read_bytes()
    result = games.run("roster", game, "--copy-from", broken)
    assert result.returncode == FAILED and result.stdout == "" and path.read_bytes() == before, result
    assert result.stderr.startswith("hstream-shifts roster: "), result.stderr

    # A stop ends the wait for another shift command, and the roster is not changed.
    lock = os.open(path.parent / ".lock", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    try:
        for number in (signal.SIGINT, signal.SIGTERM):
            waiting = games.start("roster", game, "--set", "home=9")
            wait_until(lambda: handles(waiting.pid, number), "the tool to set its handlers")
            time.sleep(0.3)
            waiting.send_signal(number)
            try:
                said, errors = waiting.communicate(timeout=20)
            except subprocess.TimeoutExpired:
                waiting.kill()
                raise AssertionError("a stop must end the wait for the shift lock") from None
            assert waiting.returncode == STOPPED and said == "", (number, waiting.returncode, said, errors)
            assert errors.splitlines()[-1] == "hstream-shifts roster: stopped; the roster was not changed", errors
    finally:
        os.close(lock)
    assert path.read_bytes() == before

    # The roster cannot be written: a failure, and it is as it was.
    if os.geteuid() != 0:
        os.chmod(path.parent, 0o555)
        try:
            result = games.run("roster", game, "--set", "home=9")
        finally:
            os.chmod(path.parent, 0o755)
        assert result.returncode == FAILED and result.stdout == "" and path.read_bytes() == before, result
        assert result.stderr.startswith("hstream-shifts roster: "), result.stderr
    # The roster is saved and the game's inventory cannot be refreshed after it: said, and the status is a
    # failure, with the roster where it is.
    (game / "_hockeymon" / ".manifest.lock").unlink()
    (game / "_hockeymon" / ".manifest.lock").mkdir()
    result = games.run("roster", game, "--set", "home=9")
    assert result.returncode == FAILED and result.stdout == f"saved the roster as revision 2: {path}\n", result
    assert result.stderr.startswith("hstream-shifts roster: the roster is saved, but the game's inventory could not be "
                                    "refreshed: "), result.stderr
    assert json.loads(path.read_text())["revision"] == 2
    # Where the flush of the roster's directory fails as well, after the roster has its name, both are said, each
    # in its line, and the roster is the one that was typed.
    result = unflushed(games, game, "roster", game, "--set", "home=8")
    errors = result.stderr.splitlines()
    assert result.returncode == FAILED and result.stdout == f"saved the roster as revision 3: {path}\n", result
    assert errors[0] == f"hstream-shifts roster: {left_unflushed(path)}" and len(errors) == 2, errors
    assert errors[1].startswith("hstream-shifts roster: the roster is saved, but the game's inventory could not be "
                                "refreshed: "), errors
    assert json.loads(path.read_text())["teams"]["home"] == {"players": [{"number": "8"}]}, path.read_text()

    # The roster is saved and the flush of its directory fails after it: the step that makes its name last
    # through a power cut. The roster is there, whole, and the inventory lists it: the command says so, prints
    # what it saved, and fails. The same words again find that the roster says them already.
    unsynced = games.new()
    typed = unsynced / "_hockeymon" / "shifts" / "roster.json"
    result = unflushed(games, unsynced, "roster", unsynced, "--set", "home=4,g31", "--own", "home", "--show")
    assert result.returncode == FAILED, result
    assert result.stderr == f"hstream-shifts roster: {left_unflushed(typed)}\n", result.stderr
    assert result.stdout == (f"saved the roster as revision 1: {typed}\n"
                             "roster revision 1, own side home\nhome: 4,g31\naway:\n"), result.stdout
    assert json.loads(typed.read_text())["revision"] == 1 and tree(typed.parent) == [".lock", "roster.json", "work"], (
        tree(typed.parent))
    assert ("_hockeymon/shifts/roster.json", "file", "saved-state", "shifts") in inventory(unsynced), inventory(unsynced)
    result = games.run("roster", unsynced, "--set", "home=4,g31", "--own", "home")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == "the roster says that already: nothing is written\n", result.stdout


def roster_output(games):
    """What `roster GAME` shows is its result: it ends well when all of it is written, and it is stopped as `list`
    is. A command that changes the roster says its lines for whoever reads them, and goes on where nobody does."""
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "roster.json"
    assert games.run("roster", game, "--set", "home=4,17,g31", "--own", "home").returncode == DONE
    shown = b"roster revision 1, own side home\nhome: 4,17,g31\naway:\n"
    stopped = "hstream-shifts roster: stopped before the roster was printed to its end\n"

    def not_written(code):
        return f"hstream-shifts roster: cannot write the roster to the standard output: {os.strerror(code)}\n"

    def run(*words, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(games.tool), "roster", str(game), *words], env=games.environment(None),
                              stderr=subprocess.PIPE, timeout=60, **options)

    for words in ((), ("--show",)):
        whole = run(*words, stdout=subprocess.PIPE)
        assert (whole.returncode, whole.stdout, whole.stderr) == (DONE, shown, b""), (words, whole)
        # An output that takes nothing, as a full disk: the roster is not shown, which is said, and the
        # command fails.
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
                                        (b"x\nqq\n", DONE, shown, "")):
        read_end, write_end = os.pipe()
        os.write(write_end, line)
        result = run("--follow-stdin", stdin=read_end, stdout=subprocess.PIPE)
        os.close(read_end)
        os.close(write_end)
        assert (result.returncode, result.stdout, result.stderr.decode()) == (status, printed, said), (line, result)
    # A line `q` while the output waits, where no signal wakes the tool: it looks for a stop while it waits,
    # and the pipe has none of its text.
    read_end, write_end = full_pipe()
    input_read, input_write = os.pipe()
    process = subprocess.Popen([str(games.tool), "roster", str(game), "--follow-stdin"], env=games.environment(None),
                               stdin=input_read, stdout=write_end, stderr=subprocess.PIPE)
    os.close(write_end)
    os.close(input_read)
    wait_until(lambda: handles(process.pid, signal.SIGTERM) and sleeps(process.pid), "roster to wait for its output")
    os.write(input_write, b"q\n")
    try:
        status = process.wait(timeout=30)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        raise AssertionError("a roster that was asked to stop did not end") from None
    assert (status, process.stderr.read().decode()) == (STOPPED, stopped)
    process.stderr.close()
    os.close(input_write)
    held = b""
    while piece := os.read(read_end, 1 << 16):
        held += piece
    os.close(read_end)
    assert held.strip(b"x") == b"", held[-400:]
    # A command that changes the roster goes on where nobody takes its lines: the roster is saved, with the
    # side that was typed, and the command ends well. So does one that finds nothing to change.
    for expected in (2, 2):
        with open("/dev/full", "wb") as full:
            result = run("--set", "away=9", "--show", stdout=full)
        assert (result.returncode, result.stderr) == (DONE, b""), result
        document = json.loads(path.read_text())
        assert document["revision"] == expected and [player["number"] for player in
                                                     document["teams"]["away"]["players"]] == ["9"], document


def list_corners(games, maker):
    """`list --format times` and `--format chapters` past what a minute of archive shows by itself, and what a line
    says of a shift or a candidate in lists that lack a period, a read, play or an origin."""
    # Two clips that whole seconds make touch are one line; a list by its name; a run that has no list.
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    times = games.file("times.txt", "00:00:10 00:00:20.4\n00:00:20.6 00:00:30\n00:00:40 00:00:45\n")
    base = ("--format", "times", "--player", "home:17", "--clock", "archive", "--archive", ARCHIVE, "--archive-start",
            "5:00")
    assert games.run("import", game, "--name", "clips", times, *base).returncode == DONE
    asked = ("list", game, "--format", "times", "--player", "home:17")
    result = games.run(*asked)
    assert (result.returncode, result.stdout) == (DONE, "00:00:10 00:00:30\n00:00:40 00:00:45\n"), result
    assert games.run(*asked, "--run", "3").returncode == MISSING
    other = games.file("other.txt", "00:00:50 00:00:55\n")
    assert games.run("import", game, "--name", "other", other, *base).returncode == DONE
    assert games.run(*asked).returncode == REFUSED
    assert games.run(*asked, "--shifts", "imported-other").stdout == "00:00:50 00:00:55\n"
    assert games.run(*asked, "--shifts", "imported-clips").stdout == "00:00:10 00:00:30\n00:00:40 00:00:45\n"

    # A directory that is named otherwise than its game: the game's id says which archives are of the list's own
    # run, and so begin where the list's archive does. Here the run's other archive has nothing that states its
    # start, so without the id nothing says where it begins.
    elsewhere = games.new("somewhere-else")
    subprocess.run([str(maker), "h264", str(elsewhere / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    mobile = "game-a-program_mobile_output-with-audio-3.mp4"
    subprocess.run([str(maker), "h264", str(elsewhere / mobile), "1800", "index-first"], check=True, timeout=60)
    result = games.run("import", elsewhere, "--name", "clips", times, *base, "--game-id", "game-a")
    assert result.returncode == DONE, result
    asked = ("list", elsewhere, "--format", "times", "--player", "home:17", "--archive", mobile)
    result = games.run(*asked, "--game-id", "game-a")
    assert (result.returncode, result.stdout) == (DONE, "00:00:10 00:00:30\n00:00:40 00:00:45\n"), result
    result = games.run(*asked)
    assert result.returncode != DONE and result.stdout == "", result

    # Twenty minutes of archive: a clip past a thousand seconds keeps its seconds, and one that ends where the
    # archive does ends there.
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "36000", "index-first"], check=True, timeout=60)
    late = games.file("late.txt", "00:17:00 00:17:10.4\n00:19:50 00:20:00\n")
    assert games.run("import", game, "--name", "late", late, *base).returncode == DONE
    result = games.run("list", game, "--format", "times", "--player", "home:17")
    assert (result.returncode, result.stdout) == (DONE, "00:17:00 00:17:11\n00:19:50 00:20:00\n"), result

    # `--review N` with a number of two digits: ten of twelve.
    game = games.new()
    twelve = "side,number,start,end,confidence\n" + "".join(f"home,{n},{10 * n},{10 * n + 5},0.4\n" for n in range(1, 13))
    assert games.run("import", game, "--name", "twelve", games.file("twelve.csv", twelve), "--format", "table",
                     "--clock", "game").returncode == DONE
    lines = games.run("list", game, "--review", "10").stdout.splitlines()
    assert lines[0] == "imported-twelve: 10 of 12 shifts for review, the least sure first" and len(lines) == 12, lines
    assert lines[10].startswith("  home:10 ") and lines[11] == "times are game time", lines

    # Of the archives of the list's run the times are positions in the first kind the baseline names, as a video
    # is cut from it: this list was imported from the mobile copy, and the run's 4K archive stands beside it.
    game = games.new()
    for name in (ARCHIVE, mobile):
        subprocess.run([str(maker), "h264", str(game / name), "1800", "index-first"], check=True, timeout=60)
    assert games.run("import", game, "--name", "clips", times, "--format", "times", "--player", "home:17", "--clock",
                     "archive", "--archive", mobile, "--archive-start", "5:00").returncode == DONE
    result = games.run("list", game, "--format", "times", "--player", "home:17")
    assert (result.returncode, result.stdout) == (DONE, "00:00:10 00:00:30\n00:00:40 00:00:45\n"), result
    assert result.stderr == ("hstream-shifts list: the clips of home:17 in the list imported-clips as positions in "
                             f"{ARCHIVE}, which begins at 00:05:00.000 of the game (person)\n"), result.stderr

    # A video of more than an hour: a chapter past the hour is H:MM:SS, and the first chapter stands at the
    # video's start wherever its clip begins. The video's sidecar is the index, so a sidecar says it.
    game = video_game(games, maker)
    first = game / "shifts" / video_name(17)
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    sidecar = sidecar_of(first)
    sidecar["duration_ms"] = 4000000
    sidecar["ranges"] = [{"start_ms": 307000, "end_ms": 4307000, "at_ms": 0}]
    sidecar["clips"][0].update({"range": 0, "at_ms": 3000})
    for at_ms, said in ((3540000, "59:00"), (3600000, "1:00:00"), (3725000, "1:02:05")):
        sidecar["clips"][1].update({"range": 0, "at_ms": at_ms})
        Path(str(first) + ".hstream-shift-video.json").write_text(json.dumps(sidecar))
        result = games.run("list", game, "--format", "chapters", "--player", "home:17")
        assert (result.returncode, result.stdout) == (DONE, f"0:00 Shift 1 of 3\n{said} Shift 3 of 3\n"), result

    # What `list` says of a player's video is said of his newest video that is no review file, also where a
    # review file was cut after it: a candidate that is refused ends the review file and leaves his video.
    game = games.new()
    subprocess.run([str(maker), "h264", str(game / ARCHIVE), "1800", "index-first"], check=True, timeout=60)
    (game / (ARCHIVE + ".hstream-archive.json")).write_text('{"schema": 1, "start_time_ms": 300000}\n')
    assert games.run("import", game, "--name", "detected", games.file("detected.json", json.dumps(REVIEW_DOCUMENT)),
                     "--format", "list", "--clock", "archive", "--archive", ARCHIVE, "--teams",
                     "A=home,B=away").returncode == DONE
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    time.sleep(1.1)
    assert games.run("video", game, "--player", "home:17", "--only-uncertain").returncode == DONE
    copy, review = video_name(17), video_name(17, form="-review")
    result = games.run("correct", game, "--player", "home:17", "--drop", "c1")
    assert result.returncode == DONE and result.stdout.splitlines()[2:] == [f"out of date: {review}"], result
    line = next(line for line in games.run("list", game).stdout.splitlines() if line.startswith("  17 "))
    assert line.endswith(", video current"), line
    assert games.run("list", game, "--player", "home:17").stdout.splitlines()[-2:] == [
        f"{copy}: current", f"{review}: out of date"]
    # One candidate is left, and is counted as one, by `list` and by the review file's plan.
    assert games.run("list", game, "--review", "5").stdout.splitlines()[2] == (
        "1 of 1 candidate, the surest first: what one decoder shows and the vote drops")
    result = games.run("video", game, "--player", "home:17", "--only-uncertain", "--dry-run")
    assert result.returncode == DONE and "home:17: 1 of 2 shifts and 1 of 1 candidate: 1 not for review\n" in (
        result.stdout), result
    # An archive is named by a name.
    result = games.run("list", game, "--format", "times", "--player", "home:17", "--archive", "")
    assert result.returncode == USAGE and result.stderr.startswith(
        "hstream-shifts list: --archive names a file of the game directory\n"), result

    # Six skaters at once in two stretches of play: counted in play, and said so.
    game = games.new()
    document = json.loads(json.dumps(REVIEW_DOCUMENT))
    document["play"], document["periods"] = [[0.0, 20.0], [30.0, 50.0]], [[0.0, 50.0]]
    document["teams"]["A"]["skaters"] = ["1", "2", "3", "4", "5", "6"]
    document["players"] = [
        {"team": "A", "number": number, "candidates": [],
         "shifts": [{"start": 0.0, "end": 50.0, "confidence": 0.95, "inferred": False, "reads": 5}]}
        for number in ("1", "2", "3", "4", "5", "6")]
    result = games.run("import", game, "--name", "crowd", games.file("crowd.json", json.dumps(document)), "--format",
                       "list", "--clock", "archive", "--archive", ARCHIVE, "--archive-start", "300", "--teams",
                       "A=home,B=away")
    assert result.returncode == DONE, result
    assert games.run("list", game).stdout.splitlines()[-2:] == [
        f"to check (times are positions in {ARCHIVE})",
        "  home: more than 5 skaters named in 2 stretches of play, 00:00:40.000 in all; the longest from 00:00:00.000 "
        "to 00:00:20.000; 6 at most"]

    # A shift with one read, a candidate without a count of reads, and spans that lie in no period.
    game = games.new()
    document = json.loads(json.dumps(REVIEW_DOCUMENT))
    document["periods"] = [[8.0, 40.0]]
    document["players"][0]["shifts"][1]["reads"] = 1
    del document["players"][0]["candidates"][0]["reads"]
    result = games.run("import", game, "--name", "detected", games.file("detected.json", json.dumps(document)),
                       "--format", "list", "--clock", "archive", "--archive", ARCHIVE, "--archive-start", "300",
                       "--teams", "A=home,B=away")
    assert result.returncode == DONE, result
    times = f"times are positions in {ARCHIVE}"
    assert games.run("list", game, "--player", "home:17").stdout.splitlines()[1:] == [
        "     1  period 1  00:00:10.000  00:00:15.000  0.93  7 reads   imported",
        "     2  period 1  00:00:30.000  00:00:06.000  0.60  1 read    imported, for review",
        "    c1            00:00:02.000  00:00:04.000  0.20  1 read    shown by paths",
        "    c2            00:00:44.000  00:00:06.000  0.38            shown by presence", times]
    # The same list without play, written by another hand: no line speaks of play, and a candidate is a candidate.
    path = game / "_hockeymon" / "shifts" / "imported-detected.json"
    written = json.loads(path.read_text())
    for member in ("play", "play_source", "periods"):
        written.pop(member, None)
    path.write_text(json.dumps(written))
    result = games.run("list", game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout.splitlines() == [
        "home:17 in imported-detected: 2 shifts, on ice 00:00:21.000, 1 to review, 2 candidates",
        "     1  00:00:10.000  00:00:15.000  0.93  7 reads   imported",
        "     2  00:00:30.000  00:00:06.000  0.60  1 read    imported, for review",
        "    c1  00:00:02.000  00:00:04.000  0.20  1 read    shown by paths",
        "    c2  00:00:44.000  00:00:06.000  0.38            shown by presence", times], result.stdout
    assert games.run("list", game, "--review", "5").stdout.splitlines()[2] == (
        "2 of 2 candidates, the surest first: what one decoder shows and the vote drops")
    # And without a statement of where its archive begins: its times are game time, and are said to be.
    del written["clock"]["origin_ns"], written["clock"]["origin_source"]
    path.write_text(json.dumps(written))
    result = games.run("list", game, "--player", "home:17")
    assert result.returncode == DONE and result.stdout.splitlines()[1:] == [
        "     1  00:05:10.000  00:00:15.000  0.93  7 reads   imported",
        "     2  00:05:30.000  00:00:06.000  0.60  1 read    imported, for review",
        "    c1  00:05:02.000  00:00:04.000  0.20  1 read    shown by paths",
        "    c2  00:05:44.000  00:00:06.000  0.38            shown by presence", "times are game time"], result.stdout


def list_views(games, maker):
    """Each view of `list` prints its result as the default view does: it fails where the text cannot be written,
    and it stops before it prints. What a view says on the way, of an archive or a video, stands before that."""
    game = video_game(games, maker)
    assert games.run("video", game, "--player", "home:17").returncode == DONE
    stopped = "hstream-shifts list: stopped before the list was printed to its end"
    not_written = f"hstream-shifts list: cannot write the list to the standard output: {os.strerror(errno.ENOSPC)}"

    def run(*words, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(games.tool), "list", str(game), *words], env=games.environment(None),
                              stderr=subprocess.PIPE, timeout=60, **options)

    for view in (("--player", "home:17"), ("--review", "5"), ("--format", "times", "--player", "home:17"),
                 ("--format", "chapters", "--player", "home:17")):
        whole = run(*view, stdout=subprocess.PIPE)
        assert whole.returncode == DONE and whole.stdout, (view, whole)
        # An output that takes nothing, as a full disk.
        with open("/dev/full", "wb") as full:
            result = run(*view, stdout=full)
        assert (result.returncode, result.stderr.decode().splitlines()[-1:]) == (FAILED, [not_written]), (view, result)
        # The end of a followed input is a stop, seen before anything is printed.
        result = run(*view, "--follow-stdin", stdout=subprocess.PIPE)
        assert (result.returncode, result.stdout, result.stderr.decode().splitlines()[-1:]) == (
            STOPPED, b"", [stopped]), (view, result)


def list_checks(games):
    """What `list` asks a person to check, and what it says of a detected list."""
    game = games.new()
    shifts = game / "_hockeymon" / "shifts"
    # Six home skaters at once for fifty seconds, one of them on for a thousand, with a guess of four seconds.
    table = ("side,number,start,end,confidence,inferred\n"
             "home,5,0,1000,0.9,false\nhome,5,2000,2004,0.9,true\nhome,11,100,160,,\nhome,12,100,160,,\n"
             "home,13,100,160,,\nhome,14,100,160,,\nhome,15,100,150,,\naway,9,0,10,,\n")
    assert games.run("import", game, "--name", "first", games.file("shifts.csv", table), "--format", "table",
                     "--clock", "game").returncode == DONE
    made = json.loads((shifts / "imported-first.json").read_text())["created_utc"]
    players = ("  5   2 shifts, on ice 00:16:44.000, read 99%, 1 without a read, video holds 1: 1 uncertain, "
               "1 to review\n"
               "  11  1 shift, on ice 00:01:00.000\n"
               "  12  1 shift, on ice 00:01:00.000\n"
               "  13  1 shift, on ice 00:01:00.000\n"
               "  14  1 shift, on ice 00:01:00.000\n"
               "  15  1 shift, on ice 00:00:50.000\n"
               "away\n"
               "  9   1 shift, on ice 00:00:10.000\n")
    crowded = ("  home: more than 5 skaters named in 1 stretch, 00:00:50.000 in all; the longest from 00:01:40.000 to "
               "00:02:30.000; 6 at most\n")
    result = games.run("list", game)
    assert (result.returncode, result.stderr) == (DONE, ""), result
    # The share of his time that a read supports is rounded down: 1000 of 1004 seconds are not all of it.
    assert result.stdout == (f"imported-first: game game-a, imported from a table, made {made}\n"
                             "an interval is a stay on the ice\n"
                             "home\n" + players +
                             "to check (times are game time)\n" + crowded +
                             "  home:5: shift 1 lasts 00:16:40.000\n"), result.stdout
    # What is long, and how soon is soon, are the baseline's.
    config = games.config(shift_baseline(changed=(("review", "long_shift_seconds"), "1000.001")))
    assert "lasts" not in games.run("list", game, config=config).stdout
    config = games.config(shift_baseline(changed=(("review", "long_shift_seconds"), "50")))
    assert games.run("list", game, config=config).stdout.endswith(
        crowded + "  home:5: shift 1 lasts 00:16:40.000\n  home:11: shift 1 lasts 00:01:00.000\n"
        "  home:12: shift 1 lasts 00:01:00.000\n  home:13: shift 1 lasts 00:01:00.000\n"
        "  home:14: shift 1 lasts 00:01:00.000\n  home:15: shift 1 lasts 00:00:50.000\n")
    config = games.config(shift_baseline(changed=(("video", "merge_gap_seconds"), "1000.001")))
    assert "  home:5: shifts 1 and 2 are 1000.000 s apart\n" in games.run("list", game, config=config).stdout
    # A goalie by the roster is no skater of the count.
    assert games.run("roster", game, "--set", "home=5,11,12,13,14,g15").returncode == DONE
    assert "more than 5 skaters" not in games.run("list", game).stdout
    # A person's word removes the crowd as well: number 15 was not on.
    assert games.run("roster", game, "--set", "home=5,11,12,13,14,15").returncode == DONE
    assert crowded in games.run("list", game).stdout
    assert games.run("correct", game, "--player", "home:15", "--drop", "1").returncode == DONE
    assert "more than 5 skaters" not in games.run("list", game).stdout

    # A detected list says how its sides' sweaters were told apart, as a colour; that its archive was paired
    # on a person's word; and it records the roster it was made with, by the hash of the roster's numbers.
    detected = json.loads((shifts / "imported-first.json").read_text())
    roster_hash = hashlib.sha256(
        ("hstream-shift-roster-numbers-v1\n" + "".join(
            f"home {number} skater dressed\n"
            for number in sorted(["5", "11", "12", "13", "14", "15"]))).encode()).hexdigest()
    detected["source"] = {
        "kind": "detected", "database": "game-a_telemetry-3.db", "run_id": "run-a", "sample_count": 300000,
        "archive": {"name": ARCHIVE, "route": "program_4k", "pairing": "asserted"},
        "generator": {"revision": "made-up", "solver": "made-up-1.0", "play_model": "play-v1", "scanner": 1,
                      "roster_sha256": roster_hash}}
    detected["clock"] = {"origin_ns": 300000000000, "origin_source": "launch.start-time-ns"}
    detected["teams"] = {"home": {"decided_by": "reads", "matched_numbers": 6, "sweater_rgb": [200, 160, 40]},
                         "away": {"matched_numbers": 1, "sweater_rgb": [16, 32, 255]}}
    (shifts / "shifts-3.json").write_text(json.dumps(detected))
    result = games.run("list", game)
    assert result.returncode == DONE, result
    lines = result.stdout.splitlines()
    assert lines[0].startswith("shifts-3: game game-a, detected in run run-a of game-a_telemetry-3.db, made "), lines
    assert lines[2] == f"the archive {ARCHIVE} begins at 00:05:00.000 of the game (launch.start-time-ns)", lines
    assert lines[4] == "home: sweaters #c8a028, told apart by reads" and "away: sweaters #1020ff" in lines, lines
    # The corrections are the game's, so the shift a person dropped is dropped in this list too, and the
    # roster's skater then has none. The roster is the one the list was made with: its hash is over numbers,
    # roles and dressed marks alone.
    assert lines[3] == "corrections: 1 statement applies", lines
    assert lines[-4:] == [
        f"to check (times are positions in {ARCHIVE})",
        f"  the archive {ARCHIVE} was paired with the run on a person's word, not by its name",
        "  home:15 is on the roster and has no shift",
        "  home:5: shift 1 lasts 00:16:40.000"], lines
    assert games.run("roster", game, "--own", "home").returncode == DONE
    assert "the roster's numbers" not in games.run("list", game).stdout
    assert games.run("roster", game, "--set", "home=15,14,13,12,11,5").returncode == DONE
    assert "the roster's numbers" not in games.run("list", game).stdout
    # Another number, a goalie's mark or a dressed mark makes it another roster.
    for side in ("home=5,11,12,13,14,15,16", "home=5,11,12,13,14,g15", "home=5,11,12,13,14,x15", "home=5,11,12,13,14"):
        assert games.run("roster", game, "--set", side).returncode == DONE
        assert "  the roster's numbers changed since this list was made with them\n" in games.run(
            "list", game).stdout, side
    # A game without a roster is not asked about one, whatever its list records.
    roster_file = shifts / "roster.json"
    kept = roster_file.read_bytes()
    roster_file.unlink()
    assert "the roster's numbers" not in games.run("list", game).stdout
    roster_file.write_bytes(kept)
    assert "the roster's numbers" in games.run("list", game).stdout
    # A list that records no roster asks nothing of it.
    del detected["source"]["generator"]["roster_sha256"]
    (shifts / "shifts-3.json").write_text(json.dumps(detected))
    assert "the roster's numbers" not in games.run("list", game).stdout

    # A list that says how its cameras were synchronized gives the corrections that with the next command, and
    # from then on the two clocks are compared: nothing is taken on trust, and nothing is said of it.
    detected["clock"].update({"frame_rate": [60000, 1001], "left_offset_ns": 0, "right_offset_ns": 16683333})
    (shifts / "shifts-3.json").write_text(json.dumps(detected))
    trust = (" the game's corrections and the list shifts-3 state nothing of their clocks that can be compared: that "
             "they are on one clock is taken on trust\n")
    assert games.run("list", game).stderr == "hstream-shifts list:" + trust
    result = games.run("correct", game, "--player", "home:5", "--off", "00:00:10-00:00:20", "--clock", "game")
    assert (result.returncode, result.stderr) == (DONE, "hstream-shifts correct:" + trust), result
    assert json.loads((shifts / "corrections.json").read_text())["clock"] == {
        "frame_rate": [60000, 1001], "left_offset_ns": 0, "right_offset_ns": 16683333}
    result = games.run("list", game)
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert games.run("correct", game, "--undo").stderr == ""
    # A list whose cameras are a frame and more apart from that is on another clock: nothing of it is shown.
    detected["clock"]["right_offset_ns"] = 50000000
    (shifts / "shifts-3.json").write_text(json.dumps(detected))
    result = games.run("list", game)
    assert result.returncode == REFUSED and result.stdout == "", result
    assert result.stderr.startswith("hstream-shifts list: the list is on another clock than the game's corrections "
                                    "were made on: right_offset_ns is 50000000 in the list and 16683333 in the "
                                    "corrections"), result.stderr


# ---- scan: a made-up run, an archive whose pictures are drawn here, and a stand-in for the number reader.

PICTURE_WIDTH, PICTURE_HEIGHT = 640, 360
SCAN_RUN = "0f000000-0000-4000-8000-00000000000a"
# 59.94 pictures a second, the rate the play model was fitted on: 900 pictures are a quarter of a minute.
RATE = (60000, 1001)
PICTURES = 900
SCAN_ARCHIVE = "game-a-program_4k_output-with-audio-3.mp4"
SCAN_DATABASE = "game-a_telemetry-3.db"
# The launch a run archives: no scoreboard, nothing drawn, the Program picture cropped.
LAUNCH = ("schema: hstream-run-configuration-v1\n"
          "launch:\n"
          "  start-time-ns: 171000000000\n"
          "resolved:\n"
          "  pipeline:\n"
          "    hmplaycropper:\n"
          "      show-scoreboard: 0\n"
          "      no-crop: 0\n"
          "      plot-play-tracking: 0\n"
          "      plot-player-tracking: 0\n"
          "      output-width: 1280\n"
          "      output-height: 720\n"
          "    hmstitcher:\n"
          "      left-frame-offset-ns: 18227309\n"
          "      right-frame-offset-ns: 0\n")
# A launch as the AMD launcher archives it: the settings as its layers were merged, and the layers, the
# structural defaults among them. Its cropper's section states one of the keys above, show-scoreboard, and none
# of the switches: that launcher resolves those from the canonical switches when it starts. Nothing drawn, the
# Program picture cropped, no scoreboard.
AMD_LAUNCH = ("schema: hstream-run-configuration-v1\n"
              "launch:\n"
              "  start-time-ns: 171000000000\n"
              "  first-sample-time-ns: 171000000000\n"
              "input-layers:\n"
              "  defaults:\n"
              "    plot:\n"
              "      plot_individual_player_tracking: false\n"
              "resolved:\n"
              "  plot:\n"
              "    debug_play_tracker: false\n"
              "    plot_individual_player_tracking: false\n"
              "    plot_moving_boxes: false\n"
              "  apply_camera:\n"
              "    crop_output_image: true\n"
              "  pipeline:\n"
              "    hmplaycropper:\n"
              "      show-scoreboard: 0\n"
              "    hmstitcher:\n"
              "      left-frame-offset-ns: \"18227309\"\n"
              "      right-frame-offset-ns: \"0\"\n")
# The Program camera of every sample, on a canvas of 2560 by 720: the picture shows it at half its size.
CAMERA = (0.0, 0.0, 1280.0, 720.0)
# The player whose number the pictures show, 17: he stands still. His box is placed so that the torso band,
# from 0.15 to 0.85 of its width, is the picture's columns 60 to 316, two columns for each of the 128 the
# reader resizes a band to. In the canvas the box is twice as large.
SWEATER = ((60.5 - 0.15 * 256 / 0.7) * 2, 60.0, 2 * 256 / 0.7, 600.0)
MOVERS = 5


def stand_in(table, name="reader"):
    """One of the graphs that stand in for the number reader's model, out of the reader's own test table.

    The graph answers, for each of a band's three colour planes, the first 95 values of its top row times 16:
    the brightest column of the red plane is the first token, of the green plane the second, of the blue
    plane the third. Token 0 ends a number and tokens 1 to 10 are the digits 0 to 9.
    """
    found = re.search(r'SHIFT_READER_STAND_IN\("%s", "([0-9a-f]{64})", (\d+),((?:\s*"[^"]*")+)\)' % name, table)
    data = bytes(int(code, 8) for code in re.findall(r"\\([0-7]{3})", found.group(3)))
    assert len(data) == int(found.group(2)) and hashlib.sha256(data).hexdigest() == found.group(1), name
    return data


def sweater_picture():
    """One picture: ice, and the standing player's box in black with three stripes over its whole height.

    The stripes are the number 17 as the stand-in reads it in the torso band: blue in the band's column 0
    (the third token ends the number), red in column 2 (the first token is the digit 1) and green in column
    8 (the second is the digit 7). Each is two pixels wide and begins at an even pixel, where the colour
    of a 4:2:0 picture has its samples.
    """
    row = bytearray(bytes((231, 235, 239)) * PICTURE_WIDTH)
    ice = bytes(row)
    row[6 * 3:372 * 3] = bytes(3) * (372 - 6)
    for column, colour in ((0, (0, 0, 255)), (2, (255, 0, 0)), (8, (0, 255, 0))):
        at = (60 + 2 * column) * 3
        row[at:at + 6] = bytes(colour) * 2
    return ice * 30 + bytes(row) * 300 + ice * (PICTURE_HEIGHT - 330)


def encoded(path, pictures):
    """An archive of that many pictures, every one a key picture, where this host's ffmpeg makes one."""
    encoder = shutil.which("ffmpeg")
    if encoder is None:
        return None
    command = [encoder, "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24",
               "-s", f"{PICTURE_WIDTH}x{PICTURE_HEIGHT}", "-r", f"{RATE[0]}/{RATE[1]}", "-i", "-", "-an",
               "-c:v", "libx264", "-preset", "ultrafast", "-crf", "10", "-bf", "0", "-g", "1", "-keyint_min", "1",
               "-sc_threshold", "0", "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(path)]
    picture = sweater_picture()
    with subprocess.Popen(command, stdin=subprocess.PIPE, stderr=subprocess.DEVNULL) as encoder:
        try:
            for _ in range(pictures):
                encoder.stdin.write(picture)
            encoder.stdin.close()
        except OSError:
            pass
        if encoder.wait(timeout=120) != 0:
            return None
    return path


def sample_ns(sample, rate):
    """The time of a run's sample on the run's clock: sample 1 lies at 0."""
    return (sample - 1) * rate[1] * 1000000000 // rate[0]


def mover(place, sample):
    """A skater who is in the telemetry and in no picture: to and fro over the right half, in 4 seconds."""
    phase = (sample + 37 * place) % 240
    return (800.0 + 3.0 * (phase if phase < 120 else 240 - phase), 40.0 + 100.0 * place, 60.0, 150.0)


def write_run(path, schema, samples, rate=RATE, launch=LAUNCH, run=SCAN_RUN, game_id="game-a", first_camera=1,
              completed=1, camera=CAMERA):
    """A telemetry database as a run publishes one: the shipped schema, one run, its tracks and its launch."""
    database = sqlite3.connect(path)
    if not database.execute("SELECT count(*) FROM sqlite_master").fetchone()[0]:
        database.executescript(schema)
    database.execute("INSERT INTO runs VALUES (?, ?, '2026-12-01T01:25:00Z', 'made-up', '{}', '{}', ?, "
                     "'end-of-stream', ?)", (run, game_id, completed, samples))
    database.execute("INSERT INTO geometries VALUES (?, 1, 2560, 720, 'stitched', 'made-up', NULL, NULL, NULL, "
                     "'identity')", (run,))
    for sample in range(1, samples + 1):
        database.execute("INSERT INTO frames VALUES (?, ?, 0, ?, NULL, NULL, ?, NULL, 0, 1, 1, 0, ?)",
                         (run, sample, sample - 1, sample_ns(sample, rate), MOVERS + 1))
        boxes = [("17", SWEATER, 0.9)] + [(str(31 + place), mover(place, sample), 0.8 - 0.02 * place)
                                         for place in range(MOVERS)]
        database.executemany("INSERT INTO tracks VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 0, '{}')",
                             [(run, sample, ordinal, track, *box, score)
                              for ordinal, (track, box, score) in enumerate(boxes)])
        if sample >= first_camera:
            database.execute("INSERT INTO cameras VALUES (?, ?, 'program', ?, ?, ?, ?)", (run, sample, *camera))
        database.execute("INSERT INTO replay_frames VALUES (?, ?, 0, 0, 2560, 720, 1, 1, 0, 0)", (run, sample))
    if launch is not None:
        database.execute("INSERT INTO config_events VALUES (?, 1, 1, 'run-configuration', 'startup', "
                         "'hstream-run-configuration-v1', 'run-config.yaml', ?)", (run, launch))
    database.commit()
    database.close()
    return path


def changed(text, path, value):
    """A baseline's text with the key at `path` given another value, or taken out with all below it."""
    lines = text.split("\n")
    at, end = -1, len(lines)
    for depth, key in enumerate(path):
        indent = "  " * depth
        found = [index for index in range(at + 1, end) if lines[index].startswith(indent + key + ":")]
        assert found, (path, key)
        at = last = found[0]
        # The key's block ends before the next line that is no deeper and is neither blank nor a comment.
        while last + 1 < end and (not lines[last + 1].strip() or lines[last + 1].lstrip().startswith("#")
                                  or lines[last + 1].startswith(indent + " ")):
            last += 1
        end = last + 1
    lines[at:end] = [] if value is None else ["  " * (len(path) - 1) + path[-1] + ": " + value]
    return "\n".join(lines)


def said(text):
    """What the tool said itself, a line each: without the lines of the libraries it calls, which are ONNX
    Runtime's count of threads and libavcodec's complaints about bytes that are no picture."""
    return [line for line in text.splitlines() if not line.startswith(("ONNX ", "["))]


def progress(text):
    """The progress lines of a scan's output as (stage, done, total), and its other lines."""
    steps, others = [], []
    for line in text.splitlines():
        step = re.fullmatch(r"HSTREAM_SHIFTS stage=(telemetry|scan) done=(\d+) total=(\d+)", line)
        if step:
            steps.append((step.group(1), int(step.group(2)), int(step.group(3))))
        else:
            assert not line.startswith("HSTREAM_SHIFTS"), line
            others.append(line)
    return steps, others


def tables(evidence):
    """Every row of every table of an evidence file, in the order of its keys."""
    database = sqlite3.connect(f"file:{evidence}?mode=ro", uri=True)
    names = [name for (name,) in database.execute("SELECT name FROM sqlite_master WHERE type='table' ORDER BY name")]
    rows = {name: database.execute(f"SELECT * FROM {name} ORDER BY 1, 2").fetchall() for name in names}
    rows["application_id"] = database.execute("PRAGMA application_id").fetchone()[0]
    database.close()
    return rows


def needed_libraries(program):
    """The shared libraries a built program names as needed, read from the file's dynamic section."""
    data = Path(program).read_bytes()
    assert data[:6] == b"\x7fELF\x02\x01", f"{program} is no 64-bit little-endian program"
    (table,) = struct.unpack_from("<Q", data, 0x20)
    size, count = struct.unpack_from("<HH", data, 0x36)
    # Each segment: its type, flags, place in the file, address, physical address, size in the file, in memory.
    segments = [struct.unpack_from("<IIQQQQQ", data, table + index * size) for index in range(count)]

    def in_file(address):
        for kind, _, offset, start, _, length, _ in segments:
            if kind == 1 and start <= address < start + length:
                return offset + address - start
        raise AssertionError(f"{program}: no segment of the file holds address {address}")

    entries = [struct.unpack_from("<qQ", data, offset + at)
               for kind, _, offset, _, _, length, _ in segments if kind == 2 for at in range(0, length, 16)]
    (strings,) = {in_file(value) for tag, value in entries if tag == 5}
    return [data[strings + value:data.index(b"\0", strings + value)].decode() for tag, value in entries if tag == 1]


def loaded_libraries(program):
    """Every shared library the system's loader maps when a program starts, by name: what the program names
    as needed and what those name in turn. The loader lists them and does not start the program."""
    listed = subprocess.run([str(program)], env={**os.environ, "LD_TRACE_LOADED_OBJECTS": "1"}, text=True,
                            capture_output=True, timeout=60, stdin=subprocess.DEVNULL, check=False)
    assert listed.returncode == 0 and " => " in listed.stdout, listed
    return [os.path.basename(line.split()[0]) for line in listed.stdout.splitlines() if line.strip()]


# What a scan loads and no other command is to: the decoder's libraries and the number reader's runtime.
DECODER_OR_READER = re.compile(r"lib(avcodec|avformat|avutil|avfilter|avdevice|swscale|swresample|onnxruntime)")


def program_of(process):
    """The process of the program a running `hstream-shifts scan` started for the scan: its number, or None
    where the tool has not started it yet or it has ended."""
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            parent = int(Path(f"/proc/{entry}/stat").read_text().rsplit(")", 1)[1].split()[1])
            if parent == process.pid and os.readlink(f"/proc/{entry}/exe").endswith("/hstream-shifts-scan"):
                return int(entry)
        except (OSError, IndexError, ValueError):
            continue
    return None


def ended(pid):
    """Whether a process has ended: it is gone, or it waits for whoever has to take its status."""
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] == "Z"
    except OSError:
        return True


class Scans:
    """What the scan cases share: the stand-in reader's file, the made-up run's database, an archive of the
    drawn pictures where this host's ffmpeg encodes one, a directory for the scans' work and a home of the
    test's own, so that no scan looks into the home of whoever runs the test."""

    def __init__(self, games, maker, table):
        self.games = games
        self.maker = maker
        self.root = games.root / "scans"
        self.root.mkdir()
        self.home = self.root / "home"
        self.home.mkdir()
        self.work = self.root / "work"
        self.work.mkdir()
        self.table = table.read_text()
        self.model = self.root / "stand-in.onnx"
        self.model.write_bytes(stand_in(self.table))
        self.database = write_run(self.root / "run.db", games.schema, PICTURES)
        self.archive = encoded(self.root / "archive.mp4", PICTURES)
        self.shipped = (games.shipped / "baseline.yaml").read_text()

    def game(self, name="game-a", number=3, database=None, archive=None):
        """A game that holds the run's database and its 4K Program archive under a run's names."""
        game = self.games.new(name)
        shutil.copyfile(database or self.database, game / f"{name}_telemetry-{number}.db")
        os.link(archive or self.archive, game / f"{name}-program_4k_output-with-audio-{number}.mp4")
        return game

    def baseline(self, *changes):
        """A configuration root whose baseline is the shipped one with keys changed or taken out."""
        text = self.shipped
        for path, value in changes:
            text = changed(text, path, value)
        return self.games.config(text)

    def environment(self, config, model, managed=False):
        environment = {**os.environ, "HM_CONFIG_ROOT": str(config or self.games.shipped), "HOME": str(self.home),
                       "HSTREAM_SHIFT_READER_ONNX": str(self.model if model is None else model)}
        environment.pop("HSTREAM_JOB_MANAGED_RUNTIME", None)
        if managed:
            environment["HSTREAM_JOB_MANAGED_RUNTIME"] = "1" if managed is True else managed
        return environment

    def run(self, *arguments, config=None, model=None, managed=False, more=None, tool=None, **options):
        """Runs the tool, or the program named as `tool`, with `more` added to a scan's environment."""
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(tool or self.games.tool), *map(str, arguments)],
                              env={**self.environment(config, model, managed), **(more or {})}, text=True,
                              capture_output=True, timeout=120, **options)

    def start(self, *arguments, config=None, model=None, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        options.setdefault("stdout", subprocess.PIPE)
        return subprocess.Popen([str(self.games.tool), *map(str, arguments)], env=self.environment(config, model),
                                text=True, stderr=subprocess.PIPE, **options)

    def work_of(self, game):
        """The work directory of a game's scans: each game has its own, as each run has on a host."""
        directory = self.work / game.parent.name
        directory.mkdir(exist_ok=True)
        return directory

    def kept(self, game):
        """The files that scans of a game left in its work directory, without the per-user directory's name."""
        return sorted(path.name for path in self.work_of(game).rglob("*") if path.is_file())

    def per_user(self, game):
        """The per-user directory a scan made in a game's work directory."""
        (directory,) = self.work_of(game).iterdir()
        assert re.fullmatch(r"hstream-shifts-%d-[0-9a-f]{16}" % os.geteuid(), directory.name), directory
        assert stat.S_IMODE(directory.stat().st_mode) == 0o700, oct(directory.stat().st_mode)
        return directory

    def scan(self, game, *more, **options):
        """`scan GAME` with the game's own work directory."""
        return self.run("scan", game, *more, "--work-dir", self.work_of(game), **options)


SCANNED = ("_hockeymon/shifts", "directory", "saved-state", "shifts"), \
    ("_hockeymon/shifts/.lock", "file", "recovery", "shifts"), \
    ("_hockeymon/shifts/shifts-3.evidence", "file", "saved-state", "shifts"), \
    ("_hockeymon/shifts/work", "directory", "temporary", "shifts")
# `scan` says the owner's sentence inside a line of its own: after its name and before what it kept.
SCAN_OWNED = OWNED.strip()


def single(value):
    """A number as an evidence file holds what the scan computes in single precision."""
    return struct.unpack("f", struct.pack("f", value))[0]


def scanning(pictures=60, pairing="name", database=SCAN_DATABASE, archive=SCAN_ARCHIVE):
    """The line a scan says before its long work; how many threads it takes depends on the host."""
    return (r"hstream-shifts scan: scanning %s \(program_4k, paired by %s\) with %s: %d key pictures, "
            r"\d+ threads? reading and [12] decoding" % (re.escape(archive), pairing, re.escape(database), pictures))


def said_only(result, *patterns):
    """Holds what a scan said on its standard error to these lines, each a pattern."""
    lines = said(result.stderr)
    assert len(lines) == len(patterns), (lines, patterns)
    for line, pattern in zip(lines, patterns):
        assert re.fullmatch(pattern, line), (line, pattern)


def refused(result, *lines, status=REFUSED):
    """A scan that did not start: its status, the lines it said, and nothing on its standard output."""
    assert result.returncode == status and result.stdout == "", result
    assert said(result.stderr) == ["hstream-shifts scan: " + line for line in lines], result.stderr


def finished(result, evidence, instants, looks, added, decoded=None, numbers="17:60", first=0, flagged=0,
             status=DONE):
    """Holds what a scan that published said on its standard output, and gives the looks the gate kept.

    `added` is how many instants this run of the command scanned, from instant `first` on, and `decoded` how
    many pictures it decoded for them: every one, unless said otherwise. A scan that only published scanned
    none. `status` is what the command ended with: done, unless a step after the evidence had its name failed.
    """
    assert result.returncode == status, result
    steps, lines = progress(result.stdout)
    assert lines, result
    telemetry = [step for step in steps if step[0] == "telemetry"]
    scan = [step for step in steps if step[0] == "scan"]
    assert steps == telemetry + scan, steps
    # The pass over the telemetry says how far it is from the run's first sample to its last.
    assert telemetry[0][1] == 1 and telemetry[-1][1] == telemetry[-1][2], telemetry
    assert all(step[2] == telemetry[0][2] for step in telemetry), telemetry
    assert sorted(set(step[1] for step in telemetry)) == [step[1] for step in telemetry], telemetry
    if added:
        assert scan[0] == ("scan", first, instants) and scan[-1] == ("scan", instants, instants), scan
        assert sorted(set(step[1] for step in scan)) == [step[1] for step in scan], scan
    else:
        assert scan == [], scan
    head = re.fullmatch(r"scanned (\d+) instants and (\d+) looks, of which the gate kept (\d+): (.+) \((\d+) (kB|MB)\)",
                        lines[0])
    assert head and (int(head.group(1)), int(head.group(2)), head.group(4)) == (instants, looks, str(evidence)), lines
    size = evidence.stat().st_size
    assert head.group(5, 6) == ((str((size + 999) // 1000), "kB") if size < 1000000
                                else (str((size + 500000) // 1000000), "MB")), (lines[0], size)
    kept = int(head.group(3))
    rest = lines[1:]
    if added:
        this = re.fullmatch(r"this run of the command added (\d+) instants in \d+\.\d s: (\d+) pictures decoded "
                            r"\(\d+\.\d s of the decoding threads\), (\d+) bands read \(\d+\.\d s\), (\d+) reads "
                            r"marked as lying where the run drew, 0 answers that were no numbers", rest[0])
        assert this and (int(this.group(1)), int(this.group(2)), int(this.group(4))) == (
            added, added if decoded is None else decoded, flagged), rest
        rest = rest[1:]
    took = re.fullmatch(r"the telemetry took \d+\.\d s, the scan \d+\.\d s, publishing \d+\.\d s; peak memory "
                        r"(\d+\.\d) MB", rest[0])
    # The most memory the process held: megabytes, of which a program that reads pictures holds more than one.
    assert took and float(took.group(1)) > 1.0, rest
    assert rest[1:] == ([f"numbers read, with the looks that read each (1 number): {numbers}"] if numbers else
                        ["no number was read with a confidence of 0.65 or more"]), rest
    return kept


def scans(games, maker, table):
    """`scan` on a made-up run: what it takes and refuses, an evidence file end to end, a scan that is
    stopped and gone on with, and what keeps it from publishing."""
    made = Scans(games, maker, table)
    scan_program(made)
    scan_usage(made)
    scan_configuration(made)
    scan_sources(made)
    if not scan_no_pictures(made):
        print("SKIPPED: this build decodes no picture in software, so `scan` refuses every archive by name: the "
              "scans that read pictures did not run")
        return
    if made.archive is None:
        print("SKIPPED: this host's ffmpeg encodes no H.264 from the pictures the test draws: the scans that read "
              "pictures did not run")
        return
    game, whole = scan_end_to_end(made)
    scan_again(made, game, whole)
    scan_places(made)
    scan_launches(made)
    scan_stopped(made)
    scan_stops_through_the_tool(made)
    scan_publishing(made, whole)
    scan_after_the_name(made, whole)
    scan_readers(made)
    scan_default_work(made, whole)


def scan_usage(made):
    game = made.games.new()
    usage = f"Usage: hstream-shifts {SCAN} [--no-wait] [--follow-stdin]\n"
    takes = "scan takes a game directory"
    number = "--run is the run's number, as its database and its archives carry it"
    pair = "--database FILE and --archive FILE name a pair: give both or neither"
    asserted = "--pairing-asserted goes with --database and --archive: it says the two are of one run"
    start = "--game-start is the game time at which the run begins: [[H:]MM:]SS[.mmm]"
    # The usage is said before the baseline is read: there is none here.
    empty = made.games.root / "no-baseline"
    for arguments, text in (
            ((), takes),
            ((game, game), takes),
            ((game, "--run", "three"), number),
            ((game, "--run", "3.0"), number),
            ((game, "--run="), number),
            ((game, "--run", "1" * 19), number),
            ((game, "--database", "a.db"), pair),
            ((game, "--archive", "a.mp4"), pair),
            ((game, "--run", "3", "--database", "a.db", "--archive", "a.mp4"),
             "--run names the game's run by its number; --database and --archive name its files"),
            ((game, "--pairing-asserted"), asserted),
            ((game, "--run", "3", "--pairing-asserted"), asserted),
            ((game, "--game-start", "soon"), start),
            ((game, "--game-start", "24:00:00.001"), start),
            ((game, "--work-dir"), "--work-dir needs a value"),
            ((game, "--run", "3", "--run=4"), "--run is given twice"),
            ((game, "--fast"), "unknown option --fast"),
            (("/",), "the game's id cannot be read from its directory: give --game-id"),
            ((".",), "the game's id cannot be read from its directory: give --game-id"),
            (("..",), "the game's id cannot be read from its directory: give --game-id")):
        result = made.run("scan", *arguments, config=empty)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts scan: {text}\n" + usage, (arguments, result.stderr)
    for arguments in (("scan", "--help"), ("scan", game, "-h", "--run")):
        result = made.run(*arguments, config=empty)
        assert result.returncode == DONE and result.stdout == usage + SCAN_SUMMARY and result.stderr == "", result
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)


def scan_configuration(made):
    """Every value a scan reads comes from the baseline, and none has a fallback in the tool."""
    game = made.games.new()
    for path, key in ((("shifts",), "shifts.scan.routes"),
                      (("shifts", "scan"), "shifts.scan.routes"),
                      (("shifts", "scan", "routes"), "shifts.scan.routes"),
                      (("shifts", "scan", "minimum_look_interval_ms"), "shifts.scan.minimum_look_interval_ms"),
                      (("shifts", "scan", "warn_below_looks_per_second"), "shifts.scan.warn_below_looks_per_second"),
                      (("shifts", "scan", "refuse_below_looks_per_second"),
                       "shifts.scan.refuse_below_looks_per_second"),
                      (("shifts", "scan", "bands"), "shifts.scan.bands"),
                      (("shifts", "scan", "gate"), "shifts.scan.gate.model"),
                      (("shifts", "scan", "gate", "model"), "shifts.scan.gate.model"),
                      (("shifts", "scan", "gate", "share"), "shifts.scan.gate.share"),
                      (("shifts", "scan", "batch"), "shifts.scan.batch"),
                      (("shifts", "scan", "cpu_fraction"), "shifts.scan.cpu_fraction"),
                      (("shifts", "scan", "maximum_threads"), "shifts.scan.maximum_threads"),
                      (("shifts", "scan", "summary_confidence"), "shifts.scan.summary_confidence"),
                      (("shifts", "play"), "shifts.play.model"),
                      (("shifts", "play", "model"), "shifts.play.model")):
        config = made.baseline((path, None))
        refused(made.scan(game, config=config), f"{key} is missing (the baseline is {config}/baseline.yaml)",
                status=CONFIGURATION)
    # A value that is none, and the poll interval a command that changes a game reads.
    for path, value, fault in (
            (("shifts", "scan", "gate", "share"), "0", "shifts.scan.gate.share must be a number above 0 and at most 1"),
            (("shifts", "scan", "batch"), "65", "shifts.scan.batch must be a whole number from 1 to 64"),
            (("shifts", "scan", "minimum_look_interval_ms"), "0.5",
             "shifts.scan.minimum_look_interval_ms must be a whole number of milliseconds from 0 to 60000"),
            (("shifts", "scan", "refuse_below_looks_per_second"), "2",
             "shifts.scan.refuse_below_looks_per_second must not be above shifts.scan.warn_below_looks_per_second"),
            (("shifts", "play", "model"), "[play-v1]", "shifts.play.model must be the name of a play model"),
            (("workflow", "poll_interval_ms"), "soon",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "1a",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "60001",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "[1000]",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "'060000'",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "a1",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "'1/'",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), "''",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow", "poll_interval_ms"), None,
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow",), None, "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow",), "1000", "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000"),
            (("workflow",), "[poll_interval_ms, 1000]",
             "workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000")):
        config = made.baseline((path, value))
        refused(made.scan(game, config=config), f"{fault} (the baseline is {config}/baseline.yaml)",
                status=CONFIGURATION)
    empty = made.games.root / "no-baseline"
    result = made.scan(game, config=empty)
    assert result.returncode == CONFIGURATION and result.stdout == "" and result.stderr.startswith(
        "hstream-shifts scan: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    assert sorted(os.listdir(game)) == ["notes.txt"] and made.kept(game) == [], (os.listdir(game), made.kept(game))


def scan_sources(made):
    """Which files a scan of a game reads, and what it refuses before it reads a picture."""
    games = made.games
    game = games.new()
    # What a game does not hold is something missing, as a game without a list is for `list`.
    refused(made.scan(game), f"{game} has no telemetry database of a completed run of the game game-a (--game-id "
            "names the game where the directory's name is not its id)", status=MISSING)
    # A hand-written archive, 120 pictures at 30 a second with a key picture every ten, and its run.
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    run = write_run(games.root / "run-120.db", games.schema, 120, rate=(30, 1))
    shutil.copyfile(run, game / SCAN_DATABASE)
    shutil.copyfile(run, game / "game-a_telemetry-4.db")
    refused(made.scan(game), f"{game} has 2 telemetry databases (runs 3, 4): name the run with --run N, or its "
            "files with --database and --archive")
    refused(made.scan(game, "--run", "9"), f"{game} has no telemetry database of run 9", status=MISSING)
    refused(made.scan(game, "--run", "4"), f"{game} holds no archive of run 4 that a scan reads (program_4k, "
            "program): --database FILE --archive FILE names a pair that is not named alike", status=MISSING)
    files = ("--database", game / "game-a_telemetry-4.db", "--archive", game / SCAN_ARCHIVE)
    refused(made.scan(game, *files), f"{SCAN_ARCHIVE} carries another label or number than game-a_telemetry-4.db, "
            "and no completed receipt of a managed run names both: nothing shows that it is that run's archive. "
            "Another run of the same recording has the same length and another camera. --pairing-asserted takes "
            "your word for it")
    # On a person's word the two are taken for one run's, and the scan goes on to look at the pair: this run
    # has nine pictures the archive lacks.
    write_run(game / "game-a_telemetry-6.db", games.schema, 129, rate=(30, 1))
    result = made.scan(game, "--database", game / "game-a_telemetry-6.db", "--archive", game / SCAN_ARCHIVE,
                       "--pairing-asserted")
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: ") and "129" in line, line
    result = made.scan(game, "--database", game / "game-a_telemetry-5.db", "--archive", game / SCAN_ARCHIVE)
    assert result.returncode == MISSING and result.stdout == "", result
    # The game is known by its directory's name, or by the name the command gives.
    other = games.new("a-directory")
    shutil.copyfile(run, other / SCAN_DATABASE)
    refused(made.scan(other), f"{other} has no telemetry database of a completed run of the game a-directory "
            "(--game-id names the game where the directory's name is not its id)", status=MISSING)
    refused(made.scan(other, "--game-id", "game-a"), f"{other} holds no archive of run 3 that a scan reads "
            "(program_4k, program): --database FILE --archive FILE names a pair that is not named alike",
            status=MISSING)

    # An archive that cannot be the run's: the run has more than eight pictures the archive lacks.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    write_run(game / SCAN_DATABASE, games.schema, 129, rate=(30, 1))
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: ") and "129" in line, line
    # An archive of another frame rate than the run.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    write_run(game / SCAN_DATABASE, games.schema, 120, rate=(25, 1))
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: "), line
    # An archive whose pictures may be shown in another order than they are stored.
    game = games.new()
    written(made.maker, "reordered", game / SCAN_ARCHIVE)
    shutil.copyfile(run, game / SCAN_DATABASE)
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: "), line
    # An archive that is no MP4 at all.
    game = games.new()
    (game / SCAN_ARCHIVE).write_text("no movie\n" * 100)
    shutil.copyfile(run, game / SCAN_DATABASE)
    result = made.scan(game)
    assert result.returncode == FAILED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: {game / SCAN_ARCHIVE} "), line
    # An archive that cannot be opened: the command's status is the one of what kept its only archive out.
    if os.geteuid() != 0:
        game = games.new()
        written(made.maker, "h264", game / SCAN_ARCHIVE)
        shutil.copyfile(run, game / SCAN_DATABASE)
        (game / SCAN_ARCHIVE).chmod(0)
        result = made.scan(game)
        (game / SCAN_ARCHIVE).chmod(0o644)
        assert result.returncode == FAILED and result.stdout == "", result
        assert said(result.stderr) == [f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: Cannot open "
                                       f"{game / SCAN_ARCHIVE}: Permission denied"], result.stderr
    # An archive that gives too few looks: three a second, where four are asked for.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    shutil.copyfile(run, game / SCAN_DATABASE)
    config = made.baseline((("shifts", "scan", "refuse_below_looks_per_second"), "4"),
                           (("shifts", "scan", "warn_below_looks_per_second"), "5"))
    result = made.scan(game, config=config)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: ") and (
        "shifts.scan.refuse_below_looks_per_second" in line), line
    # Two archives of the run, its 4K copy and its master, neither of which is scanned: each is said, and the
    # command's status is that of what kept the first of them out, whichever comes second.
    for first_is_no_movie in (True, False):
        game = games.new()
        master = "game-a-tracking_output-with-audio-3.mp4"
        no_movie, lacking = (SCAN_ARCHIVE, master) if first_is_no_movie else (master, SCAN_ARCHIVE)
        (game / no_movie).write_text("no movie\n" * 100)
        written(made.maker, "h264", game / lacking)
        write_run(game / SCAN_DATABASE, games.schema, 129, rate=(30, 1))
        result = made.scan(game)
        assert result.returncode == (FAILED if first_is_no_movie else REFUSED) and result.stdout == "", result
        first, second = said(result.stderr)
        assert first.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: "), first
        assert second.startswith(f"hstream-shifts scan: {master} is not scanned: "), second
        assert "129" in (second if first_is_no_movie else first), (first, second)
    # A run the pass over the telemetry does not take: one of a single sample.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    write_run(game / SCAN_DATABASE, games.schema, 1, rate=(30, 1))
    refused(made.scan(game), f"{game / SCAN_DATABASE}: the run has fewer than two samples")
    # What a record of the run's start says and cannot be used for is said, wherever the start comes from then:
    # a receipt whose start lies past a day, beside the start a person gives.
    game = games.new()
    (game / SCAN_ARCHIVE).write_text("no movie\n" * 100)
    write_run(game / SCAN_DATABASE, games.schema, 120, rate=(30, 1), launch=LAUNCH.replace(
        "launch:\n  start-time-ns: 171000000000\n", ""))
    (game / "_hockeymon").mkdir()
    (game / "_hockeymon" / "hstream-job-a.yaml").write_text(
        f"state: complete\nstart_time_ms: 90000000\nartifacts:\n  - destination: /elsewhere/{SCAN_DATABASE}\n")
    result = made.scan(game, "--game-start", "2:51")
    assert result.returncode == FAILED and result.stdout == "", result
    first, second = said(result.stderr)
    assert first == (f"hstream-shifts scan: a completed receipt names {SCAN_DATABASE} with a start past a day of game "
                     "time: it is not used"), first
    assert second.startswith(f"hstream-shifts scan: {SCAN_ARCHIVE} is not scanned: "), second
    # A run whose launch names no start of its own, and no other record that says when in the game it began.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    write_run(game / SCAN_DATABASE, games.schema, 120, rate=(30, 1), launch=LAUNCH.replace(
        "launch:\n  start-time-ns: 171000000000\n", ""))
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "" and "--game-start" in result.stderr, result
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)

    # A run whose list could not be written. A solve copies the game's id and the names of the run's two files
    # into the list, and a list's texts are UTF-8: the scan refuses where it starts, by the list's own rule,
    # before a model is opened or a picture read, and leaves nothing.
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    shutil.copyfile(run, game / SCAN_DATABASE)
    place = os.fsencode(game)

    def scan_of(*words):
        result = subprocess.run([os.fsencode(games.tool), b"scan", place, *words, b"--work-dir",
                                 os.fsencode(made.work_of(game))], env=made.environment(None, None),
                                capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
        return result.returncode, result.stdout, result.stderr

    def no_list(rule):
        return REFUSED, b"", b"hstream-shifts scan: a shift list cannot state this run: " + rule + b"\n"

    # A database a person names, in another encoding than UTF-8.
    database = place + b"/game-\xe9_telemetry-3.db"
    shutil.copyfile(run, database)
    assert scan_of(b"--database", database, b"--archive", os.fsencode(game / SCAN_ARCHIVE),
                   b"--pairing-asserted") == no_list(b"source.database must be UTF-8")
    os.unlink(database)
    # A game whose directory is named in that encoding, and whose run recorded the name as its id: the
    # archive and the database are named for the game, so all three are no text, and the id is said first.
    # (An archive is taken only where it is named for its game, and what a name holds beside the game's id
    # is ASCII by the name's grammar: //src/libs/shifts:shift_evidence_test holds the archive's rule alone.)
    latin = os.fsencode(games.new().parent) + b"/game-\xe9"
    os.mkdir(latin)
    with open(latin + b"/game-\xe9-program_4k_output-with-audio-3.mp4", "wb") as copy:
        copy.write((game / SCAN_ARCHIVE).read_bytes())
    shutil.copyfile(run, latin + b"/game-\xe9_telemetry-3.db")
    recorded = sqlite3.connect(os.fsdecode(latin + b"/game-\xe9_telemetry-3.db"))
    recorded.execute("UPDATE runs SET game_id = CAST(? AS TEXT)", (b"game-\xe9",))
    recorded.commit()
    recorded.close()
    place = latin
    assert scan_of() == no_list(b"game_id must be UTF-8")
    assert sorted(os.listdir(latin)) == [b"game-\xe9-program_4k_output-with-audio-3.mp4",
                                         b"game-\xe9_telemetry-3.db"], os.listdir(latin)
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)


def scan_no_pictures(made):
    """A scan of an archive whose bytes are no pictures. Says whether this build decodes pictures at all."""
    games = made.games
    game = games.new()
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    write_run(game / SCAN_DATABASE, games.schema, 120, rate=(30, 1))
    result = made.scan(game)
    if result.returncode == MISSING:
        # A build whose libavcodec has no software decoder, the Jetson's, refuses by name before the long pass.
        # An x86-64 host's libavcodec has one: a scan that says otherwise there is wrong.
        assert platform.machine() != "x86_64" and result.stdout == "", (platform.machine(), result)
        (line,) = said(result.stderr)
        assert line.startswith("hstream-shifts scan: this build cannot decode the archive's pictures: ") and (
            line.endswith(". A scan reads published files: run it on a desktop that holds the game. import, list "
                          "and cut work here")), line
        assert sorted(os.listdir(game)) == [SCAN_ARCHIVE, SCAN_DATABASE, "notes.txt"] and made.kept(game) == []
        return False
    # Where it decodes, the first picture fails: the scan ends with a failure that names the picture, the game
    # is left alone and the work is kept. The run is at 30 pictures a second, which the play model was not
    # fitted on, and that is said.
    work = re.escape(str(made.per_user(game))) + rf"/{SCAN_RUN}-[0-9a-f]{{16}}\.evidence-work"
    for _ in range(2):
        assert result.returncode == FAILED, result
        assert progress(result.stdout) == ([("telemetry", 1, 120), ("telemetry", 120, 120), ("scan", 0, 12)], [])
        said_only(result, scanning(12),
                  "hstream-shifts scan: warning: the run's frame rate is not the one the play model was fitted on: "
                  "its ten-a-second grid falls between samples, the nearest are taken, and the play is an estimate "
                  "of unknown quality",
                  rf"hstream-shifts scan: picture 0 of the archive: {re.escape(str(game / SCAN_ARCHIVE))}: video "
                  rf"sample 0 does not decode \(.+\) \(the work is kept in {work}: scan again to go on\)")
        assert sorted(os.listdir(game)) == [SCAN_ARCHIVE, SCAN_DATABASE, "notes.txt"], os.listdir(game)
        (kept, lock) = made.kept(game)
        assert re.fullmatch(rf"{SCAN_RUN}-[0-9a-f]{{16}}\.evidence-work", kept) and lock == f"{SCAN_RUN}.scanning"
        result = made.scan(game)
    # Work that is no work file any more is not gone on with and not taken away: the scan says which file and
    # what drops it.
    damaged = made.per_user(game) / kept
    damaged.write_bytes(b"no work of a scan\n" * 300)
    result = made.scan(game)
    assert result.returncode == FAILED and progress(result.stdout)[1] == [], result
    assert said(result.stderr)[-1] == (f"hstream-shifts scan: {damaged}: file is not a database (--restart drops this "
                                       "work and scans the run anew)"), result.stderr
    assert made.kept(game) == [kept, lock] and damaged.stat().st_size == 5400, made.kept(game)
    result = made.scan(game, "--restart")
    assert result.returncode == FAILED and progress(result.stdout)[0][-1] == ("scan", 0, 12), result
    assert made.kept(game) == [kept, lock] and damaged.stat().st_size != 5400, made.kept(game)
    return True


def scan_end_to_end(made):
    """One scan with the shipped baseline, and everything it leaves."""
    game = made.game()
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    kept = finished(result, evidence, 60, 360, 60)
    said_only(result, scanning())
    # The game gained its evidence and nothing else, the inventory names it, and no work is left.
    assert sorted(os.listdir(game)) == ["_hockeymon", SCAN_ARCHIVE, SCAN_DATABASE, "notes.txt"], os.listdir(game)
    assert tree(game / "_hockeymon" / "shifts") == [".lock", "shifts-3.evidence", "work"], tree(game / "_hockeymon")
    assert inventory(game) == list(SCANNED), inventory(game)
    assert made.kept(game) == [] and tree(made.per_user(game)) == [], made.kept(game)

    rows = tables(evidence)
    assert rows["application_id"] == 0x48534556 and sorted(rows) == [
        "application_id", "instants", "looks", "meta", "periods", "play", "reads", "tracks10"], sorted(rows)
    meta = dict(rows["meta"])
    stated = {
        "complete": "1", "tracks": "1", "scanner.version": "scan-1",
        "run.id": SCAN_RUN, "game.id": "game-a", "run.samples": "900", "run.frame_period_ns": "16683333",
        "canvas.width": "2560", "canvas.height": "720",
        "database.name": SCAN_DATABASE, "database.size": str((game / SCAN_DATABASE).stat().st_size),
        "archive.name": SCAN_ARCHIVE, "archive.size": str((game / SCAN_ARCHIVE).stat().st_size),
        "archive.frames": "900", "archive.route": "program_4k", "archive.pairing": "name",
        "archive.width": "640", "archive.height": "360",
        "origin.ns": "171000000000", "origin.source": "launch.start-time-ns",
        "offset.left_ns": "18227309", "offset.right_ns": "0",
        "reader.stock": hashlib.sha256(made.model.read_bytes()).hexdigest(),
        "band.torso": "0.15 0.85 0.15 0.5", "band.band": "0.2 0.8 0.17 0.42",
        "gate.model": "gate-v1", "gate.share": "0.5", "play.model": "play-v1",
        "instants.before_camera": "0", "instants.skipped": "0", "rotation.largest_deg": "0",
        "looks.read": str(kept)}
    assert {key: meta.get(key) for key in stated} == stated, meta
    assert sorted(set(meta) - set(stated)) == ["binding", "colour.columns", "gate.threshold", "looks_per_second",
                                               "overlay.brand", "settings.sha256"], sorted(meta)
    assert abs(float(meta["looks_per_second"]) - 59 / (885 * 1001 / 60000)) < 1e-9, meta["looks_per_second"]
    assert len(meta["colour.columns"].split()) == 69 and re.fullmatch("[0-9a-f]{64}", meta["settings.sha256"])
    # An evidence file goes with its game: it names no directory of the host it was made on.
    assert not any(str(made.games.root) in value or str(made.home) in value for value in meta.values()), meta

    # An instant every fifteenth picture, which is the first key picture a quarter of a second after the last;
    # picture n is the run's sample n + 1, and the Program camera is the one the telemetry states.
    assert rows["instants"] == [(k, 15 * k, 15 * k + 1, sample_ns(15 * k + 1, RATE), sample_ns(15 * k + 1, RATE),
                                 *CAMERA, 0.0, 6) for k in range(60)], rows["instants"][:3]
    # Six looks an instant: the boxes as the telemetry has them, what the scan computes in single precision.
    assert len(rows["looks"]) == 360, len(rows["looks"])
    for index, look in enumerate(rows["looks"]):
        k, place = divmod(index, 6)
        box, score = (SWEATER, 0.9) if place == 0 else (mover(place - 1, 15 * k + 1), 0.8 - 0.02 * (place - 1))
        assert look[:9] == (k, place, 17 if place == 0 else 30 + place, 0, *box, single(score)), (index, look)
        assert look[9:12] == (single(box[3] / 2), 1, 1.0), (index, look)
        assert len(look[16]) == 69 * 4, (index, len(look[16]))
        if place == 0:
            # He stands still: no velocity, over the time between his boxes a quarter of a second, 15 samples,
            # before the instant and after it, as far as the run has them.
            earlier, later = max(15 * k + 1 - 15, 1), min(15 * k + 1 + 15, PICTURES)
            assert look[12:16] == (0.0, 0.0, single(sample_ns(later, RATE) / 1e9 - sample_ns(earlier, RATE) / 1e9),
                                   0.0), look[:16]
    # The gate kept the better half or a little more, the standing player's looks among them. A look it kept
    # has a read of each band; one it did not keep has none.
    read = sorted(set(row[:2] for row in rows["reads"]))
    assert len(read) == kept and 180 <= kept < 360, (len(read), kept)
    assert [row[:4] for row in rows["reads"]] == [(k, place, "stock", band) for k, place in read
                                                  for band in ("band", "torso")], rows["reads"][:4]
    assert all((k, 0) in read for k in range(60)), read[:8]
    for k, place, _, band, inside, overlay, text, confidence, _, _ in rows["reads"]:
        assert (inside, overlay) == (1.0, 0), (k, place, band, inside, overlay)
        if (place, band) == (0, "torso"):
            # The stripes: 17, and the stand-in is sure of it.
            assert text == "17" and confidence > 0.99, (k, text, confidence)
        else:
            # Black below the stripes' band, and ice: no number.
            assert (text, confidence) == ("", 0.0), (k, place, band, text, confidence)
    # The tracked boxes ten times a second, which is every sixth sample here, and the play found in them.
    assert [row[:4] for row in rows["tracks10"]] == [(6 * step + 1, place, sample_ns(6 * step + 1, RATE),
                                                     17 if place == 0 else 30 + place)
                                                    for step in range(150) for place in range(6)]
    assert rows["play"] == [(0, 15010000000)] and rows["periods"] == [(1, 0, 15010000000)], (rows["play"],
                                                                                           rows["periods"])
    return game, rows


def scan_again(made, game, whole):
    """A game that holds the scan's evidence is not scanned again unless it is asked for."""
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    before = evidence.stat()
    result = made.scan(game)
    assert result.returncode == DONE and result.stdout == (
        f"{evidence} is the evidence of this run, archive, reader and settings already: nothing was scanned. "
        "--restart scans the run anew\n"), result
    # That line is all: a command that scans nothing does not say that it scans.
    said_only(result)
    after = evidence.stat()
    assert (before.st_ino, before.st_mtime_ns, before.st_size) == (after.st_ino, after.st_mtime_ns, after.st_size)
    assert made.kept(game) == [], made.kept(game)
    # A scan computes on a share of the CPUs it may use, and on all of them under a managed runtime: with a
    # hundredth of them that is one thread to read and one to decode, and under a managed runtime, on a host of
    # three CPUs or more, two that decode.
    # Each on a game of its own, which the scan scans: the threads are in the line a scan says when it goes on.
    hundredth = made.baseline((("shifts", "scan", "cpu_fraction"), "0.01"))
    result = made.scan(made.game(), config=hundredth)
    assert result.returncode == DONE and said(result.stderr)[0].endswith(
        ": 60 key pictures, 1 thread reading and 1 decoding"), result.stderr
    if len(os.sched_getaffinity(0)) >= 3:
        result = made.scan(made.game(), config=hundredth, managed=True)
        assert result.returncode == DONE and said(result.stderr)[0].endswith(" reading and 2 decoding"), result.stderr
    # A runtime is managed where its variable is 1: one whose variable is 0 computes on its share.
    result = made.scan(made.game(), config=hundredth, managed="0")
    assert result.returncode == DONE and said(result.stderr)[0].endswith(
        ": 60 key pictures, 1 thread reading and 1 decoding"), result.stderr
    # The game's id is its directory's name, however the directory is written.
    result = made.run("scan", f"{game}/", "--work-dir", made.work_of(game))
    assert result.returncode == DONE and result.stdout.endswith("--restart scans the run anew\n"), result
    # A work directory that takes no new file: the scan that is asked for fails at its lock, by the file's
    # name, and the game's evidence stays.
    if os.geteuid() != 0:
        directory = made.per_user(game)
        directory.chmod(0o500)
        result = made.scan(game, "--restart")
        directory.chmod(0o700)
        assert result.returncode == FAILED and progress(result.stdout)[1] == [], result
        assert said(result.stderr)[-1] == (f"hstream-shifts scan: the scan's lock {directory}/{SCAN_RUN}.scanning "
                                           "cannot be made: Permission denied"), result.stderr
        assert evidence.stat().st_ino == before.st_ino and made.kept(game) == [], made.kept(game)
        # And one that takes a file and cannot be listed may hold work of the run that the scan would neither
        # go on with nor name: it is not taken for an empty one.
        directory.chmod(0o300)
        result = made.scan(game, "--restart")
        directory.chmod(0o700)
        assert result.returncode == FAILED and progress(result.stdout)[1] == [], result
        assert said(result.stderr)[-1] == (f"hstream-shifts scan: the scan's work directory {directory} cannot be "
                                           "read: Permission denied"), result.stderr
        assert evidence.stat().st_ino == before.st_ino, evidence
        assert sorted(os.listdir(directory)) == [f"{SCAN_RUN}.scanning"], os.listdir(directory)
        (directory / f"{SCAN_RUN}.scanning").unlink()
    # A work directory that is not there is refused before anything is read: no line of progress, and no
    # other line, comes before its name. So is one that is not written in full.
    for directory in (made.work / "no-such-directory", "work"):
        refused(made.run("scan", game, "--restart", "--work-dir", directory),
                f"{directory} is not the full path of a directory that is there")
    assert evidence.stat().st_ino == before.st_ino and made.kept(game) == [], made.kept(game)
    # Asked for, the scan is made anew and gives the same evidence. What it takes away first is the run's work:
    # the files named by the run's id and the work's ending with something between them. A note of that run,
    # a name with nothing between the two, and the work of another run stay as they are.
    directory = made.per_user(game)
    strangers = [directory / f"{SCAN_RUN}-0123456789abcdef.evidence-notes", directory / f"{SCAN_RUN}-.evidence-work",
                 directory / f"{SCAN_RUN[:-1]}b-0123456789abcdef.evidence-work"]
    for stranger in strangers:
        stranger.write_text("not this scan's work\n")
    result = made.scan(game, "--restart")
    finished(result, evidence, 60, 360, 60)
    assert evidence.stat().st_ino != before.st_ino and tables(evidence) == whole
    assert made.kept(game) == sorted(stranger.name for stranger in strangers), made.kept(game)
    for stranger in strangers:
        assert stranger.read_text() == "not this scan's work\n", stranger
        stranger.unlink()
    assert inventory(game) == list(SCANNED) and made.kept(game) == [], (inventory(game), made.kept(game))
    # Other settings are another scan: fewer of the looks are read, an archive with fewer looks a second
    # than the baseline wishes is scanned with a warning, and the new evidence takes the old one's place.
    config = made.baseline((("shifts", "scan", "gate", "share"), "0.25"),
                           (("shifts", "scan", "warn_below_looks_per_second"), "4.5"))
    result = made.scan(game, config=config)
    fewer = finished(result, evidence, 60, 360, 60)
    said_only(result, scanning(), re.escape(
        "hstream-shifts scan: warning: the archive gives 4.00 looks a second, fewer than 4.50 "
        "(shifts.scan.warn_below_looks_per_second): with half the looks of an archive that has a key picture twice "
        "a second, a solver's score was 3 to 4 points lower"))
    rows = tables(evidence)
    meta = dict(rows["meta"])
    assert 90 <= fewer < int(dict(whole["meta"])["looks.read"]) and meta["looks.read"] == str(fewer), fewer
    assert meta["gate.share"] == "0.25" and meta["settings.sha256"] != dict(whole["meta"])["settings.sha256"]
    assert rows["looks"] == whole["looks"] and rows["instants"] == whole["instants"]


def scan_places(made):
    """Which of a run's archives a scan takes, what makes a game's evidence another scan's, and work in memory."""
    # The run's 4K copy and its master are both there, and both are its pictures: the first of the baseline's
    # routes is scanned and the other one is not looked at.
    game = made.game()
    master = "game-a-tracking_output-with-audio-3.mp4"
    os.link(made.archive, game / master)
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60)
    said_only(result, scanning())
    meta = dict(tables(evidence)["meta"])
    assert (meta["archive.name"], meta["archive.route"]) == (SCAN_ARCHIVE, "program_4k"), meta
    # With the routes the other way round it is the master, which is another scan than the one the game holds.
    result = made.scan(game, config=made.baseline((("shifts", "scan", "routes"), "[program, program_4k]")))
    finished(result, evidence, 60, 360, 60)
    said_only(result, r"hstream-shifts scan: scanning %s \(program, paired by name\) with %s: 60 key pictures, "
              r"\d+ threads? reading and [12] decoding" % (re.escape(master), re.escape(SCAN_DATABASE)))
    meta = dict(tables(evidence)["meta"])
    assert (meta["archive.name"], meta["archive.route"]) == (master, "program"), meta
    # And back: the evidence of the master does not stand for the 4K copy's, though the settings are the same.
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60)
    assert dict(tables(evidence)["meta"])["archive.route"] == "program_4k"
    # A database of another size is another scan too, whatever else is the same.
    database = sqlite3.connect(game / SCAN_DATABASE)
    database.execute("CREATE TABLE notes_of_a_test (text TEXT)")
    database.executemany("INSERT INTO notes_of_a_test VALUES (?)", [("x" * 1000,)] * 64)
    database.commit()
    database.close()
    assert dict(tables(evidence)["meta"])["database.size"] != str((game / SCAN_DATABASE).stat().st_size)
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60)
    assert dict(tables(evidence)["meta"])["database.size"] == str((game / SCAN_DATABASE).stat().st_size)
    # A work directory a person names is taken as it is named: where it lies in memory, with a warning.
    kind = subprocess.run(["stat", "-f", "-c", "%t", "/dev/shm"], capture_output=True, text=True, check=False)
    if kind.returncode == 0 and kind.stdout.strip() in ("1021994", "858458f6") and os.access("/dev/shm", os.W_OK):
        memory = Path(tempfile.mkdtemp(dir="/dev/shm", prefix="hstream-shifts-test-"))
        try:
            result = made.run("scan", game, "--restart", "--work-dir", memory)
            finished(result, evidence, 60, 360, 60)
            said_only(result, scanning(), re.escape(
                f"hstream-shifts scan: warning: {memory} is memory, not a disk: a scan writes its work there all the "
                "same, as it was named, and is slower for it or does not outlast this host's next start"))
        finally:
            shutil.rmtree(memory, ignore_errors=True)
    else:
        print("SKIPPED: /dev/shm is no memory file system that takes a file here: a scan whose work directory lies in "
              "memory did not run")


def scan_launches(made):
    """What the run's launch says it drew into its picture, and a run that archived none."""
    games = made.games
    # A launch that drew its players' boxes: digits drawn there would be read. A person may say otherwise.
    drawn = write_run(games.root / "run-drawn.db", games.schema, PICTURES, first_camera=20,
                      launch=LAUNCH.replace("plot-player-tracking: 0", "plot-player-tracking: 1"))
    game = made.game(database=drawn)
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    # The refusal is the one line, before the pass over the telemetry and before the scan says that it scans,
    # also where the run is to be scanned anew.
    for more in ((), ("--restart",)):
        result = made.scan(game, *more)
        assert result.returncode == REFUSED and result.stdout == "", result
        (line,) = said(result.stderr)
        assert line.startswith("hstream-shifts scan: the run drew into its own picture: ") and line.endswith(
            ". Digits drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the "
            "same"), line
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)
    # The run's first 19 samples have no Program camera: the two instants before it have no place in the
    # picture, no picture is decoded for them, and their looks are stored unread.
    result = made.scan(game, "--allow-drawn-picture")
    kept = finished(result, evidence, 60, 360, 60, decoded=58, numbers="17:58")
    said_only(result, scanning(),
              r"hstream-shifts scan: warning: the run drew into its own picture \(.+\) and is scanned on a person's "
              r"word")
    rows = tables(evidence)
    meta = dict(rows["meta"])
    assert (meta["allowed.drawn_picture"], meta["instants.before_camera"], meta["looks.read"]) == ("1", "2", str(kept))
    assert [instant[5:9] for instant in rows["instants"][:3]] == [(None,) * 4, (None,) * 4, CAMERA], (
        rows["instants"][:3])
    assert min(row[0] for row in rows["reads"]) == 2 and all(look[10] == 0 for look in rows["looks"][:12])
    # Without the person's word the run is refused again, although the game holds its evidence now: the
    # evidence stays as it is.
    before = evidence.stat()
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)
    assert line.startswith("hstream-shifts scan: the run drew into its own picture: "), line
    assert (evidence.stat().st_ino, evidence.stat().st_mtime_ns) == (before.st_ino, before.st_mtime_ns)
    assert made.kept(game) == [], made.kept(game)
    # A run launched without the Program crop shows the whole canvas, which a scan does not map.
    game = made.game(database=write_run(games.root / "run-whole.db", games.schema, PICTURES,
                                        launch=LAUNCH.replace("no-crop: 0", "no-crop: 1")))
    result = made.scan(game, "--allow-drawn-picture")
    assert result.returncode == REFUSED and result.stdout == "", result
    assert said(result.stderr)[-1].startswith("hstream-shifts scan: the run was launched without the Program crop "
                                              "(no-crop): "), result.stderr
    # A launch that handed the cropper its private settings as one text: the text stands in place of the
    # private settings made from the section's keys, which here say that the run was cropped and showed no
    # scoreboard, and a scan does not read it. Nothing says what that cropper was given, so the run is refused
    # with a person's word and without it, and nothing is left.
    assert LAUNCH.count("      no-crop: 0\n") == 1
    game = made.game(database=write_run(
        games.root / "run-one-text.db", games.schema, PICTURES,
        launch=LAUNCH.replace("      no-crop: 0\n",
                              "      no-crop: 0\n      properties:\n        plugin-private-config: "
                              "show=0;no-crop=1;show-scoreboard=1;scoreboard-scale=4\n")))
    for more in ((), ("--allow-drawn-picture",)):
        refused(made.scan(game, *more),
                "the run's cropper was handed its settings as one text (properties.plugin-private-config), which a "
                "scan does not read: nothing says whether the Program picture was cropped, whether the players' boxes "
                "were drawn into it or where its scoreboard stood")
        assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)
    # A launch whose play tracker was told to show: that element draws what each frame carries as drawing, its
    # own marks among it, into the panorama the Program picture is cut from. Refused by the switch's name.
    assert LAUNCH.count("    hmstitcher:\n") == 1
    game = made.game(database=write_run(
        games.root / "run-shown.db", games.schema, PICTURES,
        launch=LAUNCH.replace("    hmstitcher:\n",
                              "    ds-playtracker:\n      show: 1\n      draw: 1\n    hmstitcher:\n")))
    refused(made.scan(game),
            "the run drew into its own picture: whatever drawing the frames carried, which the play tracker's own "
            "show puts into the panorama (ds-playtracker.show). Digits drawn there would be read as sweater numbers; "
            "--allow-drawn-picture scans the run all the same")
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)
    # A launch as the AMD launcher archives it says what the run drew, and whether it was cropped, by the
    # canonical switches: each is refused as the cropper's own key is, by the switch's name, and leaves nothing.
    # The debug switch draws the players' boxes; the play tracker's marks, which it asks for too, reach no
    # picture of that launcher's, and nothing is said of them.
    for name, switch, line in (
            ("boxes", "plot_individual_player_tracking: false\n    plot_moving_boxes",
             "the run drew into its own picture: boxes on the tracked players "
             "(plot.plot_individual_player_tracking). Digits drawn there would be read as sweater numbers; "
             "--allow-drawn-picture scans the run all the same"),
            ("debug", "debug_play_tracker: false",
             "the run drew into its own picture: boxes on the tracked players (plot.debug_play_tracker). Digits "
             "drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the same"),
            ("whole", "crop_output_image: true",
             "the run was launched without the Program crop (apply_camera.crop_output_image): its Program picture "
             "is the whole canvas, turned, and no picture has been read through that mapping yet")):
        assert AMD_LAUNCH.count(switch) == 1, switch
        launch = AMD_LAUNCH.replace(switch, switch.replace("false", "true", 1) if name != "whole"
                                    else "crop_output_image: false")
        game = made.game(database=write_run(games.root / f"run-amd-{name}.db", games.schema, PICTURES, launch=launch))
        refused(made.scan(game), line)
        assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)
    # The same launch with every switch off is scanned. It states no output size, so the brand mark is as large
    # as it is in a picture of this size, and the run's start is its first sample's own time.
    game = made.game(database=write_run(games.root / "run-amd.db", games.schema, PICTURES, launch=AMD_LAUNCH))
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60, flagged=106)
    said_only(result, scanning())
    meta = dict(tables(evidence)["meta"])
    assert meta["origin.source"] == "launch.first-sample-time-ns" and meta["offset.left_ns"] == "18227309", meta
    assert [key for key in meta if key.startswith("overlay.")] == ["overlay.brand"], sorted(meta)
    assert meta["overlay.brand"].endswith(
        "; output=unstated show-scoreboard=0 display=real position=upper-left scoreboard-scale=unstated "
        "scoreboard-projected-width=unstated scoreboard-projected-height=unstated team-name-bytes=24 "
        "team-icon=1"), meta["overlay.brand"]
    # A run whose Program camera shows a part of the canvas where nobody is: its looks are stored, no picture
    # is decoded, nothing is read, and the scan says that it read no number.
    game = made.game(database=write_run(games.root / "run-away.db", games.schema, PICTURES,
                                        camera=(1280.0, 0.0, 1280.0, 720.0)))
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60, decoded=0, numbers=None)
    rows = tables(evidence)
    assert all(look[10:12] == (0, 0.0) for look in rows["looks"]), rows["looks"][0]
    assert all(row[6:] == ("", 0.0, None, None) for row in rows["reads"]) and rows["reads"], rows["reads"][:2]
    # A run that archived no launch says neither when in the game it began nor what it drew: a person gives
    # the first, and the second is read as absent, with a warning.
    game = made.game(database=write_run(games.root / "run-bare.db", games.schema, PICTURES, launch=None))
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "" and "--game-start" in result.stderr, result
    result = made.scan(game, "--game-start", "2:51")
    finished(result, evidence, 60, 360, 60, flagged=106)
    assert said(result.stderr)[-2:] == [
        "hstream-shifts scan: warning: the run archived no launch configuration",
        "hstream-shifts scan: warning: nothing says what the run drew into its picture: the brand mark's place is "
        "marked and no other, so the digits of a scoreboard or of a drawing would be read as sweater numbers"], (
            result.stderr)
    rows = tables(evidence)
    meta = dict(rows["meta"])
    assert meta["origin.ns"] == "171000000000" and meta["origin.source"] != "launch.start-time-ns", meta
    # The brand mark is as large as it is in a picture of this size, where no launch states the output's:
    # the reads of a skater who crosses it are marked, 53 looks of two bands each, and nobody else's.
    assert [key for key in meta if key.startswith("overlay.")] == ["overlay.brand"], sorted(meta)
    marked = [row[:2] for row in rows["reads"] if row[5]]
    assert len(marked) == 106 and {rows["looks"][6 * k + place][2] for k, place in marked} == {35}, marked[:4]
    # A run that archived a document of another kind, here settings written out without the envelope: a scan
    # does not read it, whatever it says of the cropper, and says so and what it assumes. Its start is read.
    game = made.game(database=write_run(
        games.root / "run-other-kind.db", games.schema, PICTURES,
        launch=("launch:\n  start-time-ns: 171000000000\nplot:\n  plot_individual_player_tracking: true\n"
                "pipeline:\n  hmplaycropper:\n    show-scoreboard: 1\n    no-crop: 1\n"
                "    plot-player-tracking: 1\n")))
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60, flagged=106)
    assert said(result.stderr)[-2:] == [
        "hstream-shifts scan: warning: the run archived a launch configuration of a kind a scan does not read: it "
        "is no hstream-run-configuration-v1 with the launch's settings under `resolved`",
        "hstream-shifts scan: warning: nothing says what the run drew into its picture: the brand mark's place is "
        "marked and no other, so the digits of a scoreboard or of a drawing would be read as sweater numbers"], (
            result.stderr)
    meta = dict(tables(evidence)["meta"])
    assert [key for key in meta if key.startswith("overlay.")] == ["overlay.brand"], sorted(meta)
    assert meta["overlay.brand"].endswith("; a launch configuration of another kind"), meta["overlay.brand"]
    assert "allowed.drawn_picture" not in meta and meta["origin.source"] == "launch.start-time-ns", meta
    # A run whose list could not be written for what its launch states: a solve copies each camera's start
    # into the list's clock under its chapter's name, and a start is a number or a time's text on one line.
    # The scan asks the list's rules of everything it is bound to once it knows its binding, before it says
    # that it scans: it refuses by the rule and leaves nothing.
    game = made.game(database=write_run(
        games.root / "run-start.db", games.schema, PICTURES,
        launch=LAUNCH + "  stitching:\n    input_start_times:\n      GX010001.MP4: \"a\\tb\"\n"))
    refused(made.scan(game), "a shift list cannot state this run: clock.input_start_times must give each start as "
                             "a number or as a time's text")
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)


def stop_half_way(made, game, config, *more):
    """Starts a scan and stops it with SIGINT in its middle. Gives the command's status, output and errors.

    The middle is known by whichever comes first: the scan's process has read two fifths of the archive's
    bytes since it said that it scans; its work file has grown since then, which it does when the first 512
    instants are committed; or the scan says that it is past its first instant, which it does after a second.
    """
    size = (game / SCAN_ARCHIVE).stat().st_size

    def read_bytes():
        # The archive is read by the program the tool started for the scan.
        try:
            return int(re.search(r"rchar: (\d+)", Path(f"/proc/{program_of(process)}/io").read_text()).group(1))
        except (OSError, AttributeError):
            return None

    def work_bytes():
        try:
            return sum(path.stat().st_size for path in made.work_of(game).rglob("*.evidence-work"))
        except OSError:
            return 0

    process = made.start("scan", game, *more, "--work-dir", made.work_of(game), config=config)
    descriptor = process.stdout.fileno()
    os.set_blocking(descriptor, False)
    output, began = b"", None
    while process.poll() is None:
        try:
            output += os.read(descriptor, 1 << 16)
        except BlockingIOError:
            pass
        if began is None and b"stage=scan" in output:
            began = (read_bytes(), work_bytes())
        if began is not None:
            read, steps = read_bytes(), [int(done) for done in re.findall(rb"stage=scan done=(\d+) ", output)]
            if ((read is not None and began[0] is not None and read - began[0] >= 0.4 * size)
                    or work_bytes() > began[1] or steps[-1] > 0):
                process.send_signal(signal.SIGINT)
                break
        time.sleep(0.0005)
    os.set_blocking(descriptor, True)
    rest, errors = process.communicate(timeout=120)
    return process.returncode, output.decode() + rest, errors


def scan_stopped(made):
    """A scan that is stopped keeps its work, and the next scan goes on to the evidence an unbroken one gives."""
    # Every key picture is an instant here, 900 of them, so that a scan has a middle to be stopped in.
    config = made.baseline((("shifts", "scan", "minimum_look_interval_ms"), "0"))
    unbroken = made.game()
    finished(made.scan(unbroken, config=config), unbroken / "_hockeymon" / "shifts" / "shifts-3.evidence", 900, 5400,
             900, numbers="17:900")
    whole = tables(unbroken / "_hockeymon" / "shifts" / "shifts-3.evidence")
    assert len(whole["instants"]) == 900 and len(whole["looks"]) == 5400, len(whole["instants"])

    # A signal before the scan has anything to keep. The scan's output goes into a pipe that takes no more,
    # so the scan waits at its first line of progress, in the pass over the telemetry, until the signal is
    # sent: nothing is written, in the game or beside it.
    game = made.game()
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    for number in (signal.SIGINT, signal.SIGTERM):
        read_end, write_end = full_pipe()
        process = made.start("scan", game, "--work-dir", made.work_of(game), config=config, stdout=write_end)
        os.close(write_end)
        wait_until(lambda: any(line.startswith("hstream-shifts scan: scanning ") for line in peek(process)),
                   "the scan to reach its long work")
        process.send_signal(number)
        drain(read_end)
        errors = process.said.decode() + process.stderr.read()
        assert process.wait(timeout=60) == STOPPED, (number, process.returncode, errors)
        assert said(errors)[1:] == ["hstream-shifts scan: stopped; nothing was written"], errors
        assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)

    # A signal half way. Where a scan is at a given moment depends on the host, so the stop is tried again
    # if a scan was through before the signal reached it.
    restart = ()
    for _ in range(5):
        status, output, errors = stop_half_way(made, game, config, *restart)
        if status == STOPPED:
            break
        assert status == DONE, (status, errors)
        restart = ("--restart",)
    else:
        raise AssertionError("five scans were through before they could be stopped")
    steps, lines = progress(output)
    assert lines == [] and steps[-1][0] == "scan" and steps[-1][1] < 900, (steps, lines)
    work = re.fullmatch(r"hstream-shifts scan: stopped; the work is kept in (%s/%s-[0-9a-f]{16}\.evidence-work): scan "
                        r"again to go on" % (re.escape(str(made.per_user(game))), SCAN_RUN), said(errors)[-1])
    assert work and len(said(errors)) == 2 and re.fullmatch(scanning(900), said(errors)[0]), errors
    work = Path(work.group(1))
    assert made.kept(game) == [work.name, f"{SCAN_RUN}.scanning"], made.kept(game)
    assert restart or not (game / "_hockeymon").exists()
    # Work of this scan under another name than this tool gives it, as another version's rule would leave it,
    # is not gone on with either: the scan names it and leaves it. (Where the first scan was through before
    # its stop, the game holds this scan's evidence and a scan without that work has nothing to do.)
    if not evidence.exists():
        elsewhere = work.with_name(f"{SCAN_RUN}-0123456789abcdef.evidence-work")
        work.rename(elsewhere)
        result = made.scan(game, config=config)
        assert result.returncode == REFUSED and progress(result.stdout)[1] == [], result
        assert said(result.stderr)[-1] == (
            "hstream-shifts scan: a scan of this run was begun under other conditions and its work is kept in "
            f"{elsewhere}: it differs. --restart drops that work and scans the run anew"), result.stderr
        assert made.kept(game) == [elsewhere.name, f"{SCAN_RUN}.scanning"], made.kept(game)
        elsewhere.rename(work)
    # A scan under other settings is another scan: it says where the work of the first is and leaves it.
    other = made.baseline((("shifts", "scan", "minimum_look_interval_ms"), "0"),
                          (("shifts", "scan", "gate", "share"), "0.25"))
    result = made.scan(game, config=other)
    assert result.returncode == REFUSED and progress(result.stdout)[1] == [], result
    last = said(result.stderr)[-1]
    assert last.startswith("hstream-shifts scan: a scan of this run was begun under other conditions and its work "
                           f"is kept in {work}: ") and last.endswith(
                               ". --restart drops that work and scans the run anew"), last
    assert "gate.share" in last, last
    assert made.kept(game) == [work.name, f"{SCAN_RUN}.scanning"], made.kept(game)
    # Under the same settings the scan goes on after the last instant that was kept.
    result = made.scan(game, config=config)
    going = re.fullmatch(r"hstream-shifts scan: going on after instant (\d+) of 900", said(result.stderr)[-1])
    assert going and len(said(result.stderr)) == 2, result.stderr
    at = int(going.group(1))
    assert 0 < at < 900, at
    finished(result, evidence, 900, 5400, 900 - at, numbers="17:900", first=at)
    assert tables(evidence) == whole and made.kept(game) == [], made.kept(game)

    # A scan begun anew and stopped is gone on with as well, although the game holds evidence of the same
    # scan already; until the new evidence is published the old one stays as it is.
    for _ in range(5):
        before = evidence.stat().st_ino
        status, output, errors = stop_half_way(made, game, config, "--restart")
        if status == STOPPED:
            break
        assert status == DONE, (status, errors)
    else:
        raise AssertionError("five scans were through before they could be stopped")
    assert evidence.stat().st_ino == before and len(made.kept(game)) == 2, made.kept(game)
    result = made.scan(game, config=config)
    going = re.fullmatch(r"hstream-shifts scan: going on after instant (\d+) of 900", said(result.stderr)[-1])
    assert going and 0 < int(going.group(1)) < 900, result.stderr
    finished(result, evidence, 900, 5400, 900 - int(going.group(1)), numbers="17:900", first=int(going.group(1)))
    assert tables(evidence) == whole and made.kept(game) == [], made.kept(game)
    assert evidence.stat().st_ino != before


def peek(process):
    """The lines a running tool has written to its standard error so far, without waiting for more."""
    descriptor = process.stderr.fileno()
    process.said = getattr(process, "said", b"")
    os.set_blocking(descriptor, False)
    try:
        process.said += os.read(descriptor, 1 << 16)
    except BlockingIOError:
        pass
    finally:
        os.set_blocking(descriptor, True)
    return process.said.decode().splitlines()


def scan_publishing(made, whole):
    """What keeps a finished scan out of the game: an owner, another scan of the run, another shift command."""
    game = made.game()
    shifts = game / "_hockeymon" / "shifts"
    evidence = shifts / "shifts-3.evidence"
    owner = game / "_hockeymon" / "game-operation.yaml"
    owner.parent.mkdir()
    owner.write_text(OWNER)

    def kept(result, why):
        """A scan that is complete and was not published: what it says, and its work file."""
        assert result.returncode == TRY_LATER and progress(result.stdout)[1] == [], result
        last = re.fullmatch(r"hstream-shifts scan: %s \(the scan is complete and its work is kept in "
                            r"(%s/%s-[0-9a-f]{16}\.evidence-work): scan again to publish it\)" % (
                                re.escape(why), re.escape(str(made.per_user(game))), SCAN_RUN), said(result.stderr)[-1])
        assert last, result.stderr
        assert made.kept(game) == [Path(last.group(1)).name, f"{SCAN_RUN}.scanning"], made.kept(game)
        return Path(last.group(1))

    # An operation owns the game: the scan is made, since it reads published files alone, and is not
    # published. Its work is kept, and the game's shift directory is not even made.
    result = made.scan(game)
    work = kept(result, SCAN_OWNED)
    assert progress(result.stdout)[0][-1] == ("scan", 60, 60) and not shifts.exists(), result.stdout
    # Another scan of the same run is at work in the same place: this one stands back, whatever it is asked.
    lock = os.open(made.per_user(game) / f"{SCAN_RUN}.scanning", os.O_RDWR)
    fcntl.flock(lock, fcntl.LOCK_EX)
    for more in ((), ("--restart",)):
        result = made.scan(game, *more)
        assert result.returncode == TRY_LATER and progress(result.stdout)[1] == [], result
        assert said(result.stderr)[-1] == (
            f"hstream-shifts scan: another scan of this run is at work in {made.per_user(game)}: wait until it has "
            "ended, or stop it and scan again"), result.stderr
        assert work.exists()
    os.close(lock)
    # The owner is gone, and another shift command holds the game's shift lock.
    owner.unlink()
    shifts.mkdir()
    held = os.open(shifts / ".lock", os.O_RDWR | os.O_CREAT, 0o600)
    fcntl.flock(held, fcntl.LOCK_EX)
    result = made.scan(game, "--no-wait")
    assert kept(result, f"another shift command holds this game's shift lock, {shifts}/.lock") == work
    assert [step[0] for step in progress(result.stdout)[0]] == ["telemetry"] * len(progress(result.stdout)[0])
    # Without --no-wait the scan waits for that command and says so, and a signal ends the wait: the work is
    # kept as it was.
    waiting = made.start("scan", game, "--work-dir", made.work_of(game))
    try:
        wait_until(lambda: any(line.endswith("waiting for another shift command that changes this game")
                               for line in peek(waiting)), "the scan to wait for the shift lock")
        waiting.send_signal(signal.SIGINT)
        waiting.wait(timeout=30)
    finally:
        if waiting.poll() is None:
            waiting.kill()
    errors = waiting.said.decode() + waiting.stderr.read()
    assert waiting.returncode == STOPPED, (waiting.returncode, errors)
    assert said(errors)[-1] == (f"hstream-shifts scan: stopped; the scan is complete and its work is kept in {work}: "
                                "scan again to publish it"), errors
    assert work.exists() and not evidence.exists()
    waiting.stdout.close()
    waiting.stderr.close()
    os.close(held)
    # Nothing holds the game: the scan that was complete is published without a picture being read again, and
    # says nothing of going on.
    result = made.scan(game)
    finished(result, evidence, 60, 360, 0)
    said_only(result, scanning())
    assert tables(evidence) == whole and made.kept(game) == [] and inventory(game) == list(SCANNED), made.kept(game)

    # Work that a scan of the run under other settings left is dropped only where the command says so.
    owner.write_text(OWNER)
    left = kept(made.scan(game, config=made.baseline((("shifts", "scan", "gate", "share"), "0.25"))), SCAN_OWNED)
    result = made.scan(game, config=made.baseline((("shifts", "scan", "gate", "share"), "0.75")))
    assert result.returncode == REFUSED and left.exists(), result
    assert said(result.stderr)[-1].startswith(
        f"hstream-shifts scan: a scan of this run was begun under other conditions and its work is kept in {left}: ")
    # A scan that was killed leaves the journal of its last commit beside its work: that goes with the work.
    journal = left.with_name(left.name + "-journal")
    journal.write_bytes(b"what a commit that did not end left\n")
    again = kept(made.scan(game, "--restart"), SCAN_OWNED)
    assert again != left and not left.exists() and not journal.exists() and again.exists(), (again, left)
    owner.unlink()
    finished(made.scan(game), evidence, 60, 360, 0)
    assert tables(evidence) == whole and made.kept(game) == [], made.kept(game)


def scan_program(made):
    """The scan is a program of its own, hstream-shifts-scan, which the tool starts from beside its own file:
    what each of the two loads, what the program says by itself, and the tool without it."""
    tool = made.games.tool
    program = tool.with_name("hstream-shifts-scan")
    assert program.is_file(), f"{program} is not built beside the tool: the tool's data names it"
    # The tool names neither the decoder nor the number reader's runtime as needed, and none of the libraries
    # it does name brings one: it starts without them. The program that scans names both, so the names asked
    # for here are the names this build gives them.
    needed = needed_libraries(tool)
    assert needed and not [name for name in needed if DECODER_OR_READER.match(name)], needed
    loaded = loaded_libraries(tool)
    assert not [name for name in loaded if DECODER_OR_READER.match(name)], loaded
    assert set(needed) <= set(loaded), (needed, loaded)
    scans = needed_libraries(program)
    assert {"avcodec", "onnxruntime"} <= {found.group(1) for found in map(DECODER_OR_READER.match, scans) if found}, (
        scans)

    # Started by itself the program takes the command's words and is the command: its lines, its usage under
    # the tool's name, its statuses.
    game = made.games.new()
    usage = f"Usage: hstream-shifts {SCAN} [--no-wait] [--follow-stdin]\n"
    for arguments in (("--help",), (game, "-h")):
        result = made.run(*arguments, tool=program)
        assert (result.returncode, result.stdout, result.stderr) == (DONE, usage + SCAN_SUMMARY, ""), result
    # Its synopsis is a result, as the tool's is: it fails where it cannot be written.
    for started in ((program, "--help"), (tool, "scan", "--help")):
        with open("/dev/full", "wb") as full:
            result = subprocess.run([str(word) for word in started], stdout=full, stderr=subprocess.PIPE, text=True,
                                    stdin=subprocess.DEVNULL, env=made.environment(None, None), timeout=60)
        assert (result.returncode, result.stderr) == (
            FAILED, "hstream-shifts scan: cannot write the usage to the standard output: "
            f"{os.strerror(errno.ENOSPC)}\n"), (started, result)
    for arguments, text in (((), "scan takes a game directory"), ((game, "--fast"), "unknown option --fast"),
                            (("scan", game), "scan takes a game directory")):
        result = made.run(*arguments, tool=program)
        assert (result.returncode, result.stdout) == (USAGE, ""), (arguments, result)
        assert result.stderr == f"hstream-shifts scan: {text}\n" + usage, (arguments, result.stderr)
    missing = (f"{game} has no telemetry database of a completed run of the game game-a (--game-id names the game "
               "where the directory's name is not its id)")
    refused(made.run(game, tool=program), missing, status=MISSING)
    # Through the tool: the same line and the same status, which is the program's.
    refused(made.run("scan", game), missing, status=MISSING)
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)

    # The tool without the program beside it: `scan` is refused by the program's name, with the status of
    # something that is missing, and every other command is what it was. The tool looks beside its own file
    # and nowhere else: the program stands on PATH here and is not taken from there.
    alone = made.root / "alone"
    alone.mkdir()
    shutil.copy2(tool, alone / tool.name)
    on_path = {"PATH": f"{program.parent}{os.pathsep}{os.environ.get('PATH', '')}"}
    for arguments in (("scan", game), ("scan",), ("scan", game, "--fast")):
        result = made.run(*arguments, tool=alone / tool.name, more=on_path)
        assert (result.returncode, result.stdout) == (MISSING, ""), (arguments, result)
        assert result.stderr == (f"hstream-shifts scan: {alone}/hstream-shifts-scan is not there: the scan is a "
                                 "program of its own, which is built and installed beside hstream-shifts\n"), (
                                     arguments, result.stderr)
    result = made.run("scan", "--help", tool=alone / tool.name)
    assert (result.returncode, result.stdout, result.stderr) == (DONE, usage + SCAN_SUMMARY, ""), result
    result = made.run("list", game, tool=alone / tool.name)
    assert result.returncode == MISSING and result.stderr.startswith("hstream-shifts list: "), result
    # A file of the program's name that cannot be started is a failure, said with the system's reason.
    (alone / program.name).write_text("no program\n")
    result = made.run("scan", game, tool=alone / tool.name)
    assert (result.returncode, result.stdout) == (FAILED, ""), result
    assert result.stderr == (f"hstream-shifts scan: cannot start {alone}/hstream-shifts-scan: Permission denied\n"), (
        result.stderr)
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)

    # What the tool hands the program and what it makes of the program's end, on every host: a script of the
    # program's name stands in for it beside the copied tool.
    def stands_in(script):
        (alone / program.name).write_text("#!/bin/sh\n" + script)
        (alone / program.name).chmod(0o755)

    def begun():
        """The copied tool's `scan`, started; the script that stands in has said that it started, and its
        own process number."""
        process = subprocess.Popen([str(alone / tool.name), "scan", "a"], env=made.environment(None, None), text=True,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        line = process.stdout.readline().split()
        assert line[:1] == ["started"] and len(line) == 2, line
        return process, int(line[1])

    def gone(script):
        """Holds that the script has ended, within half a minute; a script that has not is ended here."""
        try:
            wait_until(lambda: ended(script), "the program to end")
        finally:
            if not ended(script):
                os.kill(script, signal.SIGKILL)

    # The command's words, after the two switches every command takes as the command was given them; the
    # tool's standard input and output; and the program's status, whatever it is. A word after `--` is the
    # program's, though it reads as one of the tool's. Where the tool's starter ignores its children's ends,
    # the program's status is the tool's all the same.
    stands_in('printf "%s\\n" "$@"\ncat\nexit 7\n')
    for ignoring in (None, lambda: signal.signal(signal.SIGCHLD, signal.SIG_IGN)):
        result = made.run("scan", "a", "--no-wait", "b c", "--follow-stdin", "--", "--help", tool=alone / tool.name,
                          stdin=None, input="what the tool was given to read\n", preexec_fn=ignoring)
        assert (result.returncode, result.stderr) == (7, ""), result
        assert result.stdout == "--follow-stdin\n--no-wait\na\nb c\n--\n--help\nwhat the tool was given to read\n", (
            result.stdout)
    result = made.run("scan", "a", tool=alone / tool.name)
    assert (result.returncode, result.stdout, result.stderr) == (7, "a\n", ""), result
    # A stop sent to the tool's process alone reaches the program, and the tool ends with the program's
    # status and says nothing of its own.
    stands_in("trap 'echo stopped; exit 42' TERM INT\necho started $$\nwhile :; do sleep 0.02; done\n")
    for number in (signal.SIGTERM, signal.SIGINT):
        process, script = begun()
        process.send_signal(number)
        try:
            output, errors = process.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            gone(script)
            raise AssertionError(f"signal {number} to the tool did not end the program it started") from None
        assert (process.returncode, output, errors) == (42, "stopped\n", ""), (number, process.returncode, errors)
        gone(script)
    # A tool that is killed passes nothing on: the system stops the program.
    process, script = begun()
    process.kill()
    assert process.wait(timeout=30) == -signal.SIGKILL, process.returncode
    gone(script)
    assert process.stdout.read() == "stopped\n" and process.stderr.read() == "", process
    process.stdout.close()
    process.stderr.close()
    # A program that a stop ended before it watched for one has written nothing: the tool says what a scan
    # that was stopped there says. One that any other signal ended is a failure, said with the signal.
    for number in ("TERM", "INT"):
        stands_in(f"kill -{number} $$\n")
        result = made.run("scan", "a", tool=alone / tool.name)
        assert (result.returncode, result.stdout) == (STOPPED, ""), result
        assert result.stderr == "hstream-shifts scan: stopped; nothing was written\n", result.stderr
    stands_in("kill -KILL $$\n")
    result = made.run("scan", "a", tool=alone / tool.name)
    assert (result.returncode, result.stdout) == (FAILED, ""), result
    assert result.stderr == "hstream-shifts scan: hstream-shifts-scan was ended by signal 9 (Killed)\n", result.stderr

    # A stop that reaches the tool after it has set its answer to one and before it starts the program is the
    # command's all the same: no program is started after it. The tool looks whether the program is there
    # between the two; the shim makes that look wait, and the stop is sent into the wait.
    stands_in("echo started\nexit 7\n")
    assert SHIM.is_file(), f"{SHIM} is not built: the test's data names it"
    slowed = {"LD_PRELOAD": str(SHIM), "HSTREAM_SLOW_ACCESS_OF": str(alone / program.name)}
    for number in (signal.SIGTERM, signal.SIGINT):
        process = subprocess.Popen([str(alone / tool.name), "scan", "a"], text=True, stdin=subprocess.DEVNULL,
                                   env={**made.environment(None, None), **slowed, "HSTREAM_SLOW_ACCESS_MS": "60000"},
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            wait_until(lambda: handles(process.pid, number) and sleeps(process.pid), "the tool to look for the program")
            process.send_signal(number)
            output, errors = process.communicate(timeout=30)
        finally:
            if process.poll() is None:
                process.kill()
        assert (process.returncode, output, errors) == (
            STOPPED, "", "hstream-shifts scan: stopped; nothing was written\n"), (number, process.returncode, errors)
    # Without a stop the look ends and the program is started.
    result = made.run("scan", "a", tool=alone / tool.name, more={**slowed, "HSTREAM_SLOW_ACCESS_MS": "200"})
    assert (result.returncode, result.stdout, result.stderr) == (7, "started\n", ""), result


def scan_stops_through_the_tool(made):
    """A stop that is sent to the tool alone is the scan's: the tool passes it on to the program it started and
    ends with that program's status. And a tool that is killed, which can pass nothing on, takes its scan with
    it."""
    config = made.baseline((("shifts", "scan", "minimum_look_interval_ms"), "0"))

    def started(game):
        """A scan whose output goes into a pipe that takes no more: it waits at its first line of progress."""
        read_end, write_end = full_pipe()
        process = made.start("scan", game, "--work-dir", made.work_of(game), config=config, stdout=write_end)
        os.close(write_end)
        wait_until(lambda: any(line.startswith("hstream-shifts scan: scanning ") for line in peek(process)),
                   "the scan to reach its long work")
        return process, read_end, program_of(process)

    # The scan is another process than the tool, the program beside the tool's own file, with the tool's
    # standard input, output and error.
    game = made.game()
    process, read_end, program = started(game)
    assert program not in (None, process.pid), program
    assert os.readlink(f"/proc/{program}/exe") == str(made.games.tool.with_name("hstream-shifts-scan")), program
    assert standard_descriptors(program) == standard_descriptors(process.pid), standard_descriptors(program)
    # The signal goes to the tool's process alone, as a supervisor sends it; no terminal sends it to both.
    process.send_signal(signal.SIGTERM)
    drain(read_end)
    errors = process.said.decode() + process.stderr.read()
    assert process.wait(timeout=60) == STOPPED, (process.returncode, errors)
    # The line is the program's, said once, and the program has ended before the tool has.
    assert said(errors)[1:] == ["hstream-shifts scan: stopped; nothing was written"], errors
    assert not Path(f"/proc/{program}").exists(), program
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)

    # A tool that is killed: the system stops the program, which ends as a scan that is stopped ends.
    game = made.game()
    process, read_end, program = started(game)
    assert program not in (None, process.pid), program
    process.kill()
    assert process.wait(timeout=30) == -signal.SIGKILL, process.returncode
    # Both pipes end when the program has ended: it holds their other ends.
    drain(read_end)
    errors = process.said.decode() + process.stderr.read()
    assert said(errors)[1:] == ["hstream-shifts scan: stopped; nothing was written"], errors
    wait_until(lambda: ended(program), "the program to end after its tool was killed")
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)


def scan_after_the_name(made, whole):
    """A scan whose evidence has its name, where a step after that fails: the flush of the shift directory,
    which is what makes the name last through a power cut, or the refresh of the game's inventory, or both. The
    evidence is published and the command says so, lists it in the game's inventory where it can, keeps its work
    and fails; the next scan publishes once more."""
    def unflushed(game):
        shim = slow(types.SimpleNamespace(directory=game / "_hockeymon" / "shifts"), directory_error=errno.EIO)
        return made.scan(game, more={name: shim[name] for name in ("LD_PRELOAD", "HSTREAM_SLOW_FILES_IN",
                                                                   "HSTREAM_DIRECTORY_FSYNC_ERROR")})

    def left(game):
        shifts = game / "_hockeymon" / "shifts"
        return (f"hstream-shifts scan: {shifts}/shifts-3.evidence holds the whole evidence and has its name, but a "
                f"step after that failed: cannot sync {shifts}: Input/output error. The file is left as it is")

    def kept_too(game, line, and_more=""):
        """The line's end: where the work is kept. Gives the work file."""
        work = re.fullmatch(re.escape(left(game)) + and_more + r" \(the scan's work is kept too, in (%s/%s-[0-9a-f]{16}"
                            r"\.evidence-work): scan again to publish it once more\)" % (
                                re.escape(str(made.per_user(game))), SCAN_RUN), line)
        assert work, line
        return Path(work.group(1))

    game = made.game()
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    result = unflushed(game)
    # Everything a scan that published says, and the failure's status.
    finished(result, evidence, 60, 360, 60, status=FAILED)
    assert len(said(result.stderr)) == 2 and re.fullmatch(scanning(), said(result.stderr)[0]), result.stderr
    work = kept_too(game, said(result.stderr)[1])
    assert tables(evidence) == whole and inventory(game) == list(SCANNED), inventory(game)
    assert made.kept(game) == [work.name, f"{SCAN_RUN}.scanning"], made.kept(game)
    # The next scan goes on with the work that was kept: it reads no picture, publishes once more and takes
    # the work away.
    before = evidence.stat().st_ino
    result = made.scan(game)
    finished(result, evidence, 60, 360, 0)
    said_only(result, scanning())
    assert evidence.stat().st_ino != before and tables(evidence) == whole and made.kept(game) == [], made.kept(game)

    # Where the game's inventory cannot be refreshed either, both are said in the one line, and the evidence
    # is there all the same.
    game = made.game()
    evidence = game / "_hockeymon" / "shifts" / "shifts-3.evidence"
    (game / "_hockeymon" / ".manifest.lock").mkdir(parents=True)
    result = unflushed(game)
    finished(result, evidence, 60, 360, 60, status=FAILED)
    assert len(said(result.stderr)) == 2, result.stderr
    kept_too(game, said(result.stderr)[1], r"\. And the game's inventory could not be refreshed: [^()]+")
    assert tables(evidence) == whole, evidence

    # Where the inventory alone cannot be refreshed, the evidence is published as well, and the command says
    # that, and not that it is still to be published: its summary, its work kept, the status of a failure.
    game = made.game()
    shifts = game / "_hockeymon" / "shifts"
    evidence = shifts / "shifts-3.evidence"
    (game / "_hockeymon" / ".manifest.lock").mkdir(parents=True)
    result = made.scan(game)
    finished(result, evidence, 60, 360, 60, status=FAILED)
    assert len(said(result.stderr)) == 2 and re.fullmatch(scanning(), said(result.stderr)[0]), result.stderr
    unlisted = re.fullmatch(r"hstream-shifts scan: shifts-3\.evidence is published, but the game's inventory could not "
                            r"be refreshed: [^()]+ \(the scan's work is kept too, in (%s/%s-[0-9a-f]{16}"
                            r"\.evidence-work): scan again to publish it once more\)" % (
                                re.escape(str(made.per_user(game))), SCAN_RUN), said(result.stderr)[1])
    assert unlisted, result.stderr
    assert tables(evidence) == whole and made.kept(game) == [Path(unlisted.group(1)).name, f"{SCAN_RUN}.scanning"], (
        made.kept(game))
    # With the inventory's lock a lock again, the next scan publishes once more, lists the evidence and takes
    # the work away.
    (game / "_hockeymon" / ".manifest.lock").rmdir()
    result = made.scan(game)
    finished(result, evidence, 60, 360, 0)
    assert inventory(game) == list(SCANNED) and made.kept(game) == [], (inventory(game), made.kept(game))


def scan_readers(made):
    """A reader's model that cannot be had is something missing, and nothing is scanned without it."""
    game = made.game()
    garbage = made.root / "garbage.onnx"
    garbage.write_bytes(b"no model at all")
    renamed = made.root / "renamed.onnx"
    renamed.write_bytes(stand_in(made.table, "other_output_name"))
    for model in (made.root / "no-such.onnx", garbage, renamed):
        result = made.scan(game, model=model)
        assert result.returncode == MISSING and result.stdout == "", (model, result)
        (line,) = said(result.stderr)
        assert line.startswith("hstream-shifts scan: the number reader's model could not be had: "), line
    assert not (game / "_hockeymon").exists() and made.kept(game) == [], made.kept(game)


def scan_default_work(made, whole):
    """Without --work-dir a scan's work goes under the product's home, where that lies on a local disk."""
    kind = subprocess.run(["stat", "-f", "-c", "%t", str(made.home)], capture_output=True, text=True, check=False)
    if kind.returncode != 0 or kind.stdout.strip() in ("6969", "517b", "ff534d42", "fe534d42", "65735546", "1021994",
                                                         "858458f6"):
        print("SKIPPED: the test's directory is not on a local disk, where a scan keeps no work: a scan without "
              "--work-dir did not run")
        return
    (made.home / ".hstream").mkdir()
    game = made.game()
    owner = game / "_hockeymon" / "game-operation.yaml"
    owner.parent.mkdir()
    owner.write_text(OWNER)
    result = made.run("scan", game)
    assert result.returncode == TRY_LATER, result
    work = re.search(r" its work is kept in (\S+): scan again to publish it\)$", said(result.stderr)[-1])
    assert work, result.stderr
    work = Path(work.group(1))
    assert work.parent.parent == made.home / ".hstream" and re.fullmatch(
        r"hstream-shifts-%d-[0-9a-f]{16}" % os.geteuid(), work.parent.name), work
    owner.unlink()
    finished(made.run("scan", game), game / "_hockeymon" / "shifts" / "shifts-3.evidence", 60, 360, 0)
    assert tables(game / "_hockeymon" / "shifts" / "shifts-3.evidence") == whole and os.listdir(work.parent) == []
    # The game holds this scan's evidence now, and none of the places a scan looks at holds work of it: nothing
    # is scanned.
    result = made.run("scan", game)
    assert result.returncode == DONE and result.stdout.endswith("--restart scans the run anew\n"), result
    assert os.listdir(work.parent) == [], os.listdir(work.parent)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:6]), sys.argv[6])
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
