#!/usr/bin/env python3
"""Runs the built hstream-shifts on MP4s written by hand (//src/libs/media:synthetic_mp4_file) and on made-up games.

`cut` end to end, each exit status the command can give with the line it says, what stops it (a line `q` or
`quit`, the end of its standard input under --follow-stdin, SIGINT, SIGTERM) and what it leaves behind: one
file when it ends well, nothing otherwise. No encoder and no decoder is needed: whether a cut holds its
source's pictures is //src/libs/media:mp4_splice_test's to say.

`import` and `list` on games made here: a table, one player's times and a detector's document become lists
under `_hockeymon/shifts/`, the game's inventory names them with the producer `shifts`, the game's root gains
no file, and each exit status the two commands can give is given. Every game, player and number is made up;
SOMEBODY stands where a sheet holds a person's name.

`scan` on a made-up run: a telemetry database written from the shipped schema, an archive that this host's
ffmpeg encodes from pictures drawn here, in which one standing player's sweater shows three stripes, and a
graph of three nodes that stands in for the reader's model and reads those stripes as a number
(//src/libs/shifts:number_reader_stand_ins). What `scan` takes and refuses, its evidence file table by table,
a scan stopped in its middle and gone on with, and what keeps a finished scan out of the game. The scans that
read pictures say SKIPPED on a host whose ffmpeg encodes no H.264, and on a build that decodes none in
software, where `scan` refuses every archive by name; what a scan refuses before it reads a picture is held
on every host.
"""

import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import resource
import shutil
import signal
import sqlite3
import stat
import struct
import subprocess
import sys
import tempfile
import time
import traceback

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
SCAN = ("scan GAME [--run N | --database FILE --archive FILE [--pairing-asserted]] [--allow-drawn-picture]\n"
        "      [--restart] [--work-dir DIR] [--game-start TIME] [--game-id ID]")
SCAN_SUMMARY = ("Reads the sweater numbers of a finished run from its Program archive and its telemetry into the "
                "game's evidence file.\n")
ALL = ("Usage: hstream-shifts COMMAND ... [--no-wait] [--follow-stdin]\n"
       "  hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]\n"
       "      " + SUMMARY +
       "  hstream-shifts " + IMPORT + "\n      " + IMPORT_SUMMARY +
       "  hstream-shifts " + LIST + "\n      " + LIST_SUMMARY +
       "  hstream-shifts " + SCAN + "\n      " + SCAN_SUMMARY +
       "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
       "and at the end of its standard input. A command that changes a game waits while another shift\n"
       "command changes the same game; with --no-wait it ends with status 75 instead.\n"
       "docs/shift-videos.md has the details and the exit statuses.\n")
NOT_A_RANGE = " is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55"
STOPPED_LINE = "hstream-shifts cut: stopped; no file was written\n"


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


def first_chapter(path):
    """Where a cut's first chapter begins, in units of 100 ns, and its title."""
    data = path.read_bytes()
    at = data.index(b"chpl") + 4 + 8 + 1
    length = data[at + 8]
    return struct.unpack(">Q", data[at:at + 8])[0], data[at + 9:at + 9 + length].decode()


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


def close_input():
    try:
        os.close(0)
    except OSError:
        pass


def handles(pid, number):
    """Whether a process has a handler for a signal, as the kernel tells it."""
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("SigCgt:"):
            return bool(int(line.split()[1], 16) & (1 << (number - 1)))
    return False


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


def main(tool, maker, baseline, schema, table):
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
        other_sources(tool, root, maker)
        usage(tool, root, source, ranges)
        refusals(tool, root, source, ranges, written(maker, "reordered", root / "reordered.mp4"))
        failures(tool, root, source, ranges)
        stops(tool, root, source, ranges)
        hevc(tool, root, ranges, written(maker, "hevc", root / "hevc.mp4"))
        whole_groups(tool, root, written(maker, "hevc-reordering", root / "master.mp4"))

        games = Games(tool, root, baseline, schema)
        import_a_table(games)
        import_times(games)
        import_a_document(games)
        lists(games)
        import_usage(games)
        import_refusals(games)
        import_edges(games)
        waits_and_owners(games)
        configuration(games)
        scans(games, maker, table)


def cut_end_to_end(tool, root, source, ranges):
    case = Case(tool, root)
    done = case.run("cut", source, case.out, ranges)
    assert done.returncode == DONE, done
    assert done.stderr == "", done.stderr
    size = case.out.stat().st_size
    # Where each range begins: on the key picture at or before its start, and one after the other in the cut.
    assert done.stdout == (
        "range 1: 00:00:01.000 to 00:00:02.000 begins 0.000 s early, at 00:00:00.000 of the cut\n"
        "range 2: 00:00:02.500 to 00:00:03.000 begins 0.166 s early, at 00:00:01.000 of the cut\n"
        "range 3: 00:00:03.250 to 00:00:03.500 begins 0.250 s early, at 00:00:01.666 of the cut\n"
        f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n"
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
    # With its standard input closed the tool's first file gets descriptor 0, and is a file like any other.
    closed = Case(tool, root)
    result = closed.run("cut", source, closed.out, ranges, stdin=None, preexec_fn=close_input)
    assert result.returncode == DONE and closed.out.read_bytes() == plain, result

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
    nowhere = case.directory / "no-such-directory" / "cut.mp4"
    result = case.run("cut", source, nowhere, ranges)
    assert result.returncode == FAILED and result.stdout == "", result
    assert result.stderr == (f"hstream-shifts cut: cannot create {nowhere}: Cannot open Program output directory: "
                             "No such file or directory\n"), result.stderr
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


def stops(tool, root, source, ranges):
    def stopped(result, case):
        assert result.returncode == STOPPED, result
        assert result.stderr == STOPPED_LINE, result.stderr
        assert "HSTREAM_SHIFTS" not in result.stdout and case.left() == [], (result.stdout, case.left())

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
        assert result.stdout == (
            "range 1: 00:00:00.600 to 00:00:00.700 begins 0.100 s early and ends 0.300 s late, "
            "at 00:00:00.000 of the cut\n"
            "range 2: 00:00:01.000 to 00:00:02.000 begins 0.000 s early, at 00:00:00.500 of the cut\n"
            "range 3: 00:00:03.200 to 00:00:03.900 begins 0.200 s early and ends 0.100 s late, "
            "at 00:00:01.500 of the cut\n"
            f"HSTREAM_SHIFTS stage=cut done={size} total={size}\n"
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


def import_usage(games):
    game = games.new()
    usage = f"Usage: hstream-shifts {IMPORT} [--no-wait] [--follow-stdin]\n"
    base = (game, "--name", "a", games.table)
    table = base + ("--format", "table")
    name = ("--name names the import: a small letter or a digit, then up to 31 small letters, digits, underscores and "
            "hyphens")
    clock = "--clock says what the file's times are: game, or archive with --archive FILE"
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
    # Nothing of the game was touched, and what is said repeats no name a person typed for a list.
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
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
    # A file that cannot be read is a failure, and so is a shift directory that is not the game's own.
    result = games.run("import", game, game, *base)
    assert result.returncode == FAILED and result.stderr == (
        f"hstream-shifts import: cannot read {game}: Is a directory\n"), result
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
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

    # An operation owns the game: the import stops at once with the owner's record and where it is released.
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

    def run(self, *arguments, config=None, model=None, managed=False, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.run([str(self.games.tool), *map(str, arguments)],
                              env=self.environment(config, model, managed), text=True, capture_output=True,
                              timeout=120, **options)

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
OWNER = ("schema: 2\ngame_admission: exclusive\nkind: pipeline\nid: made-up-run\ntoken: a-token-nobody-reads\n"
         "host: host-a\nboot_id: 00000000-0000-4000-8000-000000000000\nworkflow_directory: \"\"\nprocess_id: 4242\n"
         "revision: 1\ncancel_requested: false\nstarted_unix_ms: 1798502400000\nprocess_start_ticks: 0\n")
OWNED = ("an operation owns this game: pipeline made-up-run on host-a, process 4242, since 2026-12-29T00:00:00Z. Try "
         "again when it has ended; if it has died, the desktop's Review ownership releases the game")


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


def finished(result, evidence, instants, looks, added, decoded=None, numbers="17:60", first=0, flagged=0):
    """Holds what a scan that ended well said on its standard output, and gives the looks the gate kept.

    `added` is how many instants this run of the command scanned, from instant `first` on, and `decoded` how
    many pictures it decoded for them: every one, unless said otherwise. A scan that only published scanned
    none.
    """
    assert result.returncode == DONE, result
    steps, lines = progress(result.stdout)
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
    scan_publishing(made, whole)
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
    refused(made.scan(game), f"{game} has no telemetry database of a completed run of the game game-a (--game-id "
            "names the game where the directory's name is not its id)")
    # A hand-written archive, 120 pictures at 30 a second with a key picture every ten, and its run.
    written(made.maker, "h264", game / SCAN_ARCHIVE)
    run = write_run(games.root / "run-120.db", games.schema, 120, rate=(30, 1))
    shutil.copyfile(run, game / SCAN_DATABASE)
    shutil.copyfile(run, game / "game-a_telemetry-4.db")
    refused(made.scan(game), f"{game} has 2 telemetry databases (runs 3, 4): name the run with --run N, or its "
            "files with --database and --archive")
    refused(made.scan(game, "--run", "9"), f"{game} has no telemetry database of run 9")
    refused(made.scan(game, "--run", "4"), f"{game} holds no archive of run 4 that a scan reads (program_4k, "
            "program): --database FILE --archive FILE names a pair that is not named alike")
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
            "(--game-id names the game where the directory's name is not its id)")
    refused(made.scan(other, "--game-id", "game-a"), f"{other} holds no archive of run 3 that a scan reads "
            "(program_4k, program): --database FILE --archive FILE names a pair that is not named alike")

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
    said_only(result, scanning())
    after = evidence.stat()
    assert (before.st_ino, before.st_mtime_ns, before.st_size) == (after.st_ino, after.st_mtime_ns, after.st_size)
    assert made.kept(game) == [], made.kept(game)
    # A scan computes on a share of the CPUs it may use, and on all of them under a managed runtime: with a
    # hundredth of them that is one thread to read and one to decode, and under a managed runtime, on a host of
    # three CPUs or more, two that decode.
    hundredth = made.baseline((("shifts", "scan", "cpu_fraction"), "0.01"))
    result = made.scan(game, config=hundredth)
    assert result.returncode == DONE and said(result.stderr)[0].endswith(
        ": 60 key pictures, 1 thread reading and 1 decoding"), result.stderr
    if len(os.sched_getaffinity(0)) >= 3:
        result = made.scan(game, config=hundredth, managed=True)
        assert result.returncode == DONE and said(result.stderr)[0].endswith(" reading and 2 decoding"), result.stderr
    # A runtime is managed where its variable is 1: one whose variable is 0 computes on its share.
    result = made.scan(game, config=hundredth, managed="0")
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
    # A work directory that is not there is refused when the scan comes to its work.
    result = made.run("scan", game, "--restart", "--work-dir", made.work / "no-such-directory")
    assert result.returncode == REFUSED and progress(result.stdout)[1] == [], result
    assert said(result.stderr)[-1] == (f"hstream-shifts scan: {made.work}/no-such-directory is not the full path of "
                                       "a directory that is there"), result.stderr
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
    result = made.scan(game)
    assert result.returncode == REFUSED and result.stdout == "", result
    (line,) = said(result.stderr)[1:]
    assert line.startswith("hstream-shifts scan: the run drew into its own picture: ") and line.endswith(
        ". Digits drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the same"), line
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
    (line,) = said(result.stderr)[1:]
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


def stop_half_way(made, game, config, *more):
    """Starts a scan and stops it with SIGINT in its middle. Gives the command's status, output and errors.

    The middle is known by whichever comes first: the scan's process has read two fifths of the archive's
    bytes since it said that it scans; its work file has grown since then, which it does when the first 512
    instants are committed; or the scan says that it is past its first instant, which it does after a second.
    """
    size = (game / SCAN_ARCHIVE).stat().st_size

    def read_bytes():
        try:
            return int(re.search(r"rchar: (\d+)", Path(f"/proc/{process.pid}/io").read_text()).group(1))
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
    work = kept(result, OWNED)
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
    left = kept(made.scan(game, config=made.baseline((("shifts", "scan", "gate", "share"), "0.25"))), OWNED)
    result = made.scan(game, config=made.baseline((("shifts", "scan", "gate", "share"), "0.75")))
    assert result.returncode == REFUSED and left.exists(), result
    assert said(result.stderr)[-1].startswith(
        f"hstream-shifts scan: a scan of this run was begun under other conditions and its work is kept in {left}: ")
    # A scan that was killed leaves the journal of its last commit beside its work: that goes with the work.
    journal = left.with_name(left.name + "-journal")
    journal.write_bytes(b"what a commit that did not end left\n")
    again = kept(made.scan(game, "--restart"), OWNED)
    assert again != left and not left.exists() and not journal.exists() and again.exists(), (again, left)
    owner.unlink()
    finished(made.scan(game), evidence, 60, 360, 0)
    assert tables(evidence) == whole and made.kept(game) == [], made.kept(game)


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
        main(*(Path(argument).resolve() for argument in sys.argv[1:6]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
