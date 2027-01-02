#!/usr/bin/env python3
"""Runs the built hstream-shifts where it makes pictures: `stills`, a grid of one player's shifts.

The pictures are drawn here: an archive this host's ffmpeg encodes from pictures of one colour each with a
bright rectangle where a player would stand, every picture a key picture, and a list written by hand whose
looks name pictures of it. No picture of anybody. What is held: the grid a player gets, read back pixel by
pixel (which picture each cell shows, where the look's box is outlined, what a cell without a look is); its
name under the game's `shifts/` and the name's version; each way to choose the list; `--out` and what it
refuses; a shift that was given to a player, which shows as a place; the shift lock, a game's owner, a stop;
what the inventory lists; each exit status the command can give; and a baseline that lacks a key.

`stills` is a command of the program the tool starts for a scan, hstream-shifts-scan, which holds the
decoder: started through the tool and by the program itself, and refused by the program's name where the tool
stands without it.

A build whose libavcodec decodes no picture in software, the Jetson's, refuses `stills` before it reads
anything of the game, once its command line and the baseline are read. Where the build has a decoder, a
library preloaded into the program stands in for such a libavcodec (NoSoftwareDecoderShim.c), and the refusal
and its place behind the baseline are held all the same. On a build that decodes none, and on a host whose
ffmpeg encodes no H.264, the test says SKIPPED once `usage` has run: every other case is left out there, the
ones that read no picture among them. On such a build the refusal's own sentence is held before that.

Every game, player and number is made up.
"""

import errno
import fcntl
import json
import os
from pathlib import Path
import platform
import re
import resource
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import traceback
import types
import zlib

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import ShiftsToolTest as base  # noqa: E402  pylint: disable=wrong-import-position

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130

STILLS = "stills GAME --player SIDE:NUMBER [--shifts NAME | --run N] [--out FILE.png] [--game-id ID]"
STILLS_SUMMARY = ("Writes one picture of a player, a crop for each of his shifts at the surest read of his number, "
                  "into GAME/shifts/.\n")
USAGE_TEXT = f"Usage: hstream-shifts {STILLS} [--no-wait] [--follow-stdin]\n"
ARCHIVE = "game-a-program_4k_output-with-audio-3.mp4"
# The archive's pictures: 640 by 360, thirty a second, ninety of them, every one a key picture.
WIDTH, HEIGHT, PICTURES = 640, 360, 90
# Where the player stands in every picture, and his colour: left, top, width, height.
PLAYER = (300, 100, 40, 80)
YELLOW = (240, 240, 40)
# The game time of the archive's first picture.
ORIGIN_MS = 300000
# The grid's colours (ShiftStills.h), and its shape as the shipped baseline has it.
GROUND, EMPTY, READ, PLACE, DROPPED = (24, 24, 28), (52, 52, 60), (80, 220, 120), (255, 170, 40), (220, 70, 70)
COLUMNS, CELL_WIDTH, CELL_HEIGHT, CAPTION, GAP = 6, 240, 320, 24, 6
# Stands in for a libavcodec without a decoder that decodes on the CPU.
NO_DECODER = Path(os.environ.get("HSTREAM_NO_SOFTWARE_DECODER_SHIM",
                                 "src/apps/hstream-shifts/no_software_decoder_shim.so")).resolve()
NOT_HERE = (". Stills are cut out of published files: make them on a desktop that holds the game. list, correct "
            "and video work here\n")
# What a command says of a game an operation owns.
OWNED = "hstream-shifts stills:" + base.OWNED.rstrip("\n")


def ground(picture):
    """The colour of an archive's picture: one colour a picture, five in turn."""
    return (40 + 40 * (picture % 5), 60, 200 - 30 * (picture % 5))


def drawn(picture):
    """One picture: its ground, and the player's rectangle."""
    row = bytearray(bytes(ground(picture)) * WIDTH)
    plain = bytes(row)
    left, top, width, height = PLAYER
    row[3 * left:3 * (left + width)] = bytes(YELLOW) * width
    return plain * top + bytes(row) * height + plain * (HEIGHT - top - height)


def encoded(path):
    """The archive, where this host's ffmpeg makes one; None where it does not."""
    encoder = shutil.which("ffmpeg")
    if encoder is None:
        return None
    command = [encoder, "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24",
               "-s", f"{WIDTH}x{HEIGHT}", "-r", "30", "-i", "-", "-an", "-c:v", "libx264", "-preset", "ultrafast",
               "-crf", "10", "-bf", "0", "-g", "1", "-keyint_min", "1", "-sc_threshold", "0", "-pix_fmt", "yuv420p",
               "-movflags", "+faststart", str(path)]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stderr=subprocess.DEVNULL) as process:
        try:
            for picture in range(PICTURES):
                process.stdin.write(drawn(picture))
            process.stdin.close()
        except OSError:
            pass
        if process.wait(timeout=120) != 0:
            return None
    return path


def look(picture, confidence=0.97, text="17", box=PLAYER):
    """A look at a picture of the archive: the run's sample is the picture's number and one."""
    return {"time_ms": ORIGIN_MS + picture * 1000 // 30, "sample_id": picture + 1,
            "box": [4 * box[0], 4 * box[1], 4 * box[2], 4 * box[3]], "archive_box": list(box), "text": text,
            "confidence": confidence}


def shift(start_s, end_s, reads=0, best=None):
    """A shift of the list, in seconds of the archive."""
    found = {"start_ms": ORIGIN_MS + 1000 * start_s, "end_ms": ORIGIN_MS + 1000 * end_s, "confidence": 0.9,
             "inferred": reads == 0, "reads": reads}
    if best:
        found["best_look"] = best
    return found


def candidate(start_s, end_s, reads=0, best=None):
    found = {"start_ms": ORIGIN_MS + 1000 * start_s, "end_ms": ORIGIN_MS + 1000 * end_s, "decoder": "paths",
             "confidence": 0.4, "reads": reads}
    if best:
        found["best_look"] = best
    return found


def players():
    """The made-up list's players. 17 has a shift with a look, a guess, a shift whose look lies at another
    picture, and two candidates, one with a look; 23 has one shift with a look; 31 is a goalie."""
    return [
        {"side": "home", "number": "17",
         "shifts": [shift(0.2, 0.9, 5, look(10)), shift(1.0, 1.4), shift(1.5, 2.0, 3, look(52, 0.81))],
         "candidates": [candidate(2.2, 2.6, 2, look(73, 0.7)), candidate(2.7, 2.9)]},
        {"side": "home", "number": "23", "shifts": [shift(0.95, 1.45, 4, look(31, 0.93, "23"))]},
        {"side": "home", "number": "31", "role": "goalie", "shifts": []},
        {"side": "away", "number": "9", "shifts": [shift(0.1, 0.8)]},
    ]


def detected(archive, listed=None):
    """A detection's list of run 3, whose own archive is the 4K copy: what the file is, and the list's players."""
    return {
        "schema": "hstream-shifts-v1", "created_utc": "2026-12-30T12:00:00Z", "game_id": "game-a", "bounds": "stay",
        "clock": {"origin_ns": ORIGIN_MS * 1000000, "origin_source": "launch.start-time-ns"},
        "source": {"kind": "detected", "database": "game-a_telemetry-3.db", "run_id": "run-a",
                   "sample_count": PICTURES + 2,
                   "archive": {"name": ARCHIVE, "route": "program_4k", "pairing": "name", "frames": PICTURES,
                               "size": archive.stat().st_size, "start_time_ms": ORIGIN_MS, "width": WIDTH,
                               "height": HEIGHT}},
        "players": players() if listed is None else listed}


def read_png(path):
    """A PNG's pixels as rows of bytes, red first: eight bits a colour, no alpha, not interlaced."""
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", data[:8]
    at, packed, width, height = 8, b"", 0, 0
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        assert zlib.crc32(kind + body) == struct.unpack(">I", data[at + 8 + length:at + 12 + length])[0], kind
        at += 12 + length
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlaced = struct.unpack(">IIBBBBB", body)
            assert (depth, colour, interlaced) == (8, 2, 0), (depth, colour, interlaced)
        elif kind == b"IDAT":
            packed += body
    raw = zlib.decompress(packed)
    stride = 3 * width
    assert len(raw) == height * (stride + 1), (len(raw), width, height)
    rows, above = [], bytearray(stride)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if kind == 1:
            for i in range(3, stride):
                line[i] = (line[i] + line[i - 3]) & 255
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + above[i]) & 255
        elif kind == 3:
            for i in range(stride):
                line[i] = (line[i] + ((line[i - 3] if i >= 3 else 0) + above[i]) // 2) & 255
        elif kind == 4:
            for i in range(stride):
                left = line[i - 3] if i >= 3 else 0
                up, corner = above[i], above[i - 3] if i >= 3 else 0
                guess = left + up - corner
                near = min((abs(guess - left), 0, left), (abs(guess - up), 1, up), (abs(guess - corner), 2, corner))
                line[i] = (line[i] + near[2]) & 255
        else:
            assert kind == 0, kind
        rows.append(line)
        above = line
    return types.SimpleNamespace(width=width, height=height, rows=rows)


def pixel(picture, x, y):
    return tuple(picture.rows[y][3 * x:3 * x + 3])


def near(colour, wanted, by=14):
    """Whether a colour that went through an encoder is the one that was drawn."""
    return all(abs(got - want) <= by for got, want in zip(colour, wanted))


def cell(index):
    """Where a cell's picture lies on a grid of the shipped shape: its left and its top."""
    return GAP + (index % COLUMNS) * (CELL_WIDTH + GAP), GAP + CAPTION + GAP + (index // COLUMNS) * (
        CELL_HEIGHT + CAPTION + GAP)


def size(cells):
    """A grid's width and height for that many cells."""
    columns = min(cells, COLUMNS)
    rows = (cells + columns - 1) // columns
    return GAP + columns * (CELL_WIDTH + GAP), GAP + CAPTION + GAP + rows * (CELL_HEIGHT + CAPTION + GAP)


class Stills:
    """What the cases share: the tool, the made-up archive, and games that hold it with a list."""

    def __init__(self, games, maker):
        self.games = games
        self.maker = maker
        self.root = games.root / "stills"
        self.root.mkdir()
        self.archive = encoded(self.root / "archive.mp4")
        self.program = games.tool.with_name("hstream-shifts-scan")

    def game(self, listed=None, name="game-a"):
        """A game that holds the archive under a run's name and the list as the run's."""
        game = self.games.new(name)
        shutil.copyfile(self.archive, game / ARCHIVE)
        self.list(game, detected(game / ARCHIVE, listed))
        return game

    @staticmethod
    def list(game, document, name="shifts-3"):
        directory = game / "_hockeymon" / "shifts"
        directory.mkdir(parents=True, exist_ok=True)
        (directory / f"{name}.json").write_text(json.dumps(document, indent=2) + "\n")

    def run(self, *arguments, **options):
        return self.games.run("stills", *arguments, **options)

    def grid_name(self, player="home-17", version=1):
        return f"game-a-shifts-{player}-program_4k-3-stills-v{version}.png"


def said(result):
    """The lines a command said on its standard error."""
    return result.stderr.splitlines()


def wrote(result, file, holds, rest, cells):
    """What a `stills` that wrote a grid says: the progress of its reading, then where the grid is and what
    it holds. Answers the grid's bytes as the command counted them."""
    lines = result.stdout.splitlines()
    steps = [line for line in lines if line.startswith("HSTREAM_SHIFTS")]
    others = [line for line in lines if not line.startswith("HSTREAM_SHIFTS")]
    assert steps and all(re.fullmatch(r"HSTREAM_SHIFTS stage=stills player=\S+ done=\d+ total=\d+", step)
                         for step in steps), steps
    total = int(steps[0].rsplit("=", 1)[1])
    assert steps[0].endswith(f"done=0 total={total}") and steps[-1].endswith(f"done={total} total={total}"), steps
    assert others[0] == f"wrote {file}: {holds}; {rest}", others
    width, height = size(cells)
    told = re.fullmatch(rf"the grid is {width}x{height} pixels, (\d+) bytes, cut out of {re.escape(ARCHIVE)}",
                        others[1])
    assert told and len(others) == 2, others
    assert int(told.group(1)) == Path(file).stat().st_size, (told.group(1), Path(file).stat().st_size)
    return total


HOLDS_17 = "home:17 in the list shifts-3: 3 shifts and 2 candidates"
REST_17 = "3 reads; without a look: 2 no read of the number"


def a_grid(made):
    """One player's grid, end to end: what the command says, where the grid lies, and its pixels."""
    game = made.game()
    grids = game / "shifts"
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    file = grids / made.grid_name()
    assert wrote(result, file, HOLDS_17, REST_17, 5) == 3
    # The game's root gains the directory of its players' files and nothing else; that directory holds the
    # grid alone; nothing is left where the grid was staged.
    assert sorted(os.listdir(game)) == ["_hockeymon", ARCHIVE, "notes.txt", "shifts"], os.listdir(game)
    assert os.listdir(grids) == [made.grid_name()], os.listdir(grids)
    assert base.tree(game / "_hockeymon" / "shifts") == [".lock", "shifts-3.json", "work"], base.tree(game)
    # The inventory names what the command touched of the private state, with this producer, and not the grid:
    # a grid is registered nowhere, as no video is.
    rows = [("_hockeymon/shifts", "directory", "saved-state", "shifts"),
            ("_hockeymon/shifts/.lock", "file", "recovery", "shifts"),
            ("_hockeymon/shifts/shifts-3.json", "file", "saved-state", "shifts"),
            ("_hockeymon/shifts/work", "directory", "temporary", "shifts")]
    assert base.inventory(game) == rows, base.inventory(game)
    listed = json.loads((game / "_hockeymon" / "manifest.json").read_text())
    assert not [entry for entry in listed["files"] if "stills" in entry["path"]], listed["files"]
    # It has the mode any new file of this user gets.
    mask = os.umask(0)
    os.umask(mask)
    assert file.stat().st_mode & 0o777 == 0o666 & ~mask, oct(file.stat().st_mode)

    # The grid: five cells in one row, each 240 by 320, under a strip for the title.
    grid = read_png(file)
    assert (grid.width, grid.height) == size(5) == (1236, 386), (grid.width, grid.height)
    assert pixel(grid, 0, 0) == GROUND and pixel(grid, 1235, 385) == GROUND
    # The title strip is written: some of it is neither the ground nor near it.
    assert any(min(pixel(grid, x, y)) > 150 for y in range(GAP, GAP + CAPTION) for x in range(GAP, 300))
    # A crop shows the box with a quarter of its height around it, widened to the cell's shape: 90 by 120 of the
    # archive's pixels around the player's middle, each of them 2.67 of the cell's. So the player fills the
    # cell's middle, the picture's own colour its corners, and the box is outlined just outside him.
    for index, picture in ((0, 10), (2, 52), (3, 73)):
        left, top = cell(index)
        assert near(pixel(grid, left + 120, top + 160), YELLOW), (index, pixel(grid, left + 120, top + 160))
        for x, y in ((8, 8), (231, 8), (8, 311), (231, 311)):
            corner = pixel(grid, left + x, top + y)
            assert near(corner, ground(picture)), (index, x, y, corner)
        # The box is 107 by 213 of the cell's pixels from 67,53; its outline is the two pixels outside it.
        for x, y in ((65, 160), (66, 160), (174, 160), (175, 160), (120, 51), (120, 52), (120, 266), (120, 267)):
            assert pixel(grid, left + x, top + y) == READ, (index, x, y, pixel(grid, left + x, top + y))
        # Inside the outline the player, outside it the picture's ground: a few pixels from the edge, which the
        # encoder and the enlargement soften.
        assert near(pixel(grid, left + 78, top + 160), YELLOW) and near(pixel(grid, left + 162, top + 160), YELLOW)
        assert near(pixel(grid, left + 54, top + 160), ground(picture)), pixel(grid, left + 54, top + 160)
        assert near(pixel(grid, left + 186, top + 160), ground(picture)), pixel(grid, left + 186, top + 160)
        # Between two cells, and between a cell and its caption's end, the ground.
        assert pixel(grid, left - 3, top + 100) == GROUND and pixel(grid, left + 120, top - 3) == GROUND
        # Its caption is written.
        assert any(min(pixel(grid, x, y)) > 150 for y in range(top + 320, top + 344) for x in range(left, left + 240))
    # The pictures are each their own: the three grounds differ.
    assert len({ground(picture) for picture in (10, 52, 73)}) == 3
    # The cells without a look, a guess and a candidate without a read: the empty cell's colour, with words.
    for index in (1, 4):
        left, top = cell(index)
        for x, y in ((3, 3), (236, 3), (3, 316), (236, 316)):
            assert pixel(grid, left + x, top + y) == EMPTY, (index, x, y, pixel(grid, left + x, top + y))
        assert any(min(pixel(grid, x, y)) > 150 for y in range(top + 100, top + 220) for x in range(left, left + 240))

    # A second grid is the next version; the first stays as it was.
    before = file.read_bytes()
    result = made.run(game, "--player", "home:17")
    second = grids / made.grid_name(version=2)
    assert result.returncode == DONE and wrote(result, second, HOLDS_17, REST_17, 5) == 3, result
    assert file.read_bytes() == before and second.read_bytes() == before, "the same list gives the same grid"
    assert sorted(os.listdir(grids)) == [made.grid_name(), made.grid_name(version=2)], os.listdir(grids)
    # A version somebody else took, whatever stands there, is passed over: a video's name never is one.
    (grids / made.grid_name(version=3)).mkdir()
    (grids / "game-a-shifts-home-17-program_4k-3-v9.mp4").write_bytes(b"a video")
    result = made.run(game, "--player", "home:17")
    assert result.returncode == DONE and (grids / made.grid_name(version=4)).is_file(), result

    # Each way to choose the list, and the game's id where the directory's name is not it.
    for words in (("--shifts", "shifts-3"), ("--run", "3"), ("--run=3",), ("--game-id", "game-a")):
        result = made.run(game, "--player", "home:17", *words)
        assert result.returncode == DONE and result.stderr == "", (words, result)
    assert len(os.listdir(grids)) == 9, os.listdir(grids)
    result = made.run(game, "--player", "home:17", "--run", "4")
    assert (result.returncode, result.stdout, said(result)) == (
        MISSING, "", ["hstream-shifts stills: the game has no list of run 4"]), result
    result = made.run(game, "--player", "home:17", "--shifts", "imported-first")
    assert (result.returncode, said(result)) == (
        MISSING, ["hstream-shifts stills: the game has no list imported-first"]), result
    # The command's words behind the tool's `scan` and the program's word are a scan's command line, which no
    # scan takes: no grid is written for them (`usage` holds what is said).
    result = made.games.run("scan", "--stills", game, "--player", "home:17")
    assert (result.returncode, result.stdout) == (USAGE, ""), result
    assert len(os.listdir(grids)) == 9, os.listdir(grids)
    return game


def other_players(made, game):
    """A player without a look, a goalie, a player nobody speaks of, and a player of one shift."""
    grids = game / "shifts"
    count = len(os.listdir(grids))
    # Nothing to show: the grid is not written, and why is said.
    result = made.run(game, "--player", "away:9")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert said(result) == ["hstream-shifts stills: away:9 in the list shifts-3: 1 shift and 0 candidates, and the "
                            "list holds a look of none of them (1 no read of the number): a grid of his would hold "
                            "no picture"], said(result)
    result = made.run(game, "--player", "home:31")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert said(result) == ["hstream-shifts stills: home:31 has no shift and no candidate in the list shifts-3: a "
                            "grid of his would hold nothing"], said(result)
    result = made.run(game, "--player", "away:77")
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert said(result) == ["hstream-shifts stills: the list shifts-3 holds no player away:77"], said(result)
    assert len(os.listdir(grids)) == count, "nothing was written"
    # One candidate is one candidate, and each reason for no look is said with its count.
    few = made.game(listed=[{"side": "home", "number": "17",
                             "shifts": [shift(0.2, 0.9, 5, look(10)), shift(1.0, 1.4), shift(1.5, 2.0, 3)],
                             "candidates": [candidate(2.7, 2.9)]}], name="game-few")
    result = made.run(few, "--player", "home:17", "--game-id", "game-a")
    assert result.returncode == DONE and result.stdout.splitlines()[-2].endswith(
        ": home:17 in the list shifts-3: 3 shifts and 1 candidate; 1 read; without a look: 2 no read of the "
        "number, 1 read outside the picture"), result
    # One shift: a grid of one cell, as wide as one cell.
    result = made.run(game, "--player", "home:23")
    file = grids / made.grid_name("home-23")
    assert result.returncode == DONE and wrote(
        result, file, "home:23 in the list shifts-3: 1 shift and 0 candidates", "1 read", 1) == 1, result
    grid = read_png(file)
    assert (grid.width, grid.height) == size(1) == (252, 386), (grid.width, grid.height)
    left, top = cell(0)
    assert near(pixel(grid, left + 8, top + 8), ground(31)) and near(pixel(grid, left + 120, top + 160), YELLOW)


def given(made):
    """A shift that is given to a player whose sweater shows no number: his grid shows it, as a place."""
    game = made.game()
    result = made.games.run("correct", game, "--player", "home:23", "--give", "1", "--to", "home:u1")
    assert result.returncode == DONE, result
    result = made.run(game, "--player", "home:u1")
    file = game / "shifts" / made.grid_name("home-u1")
    # The made-up list states nothing of its clock but where it begins, and the command says what it takes on
    # trust, as every command that applies the game's corrections does.
    assert (result.returncode, said(result)) == (DONE, [
        "hstream-shifts stills: the game's corrections and the list shifts-3 state nothing of their clocks that can "
        "be compared: that they are on one clock is taken on trust"]), result
    assert wrote(result, file, "home:u1 in the list shifts-3: 1 shift and 0 candidates", "0 reads, 1 place", 1) == 1
    grid = read_png(file)
    left, top = cell(0)
    # The picture is the one the list read 23 on; its box is outlined in the place's colour, and so is the cell.
    assert near(pixel(grid, left + 8, top + 8), ground(31)) and near(pixel(grid, left + 120, top + 160), YELLOW)
    assert pixel(grid, left + 65, top + 160) == PLACE and pixel(grid, left + 120, top + 52) == PLACE
    for x, y in ((0, 0), (2, 100), (239, 319), (120, 1), (237, 200), (120, 318)):
        assert pixel(grid, left + x, top + y) == PLACE, (x, y, pixel(grid, left + x, top + y))
    assert near(pixel(grid, left + 3, top + 3), ground(31)), pixel(grid, left + 3, top + 3)
    # And whom it was taken from shows it as a dropped shift of his own: a read, in a red frame.
    result = made.run(game, "--player", "home:23")
    assert result.returncode == DONE, result
    grid = read_png(game / "shifts" / made.grid_name("home-23"))
    assert pixel(grid, left, top) == DROPPED and pixel(grid, left + 65, top + 160) == READ
    # Two shifts given to one player are two places.
    two = made.game()
    for giver, number in (("home:23", "1"), ("home:17", "3")):
        result = made.games.run("correct", two, "--player", giver, "--give", number, "--to", "home:u1")
        assert result.returncode == DONE, result
    result = made.run(two, "--player", "home:u1")
    assert result.returncode == DONE and result.stdout.splitlines()[-2].endswith(
        ": home:u1 in the list shifts-3: 2 shifts and 0 candidates; 0 reads, 2 places"), result
    # The corrections are applied with the baseline's own rules, as `list` applies them: a cut out of the middle
    # of a shift leaves two pieces shorter than the baseline's shortest piece, which go with what was cut.
    result = made.games.run("correct", game, "--player", "home:17", "--off", "00:05:00.400-00:05:00.600",
                            "--clock", "game")
    assert result.returncode == DONE, result
    result = made.run(game, "--player", "home:17")
    assert result.returncode == DONE and result.stdout.splitlines()[-2].endswith(
        ": home:17 in the list shifts-3: 2 shifts and 2 candidates; 2 reads; without a look: 2 no read of the "
        "number"), result


def outputs(made, game):
    """`--out FILE.png`: a file the person names, outside the game or in it, and what is refused of it."""
    outside = made.root / "outside"
    outside.mkdir()
    grids = game / "shifts"
    count = len(os.listdir(grids))
    file = outside / "seventeen.png"
    result = made.run(game, "--player", "home:17", "--out", file)
    assert result.returncode == DONE and wrote(result, file, HOLDS_17, REST_17, 5) == 3, result
    assert os.listdir(outside) == ["seventeen.png"], os.listdir(outside)
    assert read_png(file).width == 1236 and len(os.listdir(grids)) == count
    # It has the mode any new file of this user gets, not its temporary's.
    mask = os.umask(0)
    os.umask(mask)
    assert stat.S_IMODE(file.stat().st_mode) == 0o666 & ~mask, oct(file.stat().st_mode)
    # The game's id, named, as the other commands that look for the game's owner take it.
    result = made.run(game, "--player", "home:17", "--out", outside / "named.png", "--game-id", "game-a")
    assert result.returncode == DONE and (outside / "named.png").is_file(), result
    (outside / "named.png").unlink()
    # A directory that takes no file: said with the file's name, and nothing is left there.
    if os.geteuid() != 0:
        locked = made.root / "locked"
        locked.mkdir()
        locked.chmod(0o555)
        result = made.run(game, "--player", "home:17", "--out", locked / "s.png")
        locked.chmod(0o755)
        assert result.returncode not in (DONE, USAGE, STOPPED) and result.stdout.count("wrote") == 0, result
        assert said(result)[-1].startswith(f"hstream-shifts stills: cannot write {locked / 's.png'}: "), said(result)
        assert os.listdir(locked) == [], os.listdir(locked)
    # What the command prints is how a person learns the grid's name: where that cannot be written the command
    # fails, and says that the grid is written.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(made.games.tool), "stills", str(game), "--player", "home:23", "--out",
                                 str(outside / "full.png")], env=made.games.environment(None), stdout=full,
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, timeout=60, check=False)
    assert result.returncode == FAILED, result
    assert result.stderr.decode().splitlines()[-1] == (
        f"hstream-shifts stills: {outside / 'full.png'} is written; cannot write what it holds to the standard "
        f"output: {os.strerror(errno.ENOSPC)}"), result.stderr
    assert read_png(outside / "full.png").width == 252
    (outside / "full.png").unlink()
    # It is not replaced.
    before = file.read_bytes()
    result = made.run(game, "--player", "home:23", "--out", file)
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert said(result) == [f"hstream-shifts stills: {file} exists, and stills does not replace a file"], said(result)
    assert file.read_bytes() == before
    # A name without a directory is a file of the directory the command stands in.
    result = made.run(game, "--player", "home:17", "--out=here.png", cwd=outside)
    assert result.returncode == DONE and (outside / "here.png").is_file(), result
    # Refused before a picture is read: a name that is no PNG's, a directory that is not there, the game's
    # private state, and the name of a video beside it.
    kept = (" lies in the game's private state, which holds what the game keeps: a grid of stills goes under "
            f"{grids}, which is where it is written without --out, or outside the game")
    state = game / "_hockeymon" / "shifts" / "seventeen.png"
    (outside / "clip.MP4").write_bytes(b"a video")
    for out, status, text in (
            (outside / "seventeen.jpg", REFUSED, f"{outside / 'seventeen.jpg'} does not end in .png: a grid of stills "
             "is a PNG picture"),
            (outside / "none" / "s.png", MISSING, f"{outside / 'none' / 's.png'} cannot be written: {outside / 'none'} "
             "is not a directory"),
            (state, REFUSED, f"{state}{kept}"),
            (outside / "clip.png", REFUSED, f"{outside / 'clip.png'} has the name of the video clip.MP4 beside it but "
             "for its ending, and a picture that is named as a video is removed when another program cleans the game "
             "directory of extracted frames: give the grid another name")):
        result = made.run(game, "--player", "home:17", "--out", out)
        assert (result.returncode, result.stdout) == (status, ""), (out, result)
        assert said(result) == [f"hstream-shifts stills: {text}"], (out, said(result))
        assert not out.exists(), out
    assert sorted(os.listdir(outside)) == ["clip.MP4", "here.png", "seventeen.png"], os.listdir(outside)
    # A player's video under the game's shifts: a grid may not take its name, and keeps its own beside it.
    video = "game-a-shifts-home-17-program_4k-3-v1.mp4"
    (grids / video).write_bytes(b"a video")
    result = made.run(game, "--player", "home:17", "--out", grids / (video[:-4] + ".png"))
    assert result.returncode == REFUSED and "has the name of the video " + video in result.stderr, result
    # A file in the game under a name of the person's own is written, into the game's shifts.
    result = made.run(game, "--player", "home:17", "--out", grids / "mine.png")
    assert result.returncode == DONE and (grids / "mine.png").is_file(), result
    # A game an operation owns: a file outside the game is written all the same, one inside it is not.
    (game / "_hockeymon" / "game-operation.yaml").write_text(base.OWNER)
    result = made.run(game, "--player", "home:17", "--out", outside / "owned.png")
    assert result.returncode == DONE and (outside / "owned.png").is_file(), result
    result = made.run(game, "--player", "home:17", "--out", grids / "owned.png")
    assert (result.returncode, said(result)) == (TRY_LATER, [OWNED]), result
    assert not (grids / "owned.png").exists()
    # And a name without a directory is a file of the game where the command stands in the game.
    result = made.run(game, "--player", "home:17", "--out=bare.png", cwd=grids)
    assert (result.returncode, said(result)) == (TRY_LATER, [OWNED]), result
    assert not (grids / "bare.png").exists()
    (game / "_hockeymon" / "game-operation.yaml").unlink()


def usage(made):
    """The command lines the command does not take, its synopsis, and the program by itself: on every host,
    whether or not its build decodes a picture."""
    game = made.games.new()
    for arguments, text in (
            ((), "stills takes a game directory"),
            ((game,), "stills takes whose grid to make: --player SIDE:NUMBER"),
            ((game, game, "--player", "home:17"), "stills takes a game directory"),
            ((game, "--player", "17"), "--player is SIDE:NUMBER, such as home:17"),
            ((game, "--player", "home:171"), "--player is SIDE:NUMBER, such as home:17"),
            ((game, "--player", "home:17", "--player", "home:23"), "--player is given twice"),
            ((game, "--player", "home:17", "--shifts", "shifts-3", "--run", "3"),
             "--shifts names a list and --run a run's: one of the two"),
            ((game, "--player", "home:17", "--run", "three"), "--run is a run's number"),
            ((game, "--player", "home:17", "--out", "dir/"), "--out names the file the grid is written to"),
            ((game, "--player", "home:17", "--out"), "--out needs a value"),
            ((game, "--player", "home:17", "--archive", ARCHIVE), "unknown option --archive"),
            ((game, "--player", "home:17", "--restart"), "unknown option --restart"),
            (("/", "--player", "home:17"), "the game's id cannot be read from its directory: give --game-id")):
        result = made.run(*arguments)
        assert (result.returncode, result.stdout) == (USAGE, ""), (arguments, result)
        assert result.stderr == f"hstream-shifts stills: {text}\n" + USAGE_TEXT, (arguments, result.stderr)
    for words in (("stills", "--help"), ("stills", game, "-h")):
        result = made.games.run(*words)
        assert (result.returncode, result.stdout, result.stderr) == (DONE, USAGE_TEXT + STILLS_SUMMARY, ""), result
    # The tool's own usage names the command after the others.
    result = made.games.run("--help")
    assert result.returncode == DONE and f"  hstream-shifts {STILLS}\n      {STILLS_SUMMARY}" in result.stdout, result
    assert result.stdout == base.ALL, result.stdout

    # The program by itself: `--stills` first, then the command's words. It says the command's lines under the
    # tool's name, and ends with the command's statuses.
    program = made.program

    def by_itself(*arguments):
        return subprocess.run([str(program), *map(str, arguments)], env=made.games.environment(None), text=True,
                              capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    result = by_itself("--stills", "--help")
    assert (result.returncode, result.stdout, result.stderr) == (DONE, USAGE_TEXT + STILLS_SUMMARY, ""), result
    result = by_itself("--stills", game)
    assert (result.returncode, result.stderr) == (
        USAGE, "hstream-shifts stills: stills takes whose grid to make: --player SIDE:NUMBER\n" + USAGE_TEXT), result
    # A game without a list, or a build without a decoder: something that is missing, said by the command.
    result = by_itself("--stills", game, "--player", "home:31")
    assert result.returncode == MISSING and said(result)[0].startswith("hstream-shifts stills: "), result
    # The word is the program's first or it is none: after a game it is an option a scan does not take, and a
    # game directory named `stills` is a scan's, whatever it is called.
    result = by_itself(game, "--stills")
    assert result.returncode == USAGE and result.stderr.startswith("hstream-shifts scan: unknown option --stills\n")
    result = by_itself("stills")
    assert result.returncode == MISSING and result.stderr.startswith("hstream-shifts scan: stills "), result
    # A word of the tool's own goes to the command: the two switches every command takes.
    result = by_itself("--stills", "--no-wait", game, "--player", "home:31", "--follow-stdin")
    assert result.returncode in (MISSING, STOPPED) and said(result)[0].startswith("hstream-shifts stills: "), result
    # The tool's own `scan` is no way to this command. A scan's words are handed to the program as they are,
    # so the word as the first of them would be the program's first: the tool refuses it there in the words a
    # scan has for an option it does not take, as the program does wherever else the word stands.
    scan_usage = f"Usage: hstream-shifts {base.SCAN} [--no-wait] [--follow-stdin]\n"
    for words in (("--stills", game, "--player", "home:31"), ("--stills",),
                  ("--no-wait", "--stills", game, "--player", "home:31"), (game, "--stills")):
        result = made.games.run("scan", *words)
        assert (result.returncode, result.stdout) == (USAGE, ""), (words, result)
        assert result.stderr == "hstream-shifts scan: unknown option --stills\n" + scan_usage, (words, result.stderr)

    # The tool without the program beside it: refused by the program's name, with the status of something
    # that is missing; its synopsis is still the tool's to print.
    alone = made.root / "alone"
    alone.mkdir()
    shutil.copy2(made.games.tool, alone / made.games.tool.name)
    result = subprocess.run([str(alone / made.games.tool.name), "stills", str(game), "--player", "home:17"],
                            env=made.games.environment(None), text=True, capture_output=True, timeout=60,
                            stdin=subprocess.DEVNULL)
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert result.stderr == (f"hstream-shifts stills: {alone}/hstream-shifts-scan is not there: a grid of stills is "
                             "made by the scan's program, which is built and installed beside hstream-shifts\n"), (
                                 result.stderr)
    result = subprocess.run([str(alone / made.games.tool.name), "stills", "--help"], env=made.games.environment(None),
                            text=True, capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    assert (result.returncode, result.stdout) == (DONE, USAGE_TEXT + STILLS_SUMMARY), result
    # A script of the program's name beside the copied tool shows what the tool hands the program: the word
    # first, then the two switches as the tool was given them, then the command's words, a word after `--` too.
    stand_in = alone / "hstream-shifts-scan"
    stand_in.write_text('#!/bin/sh\nfor word in "$@"; do echo "word $word"; done\nexit 7\n')
    stand_in.chmod(0o755)
    result = subprocess.run([str(alone / made.games.tool.name), "stills", "a game", "--follow-stdin", "--player",
                             "home:17", "--no-wait", "--", "--out"], env=made.games.environment(None), text=True,
                            capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    assert (result.returncode, result.stderr) == (7, ""), result
    assert result.stdout.splitlines() == ["word --stills", "word --follow-stdin", "word --no-wait", "word a game",
                                          "word --player", "word home:17", "word --", "word --out"], result.stdout


def refusals(made):
    """What `stills` refuses of a game: its directory, its list, its archive, its corrections."""
    result = made.run(made.root / "no-game", "--player", "home:17")
    assert (result.returncode, said(result)) == (
        MISSING, [f"hstream-shifts stills: {made.root / 'no-game'} is not a game directory"]), result
    # A game without a list.
    empty = made.games.new()
    result = made.run(empty, "--player", "home:17")
    assert result.returncode == MISSING and said(result)[0].startswith("hstream-shifts stills: "), result
    assert sorted(os.listdir(empty)) == ["notes.txt"], "a refused grid leaves a game without state as it was"
    # The archive is not there; then it is another file of its name.
    game = made.game()
    (game / ARCHIVE).unlink()
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert said(result) == [f"hstream-shifts stills: {game / ARCHIVE} is not there"], said(result)
    shutil.copyfile(made.archive, game / ARCHIVE)
    with open(game / ARCHIVE, "ab") as grown:
        grown.write(b"more")
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    grown_size = (game / ARCHIVE).stat().st_size
    assert said(result) == [f"hstream-shifts stills: {game / ARCHIVE} has {grown_size} bytes and had {grown_size - 4} "
                            "when the list was made: it is another file"], said(result)
    assert not (game / "shifts").exists(), "nothing is written for an archive that is not the list's"
    # An archive of other pictures than the list knew: the file is the list's by its size, and not by what its
    # index says.
    game = made.game()
    document = detected(game / ARCHIVE)
    document["source"]["archive"]["frames"] = PICTURES + 1
    made.list(game, document)
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, said(result)) == (
        REFUSED, [f"hstream-shifts stills: {ARCHIVE} has {PICTURES} pictures and had {PICTURES + 1} when the list was "
                  "made: it is another file"]), result
    # A look at a sample the archive does not have: the archive is not what was scanned, and no grid is written.
    listed = players()
    listed[0]["shifts"][0]["best_look"]["sample_id"] = PICTURES + 5
    game = made.game(listed)
    result = made.run(game, "--player", "home:17")
    assert result.returncode == REFUSED and not (game / "shifts").exists(), result
    assert said(result) == [f"hstream-shifts stills: the look of shift 1: {game / ARCHIVE} has no video sample "
                            f"{PICTURES + 4}: it has {PICTURES}"], said(result)
    # An import's list holds no look: nothing to show, and no archive is asked for.
    game = made.games.new()
    result = made.games.run("import", game, "--name", "first", made.games.table, "--format", "table", "--clock", "game")
    assert result.returncode == DONE, result
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert said(result) == ["hstream-shifts stills: home:17 in the list imported-first: 2 shifts and 0 candidates, and "
                            "the list holds a look of none of them (2 imported: no look): a grid of his would hold "
                            "no picture"], said(result)
    # A game whose directory's name gives a file no name has to be told one.
    odd = made.game(name="+++")
    result = made.run(odd, "--player", "home:17", "--game-id", "game-a")
    assert (result.returncode, said(result)) == (
        REFUSED, ["hstream-shifts stills: the name of the game directory gives a grid no name: it holds no letter and "
                  "no digit; --out names a file"]), result
    result = made.run(odd, "--player", "home:17", "--game-id", "game-a", "--out", made.root / "odd.png")
    assert result.returncode == DONE and (made.root / "odd.png").is_file(), result


def waits_owners_and_stops(made):
    """The shift lock, a game's owner, and what stops the command."""
    game = made.game()
    grids = game / "shifts"
    state = game / "_hockeymon"
    lock_file = state / "shifts" / ".lock"
    lock_file.touch()
    # Another shift command changes the game: without waiting, try again later; nothing is written.
    with open(lock_file, "r+b") as held:
        fcntl.flock(held, fcntl.LOCK_EX)
        result = made.run(game, "--player", "home:17", "--no-wait")
        assert (result.returncode, said(result)) == (TRY_LATER, [
            f"hstream-shifts stills: another shift command holds this game's shift lock, {lock_file}"]), result
        assert not grids.exists() and base.tree(state / "shifts") == [".lock", "shifts-3.json"], base.tree(state)
        # Waiting for it: the command says that it waits, and writes when the lock is let go.
        process = made.games.start("stills", game, "--player", "home:17")
        assert process.stderr.readline() == "hstream-shifts stills: waiting for another shift command that changes " \
            "this game\n"
        assert not grids.exists()
        fcntl.flock(held, fcntl.LOCK_UN)
        out, err = process.communicate(timeout=60)
        assert process.returncode == DONE and (grids / made.grid_name()).is_file(), (out, err)
        # A stop while it waits: nothing more is written, and nothing is left staged.
        fcntl.flock(held, fcntl.LOCK_EX)
        for stop in (signal.SIGTERM, signal.SIGINT):
            process = made.games.start("stills", game, "--player", "home:17")
            assert process.stderr.readline().endswith("waiting for another shift command that changes this game\n")
            process.send_signal(stop)
            out, err = process.communicate(timeout=60)
            assert process.returncode == STOPPED, (stop, out, err)
            assert err.splitlines()[-1] == "hstream-shifts stills: stopped; no grid was written", err
        fcntl.flock(held, fcntl.LOCK_UN)
    assert os.listdir(grids) == [made.grid_name()], os.listdir(grids)
    assert base.tree(state / "shifts") == [".lock", "shifts-3.json", "work"], base.tree(state / "shifts")

    # The end of the input it follows stops it before its first picture; an input that stays open does not.
    result = made.run(game, "--player", "home:17", "--follow-stdin")
    assert (result.returncode, said(result)) == (STOPPED, ["hstream-shifts stills: stopped; no grid was written"]), (
        result)
    assert result.stdout == "HSTREAM_SHIFTS stage=stills player=home:17 done=0 total=3\n", result.stdout
    read_end, write_end = os.pipe()
    result = made.run(game, "--player", "home:17", "--follow-stdin", stdin=read_end)
    os.close(read_end)
    os.close(write_end)
    assert result.returncode == DONE, result
    # A line `q` stops it as the end does.
    result = made.run(game, "--player", "home:17", "--follow-stdin", input="q\n", stdin=None)
    assert result.returncode == STOPPED, result
    assert sorted(os.listdir(grids)) == [made.grid_name(), made.grid_name(version=2)], os.listdir(grids)

    # An operation owns the game: nothing is written, and the owner's record is said.
    (state / "game-operation.yaml").write_text(base.OWNER)
    result = made.run(game, "--player", "home:17")
    assert (result.returncode, said(result)) == (TRY_LATER, [OWNED]), result
    assert len(os.listdir(grids)) == 2
    (state / "game-operation.yaml").unlink()

    # The flush of the game's shifts fails after the grid has its name: the grid stands, which is said, and
    # the command fails.
    environment = base.slow(types.SimpleNamespace(directory=grids), directory_error=errno.EIO)
    environment["HM_CONFIG_ROOT"] = made.games.environment(None)["HM_CONFIG_ROOT"]
    result = subprocess.run([str(made.games.tool), "stills", str(game), "--player", "home:17"], env=environment,
                            text=True, capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    third = grids / made.grid_name(version=3)
    assert result.returncode == FAILED and third.is_file(), result
    assert said(result) == [f"hstream-shifts stills: the grid is written as {third}, but a step after that failed: "
                            f"cannot synchronize {grids}: Input/output error. The file is left as it is"], said(result)
    # A shifts that is a symbolic link is refused by name.
    linked = made.game()
    elsewhere = made.root / "elsewhere"
    elsewhere.mkdir()
    (linked / "shifts").symlink_to(elsewhere)
    result = made.run(linked, "--player", "home:17")
    assert (result.returncode, said(result)) == (
        REFUSED, [f"hstream-shifts stills: {linked / 'shifts'} is a symbolic link or no directory: a grid of stills "
                  "is written into a directory of the game itself"]), result
    assert os.listdir(elsewhere) == []


def configuration(made, game):
    """Every value comes from the baseline: a key that is missing or malformed ends the command by its name."""
    shipped = (made.games.shipped / "baseline.yaml").read_text()
    for key, value, must in (("columns", None, "is missing"),
                             ("cell_width", "0", "must be a whole number of pixels from 32 to 1024"),
                             ("cell_height", None, "is missing"),
                             ("caption_height", "4", "must be a whole number of pixels from 8 to 128"),
                             ("gap", "-1", "must be a whole number of pixels from 0 to 64"),
                             ("margin", "wide", "must be a number from 0 to 4"),
                             ("around_seconds", None, "is missing")):
        config = made.games.config(base.changed(shipped, ("shifts", "stills", key), value))
        result = made.run(game, "--player", "home:17", config=config)
        assert (result.returncode, result.stdout) == (CONFIGURATION, ""), (key, result)
        assert said(result) == [f"hstream-shifts stills: shifts.stills.{key} {must} (the baseline is "
                                f"{config / 'baseline.yaml'})"], (key, said(result))
    config = made.games.config(base.changed(shipped, ("shifts", "correct", "drop_share"), None))
    result = made.run(game, "--player", "home:17", config=config)
    assert result.returncode == CONFIGURATION and "shifts.correct.drop_share is missing" in result.stderr, result
    config = made.games.config(base.changed(shipped, ("workflow", "poll_interval_ms"), None))
    result = made.run(game, "--player", "home:17", config=config)
    assert result.returncode == CONFIGURATION and "workflow.poll_interval_ms" in result.stderr, result
    # No baseline at all where the command is told to look for one.
    empty = made.root / "no-baseline"
    empty.mkdir()
    result = made.run(game, "--player", "home:17", config=empty)
    assert (result.returncode, result.stdout) == (CONFIGURATION, ""), result
    assert said(result) and said(result)[0].startswith("hstream-shifts stills: "), said(result)
    # Another shape gives another grid: two cells a row of 64 by 96, no gap.
    text = shipped
    for key, value in (("columns", "2"), ("cell_width", "64"), ("cell_height", "96"), ("caption_height", "16"),
                       ("gap", "0")):
        text = base.changed(text, ("shifts", "stills", key), value)
    out = made.root / "small.png"
    result = made.run(game, "--player", "home:17", "--out", out, config=made.games.config(text))
    assert result.returncode == DONE, result
    grid = read_png(out)
    assert (grid.width, grid.height) == (128, 16 + 3 * (96 + 16)), (grid.width, grid.height)


def no_decoder(made, game):
    """A build that decodes no picture in software refuses before it reads anything of the game, with the
    status a scan ends with there: a library that stands in for the Jetson's libavcodec is preloaded into the
    program."""
    assert NO_DECODER.is_file(), f"{NO_DECODER} is not built: the test's data names it"
    environment = {**made.games.environment(None), "LD_PRELOAD": str(NO_DECODER)}
    refusal = ("hstream-shifts stills: this build cannot decode an archive's pictures: libavcodec here has no "
               "software decoder for H.264 or for HEVC (it has no decoder for either at all)" + NOT_HERE)
    count = len(os.listdir(game / "shifts"))
    # Whatever the game is: one that is there, one that is not, one without a list.
    for directory in (game, made.root / "no-game", made.games.new()):
        result = subprocess.run([str(made.games.tool), "stills", str(directory), "--player", "home:17"],
                                env=environment, text=True, capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
        assert (result.returncode, result.stdout, result.stderr) == (MISSING, "", refusal), (directory, result)
    assert len(os.listdir(game / "shifts")) == count
    # A command line that is none, and a baseline that lacks a key, are said first, as on every build.
    result = subprocess.run([str(made.games.tool), "stills", str(game)], env=environment, text=True,
                            capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    assert result.returncode == USAGE, result
    config = made.games.config(base.changed((made.games.shipped / "baseline.yaml").read_text(),
                                            ("shifts", "stills", "columns"), None))
    result = subprocess.run([str(made.games.tool), "stills", str(game), "--player", "home:17"],
                            env={**environment, "HM_CONFIG_ROOT": str(config)}, text=True, capture_output=True,
                            timeout=60, stdin=subprocess.DEVNULL)
    assert (result.returncode, result.stdout) == (CONFIGURATION, ""), result
    assert said(result) == ["hstream-shifts stills: shifts.stills.columns is missing (the baseline is "
                            f"{config / 'baseline.yaml'})"], said(result)


def main(tool, maker, baseline, schema):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        root = Path(directory)
        games = base.Games(tool, root, baseline, schema)
        made = Stills(games, maker)
        assert made.program.is_file(), f"{made.program} is not built beside the tool: the tool's data names it"
        usage(made)
        # Whether this build decodes pictures in software at all: the Jetson's does not, and refuses by name
        # before it reads anything of a game. An x86-64 host's libavcodec has such a decoder: a refusal there is
        # wrong.
        probe = made.run(root / "no-game", "--player", "home:17")
        if probe.returncode == MISSING and "this build cannot decode an archive's pictures" in probe.stderr:
            assert platform.machine() != "x86_64" and probe.stdout == "", (platform.machine(), probe)
            (line,) = said(probe)
            assert line.startswith("hstream-shifts stills: this build cannot decode an archive's pictures: libavcodec "
                                   "here has no software decoder for H.264 or for HEVC (") and (
                                       line + "\n").endswith(")" + NOT_HERE), line
            print("SKIPPED: this build decodes no picture in software, so `stills` refuses by name before it reads "
                  "anything of a game: of the cases, `usage` alone ran")
            return
        if made.archive is None:
            print("SKIPPED: this host's ffmpeg encodes no H.264 from the pictures the test draws: of the cases, "
                  "`usage` alone ran")
            return
        game = a_grid(made)
        other_players(made, game)
        given(made)
        outputs(made, game)
        refusals(made)
        waits_owners_and_stops(made)
        configuration(made, game)
        no_decoder(made, game)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:5]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
