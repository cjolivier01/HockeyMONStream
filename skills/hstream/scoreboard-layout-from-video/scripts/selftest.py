#!/usr/bin/env python3
"""Run the skill's helper scripts on a drawn scoreboard and check what they print.

Draws a board whose clock counts down inside a recording filmed at an angle, then samples it,
measures it, takes the census of its digit boxes (with a segment that never lights), pastes a digit
into a box that never lit, checks the layout's lattice, and checks a file of readings with three
faults in it. game_boards.py and a Program run need a real game and are not tried. Run it before
relying on the helpers: it fails when the repository's reader has changed under them.

    python3 skills/hstream/scoreboard-layout-from-video/scripts/selftest.py
"""

import json
import re
import subprocess
import sys
import tempfile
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
FRAME = (640, 360)
CORNERS = [[170, 60], [480, 70], [475, 195], [165, 185]]
RATE = 30


def draw(board, cell, numeral, dead=""):
    x, y, _, _ = cell
    for bar in NUMERALS[numeral]:
        if bar not in dead:
            (x1, y1), (x2, y2) = STROKES[bar]
            cv2.line(board, (x + x1, y + y1), (x + x2, y + y2), (20, 160, 245), 3)


def board_image(clock, home, away, period, dead_last=""):
    board = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
    for index, (cell, char) in enumerate(zip(CELLS, clock)):
        if char != " ":
            draw(board, cell, int(char), dead_last if index == 3 else "")
    for x, y, w, h in DOTS:
        board[y : y + h, x : x + w] = 235
    for name, text in (("home_score", home), ("away_score", away), ("period", period)):
        for cell, char in zip(LAYOUT["fields"][name]["number"]["digits"], text):
            if char != " ":
                draw(board, cell, int(char))
    return board


def clock_text(seconds_left):
    return f"{seconds_left // 60:2d}{seconds_left % 60:02d}"


def run(script, *arguments):
    done = subprocess.run(
        [sys.executable, "-B", str(HERE / script), *map(str, arguments)], capture_output=True, text=True
    )
    if done.returncode:
        raise AssertionError(f"{script} failed:\n{done.stdout}\n{done.stderr}")
    return done.stdout


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def main():
    for path in sorted((REPOSITORY / "configs/scoreboard-layouts").glob("*.json")):
        Layout.parse(load_json(path))
    layout = Layout.parse(LAYOUT)

    with tempfile.TemporaryDirectory(prefix="scoreboard-layout-selftest-") as scratch:
        scratch = Path(scratch)
        (scratch / "layout.json").write_text(json.dumps(LAYOUT))
        (scratch / "board.json").write_text(json.dumps({"size": list(FRAME), "corners": CORNERS}))

        # Twelve seconds of a clock that starts at 12:35, filmed at an angle. The away score goes
        # from 3 to 4 after six seconds.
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
                frame.pts = index
                for packet in stream.encode(frame):
                    output.mux(packet)
            for packet in stream.encode():
                output.mux(packet)

        # 1. Sampling: one board a second, each reading the clock of its second.
        text = run(
            "sample_boards.py",
            scratch / "game.mkv",
            "--geometry",
            scratch / "board.json",
            "--out",
            scratch / "s",
            "--every",
            1,
            "--layout",
            scratch / "layout.json",
        )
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
        again = subprocess.run(
            [
                sys.executable,
                "-B",
                str(HERE / "sample_boards.py"),
                str(scratch / "game.mkv"),
                "--geometry",
                str(scratch / "board.json"),
                "--out",
                str(scratch / "s"),
            ],
            capture_output=True,
            text=True,
        )
        check(
            again.returncode == 1 and "not empty" in again.stderr,
            "sample_boards wrote into a directory that held boards",
        )

        # 2. Measuring on the brightest-value picture. The second clock digit showed several numerals,
        # so its strokes span its cell, 38 to 61. The first one only ever showed a 1: its right strokes
        # alone are lit, and its cell has to come from the pitch of the others.
        text = run("lit_runs.py", scratch / "s/max.png", "--rect", "0,0,140,56")
        columns = [
            tuple(map(int, pair))
            for pair in re.findall(r"(\d+)-(\d+) \(\d+\)", text.split("lit columns")[1].split("\n")[0])
        ]
        check(len(columns) == 5, f"lit_runs found {len(columns)} runs of lit columns in the clock, not 5:\n{text}")
        check(
            abs(columns[1][0] - 39) <= 2 and abs(columns[1][1] - 60) <= 2,
            f"lit_runs puts the second digit at {columns[1]}, not near 39-60:\n{text}",
        )
        check(
            26 <= columns[0][0] and columns[0][1] <= 32, f"lit_runs puts the strokes of the 1 at {columns[0]}:\n{text}"
        )
        check(
            abs(columns[2][0] - 65) <= 2 and columns[2][1] - columns[2][0] <= 6,
            f"lit_runs found no colon lamp near x 65: {columns}",
        )
        check("@" in text or "#" in text, "lit_runs drew no lit pixel")

        # 3. The census of the sampled boards, also moved by one pixel, with each board's readings.
        text = run(
            "box_census.py",
            scratch / "s/boards",
            "--layout",
            scratch / "layout.json",
            "--shift",
            1,
            "--list",
            "--json",
            scratch / "census.json",
        )
        census = json.loads((scratch / "census.json").read_text())
        check(
            census["fields"]["game_clock"]
            == {"read": 13, "between": 0, "unread": 0, "values": census["fields"]["game_clock"]["values"]},
            f"the census did not read every clock:\n{text}",
        )
        check(
            census["fields"]["away_score"]["values"] == {"3": 6, "4": 7},
            f"the census counts away scores {census['fields']['away_score']['values']}",
        )
        check(
            all(not counts.get("changed") for counts in census["shift"]["fields"].values()),
            f"a board moved one pixel read another value:\n{text}",
        )
        check("which never lit" not in text, f"the census reports a dead segment on a whole board:\n{text}")
        first = next(line for line in text.splitlines() if line.lstrip().startswith(boards[0].name))
        check(
            "game_clock 12:35" in first and "home_score 2" in first and "away_score 3" in first,
            f"the census lists the first board as: {first}",
        )
        # Boards of another size are read as --whole-board reads them: resampled to the layout's size.
        (scratch / "half").mkdir()
        for path in boards[:3]:
            board = cv2.imread(str(path))
            cv2.imwrite(
                str(scratch / "half" / path.name), cv2.resize(board, None, fx=2, fy=2, interpolation=cv2.INTER_LINEAR)
            )
        text = run("box_census.py", scratch / "half", "--layout", scratch / "layout.json", "--list")
        check(
            "the boards are 600 x 240" in text and "game_clock 12:35" in text,
            f"the census did not resample boards of another size:\n{text}",
        )

        # 4. A last clock digit whose upper left segment never lights, on every numeral.
        (scratch / "dead").mkdir()
        for second in range(40):
            cv2.imwrite(
                str(scratch / f"dead/b{second:02d}.png"),
                board_image(clock_text(755 - second), "12", "0", "3", dead_last="f"),
            )
        text = run("box_census.py", scratch / "dead", "--layout", scratch / "layout.json")
        check(
            "20 boards did not read and show a numeral without f, which never lit" in text,
            f"the census did not name the dead segment:\n{text}",
        )
        check(text.count("which never lit") == 1, f"the census suspects a segment of a whole digit:\n{text}")
        check(
            "8 without f" in text and "0 without f" in text,
            f"the census did not name the patterns of the dead segment:\n{text}",
        )
        mended = json.loads(json.dumps(LAYOUT))
        mended["fields"]["game_clock"]["mm:ss"]["dead_segments"] = ["", "", "", "f"]
        (scratch / "mended.json").write_text(json.dumps(mended))
        run(
            "box_census.py",
            scratch / "dead",
            "--layout",
            scratch / "mended.json",
            "--json",
            scratch / "mended-census.json",
        )
        last = next(
            cell
            for cell in json.loads((scratch / "mended-census.json").read_text())["cells"]
            if cell["dead_segments"] == "f"
        )
        check(
            not last["glyphs"].get("unread"),
            f"with its dead segment named the digit still fails to read: {last['glyphs']}",
        )

        # Two directories in one census, each board named by its directory's number.
        text = run(
            "box_census.py", scratch / "s/boards", scratch / "half", "--layout", scratch / "layout.json", "--list"
        )
        check(
            "16 boards" in text and f"  2:{boards[0].name}: " in text and "1: " in text,
            f"the census did not take two directories:\n{text}",
        )

        # Boards of another source that stand 3 pixels right and 2 down are found to.
        (scratch / "moved").mkdir()
        (scratch / "timed").mkdir()
        for index, path in enumerate(boards[:4]):
            board = cv2.imread(str(path))
            cv2.imwrite(str(scratch / f"timed/t{index:09.2f}.png"), board)
            away = cv2.warpAffine(board, np.float32([[1, 0, 3], [0, 1, 2]]), (board.shape[1], board.shape[0]))
            cv2.imwrite(str(scratch / f"moved/t{index:09.2f}.png"), away)
        done = subprocess.run(
            [sys.executable, "-B", str(HERE / "compare_boards.py"), str(scratch / "timed"), str(scratch / "moved")],
            capture_output=True,
            text=True,
        )
        found = re.search(r"whole board +([+-][0-9.]+) +([+-][0-9.]+)", done.stdout)
        check(
            done.returncode == 2
            and found
            and abs(float(found.group(1)) - 3) < 0.3
            and abs(float(found.group(2)) - 2) < 0.3,
            f"compare_boards did not find boards moved by 3 and 2 pixels:\n{done.stdout}{done.stderr}",
        )
        text = run("compare_boards.py", scratch / "timed", scratch / "timed")
        check("within a pixel everywhere" in text, f"compare_boards parts a directory from itself:\n{text}")

        # The private copy of a game: recordings linked, in camera directories too, the game's outputs
        # and its owner's claim left out, its saved state copied.
        import program_window

        game = scratch / "games/g1"
        for name in (
            "cam1/GX010001.MP4",
            "cam2/GX010002.MP4",
            "top.mp4",
            "g1-program_output-with-audio-1.mp4",
            "_hockeymon/config.yaml",
            "_hockeymon/game-operation.yaml",
            "_hockeymon/hstream-runtime/state",
        ):
            (game / name).parent.mkdir(parents=True, exist_ok=True)
            (game / name).write_text("x")
        copy = program_window.private_copy(game, scratch / "work")
        made = sorted(
            str(path.relative_to(copy)) + ("@" if path.is_symlink() else "")
            for path in copy.rglob("*")
            if path.is_symlink() or path.is_file()
        )
        check(
            made == ["_hockeymon/config.yaml", "cam1/GX010001.MP4@", "cam2/GX010002.MP4@", "top.mp4@"],
            f"the private copy of a game holds {made}",
        )
        check((game / "top.mp4").read_text() == "x" and not (game / "top.mp4").is_symlink(), "the game was changed")

        # 5. The home score's tens box never lit: its own ones digit pasted there reads 22, and
        # eight pixels off the box it does not.
        text = run(
            "paste_test.py",
            scratch / "s/boards",
            "--layout",
            scratch / "layout.json",
            "--field",
            "home_score",
            "--span",
            8,
        )
        rows = {
            int(row.split()[0]): [int(n) for n in row.split()[1:5]]
            for row in text.splitlines()
            if re.match(r" *[+-]\d+ ", row)
        }
        check(rows[0] == [13, 0, 0, 0], f"paste_test did not read the pasted tens digit on every board:\n{text}")
        check(rows[8][0] < 13 and rows[-8][0] < 13, f"paste_test read a digit eight pixels off its box:\n{text}")

        # 6. The layout check: one lattice passes, a box one pixel wider than its neighbours does not.
        text = run("check_layout.py", scratch / "layout.json")
        check(text.rstrip().endswith("0 faults"), f"check_layout faults a regular layout:\n{text}")
        uneven = json.loads(json.dumps(LAYOUT))
        uneven["fields"]["home_score"]["number"]["digits"][0][2] += 1
        (scratch / "uneven.json").write_text(json.dumps(uneven))
        done = subprocess.run(
            [sys.executable, "-B", str(HERE / "check_layout.py"), str(scratch / "uneven.json")],
            capture_output=True,
            text=True,
        )
        check(
            done.returncode == 1 and "one display has one size" in done.stdout,
            f"check_layout passed a display of two box sizes:\n{done.stdout}",
        )

        # 7. Readings with a clock that rises, a score that falls and a period shown for one reading.
        def record(second, clock, home, period):
            fields = {
                "game_clock": {
                    "display": clock,
                    "milliseconds": (int(clock.split(":")[0]) * 60 + int(clock.split(":")[1])) * 1000,
                }
            }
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
        faulty = list(clean)
        faulty[5] = record(5, "12:38", 1, 2)
        faulty[10] = record(10, "12:18", 1, 2)
        faulty[14] = "noise " + "HSTREAM_SCOREBOARD_READING " + record(14, "12:21", 2, 7)
        (scratch / "faulty.log").write_text("\n".join(faulty) + "\n")
        text = run("check_readings.py", scratch / "faulty.log")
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
        for phrase in (
            "game_clock rose 12:31 -> 12:38",
            "game_clock fell 8 s in 1 s",
            "home_score fell 2 -> 1",
            "period showed 7 for one reading",
        ):
            check(phrase in text, f"check_readings did not report '{phrase}':\n{text}")
    print(
        "selftest passed: sample_boards, lit_runs, box_census, compare_boards, paste_test, check_layout "
        "and check_readings"
    )


if __name__ == "__main__":
    main()
