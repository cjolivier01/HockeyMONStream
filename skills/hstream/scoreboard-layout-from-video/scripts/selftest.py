#!/usr/bin/env python3
"""Run the skill's helper scripts on a drawn scoreboard and check what they say.

Draws a board whose clock counts down inside a recording filmed at an angle, then samples it,
measures it, takes the census of its digit boxes (with a segment that never lights, a board of red
lamps, a dim digit, boards that stand off their saved place, a penalty clock that follows a colon
of its own, a box at the board's edge), compares directories of boards, pastes a digit into a box
that never lit, checks the layout's lattice, explains boards, and checks a file of readings with
faults in it. program_window.py is run against a stand-in for Program that checks what it is
launched with and speaks its pause protocol, and game_boards.py against a stand-in for the job it
starts: what they do with a real game and a GPU is not tried here. Run it before relying on the
helpers: it fails when the repository's reader has changed under them. It takes a minute or two.

    python3 skills/hstream/scoreboard-layout-from-video/scripts/selftest.py
"""

import argparse
import contextlib
import errno
import io
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPOSITORY = HERE.parents[3]
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPOSITORY / "scripts"))

import av
import cv2
import numpy as np
from read_scoreboard import load_json
from scoreboard_digits import Layout, read_fields

SIZE = [300, 120]
CELLS = [[x, 5, 24, 44] for x in (8, 38, 78, 108)]
DOTS = [[65, 16, 4, 4], [65, 36, 4, 4]]
LAYOUT = {
    "schema": "hstream-scoreboard-layout-v1",
    "name": "selftest",
    "size": SIZE,
    "fields": {
        "game_clock": {"mm:ss": {"digits": CELLS, "dots": DOTS}},
        "home_score": {"number": {"digits": [[155, 5, 24, 44], [185, 5, 24, 44]]}},
        "away_score": {"number": {"digits": [[225, 5, 24, 44]]}},
        "period": {"number": {"digits": [[260, 6, 24, 44]]}},
    },
}
# A penalty clock on a second row, with a colon of its own to follow.
ROW = {
    "m:ss": {"digits": [[8, 64, 24, 44], [48, 64, 24, 44], [78, 64, 24, 44]], "dots": [[37, 75, 4, 4], [37, 95, 4, 4]]}
}
# The strokes of a digit in a 24 x 44 cell, and the strokes of each numeral.
STROKES = {
    "a": ((4, 3), (19, 3)),
    "b": ((20, 6), (20, 18)),
    "c": ((20, 25), (20, 38)),
    "d": ((4, 40), (19, 40)),
    "e": ((3, 25), (3, 38)),
    "f": ((3, 6), (3, 18)),
    "g": ((4, 22), (19, 22)),
}
NUMERALS = ("abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg")
LIT = (20, 160, 245)
FRAME = (640, 360)
CORNERS = [[170, 60], [480, 70], [475, 195], [165, 185]]
RATE = 30
# The recording's first frame is not at time zero: times count from the first frame.
FIRST = 45

# Program's side of program_window.py: the claim on the game, the record that a board can be had,
# readings, and the pause commands as src/apps/hstream-cli/PipelineApp.cpp answers them.
STAND_IN_PROGRAM = r"""
import json, os, shutil, signal, socket, sys, threading, time
from pathlib import Path

how = os.environ.get("STAND_IN", "normal")
# It plays its time, and on until it has been asked for this many boards: no check below depends
# on how fast this machine is.
asked_for = int(os.environ.get("STAND_IN_ASKED", "0"))
# A stand-in that answers no pause plays on a moment after the last one, so that it is seen not to answer.
linger = 1.0 if how == "silent" else 0.0
log = open(os.environ["STAND_IN_LOG"], "a")
def note(text):
    log.write(text + "\n"); log.flush()
def say(text):
    print(text, flush=True)
arguments = sys.argv[1:]
game = Path(os.environ["HM_GAME_DIR"]) / arguments[arguments.index("-g") + 1]
limit = next(float(a.split("=")[1]) for a in arguments if a.startswith("--time-limit="))
start = next(a for a in arguments if a.startswith("--start-time=")).split("=")[1].split(":")
state = {"generation": 0, "paused": False, "leave": False, "ended": False, "asked": 0, "last": 0.0}
state["clock"] = begins = int(start[0]) * 3600 + int(start[1]) * 60 + int(start[2])
frames = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
# What program_window.py has to launch Program with, or the run would not be the one the skill describes.
wrong = []
layouts = [a.split("=", 2)[2] for a in arguments if a.startswith("--options=rink.scoreboard.readings.layout=")]
if len(layouts) != 1 or not Path(layouts[0]).is_file():
    wrong.append("no layout file to read by")
if "--options=rink.scoreboard.readings.log=true" not in arguments:
    wrong.append("the readings are not printed")
if "--enable-sinks=FAKE" not in arguments:
    wrong.append("the run writes an output")
if os.environ.get("HM_NO_SCOREBOARD") != "1":
    wrong.append("the scoreboard selector may open")
# The run's working output: a directory of its own in the work directory, beside its games, never the owner's.
output, games = Path(os.environ.get("HM_OUTPUT_WORK_DIR") or "/"), Path(os.environ["HM_GAME_DIR"])
if not output.is_dir() or output.parent != games.parent or output == games:
    wrong.append("the run's working output is not a directory of its own under the work directory")
if "--options=rink.scoreboard.readings.record=false" not in arguments:
    wrong.append("the run keeps a scoreboard timeline")
if int(start[1]) > 59 or int(start[2]) > 59:
    wrong.append("the start is no time of day")
if wrong:
    note("bad launch: " + "; ".join(wrong))
    sys.exit(9)
claim = game / "_hockeymon/game-operation.yaml"
boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
claim.write_text(f"schema: 2\nhost: {socket.gethostname()}\nboot_id: {boot}\nprocess_id: {os.getpid()}\n")
def interrupted(*_):
    note("interrupted")
    state["leave"] = how != "deaf"
signal.signal(signal.SIGINT, interrupted)
def publish(generation):
    shutil.copyfile(os.environ["STAND_IN_PICTURE"], os.path.join(frames, "frame.png"))
    if how == "stale" and generation % 2 == 0:
        # The receipt of the pause before, with this pause's time: not this pause's board.
        generation -= 1
    else:
        note(f"published {state['clock']:.2f}")
    receipt = {"version": 1, "generation": str(generation), "width": 30, "height": 20, "source": "stitched"}
    receipt["time_ns"] = str(round(state["clock"] * 1e9))
    with open(os.path.join(frames, ".frame.json.tmp"), "w") as out:
        json.dump(receipt, out)
    os.replace(os.path.join(frames, ".frame.json.tmp"), os.path.join(frames, "frame.json"))
# One lock for a pause taken and for the end: it takes no pause once it has ended, and like Program
# it does not end while it stands paused, also when it is interrupted. So every pause it answers is
# resumed before it leaves, or it does not leave.
lock = threading.Lock()
def commands():
    for line in sys.stdin:
        word, _, number = line.strip().lstrip("@").partition(" ")
        generation = int(number)
        note(line.strip())
        if word == "process-pause":
            state["asked"], state["last"] = state["asked"] + 1, time.monotonic()
            if how == "silent":
                continue
            if how == "late":
                time.sleep(0.6)
            with lock:
                if state["ended"]:
                    continue
                if how == "refuse" and generation % 2 == 0:
                    say("runtime process pause failed: seek still pending")
                elif generation <= state["generation"]:
                    say(f"runtime command ignored: stale process pause/resume generation={generation}")
                else:
                    state["generation"], state["paused"] = generation, True
                    publish(generation)
                    note(f"paused {generation}")
                    say(f"HSTREAM_PROCESS_PAUSE status=prepared generation={generation}")
                    if how == "exit-in-pause" and generation == 3:
                        note("dies while paused")
                        os._exit(3)
        elif generation != state["generation"]:
            say(f"runtime command ignored: stale process pause/resume generation={generation}")
        else:
            state["paused"] = False
            note(f"resumed {generation}")
            say(f"HSTREAM_PROCESS_PAUSE status=resumed generation={generation}")
threading.Thread(target=commands, daemon=True).start()
say("HSTREAM_SCOREBOARD_LAYOUT_READY source=none")
time.sleep(0.1)
say("HSTREAM_SCOREBOARD_LAYOUT_READY source=" + ("stitched" if frames else "none"))
ticks = 0
def playing():
    return ticks < round(limit * 10) or state["asked"] < asked_for or time.monotonic() - state["last"] < linger
while True:
    with lock:
        if not state["paused"] and (state["leave"] or not (playing() or how == "deaf")):
            state["ended"] = True
            break
    time.sleep(0.02)
    if not state["paused"]:
        ticks += 1
        if how != "still":
            state["clock"] = begins + ticks / 10
        record = {"schema": "hstream-scoreboard-reading-v1", "layout": "placeholder", "fields": {"period": None}}
        record["time_ns"] = round(state["clock"] * 1e9)
        say("HSTREAM_SCOREBOARD_READING " + json.dumps(record))
claim.unlink()
note("left playing")
"""

# The job game_boards.py starts for each board: hstream-web-job --request FILE.
STAND_IN_JOB = r"""
import json, os, shutil, sys
from pathlib import Path

request = json.loads(Path(sys.argv[sys.argv.index("--request") + 1]).read_text())
root = Path(request["root"])
seconds = int(request["payload"]["playback_start_ns"]) / 1e9
assert request["operation"] == "scoreboard-layout-frame", request
assert (root / request["game_dir"] / "_hockeymon/mapping_0000.tif").is_file(), "the maps were not staged"
tried = Path(os.environ["STAND_IN_STATE"]) / f"tried-{seconds:g}"
first = not tried.exists()
tried.write_text(str(os.getpid()))
def listed(name):
    return [float(t) for t in os.environ.get(name, "").split(",") if t]
fails = seconds in listed("STAND_IN_ALWAYS") or (first and seconds in listed("STAND_IN_ONCE"))
if os.environ.get("STAND_IN_DEAD") or fails:
    result = {"error": "DEADLINE_EXCEEDED: Camera preview timed out", "state": "failed"}
    (root / "operation-result.json").write_text(json.dumps(result))
    sys.exit(1)
if os.environ.get("STAND_IN_SLOW") and seconds not in listed("STAND_IN_QUICK"):
    import time
    time.sleep(float(os.environ["STAND_IN_SLOW"]))
shutil.copyfile(os.environ["STAND_IN_PICTURE"], root / "scoreboard-layout-frame.png")
source = "rink-mask-input" if seconds in listed("STAND_IN_OTHER") else "playback-start"
(root / "operation-data.json").write_text(json.dumps({"source": source}))
(root / "operation-result.json").write_text(json.dumps({"state": "succeeded"}))
"""


def stroke(board, cell, bar, color=LIT):
    (x1, y1), (x2, y2) = STROKES[bar]
    cv2.line(board, (cell[0] + x1, cell[1] + y1), (cell[0] + x2, cell[1] + y2), color, 3)


def draw(board, cell, numeral, dead="", color=LIT):
    for bar in NUMERALS[numeral]:
        if bar not in dead:
            stroke(board, cell, bar, color)


def board_image(clock, home, away, period, dead_last="", dots=True, penalty=None, penalty_at=(0, 0), period_at=None):
    """A drawn board. `penalty` lights the penalty clock of ROW, `penalty_at` pixels from its saved
    place; `period_at` puts the period digit in another cell."""
    board = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
    for index, (cell, char) in enumerate(zip(CELLS, clock)):
        if char != " ":
            draw(board, cell, int(char), dead_last if index == 3 else "")
    if dots:
        for x, y, w, h in DOTS:
            board[y : y + h, x : x + w] = 235
    cells = {name: LAYOUT["fields"][name]["number"]["digits"] for name in ("home_score", "away_score", "period")}
    if period_at:
        cells["period"] = [period_at]
    for name, text in (("home_score", home), ("away_score", away), ("period", period)):
        for cell, char in zip(cells[name], text):
            if char != " ":
                draw(board, cell, int(char))
    if penalty:
        dx, dy = penalty_at
        for (x, y, w, h), char in zip(ROW["m:ss"]["digits"], penalty):
            draw(board, [x + dx, y + dy, w, h], int(char))
        for x, y, w, h in ROW["m:ss"]["dots"]:
            board[y + dy : y + dy + h, x + dx : x + dx + w] = 235
    return board


def variant(scratch, name, **changes):
    """A layout like LAYOUT but for the changes, written as scratch/name.json. A field given as a
    value replaces or adds that field."""
    layout = json.loads(json.dumps(LAYOUT))
    for key, value in changes.items():
        if key in ("clock_registration_radius", "illumination", "name"):
            layout[key] = value
        else:
            layout["fields"][key] = value
    (scratch / f"{name}.json").write_text(json.dumps(layout))
    return scratch / f"{name}.json"


def clock_text(seconds_left):
    return f"{seconds_left // 60:2d}{seconds_left % 60:02d}"


def run(script, *arguments, status=0):
    done = subprocess.run(
        [sys.executable, "-B", str(HERE / script), *map(str, arguments)], capture_output=True, text=True
    )
    if done.returncode != status:
        raise AssertionError(f"{script} ended with {done.returncode}, not {status}:\n{done.stdout}\n{done.stderr}")
    return done.stdout + done.stderr


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def written(directory, boards):
    directory.mkdir()
    for index, board in enumerate(boards):
        cv2.imwrite(str(directory / f"b{index:02d}.png"), board)
    return directory


def census_of(scratch, name, layout, *arguments):
    """The census of a directory as text and as its JSON."""
    target = scratch / f"census-{name}.json"
    target.unlink(missing_ok=True)
    text = run("box_census.py", *arguments, "--layout", layout, "--json", target)
    return text, json.loads(target.read_text())


def glyphs(census, field, index):
    return next(
        cell["glyphs"] for cell in census["cells"] if cell["field"] == field and f"[{index}]" in cell["uses"][0]
    )


def recording(scratch):
    """Twelve seconds of a clock that starts at 12:35, filmed at an angle. The away score goes from 3
    to 4 after six seconds."""
    source = np.float32([(0, 0), (SIZE[0] - 1, 0), (SIZE[0] - 1, SIZE[1] - 1), (0, SIZE[1] - 1)])
    onto = cv2.getPerspectiveTransform(source, np.float32(CORNERS))
    with av.open(str(scratch / "game.mkv"), "w") as output:
        stream = output.add_stream("ffv1", rate=RATE)
        stream.codec_context.width, stream.codec_context.height = FRAME
        stream.codec_context.pix_fmt = "bgr0"
        for index in range(12 * RATE + 1):
            second = index // RATE
            board = board_image(clock_text(755 - second), " 2", "3" if second < 6 else "4", "2")
            picture = np.full((FRAME[1], FRAME[0], 3), 30, np.uint8)
            cv2.warpPerspective(board, onto, FRAME, dst=picture, borderMode=cv2.BORDER_TRANSPARENT)
            frame = av.VideoFrame.from_ndarray(picture, format="bgr24")
            frame.pts = FIRST + index
            for packet in stream.encode(frame):
                output.mux(packet)
        for packet in stream.encode():
            output.mux(packet)


def sampling(scratch, layout):
    """One board a second, each reading the clock of its second, counted from the first frame."""
    sample = ("sample_boards.py", scratch / "game.mkv", "--geometry", scratch / "board.json")
    text = run(*sample, "--out", scratch / "s", "--every", 1, "--layout", scratch / "layout.json")
    boards = sorted((scratch / "s/boards").glob("*.png"))
    check(len(boards) == 13, f"sample_boards wrote {len(boards)} boards for 13 times:\n{text}")
    for path in boards:
        second = round(float(re.search(r"_t([0-9.]+)\.png$", path.name).group(1)))
        fields = read_fields(cv2.imread(str(path)), layout)
        expected = f"{(755 - second) // 60}:{(755 - second) % 60:02d}"
        check(
            fields["game_clock"] and fields["game_clock"]["display"] == expected,
            f"{path.name} reads {fields['game_clock']}, not {expected}",
        )
        check(
            fields["away_score"] == (3 if second < 6 else 4),
            f"{path.name} reads an away score of {fields['away_score']}",
        )
    for name in ("max.png", "min.png", "mean.png", "grid.png", "sheet-01.png", "samples.json"):
        check((scratch / "s" / name).is_file(), f"sample_boards wrote no {name}")
    check(
        json.loads((scratch / "s/samples.json").read_text())["size"] == SIZE,
        "samples.json does not state the reference size",
    )
    # The grid's lines stand at the board's own pixels: the line of x = 50 is the picture's column
    # 34 + 50 times its enlargement, and no line stands five board pixels further.
    grid = cv2.imread(str(scratch / "s/grid.png"))
    factor = (grid.shape[1] - 64) // SIZE[0]
    check(
        tuple(grid[25, 34 + 50 * factor]) == (0, 200, 255) and tuple(grid[25, 34 + 55 * factor]) != (0, 200, 255),
        f"grid.png does not draw its lines at the board's pixels (enlarged {factor} times)",
    )
    text = run(*sample, "--out", scratch / "s", status=1)
    check("not empty" in text, "sample_boards wrote into a directory that held boards")
    # Two times before one frame are one board; a time past the end is none.
    text = run(*sample, "--out", scratch / "few", "--times", "0,0.02,0.03,99")
    check(
        sorted(path.name for path in (scratch / "few/boards").glob("*.png"))
        == ["game_t000000.00.png", "game_t000000.03.png"]
        and "2 boards" in text
        and "no frame at 99.0 s" in text,
        f"sample_boards did not take the first frame at or after each time, once:\n{text}",
    )
    # Two recordings of one name keep their boards apart.
    for name in ("cam1", "cam2"):
        (scratch / name).mkdir()
        shutil.copy(scratch / "game.mkv", scratch / name / "game.mkv")
    text = run(
        "sample_boards.py",
        scratch / "cam1/game.mkv",
        scratch / "cam2/game.mkv",
        "--geometry",
        scratch / "board.json",
        "--out",
        scratch / "two",
        "--times",
        "0,1",
    )
    names = sorted(path.name for path in (scratch / "two/boards").glob("*.png"))
    check(
        names == ["1-game_t000000.00.png", "1-game_t000001.00.png", "2-game_t000000.00.png", "2-game_t000001.00.png"],
        f"sample_boards wrote {names} for two recordings of one name:\n{text}",
    )
    return boards


def measuring(scratch):
    """The brightest-value picture: the second clock digit showed several numerals, so its strokes
    span its cell, 38 to 61. The first one only ever showed a 1: its right strokes alone are lit."""
    text = run("lit_runs.py", scratch / "s/max.png", "--rect", "20,2,120,54")
    columns = [
        tuple(map(int, pair))
        for pair in re.findall(r"(\d+)-(\d+) \(\d+\)", text.split("lit columns")[1].split("\n")[0])
    ]
    check(len(columns) == 5, f"lit_runs found {len(columns)} runs of lit columns in the clock, not 5:\n{text}")
    check(
        abs(columns[1][0] - 39) <= 2 and abs(columns[1][1] - 60) <= 2,
        f"lit_runs puts the second digit at {columns[1]}, not near 39-60:\n{text}",
    )
    check(26 <= columns[0][0] and columns[0][1] <= 32, f"lit_runs puts the strokes of the 1 at {columns[0]}:\n{text}")
    check(
        abs(columns[2][0] - 65) <= 2 and columns[2][1] - columns[2][0] <= 6,
        f"lit_runs found no colon lamp near x 65: {columns}",
    )
    check("no drawing of a rectangle more than 100 pixels across" in text, f"lit_runs drew a wide rectangle:\n{text}")
    # Exact places, in the picture's own pixels, at each level asked for.
    picture = np.zeros((30, 90, 3), np.uint8)
    picture[4:9, 40:50] = 200
    picture[6:8, 60:62] = 90
    cv2.imwrite(str(scratch / "runs.png"), picture)
    text = run("lit_runs.py", scratch / "runs.png", "--rect", "30,2,50,20", "--threshold", "30,100")
    check(
        "lit columns (2 runs): 40-49 (10)  60-61 (2)" in text
        and "lit rows (1 runs): 4-8 (5)" in text
        and "lit columns (1 runs): 40-49 (10)\n" in text,
        f"lit_runs misplaces a 10-pixel and a 2-pixel run, or does not take two levels:\n{text}",
    )
    check("@" in text or "#" in text, f"lit_runs drew no lit pixel of a narrow rectangle:\n{text}")


def census(scratch, boards):
    layout = scratch / "layout.json"
    # The sampled boards, each also read one pixel off, with every board's readings.
    text, counts = census_of(scratch, "s", layout, scratch / "s/boards", "--shift", 1, "--list")
    check(
        counts["fields"]["game_clock"]
        == {"read": 13, "between": 0, "unread": 0, "values": counts["fields"]["game_clock"]["values"]},
        f"the census did not read every clock:\n{text}",
    )
    check(
        counts["fields"]["away_score"]["values"] == {"3": 6, "4": 7},
        f"the census counts away scores {counts['fields']['away_score']['values']}",
    )
    check(
        all(counts_.get("same") == 104 for counts_ in counts["shift"]["fields"].values()),
        f"a board read one pixel off did not read the same:\n{text}",
    )
    check("which never lit" not in text, f"the census reports a dead segment on a whole board:\n{text}")
    check(
        "read: 1x13   blank 0   unread 0   never read: 0 2 3 4 5 6 7 8 9" in text,
        f"the census does not list the numerals the first clock digit never showed:\n{text}",
    )
    first = next(line for line in text.splitlines() if line.lstrip().startswith(boards[0].name))
    check(
        "game_clock 12:35" in first and "home_score 2" in first and "away_score 3" in first,
        f"the census lists the first board as: {first}",
    )
    # Without lamps to follow, the whole board is moved: eight pixels off, nothing reads.
    text, counts = census_of(scratch, "s8", layout, scratch / "s/boards", "--shift", 8)
    check(
        counts["shift"]["boards_moved_against_lamps"] == 0
        and counts["shift"]["fields"]["game_clock"].get("lost") == 104,
        f"boards moved eight pixels still read their clock:\n{text}",
    )
    # --fields keeps the report to one field; boards that follow with the same readings share a line.
    text = run("box_census.py", scratch / "s/boards", "--layout", layout, "--list", "--fields", "home_score")
    check(
        "game_clock" not in text.split("fields:")[1]
        and f"{boards[0].name} to {boards[-1].name} (13 boards): home_score 2" in text,
        f"the census did not keep to one field, or to one line for equal boards:\n{text}",
    )
    check(
        "no field" in run("box_census.py", scratch / "s/boards", "--layout", layout, "--fields", "shots", status=1), ""
    )

    # Boards of another size are read as --whole-board reads them: resampled to the layout's size.
    (scratch / "half").mkdir()
    for path in boards[:3]:
        board = cv2.imread(str(path))
        cv2.imwrite(
            str(scratch / "half" / path.name), cv2.resize(board, None, fx=2, fy=2, interpolation=cv2.INTER_LINEAR)
        )
    text = run("box_census.py", scratch / "half", "--layout", layout, "--list")
    check(
        "the boards are 600 x 240" in text and "game_clock 12:35" in text,
        f"the census did not resample boards of another size:\n{text}",
    )
    # Two directories in one census, each board named by its directory's number.
    text = run("box_census.py", scratch / "s/boards", scratch / "half", "--layout", layout, "--list")
    check(
        "16 boards" in text and f"  2:{boards[0].name}: " in text and "1: " in text,
        f"the census did not take two directories:\n{text}",
    )

    # A last clock digit whose upper left segment never lights, on every numeral.
    dead = written(
        scratch / "dead", [board_image(clock_text(755 - s), "12", "0", "3", dead_last="f") for s in range(40)]
    )
    text = run("box_census.py", dead, "--layout", layout)
    check(
        "20 boards did not read and show a numeral without f, which never lit" in text,
        f"the census did not name the dead segment:\n{text}",
    )
    check(text.count("which never lit") == 1, f"the census suspects a segment of a whole digit:\n{text}")
    check(
        "8 without f" in text and "0 without f" in text, f"the census did not name the dead segment's patterns:\n{text}"
    )
    mended = json.loads(json.dumps(LAYOUT))
    mended["fields"]["game_clock"]["mm:ss"]["dead_segments"] = ["", "", "", "f"]
    (scratch / "mended.json").write_text(json.dumps(mended))
    text, counts = census_of(scratch, "mended", scratch / "mended.json", dead)
    last = next(cell for cell in counts["cells"] if cell["dead_segments"] == "f")
    check(
        not last["glyphs"].get("unread"), f"with its dead segment named the digit still fails to read: {last['glyphs']}"
    )
    # A 3 and a 9 are one numeral without f: such a clock is left between two values, not read.
    check(
        counts["fields"]["game_clock"]["between"] == 8 and counts["fields"]["game_clock"]["read"] == 32,
        f"the census does not count a clock left between two values:\n{text}",
    )
    # The same segment lit on two boards of 42, as a false lock lights it, is still named.
    for index, second in enumerate((0, 7)):
        cv2.imwrite(str(dead / f"whole{index}.png"), board_image(clock_text(755 - second), "12", "0", "3"))
    text = run("box_census.py", dead, "--layout", layout)
    check(
        "20 of the 20 boards that did not read show a numeral without f, which was lit on 5 % of the boards" in text,
        f"the census did not name a dead segment that two boards lit:\n{text}",
    )
    # Lit on eight boards of 48 the segment works: what does not read there is something else.
    for index, second in enumerate((1, 5, 6, 9, 10, 11)):
        cv2.imwrite(str(dead / f"more{index}.png"), board_image(clock_text(755 - second), "12", "0", "3"))
    text = run("box_census.py", dead, "--layout", layout)
    check("which was lit on" not in text, f"the census calls a segment dead that eight boards of 48 lit:\n{text}")

    # With a search radius the reader follows the lamps: boards that stand 7 right and 6 down of
    # their saved place read where the lamps are, and three boards without a colon find none.
    locked = json.loads(json.dumps(LAYOUT))
    locked["clock_registration_radius"] = 10
    (scratch / "locked.json").write_text(json.dumps(locked))
    away = np.float32([[1, 0, 7], [0, 1, 6]])
    moved = [
        cv2.warpAffine(
            cv2.imread(str(path)), away, tuple(SIZE), borderMode=cv2.BORDER_CONSTANT, borderValue=(10, 10, 10)
        )
        for path in boards
    ]
    moved += [board_image(clock_text(700 - s), " 2", "3", "2", dots=False) for s in range(3)]
    text, counts = census_of(
        scratch, "moved", scratch / "locked.json", written(scratch / "moved76", moved), "--shift", 1
    )
    check(
        counts["registered"] == 13 and sum(counts["offsets"].values()) == 13
        # A lamp of four pixels has two middles: the lamps are found within a pixel of 7,6.
        and all(
            abs(int(place.split(",")[0]) - 7) <= 1 and abs(int(place.split(",")[1]) - 6) <= 1
            for place in counts["offsets"]
        ),
        f"the census found the lamps on {counts['registered']} of 16 boards at {counts['offsets']}:\n{text}",
    )
    check(counts["fields"]["game_clock"]["read"] == 13, f"boards 7,6 off their saved place did not read:\n{text}")
    for index in (1, 2, 3):
        seen = glyphs(counts, "game_clock", index)
        # The three boards without a colon stand at the saved place and show a digit there too.
        check(
            sum(count for glyph, count in seen.items() if glyph.isdigit()) == 16,
            f"the census did not read clock digit {index} where the lamps put it: {seen}",
        )
    check(
        counts["shift"]["boards_moved_against_lamps"] == 13
        # The three boards without a colon read no clock, moved or not.
        and counts["shift"]["fields"]["game_clock"].get("same") == 128,
        f"with the lamps found, digit boxes one pixel off did not read the same:\n{text}",
    )
    # With the lamps found the digit boxes are moved against them: nine pixels off, a board that the
    # reader would follow whole no longer reads in any direction that moves them sideways.
    text, counts = census_of(scratch, "locked9", scratch / "locked.json", scratch / "s/boards", "--shift", 9)
    check(
        counts["shift"]["boards_moved_against_lamps"] == 13
        and counts["shift"]["fields"]["game_clock"].get("lost", 0) >= 78
        and not counts["shift"]["fields"]["game_clock"].get("changed"),
        f"digit boxes nine pixels off their lamps still read:\n{text}",
    )

    # A box that two formats of a field share is counted once, as the first of them reads it.
    shared = json.loads(json.dumps(LAYOUT))
    shared["fields"]["game_clock"]["ss.t"] = {
        "digits": CELLS[:3],
        "dots": [[103, 44, 3, 3]],
        "blank_digits": [CELLS[3]],
    }
    (scratch / "shared.json").write_text(json.dumps(shared))
    text, counts = census_of(scratch, "shared", scratch / "shared.json", scratch / "s/boards")
    check(
        counts["fields"]["game_clock"]["read"] == 13 and sum(glyphs(counts, "game_clock", 1).values()) == 13,
        f"the census counted a box of two formats more than once:\n{text}",
    )

    # A clock in tenths that follows its decimal lamp: digit boxes one pitch off read the next digits,
    # which is another value, and is said to be on a clock in tenths.
    tenths = {"schema": LAYOUT["schema"], "name": "tenths", "size": SIZE, "clock_registration_radius": 4}
    cells = [[100, 30, 24, 44], [130, 30, 24, 44], [164, 30, 24, 44]]
    tenths["fields"] = {"game_clock": {"ss.t": {"digits": cells, "dots": [[157, 70, 4, 4]]}}}
    (scratch / "tenths.json").write_text(json.dumps(tenths))
    board = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
    for cell, numeral in zip(cells + [[194, 30, 24, 44]], (1, 2, 3, 4)):
        draw(board, cell, numeral)
    board[70:74, 157:161] = 235
    text, counts = census_of(
        scratch, "tenths", scratch / "tenths.json", written(scratch / "tenths", [board]), "--shift", 30
    )
    moved = counts["shift"]["fields"]["game_clock"]
    check(
        counts["fields"]["game_clock"]["values"] == {"12.3": 1}
        and moved.get("changed", 0) >= 1
        and moved.get("changed in tenths") == moved.get("changed")
        and "changed on a clock in tenths only" in text
        and "12.3 -> 23.4" in text,
        f"the census did not report a clock in tenths whose boxes read the next digits:\n{text}",
    )

    # Boxes moved one pitch read the neighbour: that is another value, not a lost one.
    pair = {
        "schema": LAYOUT["schema"],
        "name": "pair",
        "size": SIZE,
        "fields": {"period": {"number": {"digits": [[100, 30, 24, 44]]}}},
    }
    (scratch / "pair.json").write_text(json.dumps(pair))
    board = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
    draw(board, [100, 30, 24, 44], 3)
    draw(board, [130, 30, 24, 44], 8)
    text, counts = census_of(
        scratch, "pair", scratch / "pair.json", written(scratch / "pair", [board] * 2), "--shift", 30
    )
    check(
        counts["shift"]["fields"]["period"] == {"lost": 14, "changed": 2}
        and "! boxes moved read another value" in text
        and "moved -30,0: 3 -> 8" in text,
        f"the census did not report boxes that read their neighbour:\n{text}",
    )

    # A board of red lamps is read by its red light: a white cable across a dark tens box is nothing.
    red = json.loads(json.dumps(LAYOUT))
    red["illumination"] = "red"
    (scratch / "red.json").write_text(json.dumps(red))
    crossed = []
    for second in range(5):
        board = board_image(clock_text(755 - second), " 2", "3", "2")
        cv2.line(board, (150, 27), (182, 27), (255, 255, 255), 3)
        crossed.append(board)
    text, counts = census_of(scratch, "red", scratch / "red.json", written(scratch / "red", crossed))
    check(
        counts["fields"]["home_score"]["values"] == {"2": 5} and glyphs(counts, "home_score", 0) == {"blank": 5},
        f"the census did not read a red board by its red light:\n{text}",
    )
    text, counts = census_of(scratch, "white", layout, scratch / "red")
    check(
        counts["fields"]["home_score"]["read"] == 0,
        f"a cable across a tens box did not stop a board read by all its light:\n{text}",
    )

    # A dim digit beside a lit one is blank, as the reader's rule has it, though alone it reads 7.
    dim = []
    for second in range(5):
        board = board_image(clock_text(755 - second), " 2", "3", "2")
        draw(board, LAYOUT["fields"]["home_score"]["number"]["digits"][0], 7, color=tuple(int(0.45 * c) for c in LIT))
        dim.append(board)
    text, counts = census_of(scratch, "dim", layout, written(scratch / "dim", dim))
    check(
        counts["fields"]["home_score"]["values"] == {"2": 5} and glyphs(counts, "home_score", 0) == {"blank": 5},
        f"the census did not take a dim tens digit for blank:\n{text}",
    )
    own_colon(scratch)
    return scratch / "moved76"


def own_colon(scratch):
    """A penalty clock follows a colon of its own; lamps far from the rest; a box at the board's edge."""
    rowed = variant(scratch, "rowed", clock_registration_radius=10, home_penalty_1_clock=ROW)

    def boards(count, **how):
        return [
            board_image(clock_text(755 - s), " 2", "3", "2", penalty=f"{(120 - s) // 60}{(120 - s) % 60:02d}", **how)
            for s in range(count)
        ]

    # The row stands 7 pixels right of where the game clock's lamps put it: it is read at its colon.
    text, counts = census_of(
        scratch, "rowed", rowed, written(scratch / "rowed", boards(6, penalty_at=(7, 0))), "--shift", 1
    )
    check(
        counts["registered"] == 6
        and counts["fields"]["home_penalty_1_clock"]["values"].get("2:00") == 1
        and counts["fields"]["home_penalty_1_clock"]["read"] == 6,
        f"a row that follows its own colon was not read there:\n{text}",
    )
    for index in (0, 1, 2):
        seen = glyphs(counts, "home_penalty_1_clock", index)
        check(
            sum(n for glyph, n in seen.items() if glyph.isdigit()) == 6,
            f"the census read digit {index} of the row elsewhere: {seen}",
        )
    check(
        counts["shift"]["fields"]["home_penalty_1_clock"].get("same") == 48,
        f"the row's digit boxes one pixel off its colon did not read the same:\n{text}",
    )
    text = run("explain_board.py", scratch / "rowed/b00.png", "--layout", rowed, "--fields", "home_penalty_1_clock")
    check(
        re.search(
            r"m:ss \(its own colon, [678] right of its saved place\): lamps lit lit; digits 2, 0, 0 -> reads 2:00", text
        ),
        f"explain_board does not place a row at its own colon:\n{text}",
    )
    # Without the game clock's lamps the board is moved whole, but the row finds its colon again:
    # its digit boxes are moved against that colon, and seven pixels off they read in no direction.
    # (Moved whole and sideways, the board would be read at the row's colon again.)
    dark = written(scratch / "rowed-dark", boards(4, dots=False))
    text, counts = census_of(scratch, "rowed-dark", rowed, dark, "--shift", 7)
    moved = counts["shift"]["fields"]["home_penalty_1_clock"]
    check(
        counts["registered"] == 0 and counts["fields"]["home_penalty_1_clock"]["read"] == 4 and moved == {"lost": 32},
        f"a row with its own colon was not tested where the game clock has no lamp:\n{text}",
    )
    check(
        "but for one that follows a colon of its own" in text,
        f"the census says every field is read at its saved place:\n{text}",
    )
    text = run("explain_board.py", scratch / "rowed-dark/b00.png", "--layout", rowed)
    check(
        "lamps: not found" in text and "but for one that follows a colon of its own" in text and "reads 2:00" in text,
        f"explain_board does not say how a row reads where the game clock has no lamp:\n{text}",
    )

    # Lamps found 12 pixels from where the other boards have them are marked.
    wide = variant(scratch, "wide", clock_registration_radius=16)
    plain = [board_image(clock_text(755 - s), " 2", "3", "2") for s in range(6)]
    plain[5] = cv2.warpAffine(plain[5], np.float32([[1, 0, 12], [0, 1, 0]]), tuple(SIZE), borderValue=(10, 10, 10))
    text = run("box_census.py", written(scratch / "far", plain), "--layout", wide)
    check(
        re.search(r"! more than 8 pixels from the commonest place: 1[23],0 x1", text),
        f"the census does not mark lamps found far from the rest:\n{text}",
    )

    # A box two pixels from the board's edge: the lamps put it off the board on boards that stand
    # 7 pixels right, and moved 3 pixels right it leaves the board.
    edge = variant(scratch, "edge", clock_registration_radius=10, period={"number": {"digits": [[274, 6, 24, 44]]}})
    at_edge = [board_image(clock_text(755 - s), " 2", "3", "2", period_at=[274, 6, 24, 44]) for s in range(4)]
    text, counts = census_of(scratch, "edge", edge, written(scratch / "edge", at_edge), "--shift", 3)
    check(
        counts["fields"]["period"]["read"] == 4 and counts["shift"]["fields"]["period"] == {"same": 20, "lost": 12},
        f"a digit box moved off the board was still read:\n{text}",
    )
    right = np.float32([[1, 0, 7], [0, 1, 0]])
    off = [cv2.warpAffine(board, right, tuple(SIZE), borderValue=(10, 10, 10)) for board in at_edge]
    text, counts = census_of(scratch, "off", edge, written(scratch / "off", off))
    check(
        counts["registered"] == 4
        and glyphs(counts, "period", 0) == {"off the board": 4}
        and counts["fields"]["period"]["read"] == 0,
        f"a box the lamps put off the board was counted as read:\n{text}",
    )


def explaining(scratch, boards):
    text = run("explain_board.py", boards[0], "--layout", scratch / "layout.json")
    check(
        "game_clock: 12:35" in text and "mm:ss: lamps lit lit; digits 1, 2, 3, 5 -> reads 12:35" in text,
        f"explain_board does not say how the first board reads:\n{text}",
    )
    dark = sorted((scratch / "moved76").glob("*.png"))[-1]
    text = run("explain_board.py", dark, "--layout", scratch / "locked.json", "--fields", "game_clock")
    check(
        "lamps: not found" in text and "game_clock: no value" in text and "a lamp that must be lit is dark" in text,
        f"explain_board does not say why a clock without its colon does not read:\n{text}",
    )
    check("home_score" not in text, f"explain_board did not keep to the field asked for:\n{text}")
    moved = sorted((scratch / "moved76").glob("*.png"))[0]
    text = run("explain_board.py", moved, "--layout", scratch / "locked.json")
    check(
        re.search(r"found, [678] right and [567] down of its saved place", text)
        and "mm:ss: lamps lit lit; digits 1, 2, 3, 5 -> reads 12:35" in text,
        f"explain_board does not say where the lamps are:\n{text}",
    )
    text = run(
        "explain_board.py", scratch / "dead/b00.png", "--layout", scratch / "layout.json", "--fields", "game_clock"
    )
    check(
        "unread [acdg (3 without b, 5 without f)]" in text and "a digit is unread" in text,
        f"explain_board does not show the strokes of a digit that did not read:\n{text}",
    )
    text = run(
        "explain_board.py", scratch / "dead/b00.png", "--layout", scratch / "mended.json", "--fields", "game_clock"
    )
    check(
        "digits 1, 2, 3, 5 (dead f) -> reads 12:35" in text,
        f"explain_board does not read through a dead segment:\n{text}",
    )
    text = run("explain_board.py", scratch / "red/b00.png", "--layout", scratch / "red.json", "--fields", "home_score")
    check(
        "number: digits blank, 2 -> reads 2" in text,
        f"explain_board does not read a red board by its red light:\n{text}",
    )
    text = run(
        "explain_board.py", scratch / "dim/b00.png", "--layout", scratch / "layout.json", "--fields", "home_score"
    )
    check(
        "digits blank (dim beside a lit digit; alone it read 7), 2 -> reads 2" in text,
        f"explain_board does not say that a dim digit is blank:\n{text}",
    )


def comparing(scratch, boards):
    def directory(name, change):
        (scratch / name).mkdir()
        for index, path in enumerate(boards[:4]):
            cv2.imwrite(str(scratch / name / f"t{index:09.2f}.png"), change(cv2.imread(str(path))))
        return scratch / name

    def moved(dx, dy):
        return lambda board: cv2.warpAffine(board, np.float32([[1, 0, dx], [0, 1, dy]]), tuple(SIZE))

    def corner(board):
        board[0:40, 200:300] = moved(3, 0)(board)[0:40, 200:300]
        return board

    timed = directory("timed", lambda board: board)
    text = run("compare_boards.py", timed, directory("moved32", moved(3, 2)), status=2)
    found = re.search(r"whole board +([+-][0-9.]+) +([+-][0-9.]+)", text)
    check(
        found and abs(float(found.group(1)) - 3) < 0.3 and abs(float(found.group(2)) - 2) < 0.3,
        f"compare_boards did not find boards moved by 3 and 2 pixels:\n{text}",
    )
    # Boards moved whole have one place in every part: a bar that agrees as well all along itself
    # is no second place.
    check(
        "no one place" not in text and "no clear place" not in text,
        f"compare_boards gave a moved board two places:\n{text}",
    )
    found = re.search(r"top +left +([+-][0-9.]+) +([+-][0-9.]+)", text)
    check(
        found and abs(float(found.group(1)) - 3) < 0.5 and abs(float(found.group(2)) - 2) < 0.5,
        f"compare_boards does not place a ninth of a board as it places the whole:\n{text}",
    )
    text = run("compare_boards.py", timed, directory("moved2", moved(2, 0)), status=2)
    check("up to 2.0 pixels apart" in text, f"compare_boards passed boards two pixels apart:\n{text}")
    # One ninth of the board moved alone, as where two cameras overlap on part of it.
    text = run("compare_boards.py", timed, directory("corner", corner), status=2)
    found = re.search(r"top +right +([+-][0-9.]+) +([+-][0-9.]+)", text)
    check(
        found and abs(float(found.group(1)) - 3) < 0.5 and "up to" in text,
        f"compare_boards passed boards of which one part moved:\n{text}",
    )

    # Twelve rows taller, a third of the board is 44 rows: a height the transform pads to an odd one.
    def taller(board):
        return cv2.copyMakeBorder(board, 0, 12, 0, 0, cv2.BORDER_CONSTANT, value=(10, 10, 10))

    def taller_moved(board):
        return cv2.warpAffine(taller(board), np.float32([[1, 0, 3], [0, 1, 2]]), (SIZE[0], SIZE[1] + 12))

    text = run("compare_boards.py", directory("tall", taller), directory("tall32", taller_moved), status=2)
    found = re.search(r"top +left +([+-][0-9.]+) +([+-][0-9.]+)", text)
    check(
        found and abs(float(found.group(1)) - 3) < 0.3 and abs(float(found.group(2)) - 2) < 0.3,
        f"compare_boards is off on boards of a size the transform pads:\n{text}",
    )

    # A part is measured on the pictures as they are. OpenCV's transform multiplies the pictures
    # it is given by its window, in place, when their size suits it as this drawn board's does:
    # measured after the whole board, marks in the board's last rows were dimmed to nothing.
    def low(board):
        low.count += 1
        for x in range(20 + 7 * low.count, 280, 45):
            board[111:116, x : x + 18] = LIT
        return board

    low.count = 0
    marked = directory("low", low)
    low.count = 0
    text = run("compare_boards.py", marked, directory("low32", lambda board: moved(3, 2)(low(board))), status=2)
    found = re.findall(r"bottom +(?:left|centre|right) +([+-][0-9.]+) +([+-][0-9.]+)", text)
    check(
        len(found) == 3 and all(abs(float(dx) - 3) < 0.5 and abs(float(dy) - 2) < 0.5 for dx, dy in found),
        f"compare_boards did not measure marks in a board's last rows as they are:\n{text}",
    )

    # Boards that stand 3 pixels off at two times and 9 at two others have no one place.
    def either(board):
        either.count += 1
        return moved(3 if either.count <= 2 else 9, 0)(board)

    either.count = 0
    text = run("compare_boards.py", timed, directory("either", either), status=2)
    check(
        "top    right    no one place: its pairs stand from +3.0 to +9.0 right" in text
        and "parts have no one place" in text,
        f"compare_boards gave one place to boards that have two:\n{text}",
    )

    # Boards that stand in place at two times and 9 pixels off at two others are not in place.
    def sometimes(board):
        sometimes.count += 1
        return board if sometimes.count <= 2 else moved(9, 0)(board)

    sometimes.count = 0
    text = run("compare_boards.py", timed, directory("sometimes", sometimes), status=2)
    check(
        "parts have no one place" in text and "up to" not in text,
        f"compare_boards passed boards that are in place at some times only:\n{text}",
    )

    # A blend keeps one camera's fine detail and mixes in the other's light: the detail stands still
    # where the digits have moved six pixels. Drawn as soft digits over a grain both pictures share.
    grain = np.random.default_rng(7).normal(0, 8, (SIZE[1], SIZE[0], 1))

    def soft(board):
        return 2 * cv2.GaussianBlur(board.astype(np.float32), (0, 0), 4)

    def grained(board):
        return np.clip(soft(board) + grain, 0, 255).astype(np.uint8)

    def blended(board):
        there = cv2.warpAffine(
            soft(board), np.float32([[1, 0, 6], [0, 1, 0]]), tuple(SIZE), borderMode=cv2.BORDER_REPLICATE
        )
        return np.clip(there + grain, 0, 255).astype(np.uint8)

    text = run("compare_boards.py", directory("grained", grained), directory("blended", blended), status=2)
    check(
        "no one place: its pairs stand from" in text and "to +6.0 right" in text and "parts have no one place" in text,
        f"compare_boards passed boards whose light moved under their detail:\n{text}",
    )

    # A part that shows digits in one picture and nothing in the other cannot be placed, and is not
    # known to be in place.
    def emptied(board):
        board[0:40, 200:300] = 10
        return board

    text = run("compare_boards.py", timed, directory("emptied", emptied), status=2)
    check(
        re.search(r"top +right +no clear place", text) and "1 part has no clear place" in text and "up to" not in text,
        f"compare_boards passed a part it could not place:\n{text}",
    )

    # A line across a part agrees with itself as well anywhere along its length: that is no second
    # place for boards that stand in place.
    def lined(board):
        cv2.line(board, (0, 60), (SIZE[0] - 1, 60), (200, 200, 200), 2)
        return board

    text = run("compare_boards.py", directory("lined", lined), directory("lined-too", lined))
    check("within a pixel everywhere" in text, f"compare_boards gave a line along a part a second place:\n{text}")

    # Light that lies within a few rows of the line between two parts is placed too: the part is
    # the template, and the room to look in comes from its neighbours.
    def banded(index, aside):
        board = np.full((SIZE[1], SIZE[0], 3), 10, np.float32)
        for x in range(20 + 7 * index, 280, 45):
            board[35:45, x : x + 18] = LIT
        light = 2 * cv2.GaussianBlur(board, (0, 0), 3)
        if aside:
            light = cv2.warpAffine(
                light, np.float32([[1, 0, 6], [0, 1, 0]]), tuple(SIZE), borderMode=cv2.BORDER_REPLICATE
            )
        return np.clip(light + np.random.default_rng(11).normal(0, 6, (SIZE[1], SIZE[0], 1)), 0, 255).astype(np.uint8)

    for name, aside in (("band", False), ("band-aside", True)):
        (scratch / name).mkdir()
        for index in range(4):
            cv2.imwrite(str(scratch / name / f"t{index:09.2f}.png"), banded(index, aside))
    text = run("compare_boards.py", scratch / "band", scratch / "band-aside", status=2)
    check(
        re.search(r"middle +centre +no one place: its pairs stand from \S+ to \+6\.0 right", text),
        f"compare_boards did not place light that lies near the line between two parts:\n{text}",
    )

    # The same along the line between two columns of parts: the room comes from the neighbours on
    # every side.
    def upright(index, aside):
        board = np.full((SIZE[1], SIZE[0], 3), 10, np.float32)
        for y in range(8 + 5 * index, 110, 30):
            board[y : y + 12, 95:105] = LIT
        light = 2 * cv2.GaussianBlur(board, (0, 0), 3)
        if aside:
            light = cv2.warpAffine(
                light, np.float32([[1, 0, 0], [0, 1, 6]]), tuple(SIZE), borderMode=cv2.BORDER_REPLICATE
            )
        return np.clip(light + np.random.default_rng(11).normal(0, 6, (SIZE[1], SIZE[0], 1)), 0, 255).astype(np.uint8)

    for name, aside in (("upright", False), ("upright-aside", True)):
        (scratch / name).mkdir()
        for index in range(4):
            cv2.imwrite(str(scratch / name / f"t{index:09.2f}.png"), upright(index, aside))
    text = run("compare_boards.py", scratch / "upright", scratch / "upright-aside", status=2)
    check(
        re.search(r"middle +centre +no one place: its pairs stand from .* right and from \S+ to \+6\.0 down", text),
        f"compare_boards did not place light that lies near the line between two columns of parts:\n{text}",
    )
    # The light's place counts only where the two pictures agree clearly better than at the detail's
    # place. A bar with a speck beside it agrees a hundredth better five pixels off: no second place.
    # A digit that stands six pixels off agrees there and nowhere else.
    import compare_boards

    def bar(speck):
        part = np.full((40, 100), 10, np.float32)
        part[19:21, :] = 200
        part[14:16, speck : speck + 2] = 120
        return part

    digits = cv2.imread(str(boards[0])).astype(np.float32).mean(axis=2)[0:40, 0:100]
    aside = cv2.warpAffine(digits, np.float32([[1, 0, 6], [0, 1, 0]]), (100, 40), borderMode=cv2.BORDER_REPLICATE)
    unlike = np.random.default_rng(5).normal(60, 40, digits.shape).astype(np.float32)
    check(
        compare_boards.light_place(bar(50), bar(45), (0.0, 0.0, 1.0)) is None
        and compare_boards.light_place(digits, aside, (0.0, 0.0, 1.0)) == (6.0, 0.0, 1.0)
        and compare_boards.light_place(digits, aside, (6.0, 0.0, 1.0)) is None
        # Two pictures that agree nowhere have no place by their light.
        and compare_boards.light_place(digits, unlike, (0.0, 0.0, 1.0)) is None,
        "compare_boards does not place a part's light where it clearly stands, and only there",
    )
    # Light under the level a ninth with nothing on it is left out by is not placed, though it
    # stands six pixels off; nor is any light where the detail has no clear place of its own.
    faint = np.full((40, 100), 10, np.float32)
    faint[12:28, 20:26] = 22
    faint[15:22, 60:75] = 22
    faint_aside = cv2.warpAffine(faint, np.float32([[1, 0, 6], [0, 1, 0]]), (100, 40), borderMode=cv2.BORDER_REPLICATE)
    check(
        compare_boards.light_place(faint, faint_aside, (0.0, 0.0, 1.0)) is None
        and compare_boards.light_place(digits, aside, (0.0, 0.0, compare_boards.CLEAR / 2)) is None,
        "compare_boards places light too faint to place, or light against a detail that has no place",
    )
    text = run("compare_boards.py", timed, timed)
    check("within a pixel everywhere" in text, f"compare_boards parts a directory from itself:\n{text}")
    text = run(
        "compare_boards.py",
        directory("dark1", lambda b: np.full_like(b, 12)),
        directory("dark2", lambda b: np.full_like(b, 12)),
        status=1,
    )
    check("cannot be compared" in text, f"compare_boards placed boards with nothing on them:\n{text}")


def private_copy(scratch):
    """The private copy of a game: recordings linked, in camera directories too, the game's outputs,
    their pins beside the state and its owner's claim left out, its saved state copied with its times."""
    import program_window

    game = scratch / "games/g1"
    for name in (
        "cam1/GX010001.MP4",
        "cam2/GX010002.MP4",
        "top.mp4",
        "g1-program_output-with-audio-1.mp4",
        "_hockeymon/config.yaml",
        "_hockeymon/mapping_0000.tif",
        "_hockeymon/game-operation.yaml",
        "_hockeymon/hstream-job-1.yaml",
        "_hockeymon/g1-program_output-with-audio-1.mp4.hstream-pin",
        "_hockeymon/hstream-runtime/state",
        "_hockeymon/workflows/run/state",
        "_hockeymon/stitching-experiments/store",
    ):
        (game / name).parent.mkdir(parents=True, exist_ok=True)
        (game / name).write_text("x")
    os.utime(game / "_hockeymon/config.yaml", (1_600_000_000, 1_600_000_000))
    (game / "_hockeymon/alias.tif").symlink_to(game / "_hockeymon/mapping_0000.tif")
    (game / "_hockeymon/nothing.tif").symlink_to(game / "_hockeymon/missing")
    # What an interrupted copy leaves is not taken for the copy.
    (scratch / "work/games/.g1.partial/_hockeymon").mkdir(parents=True)
    (scratch / "work/games/.g1.partial/_hockeymon/config.yaml").write_text("half")
    copy = program_window.private_copy(game, scratch / "work")
    made = sorted(
        str(path.relative_to(copy)) + ("@" if path.is_symlink() else "")
        for path in copy.rglob("*")
        if path.is_symlink() or path.is_file()
    )
    check(
        made
        == [
            "_hockeymon/alias.tif",
            "_hockeymon/config.yaml",
            "_hockeymon/mapping_0000.tif",
            "cam1/GX010001.MP4@",
            "cam2/GX010002.MP4@",
            "top.mp4@",
        ],
        f"the private copy of a game holds {made}",
    )
    check((copy / "_hockeymon/config.yaml").read_text() == "x", "the private copy is what an interrupted copy left")
    check((copy / "_hockeymon/config.yaml").stat().st_mtime == 1_600_000_000, "the copy of the state lost its times")
    check(not (scratch / "work/games/.g1.partial").exists(), "the interrupted copy was left beside the whole one")
    check((game / "top.mp4").read_text() == "x" and not (game / "top.mp4").is_symlink(), "the game was changed")
    return game


def program_runs(scratch, game):
    """program_window.py against a stand-in for Program: boards from pauses, pauses refused or not
    answered, a run that dies while paused, one that does not end, a claim left behind, a full disk."""
    import program_window

    stand_in = scratch / "stand-in-program"
    stand_in.write_text(f"#!{sys.executable}\n{STAND_IN_PROGRAM}")
    stand_in.chmod(0o755)
    work = scratch / "work"
    claim = work / "games/g1/_hockeymon/game-operation.yaml"
    program_window.STOP_SECONDS = 3.0
    cv2.imwrite(str(scratch / "picture.png"), np.full((20, 30, 3), 90, np.uint8))
    os.environ["STAND_IN_PICTURE"] = str(scratch / "picture.png")

    def play(how, tag, asked=4, answer=5.0, wall=60, boards=True, start=1000, work=work, every=0.05):
        program_window.ANSWER_SECONDS = answer
        os.environ["STAND_IN"] = how
        os.environ["STAND_IN_ASKED"] = str(asked if boards else 0)
        os.environ["STAND_IN_LOG"] = str(scratch / f"stand-in-{tag}.log")
        said = io.StringIO()
        arguments = argparse.Namespace(
            game=game,
            work=work,
            layout=None if boards else str(scratch / "layout.json"),
            boards=boards,
            board_every=every,
            start=start,
            seconds=1,
            per_second=10,
            tag=tag,
            cli=stand_in,
            option=[],
            wall_limit=wall,
        )
        failure, reported = None, []
        hook, sys.unraisablehook = sys.unraisablehook, reported.append
        with contextlib.redirect_stdout(said):
            try:
                status = program_window.run(arguments)
            except OSError as exc:
                status, failure = None, exc
            finally:
                sys.unraisablehook = hook
        check(
            not reported,
            f"the run {tag} left the interpreter an error to report when it freed the run's pipes: "
            f"{[repr(entry.exc_value) for entry in reported]}",
        )
        log = scratch / f"stand-in-{tag}.log"
        log = log.read_text() if log.is_file() else "(the stand-in wrote no log: it did not get as far)"
        saved = sorted(path.name for path in (work / "runs" / tag / "boards").glob("*.png")) if boards else []
        return status, said.getvalue(), log, saved, failure

    status, said, log, saved, _ = play("normal", "normal")
    record = json.loads((work / "runs/normal/run.json").read_text())
    check(
        status == 0 and len(saved) >= 3 and record["readings"] >= 10 and record["boards"] == len(saved),
        f"a run that answers every pause gave {len(saved)} boards and {record['readings']} readings:\n{said}{log}",
    )
    check(
        all(re.fullmatch(r"t00100\d\.\d\d\.png", name) for name in saved) and (work / "runs/normal/max.png").is_file(),
        f"the boards are not named by their time in the recording: {saved}",
    )
    check(
        log.count("paused ") == log.count("resumed ") >= 3 and "left playing" in log and not claim.exists(),
        f"the run was not resumed after every pause:\n{log}",
    )
    # A start past the first hour is a time of day, and the boards are named by it.
    status, said, log, saved, _ = play("normal", "hour", start=3725)
    check(
        status == 0 and len(saved) >= 3 and all(re.fullmatch(r"t00372[5-9]\.\d\d\.png", name) for name in saved),
        f"a start at 1:02:05 gave the boards {saved}:\n{said}{log}",
    )
    # The copy and the runs go outside the game: the game is only read.
    for inside in (game / "w", game.parent):
        try:
            play("normal", "inside", work=inside)
            check(False, f"a run was started with its work directory at {inside}")
        except ValueError as exc:
            check("outside the game" in str(exc), f"a work directory in or above the game was refused with: {exc}")
    check(not (game / "w").exists() and not (game.parent / "runs").exists(), "a refused run wrote beside the game")
    status, said, log, saved, _ = play("normal", "read", boards=False)
    check(
        status == 0 and "; 10 readings in" in said and "process-pause" not in log,
        f"a run for its readings alone:\n{said}{log}",
    )
    # Pauses that find the run at one time give one board.
    status, said, log, saved, _ = play("still", "still")
    record = json.loads((work / "runs/still/run.json").read_text())
    check(
        status == 0 and saved == ["t001000.00.png"] and record["boards"] == 1 and log.count("paused ") >= 4,
        f"pauses at one time of the recording gave {record['boards']} boards: {saved}\n{said}",
    )
    # A receipt that is not this pause's is no board.
    status, said, log, saved, _ = play("stale", "stale", asked=6)
    published = [f"t{float(line.split()[1]):09.2f}.png" for line in log.splitlines() if line.startswith("published ")]
    check(
        status == 0 and len(saved) >= 3 and saved == sorted(set(published)) and log.count("process-pause") >= 6,
        f"a board was kept for a receipt of another pause: {saved} of {published}\n{said}",
    )
    status, said, log, saved, _ = play("refuse", "refuse")
    check(
        status == 0 and len(saved) >= 2 and "left playing" in log,
        f"a run that refuses every second pause:\n{said}{log}",
    )
    status, said, log, saved, _ = play("silent", "silent", asked=3, answer=0.3)
    check(
        status == 0 and not saved and "three pauses in a row" in said and log.count("process-pause") == 3,
        f"a run that answers no pause was asked {log.count('process-pause')} times:\n{said}",
    )
    # A run that answers its pauses late stands paused when the asking ends: it is resumed and
    # plays to its end, well before the wall limit.
    status, said, log, saved, _ = play("late", "late", asked=3, answer=0.3, wall=30)
    check(
        status == 0
        and "three pauses in a row" in said
        and "passed its wall limit" not in said
        and "left playing" in log,
        f"a run that answers late was left paused:\n{said}{log}",
    )
    # A pause answered too late to be heard, and then the wall limit: the run stands paused, and is
    # resumed before it is interrupted, so it ends by itself.
    status, said, log, saved, _ = play("late", "late-limit", asked=100, answer=0.3, wall=2, every=1.0)
    check(
        status == 1 and "passed its wall limit" in said and "did not end" not in said and "left playing" in log,
        f"a run stopped after a pause it answered late was not resumed first:\n{said}{log}",
    )
    check(not claim.exists(), "a run stopped after a late pause left the copy claimed")
    # The game's settings saved again after the copy was made: the run says that it uses the copy.
    check("settings were saved again" not in said, f"a copy of an unchanged game is called old:\n{said}")
    os.utime(game / "_hockeymon/config.yaml", (1_700_000_000, 1_700_000_000))
    status, said, log, saved, _ = play("normal", "saved-again")
    check(
        status == 0 and "settings were saved again since this copy was made" in said,
        f"an old copy was used silently:\n{said}",
    )
    # A copy with no record of what it was made from says nothing either way.
    record = work / "g1.copied-from.json"
    kept = record.read_text()
    record.unlink()
    status, said, log, saved, _ = play("normal", "no-record")
    check(status == 0 and "settings were saved again" not in said, f"a copy with no record is called old:\n{said}")
    record.write_text(kept)
    os.utime(game / "_hockeymon/config.yaml", (1_600_000_000, 1_600_000_000))
    # A run that dies while paused leaves its claim; the next run sees that the process is gone.
    status, said, log, saved, _ = play("exit-in-pause", "dies")
    check(status == 1 and len(saved) >= 2 and claim.exists(), f"a run that dies while paused:\n{said}{log}")
    status, said, log, saved, _ = play("normal", "after")
    check(
        status == 0 and "removed the claim of process" in said and len(saved) >= 3,
        f"the claim of a run that died was not removed:\n{said}",
    )
    # A claim of a process that runs is someone's.
    boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    claim.write_text(f"host: {socket.gethostname()}\nboot_id: {boot}\nprocess_id: {os.getpid()}\n")
    try:
        play("normal", "claimed")
        check(False, "a run was started on a copy that a running process has claimed")
    except ValueError as exc:
        check("in progress" in str(exc) and claim.exists(), f"a claimed copy was refused with: {exc}")
    claim.unlink()
    # A run that does not end at its interrupt is ended at the wall limit, and reported.
    status, said, log, saved, _ = play("deaf", "deaf", wall=4)
    check(
        status == 1 and "passed its wall limit" in said and "did not end" in said and "interrupted" in log,
        f"a run that does not end:\n{said}{log}",
    )
    check(claim.exists(), "a killed stand-in left no claim: the next check has nothing to remove")
    # A failure of the script itself (a full disk) ends the run as Stop does: resumed, then interrupted.
    copyfile, calls = shutil.copyfile, []

    def full(source, target):
        calls.append(target)
        if len(calls) == 2:
            raise OSError(errno.ENOSPC, "No space left on device", str(target))
        return copyfile(source, target)

    program_window.shutil.copyfile = full
    try:
        status, said, log, saved, failure = play("normal", "full")
    finally:
        program_window.shutil.copyfile = copyfile
    check(
        failure is not None and failure.errno == errno.ENOSPC and len(saved) == 1,
        f"a full disk did not stop the script: {failure}\n{said}",
    )
    check(
        "interrupted" in log and "left playing" in log and log.count("paused ") == log.count("resumed ") >= 2,
        f"after a failure the run was not resumed and interrupted:\n{log}",
    )
    check(not claim.exists(), "after a failure of the script the copy was left claimed")
    # Told to end (a caller's timeout, a closed terminal), the script ends its run first.
    for number in (signal.SIGTERM, signal.SIGHUP):
        tag = f"told-{int(number)}"
        log = scratch / f"stand-in-{tag}.log"
        environment = dict(os.environ, STAND_IN="normal", STAND_IN_ASKED="100000", STAND_IN_LOG=str(log))
        command = [sys.executable, "-B", str(HERE / "program_window.py"), str(game), "--work", str(work), "--boards"]
        command += ["--start", "1000", "--seconds", "1", "--board-every", "0.05", "--tag", tag, "--cli", str(stand_in)]
        script = subprocess.Popen(command, env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        waited = time.monotonic()
        while len(list((work / "runs" / tag / "boards").glob("*.png"))) < 2 and time.monotonic() - waited < 60:
            time.sleep(0.05)
        script.send_signal(number)
        said = script.communicate(timeout=120)[0]
        check(
            script.returncode == 130
            and "the run was stopped first" in said
            and "interrupted" in log.read_text()
            and "left playing" in log.read_text(),
            f"told to end by signal {int(number)}, the script ended with {script.returncode}:\n{said}{log.read_text()}",
        )
        check(not claim.exists(), "told to end, the script left the copy claimed")


def game_survey(scratch):
    """game_boards.py against a stand-in for the job: a time that fails once is tried again, one that
    always fails is listed, a game the job cannot read stops the run, the staged copy always goes."""
    job = scratch / "stand-in-job"
    job.write_text(f"#!{sys.executable}\n{STAND_IN_JOB}")
    job.chmod(0o755)
    game = scratch / "games/g2"
    (game / "_hockeymon").mkdir(parents=True)
    for name in ("GX010001.MP4", "GX010002.MP4", "_hockeymon/mapping_0000.tif", "_hockeymon/mapping_0001.tif"):
        (game / name).write_text("x")
    (game / "_hockeymon/config.yaml").write_text(
        "game:\n  videos:\n    left: [GX010001.MP4]\n    right: [GX010002.MP4]\n"
        "rink:\n  scoreboard:\n    perspective_polygon: [[0, 0], [9, 0], [9, 9], [0, 9]]\n"
    )

    def survey(name, *arguments, status=0, **settings):
        state = scratch / f"job-state-{name}"
        state.mkdir()
        environment = {key: value for key, value in os.environ.items() if not key.startswith("STAND_IN_")}
        environment.update(STAND_IN_STATE=str(state), STAND_IN_PICTURE=str(scratch / "picture.png"), **settings)
        out = scratch / f"survey-{name}"
        done = subprocess.run(
            [sys.executable, "-B", str(HERE / "game_boards.py"), str(game), "--out", str(out), "--web-job", str(job)]
            + [str(argument) for argument in arguments],
            capture_output=True,
            text=True,
            env=environment,
        )
        text = done.stdout + done.stderr
        check(done.returncode == status, f"game_boards ended with {done.returncode}, not {status}:\n{text}")
        check(not list(out.glob("job-*")), f"game_boards left its staged copy behind:\n{text}")
        check(status == 0 or not out.exists(), f"a survey that failed left files behind:\n{text}")
        return text, sorted(path.name for path in (out / "boards").glob("*.png")), out

    text, saved, out = survey(
        "some", "--times", "0,60,120,180,300", "--jobs", 2, STAND_IN_ONCE="60,120", STAND_IN_ALWAYS="300"
    )
    check(
        saved == [f"t{seconds:09.2f}.png" for seconds in (0, 60, 120, 180)],
        f"game_boards did not try a failed time again:\n{text}",
    )
    check(
        "1 of 5 times gave no board, also when tried again alone: --times 300" in text
        and json.loads((out / "samples.json").read_text())["missed_seconds"] == [300.0],
        f"game_boards did not list the time that gave no board:\n{text}",
    )
    text, saved, _ = survey("first", "--times", "0,60,120", STAND_IN_ONCE="0")
    check(
        len(saved) == 3 and "gave no board" not in text, f"a first sample that failed once stopped the survey:\n{text}"
    )
    text, saved, _ = survey("dead", "--times", "0,60,120,180", status=1, STAND_IN_DEAD="1")
    check(
        not saved and "the first 3 requests failed" in text and "busy machine" in text,
        f"game_boards went on with a game the job cannot read:\n{text}",
    )
    like = scratch / "like"
    like.mkdir()
    for seconds in (10.5, 11.25):
        (like / f"t{seconds:09.2f}.png").write_text("x")
    text, saved, _ = survey("like", "--like", like)
    check(
        saved == ["t000010.50.png", "t000011.25.png"],
        f"game_boards did not sample at the times of other boards:\n{text}",
    )
    # Of many boards, twelve times spread from the first to the last.
    for seconds in range(20, 40):
        (like / f"t{seconds:09.2f}.png").write_text("x")
    text, saved, _ = survey("like12", "--like", like)
    check(
        len(saved) == 12 and saved[0] == "t000010.50.png" and saved[-1] == "t000039.00.png",
        f"game_boards did not take twelve of many boards' times:\n{text}",
    )
    # A frame that is not of the time asked for is no board of that time.
    text, saved, _ = survey("other", "--times", "0,60,120", STAND_IN_OTHER="60")
    check(
        saved == ["t000000.00.png", "t000120.00.png"] and "the frame came from rink-mask-input" in text,
        f"game_boards kept a frame of another source:\n{text}",
    )
    # The boards and the staged copy go outside the game.
    done = subprocess.run(
        [
            sys.executable,
            "-B",
            str(HERE / "game_boards.py"),
            str(game),
            "--out",
            str(game / "boards"),
            "--web-job",
            str(job),
        ],
        capture_output=True,
        text=True,
    )
    check(
        done.returncode == 1 and "outside the game" in done.stderr and not (game / "boards").exists(),
        f"game_boards took an output directory inside the game:\n{done.stdout}{done.stderr}",
    )
    # A link is not removed with what it names: an output directory that is one is refused.
    (scratch / "linked-to").mkdir()
    (scratch / "linked").symlink_to(scratch / "linked-to")
    done = subprocess.run(
        [
            sys.executable,
            "-B",
            str(HERE / "game_boards.py"),
            str(game),
            "--out",
            str(scratch / "linked"),
            "--web-job",
            str(job),
        ],
        capture_output=True,
        text=True,
    )
    check(
        done.returncode == 1 and "is a symbolic link" in done.stderr and not list((scratch / "linked-to").iterdir()),
        f"game_boards took a symbolic link for its output directory:\n{done.stdout}{done.stderr}",
    )

    # Told to end, the survey stops the jobs that run, samples no time that still waits, and leaves
    # nothing: while its first job runs alone, and among several.
    def told(name, number, times, jobs, quick, wait_for):
        state = scratch / f"job-state-{name}"
        state.mkdir()
        environment = dict(os.environ, STAND_IN_STATE=str(state), STAND_IN_PICTURE=str(scratch / "picture.png"))
        environment.update(STAND_IN_SLOW="20", STAND_IN_QUICK=quick)
        out = scratch / f"survey-{name}"
        command = [
            sys.executable,
            "-B",
            str(HERE / "game_boards.py"),
            str(game),
            "--out",
            str(out),
            "--web-job",
            str(job),
        ]
        command += ["--times", times, "--jobs", str(jobs)]
        script = subprocess.Popen(
            command, env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True
        )
        began = time.monotonic()
        while not all((state / f"tried-{seconds}").exists() for seconds in wait_for) and time.monotonic() - began < 60:
            time.sleep(0.05)
        time.sleep(0.2)
        started = sorted(path.name for path in state.glob("tried-*"))
        signalled = time.monotonic()
        script.send_signal(number)
        said = script.communicate(timeout=120)[1]
        took = time.monotonic() - signalled
        time.sleep(1)
        check(
            script.returncode == 130 and not out.exists() and took < 5,
            f"told to end ({name}), game_boards ended with {script.returncode} after {took:.1f} s:\n{said}",
        )
        check(
            sorted(path.name for path in state.glob("tried-*")) == started,
            f"told to end ({name}), game_boards went on to sample times that waited: {sorted(state.glob('tried-*'))}",
        )
        running = [path.name for path in state.glob("tried-*") if Path(f"/proc/{path.read_text()}").exists()]
        check(not running, f"told to end ({name}), game_boards left its jobs running: {running}")

    told("told-first", signal.SIGTERM, "0,60,120,180", 4, "", ("0",))
    told("told-among", signal.SIGHUP, "0,60,120,180,240,300", 2, "0", ("60", "120"))


def pasting(scratch):
    """The home score's tens box never lit: its own ones digit pasted there reads 22, and eight
    pixels off the box it does not."""
    import paste_test

    text = run(
        "paste_test.py", scratch / "s/boards", "--layout", scratch / "layout.json", "--field", "home_score", "--span", 8
    )
    rows = {
        int(row.split()[0]): [int(n) for n in row.split()[1:5]]
        for row in text.splitlines()
        if re.match(r" *[+-]\d+ ", row)
    }
    check(rows[0] == [13, 0, 0, 0], f"paste_test did not read the pasted tens digit on every board:\n{text}")
    check(rows[8][0] < 13 and rows[-8][0] < 13, f"paste_test read a digit eight pixels off its box:\n{text}")
    check(all(row[1] == 0 for row in rows.values()), f"paste_test read a clean digit as another value:\n{text}")
    # An 8 without its left strokes is a 3: a copy moved towards the lit digit must not cover them.
    # Up to ten pixels towards it the field reads as before; further, the copy's own left strokes
    # stand where a 1 has its strokes, and the field honestly reads another value.
    eights = written(scratch / "eights", [board_image(clock_text(755 - s), " 8", "3", "2") for s in range(4)])
    text = run("paste_test.py", eights, "--layout", scratch / "layout.json", "--field", "home_score", "--span", 14)
    rows = {
        int(row.split()[0]): [int(n) for n in row.split()[1:5]]
        for row in text.splitlines()
        if re.match(r" *[+-]\d+ ", row)
    }
    check(
        rows[0] == [4, 0, 0, 0] and all(rows[dx][1] == 0 for dx in range(-14, 11)) and rows[9] == [0, 0, 0, 4],
        f"paste_test damaged the digit beside the one it tests:\n{text}",
    )
    check(rows[14][1] == 4 and "8!" in text, f"paste_test does not mark a pasted digit read as another value:\n{text}")
    # A 0 beside a 0 reads 0 whether or not the copy is seen: boards that show a 0 are left out.
    for index in range(2):
        cv2.imwrite(str(eights / f"zero{index}.png"), board_image(clock_text(700 - index), " 0", "3", "2"))
    text = run("paste_test.py", eights, "--layout", scratch / "layout.json", "--field", "home_score", "--span", 1)
    check(
        "numerals pasted: 8x4; 2 boards that show a 0 are left out" in text,
        f"paste_test counts a 0 pasted beside a 0:\n{text}",
    )
    # With a search radius the lit digit is taken where the lamps put it: on boards that stand 14
    # pixels from their saved place, a copy taken at the saved place would hold half a digit.
    aside = np.float32([[1, 0, 14], [0, 1, 0]])
    far = [
        cv2.warpAffine(board_image(clock_text(755 - s), " 2", "3", "2"), aside, tuple(SIZE), borderValue=(10, 10, 10))
        for s in range(4)
    ]
    text = run(
        "paste_test.py", written(scratch / "aside", far), "--layout", scratch / "wide.json", "--field", "home_score"
    )
    check(
        re.search(r"\n +\+0 +4 +0 +0 +0", text),
        f"paste_test did not take the lit digit where the lamps put it:\n{text}",
    )
    check("resampled" not in text, f"paste_test says it resampled boards of the layout's size:\n{text}")
    check(
        [paste_test.outcome(read, 7) for read in (None, 77, 7, 71, 17)]
        == ["unread", "right", "not seen", "wrong", "wrong"]
        and paste_test.outcome(11, 1) == "right",
        "paste_test does not tell a wrong value from a right one",
    )
    text = run(
        "paste_test.py", scratch / "half", "--layout", scratch / "layout.json", "--field", "home_score", "--span", 1
    )
    check(
        "the boards were resampled to the layout's 300 x 120" in text, f"paste_test did not say it resampled:\n{text}"
    )
    text = run(
        "paste_test.py", scratch / "s/boards", "--layout", scratch / "layout.json", "--field", "period", status=1
    )
    check("one digit box" in text, f"paste_test took a field of one box:\n{text}")


def lattice(scratch):
    """The layout check: one lattice passes, a display that is not one does not."""
    text = run("check_layout.py", scratch / "layout.json")
    check(text.rstrip().endswith("0 faults"), f"check_layout faults a regular layout:\n{text}")
    # The two scores are built alike and have two boxes and one: that is noted, and no fault.
    check(
        "note: score number differs between like displays: home_score 24x44 steps [30]; away_score 24x44 steps []"
        in text,
        f"check_layout does not note like displays that differ:\n{text}",
    )

    def faulted(name, change, phrase):
        other = json.loads(json.dumps(LAYOUT))
        change(other["fields"])
        (scratch / f"{name}.json").write_text(json.dumps(other))
        text = run("check_layout.py", scratch / f"{name}.json", status=1)
        check(phrase in text and "1 faults" in text, f"check_layout did not fault {name}:\n{text}")

    def wider(fields):
        fields["home_score"]["number"]["digits"][0][2] += 1

    def lower(fields):
        fields["home_score"]["number"]["digits"][0][1] += 1

    def crowded(fields):
        fields["game_clock"]["mm:ss"]["digits"][1][0] += 1

    def stray(fields):
        fields["game_clock"]["ss.t"] = {
            "digits": CELLS[:2] + [[79, 5, 24, 44]],
            "dots": [[103, 44, 3, 3]],
            "blank_digits": [CELLS[3]],
        }

    faulted("wider", wider, "one display has one size")
    faulted("lower", lower, "one display has one top edge")
    faulted("crowded", crowded, "one display has one pitch")
    faulted("stray", stray, "is not one of the field's digit boxes")
    text = run("check_layout.py", scratch / "missing.json", status=1)
    check("not a layout the readers take" in text, f"check_layout took a file that is not there:\n{text}")


def readings(scratch):
    """Readings with a clock that rises and falls, a score that falls and jumps, a period shown for
    one reading, time that goes back, and a field that never reads."""

    def record(second, clock, home, period):
        minutes, seconds = clock.split(":")
        fields = {"game_clock": {"display": clock, "milliseconds": (int(minutes) * 60 + int(seconds)) * 1000}}
        fields.update(home_score=home, period=period, away_score=None)
        return json.dumps(
            {
                "schema": "hstream-scoreboard-reading-v1",
                "layout": "selftest",
                "time_ns": second * 10**9,
                "fields": fields,
            }
        )

    clean = [record(s, f"{(755 - s) // 60}:{(755 - s) % 60:02d}", 1 if s < 8 else 2, 2) for s in range(20)]
    (scratch / "clean.jsonl").write_text("\n".join(clean) + "\n")
    text = run("check_readings.py", scratch / "clean.jsonl")
    check("\n0 findings" in text and "20 readings" in text, f"check_readings faults clean readings:\n{text}")
    check(
        re.search(r"away_score +0 +20 +20 from 0\.0 s", text) and re.search(r"home_score +20 +0 +none; 1 2", text),
        f"check_readings does not count the readings without a value, or their longest run:\n{text}",
    )
    faulty = list(clean)
    faulty[5] = record(5, "12:38", 1, 2)
    faulty[10] = record(10, "12:18", 1, 2)
    faulty[14] = "noise " + "HSTREAM_SCOREBOARD_READING " + record(14, "12:21", 2, 7)
    faulty[16] = record(16, "12:17", 2, 2)
    faulty[18] = record(18, "12:17", 5, 2)
    faulty.append(record(3, "12:32", 5, 2))
    (scratch / "faulty.log").write_text("\n".join(faulty) + "\n")
    text = run("check_readings.py", scratch / "faulty.log")
    for phrase in (
        "game_clock rose 12:31 -> 12:38",
        "game_clock fell 8 s in 1 s",
        "game_clock fell 3 s in 1 s",
        "home_score fell 2 -> 1",
        "home_score jumped 2 -> 5",
        "period showed 7 for one reading",
        "time went back from 19.0 s",
    ):
        check(phrase in text, f"check_readings did not report '{phrase}':\n{text}")
    tenths = [
        json.dumps({"time_ns": index * 10**8, "fields": {"game_clock": {"display": shown, "milliseconds": ms}}})
        for index, (shown, ms) in enumerate((("54.3", 54300), ("54.2", 54200), ("54.1", 54100), ("54.2", 54200)))
    ]
    (scratch / "tenths.jsonl").write_text("\n".join(tenths) + "\n")
    check(
        "rose 1 tenths 54.1 -> 54.2 (a clock in tenths that stopped)"
        in run("check_readings.py", scratch / "tenths.jsonl"),
        "check_readings did not name a tenth published past a stop",
    )


def main():
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    for path in sorted((REPOSITORY / "configs/scoreboard-layouts").glob("*.json")):
        Layout.parse(load_json(path))
    layout = Layout.parse(LAYOUT)
    sys.path.insert(0, str(HERE))
    with tempfile.TemporaryDirectory(prefix="scoreboard-layout-selftest-") as scratch:
        scratch = Path(scratch)
        (scratch / "layout.json").write_text(json.dumps(LAYOUT))
        (scratch / "board.json").write_text(json.dumps({"size": list(FRAME), "corners": CORNERS}))
        recording(scratch)
        boards = sampling(scratch, layout)
        measuring(scratch)
        census(scratch, boards)
        explaining(scratch, boards)
        comparing(scratch, boards)
        program_runs(scratch, private_copy(scratch))
        game_survey(scratch)
        pasting(scratch)
        lattice(scratch)
        readings(scratch)
    print(
        "selftest passed: sample_boards, lit_runs, box_census, explain_board, compare_boards, program_window and "
        "game_boards (against stand-ins), paste_test, check_layout and check_readings"
    )


if __name__ == "__main__":
    main()
