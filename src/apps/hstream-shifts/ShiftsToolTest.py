#!/usr/bin/env python3
"""Runs the built hstream-shifts on MP4s written by hand (//src/libs/media:synthetic_mp4_file).

`cut` end to end, each exit status the command can give with the line it says, what stops it (a line `q` or
`quit`, the end of its standard input under --follow-stdin, SIGINT, SIGTERM) and what it leaves behind: one
file when it ends well, nothing otherwise. No encoder and no decoder is needed: whether a cut holds its
source's pictures is //src/libs/media:mp4_splice_test's to say.
"""

import os
from pathlib import Path
import resource
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time
import traceback

DONE, FAILED, USAGE, REFUSED, MISSING, STOPPED = 0, 1, 64, 65, 69, 130

SYNOPSIS = "Usage: hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture] [--follow-stdin]\n"
SUMMARY = "Copies the time ranges RANGES.txt lists out of SOURCE.mp4 into the new file OUT.mp4, without decoding.\n"
ALL = ("Usage: hstream-shifts COMMAND ... [--follow-stdin]\n"
       "  hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture]\n"
       "      " + SUMMARY +
       "A command stops on SIGINT and SIGTERM. With --follow-stdin it also stops on a line `q` or `quit`\n"
       "and at the end of its standard input. docs/shift-videos.md has the details and the exit statuses.\n")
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
        other_sources(tool, root, maker)
        usage(tool, root, source, ranges)
        refusals(tool, root, source, ranges, written(maker, "reordered", root / "reordered.mp4"))
        failures(tool, root, source, ranges)
        stops(tool, root, source, ranges)
        hevc(tool, root, ranges, written(maker, "hevc", root / "hevc.mp4"))
        whole_groups(tool, root, written(maker, "hevc-reordering", root / "master.mp4"))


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


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
