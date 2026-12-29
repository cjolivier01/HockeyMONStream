#!/usr/bin/env python3
"""Runs the built hstream-shifts on MP4s written by hand (//src/libs/media:synthetic_mp4_file).

`cut` end to end, each exit status the command can give, what stops it (a line `q` or `quit`, the end of
its standard input under --follow-stdin, SIGINT, SIGTERM) and what it leaves behind: one file when it ends
well, nothing otherwise. No encoder and no decoder is needed: whether a cut holds its source's pictures is
//src/libs/media:mp4_splice_test's to say.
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
import traceback

DONE, FAILED, USAGE, REFUSED, MISSING, STOPPED = 0, 1, 64, 65, 69, 130


def written(maker, kind, path):
    """Four seconds at 30 pictures a second with sound, a key picture every ten, the index first.

    `kind` is h264, hevc (an IDR picture first, CRA pictures after it) or reordered (the H.264 file with
    its pictures presented in another order than they are decoded).
    """
    subprocess.run([str(maker), kind, str(path), "120", "index-first"], check=True, timeout=60)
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
        usage(tool, root, source, ranges)
        refusals(tool, root, source, ranges, written(maker, "reordered", root / "reordered.mp4"))
        failures(tool, root, source, ranges)
        stops(tool, root, source, ranges)
        hevc(tool, root, ranges, written(maker, "hevc", root / "hevc.mp4"))


def cut_end_to_end(tool, root, source, ranges):
    case = Case(tool, root)
    done = case.run("cut", source, case.out, ranges)
    assert done.returncode == DONE, done
    assert done.stderr == "", done.stderr
    size = case.out.stat().st_size
    # Where each range begins: on the key picture at or before its start, and one after the other in the cut.
    assert done.stdout.splitlines() == [
        "range 1: 00:00:01.000 to 00:00:02.000 begins 0.000 s early, at 00:00:00.000 of the cut",
        "range 2: 00:00:02.500 to 00:00:03.000 begins 0.167 s early, at 00:00:01.000 of the cut",
        "range 3: 00:00:03.250 to 00:00:03.500 begins 0.250 s early, at 00:00:01.666 of the cut",
        f"HSTREAM_SHIFTS stage=cut done={size} total={size}",
        f"cut 3 ranges into {case.out}: 00:00:02.166 of video, {size} bytes; the sound ends 0.009 s after the video",
    ], done.stdout
    assert boxes(case.out) == ["ftyp", "moov", "mdat"], boxes(case.out)
    assert case.left() == ["cut.mp4"], case.left()
    # A new file as any other of this user's: not the private mode of the temporary it was written through.
    mask = os.umask(0)
    os.umask(mask)
    assert stat.S_IMODE(case.out.stat().st_mode) == 0o666 & ~mask, oct(case.out.stat().st_mode)

    # The two switches are taken for an H.264 source too, where neither changes the cut, and so are words
    # after `--`, which are files whatever they look like.
    plain = case.out.read_bytes()
    for arguments in (("--idr-only", "--no-end-of-sequence", source, "OUT", ranges),
                      ("--", source, "OUT", ranges),
                      (source, "--idr-only", "OUT", "--", ranges)):
        again = Case(tool, root)
        result = again.run("cut", *[again.out if word == "OUT" else word for word in arguments])
        assert result.returncode == DONE and again.out.read_bytes() == plain, (arguments, result)
    dashed = Case(tool, root)
    result = dashed.run("cut", source, dashed.out, "--", "--no-end-of-sequence")
    assert result.returncode == MISSING and "--no-end-of-sequence is not there" in result.stderr, result

    # Whoever reads the tool's output may go away: the cut is made all the same.
    deaf = Case(tool, root)
    read_end, write_end = os.pipe()
    os.close(read_end)
    result = deaf.run("cut", source, deaf.out, ranges, stdout=write_end)
    os.close(write_end)
    assert result.returncode == DONE and deaf.out.read_bytes() == plain, result

    # More ranges than a chapter list holds are cut without one, and the tool says so.
    many = root / "many.txt"
    many.write_text("00:00:01 00:00:01.1\n" * 256)
    crowded = Case(tool, root)
    result = crowded.run("cut", source, crowded.out, many)
    assert result.returncode == DONE and "more than 255 ranges, so the cut has no chapter list" in result.stderr, result
    assert b"chpl" not in crowded.out.read_bytes() and b"chpl" in plain
    many.write_text("00:00:01 00:00:01.1\n" * 255)
    listed = Case(tool, root)
    result = listed.run("cut", source, listed.out, many)
    assert result.returncode == DONE and result.stderr == "" and b"chpl" in listed.out.read_bytes(), result
    assert b"Range 255 of 255, from 00:00:01.000" in listed.out.read_bytes()


def usage(tool, root, source, ranges):
    case = Case(tool, root)
    for arguments in ((), ("slice",), ("cut",), ("cut", source, case.out), ("cut", source, case.out, ranges, ranges),
                      ("cut", source, case.out, ranges, "--fast"), ("cut", "--follow-stdin"), ("--follow-stdin",)):
        result = case.run(*arguments)
        assert result.returncode == USAGE, (arguments, result)
        assert "Usage: hstream-shifts" in result.stderr and result.stdout == "", (arguments, result)
        assert case.left() == [], (arguments, case.left())
    assert "unknown option --fast" in case.run("cut", source, case.out, ranges, "--fast").stderr
    assert "unknown command" in case.run("slice").stderr
    for arguments in (("--help",), ("-h",), ("cut", "--help"), ("cut", source, "-h", case.out)):
        result = case.run(*arguments)
        assert result.returncode == DONE and result.stderr == "", (arguments, result)
        assert "cut SOURCE.mp4 OUT.mp4 RANGES.txt [--idr-only] [--no-end-of-sequence]" in result.stdout, result.stdout
    assert case.left() == [], case.left()


def refusals(tool, root, source, ranges, reordered):
    def refused(name, text, *words, status=REFUSED):
        case = Case(tool, root)
        listing = root / f"{name}.txt"
        if isinstance(text, bytes):
            listing.write_bytes(text)
        else:
            listing.write_text(text)
        result = case.run("cut", source, case.out, listing)
        assert result.returncode == status, (name, result)
        for word in words:
            assert word in result.stderr, (name, word, result.stderr)
        assert result.stdout == "" and case.left() == [], (name, result.stdout, case.left())
        return result

    # A row that cannot be read is named by its line, and its text is not repeated: such lists come from
    # sheets whose cells hold more than times.
    result = refused("words", "00:00:01 00:00:02\n\nSOMEBODY 00:00:03\n", "words.txt line 3 is not `START END`")
    assert "SOMEBODY" not in result.stderr, result.stderr
    refused("three-fields", "00:00:01 00:00:02 00:00:01.5\n", "line 1 is not `START END`")
    refused("one-field", "# first\n00:00:01\n", "line 2 is not `START END`")
    refused("comment-after", "00:00:01 00:00:02 # shift 1\n", "line 1 is not `START END`")
    refused("reversed", "00:00:01 00:00:02\n00:00:03 00:00:02\n", "line 2 ends at or before its start")
    refused("no-length", "1 1\n", "line 1 ends at or before its start")
    refused("nothing", "# no ranges\n\n", "nothing.txt holds no range")
    refused("empty", "", "empty.txt holds no range")
    refused("too-large", "# " + "x" * (1 << 20) + "\n00:00:01 00:00:02\n",
            "too-large.txt is larger than a list of ranges")
    refused("past-the-end", "00:00:01 00:00:02\n00:00:04 00:00:05\n",
            "Range 2 (00:00:04.000 to 00:00:05.000) holds no picture: the video runs from 00:00:00.000 to 00:00:04.000")
    # The largest list that is taken: a megabyte to the byte.
    case = Case(tool, root)
    largest = root / "largest.txt"
    row = "00:00:01 00:00:02\n"
    largest.write_text("#" + "x" * ((1 << 20) - len(row) - 2) + "\n" + row)
    assert largest.stat().st_size == 1 << 20
    assert case.run("cut", source, case.out, largest).returncode == DONE

    # Times: what is one and what is not.
    for good in ("0 1", "00:00:00.000 0:00:01", "59.999 60", "1:00 1:00.5", "000001 2", "0:59:59 1:00:00"):
        case = Case(tool, root)
        listing = root / "time.txt"
        listing.write_text(good + "\n")
        result = case.run("cut", source, case.out, listing)
        # Read as a time: the only refusal left is a range past the four seconds of the source.
        assert result.returncode == DONE or "holds no picture" in result.stderr, (good, result)
    for bad in ("1: 2", ":01 2", "1:2 3", "0:60 0:61", "1:00:00:00 2:00:00:00", "1.0005 2", "1. 2", "-1 2", "1,5 2",
                "0000001 2", "1e0 2", "+1 2", "1:60:00 2:00:00", "01:1 2", "1.5s 2"):
        refused("bad-time", bad + "\n", "line 1 is not `START END`")

    # A source the splice does not take is refused by what it is; one that is damaged is a failure.
    case = Case(tool, root)
    result = case.run("cut", reordered, case.out, ranges)
    assert result.returncode == REFUSED and "in another order than it decodes them" in result.stderr, result
    assert case.left() == [], case.left()

    # An output that exists is refused and stays as it is.
    case = Case(tool, root)
    case.out.write_text("kept")
    result = case.run("cut", source, case.out, ranges)
    assert result.returncode == REFUSED, result
    assert f"{case.out} exists, and cut does not replace a file" in result.stderr, result
    assert case.out.read_text() == "kept" and case.left() == ["cut.mp4"], case.left()
    # The source itself is such an output.
    result = case.run("cut", source, source, ranges)
    assert result.returncode == REFUSED and "exists, and cut does not replace a file" in result.stderr, result

    # What is not there is not the same as what is refused.
    case = Case(tool, root)
    result = case.run("cut", root / "absent.mp4", case.out, ranges)
    assert result.returncode == MISSING and "absent.mp4 is not there" in result.stderr, result
    result = case.run("cut", source, case.out, root / "absent.txt")
    assert result.returncode == MISSING and "absent.txt is not there" in result.stderr, result
    assert case.left() == [], case.left()


def failures(tool, root, source, ranges):
    case = Case(tool, root)
    damaged = root / "damaged.mp4"
    damaged.write_bytes(source.read_bytes()[:200])
    result = case.run("cut", damaged, case.out, ranges)
    assert result.returncode == FAILED and "ends inside its moov box" in result.stderr, result
    result = case.run("cut", source, case.directory / "no-such-directory" / "cut.mp4", ranges)
    assert result.returncode == FAILED and "cannot create" in result.stderr, result
    result = case.run("cut", source, case.out, case.directory)
    assert result.returncode == FAILED and "cannot read" in result.stderr, result
    assert case.left() == [], case.left()

    # A write that fails part of the way, here at a size limit of one page: no file, and nothing left.
    def limited():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

    result = case.run("cut", source, case.out, ranges, preexec_fn=limited)
    assert result.returncode == FAILED and "Cannot write the cut file" in result.stderr, result
    assert case.left() == [], case.left()


def stops(tool, root, source, ranges):
    def stopped(result, case):
        assert result.returncode == STOPPED, result
        assert "stopped; no file was written" in result.stderr, result.stderr
        assert "HSTREAM_SHIFTS" not in result.stdout and case.left() == [], (result.stdout, case.left())

    # A line `q` or `quit` on standard input, with the input still open, stops a cut started with --follow-stdin.
    for line in (b"q\n", b"quit\n", b"quit\r\n", b"wait\nq\n", b"a line that is far longer than any command\nq\n"):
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
    for line in (b"", b"x\nqq\nQ\nquit now\n q\nq \n", b"q", b"quit"):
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
        process = subprocess.Popen([str(tool), "cut", str(source), str(case.out), str(listing)],
                                   stdin=subprocess.DEVNULL, stdout=write_end, stderr=subprocess.PIPE, text=True)
        os.close(write_end)
        with open(listing, "w") as pipe:
            pipe.write(ranges.read_text())
        process.send_signal(number)
        drain(read_end)
        errors = process.stderr.read()
        assert process.wait(timeout=60) == STOPPED, (number, process.returncode, errors)
        assert "stopped; no file was written" in errors and case.left() == [], (errors, case.left())

    # A signal while the tool waits for its list: the wait ends. The signal is sent until the tool is gone,
    # because one that arrives between two of the tool's steps interrupts nothing.
    case = Case(tool, root)
    listing = root / "ranges-never.fifo"
    os.mkfifo(listing)
    process = subprocess.Popen([str(tool), "cut", str(source), str(case.out), str(listing)],
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    with open(listing, "w"):
        for _ in range(3000):
            process.send_signal(signal.SIGTERM)
            try:
                process.wait(timeout=0.01)
                break
            except subprocess.TimeoutExpired:
                pass
    assert process.returncode == STOPPED and case.left() == [], (process.returncode, process.stderr.read())
    process.stdout.close()
    process.stderr.close()


def hevc(tool, root, ranges, source):
    """The two switches reach the splice: with an HEVC source each changes the cut."""
    sizes = {}
    for name, flags in (("closed", ()), ("open", ("--no-end-of-sequence",)), ("idr", ("--idr-only",))):
        case = Case(tool, root)
        result = case.run("cut", source, case.out, ranges, *flags)
        assert result.returncode == DONE and result.stderr == "", (name, result)
        sizes[name] = case.out.stat().st_size
        early = [line.split(" begins ")[1].split(" s early")[0] for line in result.stdout.splitlines()[:3]]
        # The source's one IDR picture is its first; with --idr-only every range goes back to it.
        assert early == (["1.000", "2.500", "3.250"] if name == "idr" else ["0.000", "0.167", "0.250"]), (name, early)
    # Six bytes close each of the three ranges.
    assert sizes["closed"] == sizes["open"] + 18, sizes


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
