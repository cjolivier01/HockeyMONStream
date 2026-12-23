#!/usr/bin/env python3
"""Exercise the file reader with independently drawn digits and lossless video."""

import base64
from copy import deepcopy
import json
import os
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path
from types import SimpleNamespace

import av
import cv2
import numpy as np
from read_scoreboard import Board, due_frames, geometry_points
from scoreboard_digits import Layout, read_fields
from scoreboard_layout_catalog import catalog_revision, empty_catalog, save_layout, validate_profile

ROOT = (
    Path(os.environ["TEST_SRCDIR"]) / os.environ["TEST_WORKSPACE"] / "scripts"
    if "TEST_SRCDIR" in os.environ
    else Path(__file__).resolve().parent
)
SIZE = [300, 120]
CELLS = [[x, 5, 24, 44] for x in (8, 38, 78, 108)]
DOTS = [[65, 16, 4, 4], [65, 36, 4, 4]]
SPEC = {
    "schema": "hstream-scoreboard-layout-v1",
    "name": "test",
    "size": SIZE,
    "fields": {
        "game_clock": {
            "mm:ss": {"digits": CELLS, "dots": DOTS},
            "ss.t": {"digits": CELLS[:3], "dots": DOTS[1:], "dark_dots": DOTS[:1], "blank_digits": CELLS[3:]},
        },
        "home_score": {"number": {"digits": [[155, 5, 24, 44], [185, 5, 24, 44]]}},
        "away_score": {"number": {"digits": [[225, 5, 24, 44]]}},
        "period": {"number": {"digits": [[260, 6, 24, 44]]}},
        "away_penalty_2_player": {"number": {"digits": [[8, 68, 24, 44], [38, 68, 24, 44]]}},
        "home_penalty_1_clock": {
            "m:ss": {
                "digits": [[140, 68, 24, 44], [180, 68, 24, 44], [210, 68, 24, 44]],
                "dots": [[168, 80, 4, 4], [168, 100, 4, 4]],
            }
        },
    },
}
# Physical strokes from top to bottom, independent of the recognition windows.
STROKES = {
    "a": ((4, 3), (19, 3)),
    "b": ((20, 6), (20, 18)),
    "c": ((20, 25), (20, 38)),
    "d": ((4, 40), (19, 40)),
    "e": ((3, 25), (3, 38)),
    "f": ((3, 6), (3, 18)),
    "g": ((4, 22), (19, 22)),
}
SYMBOLS = ("abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg")


def draw(board, cell, strokes, color=(20, 160, 245)):
    x, y, _, _ = cell
    for bar in strokes:
        (x1, y1), (x2, y2) = STROKES[bar]
        cv2.line(board, (x + x1, y + y1), (x + x2, y + y2), color, 3)


def board_image(clock=" 943", dots=DOTS):
    board = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
    for box, char in zip(CELLS, clock):
        if char != " ":
            draw(board, box, SYMBOLS[int(char)])
    for x, y, w, h in dots:
        board[y : y + h, x : x + w] = 235
    for name, value in (("home_score", "12"), ("away_score", "0"), ("period", "3"), ("away_penalty_2_player", "27")):
        for box, char in zip(SPEC["fields"][name]["number"]["digits"], value):
            draw(board, box, SYMBOLS[int(char)], (240, 40, 70))
    return board


class ScoreboardTest(unittest.TestCase):
    def setUp(self):
        self.layout = Layout.parse(SPEC)

    def test_all_digits_unknown_and_holes(self):
        for value in range(10):
            board = board_image()
            board[:55, 150:220] = 10
            second = SPEC["fields"]["home_score"]["number"]["digits"][1]
            draw(board, second, SYMBOLS[value])
            self.assertEqual(read_fields(board, self.layout)["home_score"], value)
        board[:55, 150:220] = 10
        draw(board, second, "af")  # incomplete glyph
        self.assertIsNone(read_fields(board, self.layout)["home_score"])
        board[:55, 150:220] = 10
        draw(board, SPEC["fields"]["home_score"]["number"]["digits"][0], SYMBOLS[2])
        self.assertIsNone(read_fields(board, self.layout)["home_score"])

    def test_clock_mapping_diagnostics(self):
        numeral = "Use Digit for each numeral, left to right. "
        colon = "Use Lit separator for the upper and lower colon dots."
        decimal = "Use Lit separator for the decimal point."
        implicit = "Leave Lit separator empty for an implicit decimal."
        field = "away_penalty_1_clock"
        for pattern, spec, expected in (
            ("m:ss", {"digits": CELLS[:1]}, "has 1 of 3 Digit boxes and 0 of 2 Lit separator boxes. " + numeral + colon),
            ("mm:ss", {}, "has 0 of 4 Digit boxes and 0 of 2 Lit separator boxes. " + numeral + colon),
            ("s.t", {"digits": [], "dots": DOTS}, "has 0 of 2 Digit boxes and 2 of 1 Lit separator boxes. " + numeral + decimal + " Remove the extra boxes."),
            ("ss.t", {"digits": CELLS + CELLS[:1]}, "has 5 of 3 Digit boxes and 0 of 1 Lit separator boxes. " + numeral + decimal + " Remove the extra boxes."),
            ("ss.t", {"implicit_decimal": True, "digits": CELLS[:3], "dots": DOTS[:1]},
             "has 3 of 3 Digit boxes and 1 of 0 Lit separator boxes. " + numeral + implicit + " Remove the extra boxes."),
            ("ss.t", {"implicit_decimal": True, "digits": CELLS[:3], "dark_dots": DOTS[:1]},
             "has 1 of 2 Dark separator boxes and 0 Blank digit boxes. Map both unlit colon dots as Dark separator and at least one unused digit as Blank digit."),
        ):
            with self.subTest(pattern=pattern, spec=spec), self.assertRaises(ValueError) as error:
                validate_profile({**SPEC, "fields": {field: {pattern: spec}}})
            self.assertEqual(str(error.exception), f"Away penalty 1 clock ({pattern}) {expected}")

        for spec, message in (
            ({"digits": list(reversed(CELLS[:3])), "dots": DOTS}, "Digits must be ordered left to right"),
            ({"digits": CELLS[:3], "dots": [DOTS[0], DOTS[0]]}, "Duplicate clock separator cell"),
            ({"digits": CELLS[:3], "dots": None}, "Expected a list of boxes for each box type"),
            ({"digits": [CELLS[0][:3], *CELLS[1:3]], "dots": DOTS}, "Cell must be [x, y, width, height] in layout pixels"),
        ):
            with self.subTest(spec=spec), self.assertRaises(ValueError) as error:
                validate_profile({**SPEC, "fields": {field: {"m:ss": spec}}})
            self.assertEqual(str(error.exception), "Away penalty 1 clock (m:ss): " + message)

    def test_red_clock_with_implicit_decimal(self):
        profile = deepcopy(SPEC)
        profile["illumination"] = "red"
        fmt = profile["fields"]["game_clock"]["ss.t"]
        fmt.update(implicit_decimal=True, dots=[], dark_dots=DOTS)
        layout = validate_profile(profile)
        board = board_image("136 ", [])
        # A white reflection over an otherwise dark part of the board.
        draw(board, CELLS[3], SYMBOLS[1], color=(215, 215, 215))
        self.assertEqual(read_fields(board, layout)["game_clock"]["display"], "13.6")
        x, y, w, h = DOTS[0]
        board[y : y + h, x : x + w] = (5, 15, 230)
        self.assertIsNone(read_fields(board, layout)["game_clock"])
        fmt["dark_dots"] = DOTS[:1]
        with self.assertRaises(ValueError):
            validate_profile(profile)
        fmt.update(dark_dots=DOTS, blank_digits=[CELLS[0]])
        with self.assertRaises(ValueError):
            validate_profile(profile)

    def test_private_catalog_save_conflict_and_preview(self):
        initial = empty_catalog()
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, HOME=directory)
            tool = str(ROOT / "scoreboard_layout_tool.py")

            def run(command, request):
                return subprocess.run(
                    [sys.executable, tool, command], env=env, input=json.dumps(request), text=True, capture_output=True
                )

            revision = catalog_revision(initial)
            request = dict(revision=revision, id="north-board", profile=SPEC, rink="rink-a")
            first = run("save", request)
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertNotEqual(run("save", request).returncode, 0)
            saved = json.loads(run("catalog", {}).stdout)
            self.assertEqual(saved["catalog"]["rinks"]["rink-a"], "managed:north-board")
            second = save_layout(saved["catalog"], revision=saved["revision"], id="north-board", rink="rink-b")
            self.assertEqual(second["rinks"]["rink-a"], second["rinks"]["rink-b"])
            for invalid in ("@rink", "../../unsafe", "managed:absent"):
                with self.assertRaises(ValueError):
                    save_layout(
                        second, revision=catalog_revision(second), id="north-board", rink="rink-c", rink_layout=invalid
                    )
            with self.assertRaises(ValueError):
                save_layout(second, revision=catalog_revision(second), id="", rink="../invalid", rink_layout="")
            removed = save_layout(second, revision=catalog_revision(second), id="", rink="rink-a", rink_layout="")
            self.assertEqual(removed["rinks"], {"rink-b": "managed:north-board"})
            self.assertEqual(removed["layouts"], second["layouts"])
            with self.assertRaisesRegex(ValueError, "changed"):
                save_layout(removed, revision=catalog_revision(second), id="", rink="rink-b", rink_layout="")
            other = save_layout(removed, revision=catalog_revision(removed), id="south", profile=dict(SPEC, name="South"))
            with self.assertRaisesRegex(ValueError, "in use"):
                save_layout(
                    other, revision=catalog_revision(other), id="south", profile=dict(SPEC, name=SPEC["name"].upper())
                )
            self.assertEqual(save_layout(other, revision=catalog_revision(other), id="north-board", profile=SPEC), other)
            image = cv2.imencode(".png", board_image())[1].tobytes()
            preview = run("preview", dict(profile=SPEC, image=base64.b64encode(image).decode()))
            self.assertEqual(preview.returncode, 0, preview.stderr)
            self.assertEqual(json.loads(preview.stdout)["fields"]["home_score"], 12)

    def test_clocks_and_independent_penalties(self):
        fields = read_fields(board_image(), self.layout)
        self.assertEqual(
            fields,
            {
                "home_score": 12,
                "away_score": 0,
                "period": 3,
                "game_clock": {"display": "9:43", "milliseconds": 583000},
                "away_penalty_2_player": 27,
                "home_penalty_1_clock": None,
            },
        )
        for clock, dots, expected in (
            (" 005", DOTS, "0:05"),
            (" 069", DOTS, None),
            (" 000", DOTS[:1], None),
            (" 943", DOTS[1:], None),
            (" 00 ", DOTS[1:], "0.0"),
            ("591 ", DOTS[1:], "59.1"),
            ("608 ", DOTS[1:], None),
        ):
            reading = read_fields(board_image(clock, dots), self.layout)["game_clock"]
            self.assertEqual(reading and reading["display"], expected, clock)
        board = board_image()
        fmt = SPEC["fields"]["home_penalty_1_clock"]["m:ss"]
        for x, y, w, h in fmt["dots"]:
            board[y : y + h, x : x + w] = 230
        self.assertIsNone(read_fields(board, self.layout)["home_penalty_1_clock"])
        for box, char in zip(fmt["digits"], "000"):
            draw(board, box, SYMBOLS[int(char)])
        self.assertEqual(read_fields(board, self.layout)["home_penalty_1_clock"]["milliseconds"], 0)

    def test_validation_and_shipped_layouts(self):
        for name in ("eagles", "city-national", "dublin-iceland", "vallco", "blaine-super-rink-1"):
            path = ROOT.parent / "configs" / "scoreboard-layouts" / (name + ".json")
            layout = Layout.parse(json.loads(path.read_text()))
            self.assertTrue({"home_score", "away_score", "game_clock", "period"} <= layout.fields.keys(), name)
        for box in ([-1, 0, 10, 20], [1, 1, 900, 1], [0, True, 10, 20]):
            spec = {**SPEC, "fields": {"period": {"number": {"digits": [box]}}}}
            with self.assertRaises(ValueError):
                Layout.parse(spec)
        for points in ([[0, 0]] * 4, [[1, 1], [99, 40], [99, 1], [1, 40]]):
            with self.assertRaises(ValueError):
                geometry_points({"size": SIZE, "corners": points}, tuple(SIZE))
        with self.assertRaises(ValueError):
            Board((640, 480), {"size": SIZE, "corners": []}, self.layout)

    def test_eagles_shifted_shots_and_final_minute(self):
        layout = Layout.parse(json.loads((ROOT.parent / "configs/scoreboard-layouts/eagles.json").read_text()))

        def paint(board, x, y, width, height, number):
            tile = np.zeros((44, 24, 3), np.uint8)
            draw(tile, (0, 0, 24, 44), SYMBOLS[number])
            board[y : y + height, x : x + width] = cv2.resize(tile, (width, height))

        for digits, expected in (((4, 3, 9), "43.9"), ((2, 2, 6), "22.6")):
            board = np.zeros((271, 729, 3), np.uint8)
            for x, number in zip((300, 335, 376), digits, strict=True):
                paint(board, x, 22, 32, 60, number)
            board[68:74, 370:375] = 230
            # One zero shifted left as in the first twenty seconds of the export.
            paint(board, 435, 166, 17, 34, 0)
            fields = read_fields(cv2.GaussianBlur(board, (5, 5), 1.2), layout)
            self.assertEqual(fields["away_shots"], 0)
            self.assertEqual(fields["game_clock"]["display"], expected)
            # A genuine tens digit still counts at this position.
            paint(board, 417, 166, 17, 34, 1)
            self.assertEqual(read_fields(board, layout)["away_shots"], 10)

    def test_large_selector_canvas_and_full_width_board(self):
        picture = board_image()
        canvas = np.zeros((120, 40000, 3), np.uint8)
        canvas[:, -300:] = picture
        geometry = {"size": [40000, 120], "corners": [[39700, 0], [39999, 0], [39999, 119], [39700, 119]]}
        region = Board((40000, 120), geometry, self.layout)
        np.testing.assert_array_equal(region.rectify(canvas), picture)
        full_board = cv2.resize(picture, (40000, 120))
        fields = read_fields(Board((40000, 120), None, self.layout).rectify(full_board), self.layout)
        self.assertEqual(fields["home_score"], 12)
        self.assertEqual(fields["game_clock"]["display"], "9:43")
        with self.assertRaises(ValueError):
            Board((1, 120), None, self.layout)

    def test_fractional_pts_gaps_and_bad_frames(self):
        def frame(pts):
            return SimpleNamespace(pts=pts, time_base=Fraction(1001, 30000), width=300, height=120, is_corrupt=False)

        frames = [frame(pts) for pts in (12, 13, 13, 14, 43, 44)]
        self.assertEqual([t for t, _ in due_frames(frames, 50, tuple(SIZE))], [0, 66733333, 1034366666, 1067733333])
        for change in ({"pts": 0}, {"pts": None}, {"is_corrupt": True}, {"height": 121}):
            invalid = frame(14)
            invalid.__dict__.update(change)
            with self.assertRaises(ValueError):
                list(due_frames([*frames[:2], invalid], 1000, tuple(SIZE)))

    def test_cli_perspective_video_and_inspection(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            corners = [[31, 20], [358, 8], [370, 150], [18, 164]]
            original = np.float32([[0, 0], [299, 0], [299, 119], [0, 119]])
            transform = cv2.getPerspectiveTransform(original, np.float32(corners))
            layout = root / "layout.json"
            layout.write_text(json.dumps(SPEC))
            geometry = root / "geometry.json"
            geometry.write_text(json.dumps({"size": [400, 180], "corners": corners}))
            args = [str(ROOT / "read_scoreboard.py"), "--layout", str(layout), "--geometry", str(geometry)]
            path = root / "game.mkv"
            with av.open(str(path), "w") as output:
                stream = output.add_stream("ffv1", rate=4)
                codec = stream.codec_context
                codec.width, codec.height, codec.pix_fmt = 400, 180, "bgr0"
                for i in range(5):
                    image = cv2.warpPerspective(board_image(" 94" + str(5 - i)), transform, (400, 180))
                    frame = av.VideoFrame.from_ndarray(image, format="bgr24")
                    frame.pts = i + 8
                    for packet in stream.encode(frame):
                        output.mux(packet)
                for packet in stream.encode():
                    output.mux(packet)

            def invoke(*opts, check=True):
                return subprocess.run(
                    [sys.executable, *args, *map(str, opts)], capture_output=True, text=True, check=check
                )

            result = invoke("--sample-ms", 500, path)
            records = [json.loads(line) for line in result.stdout.splitlines()]
            self.assertEqual([r["time_ns"] for r in records], [0, 500000000, 1000000000])
            self.assertEqual([r["fields"]["game_clock"]["display"] for r in records], ["9:45", "9:43", "9:41"])
            self.assertEqual(records[0]["fields"]["home_score"], 12)
            still = root / "still.png"
            cv2.imwrite(str(still), image)
            self.assertIsNone(json.loads(invoke(still).stdout)["time_ns"])
            preview = root / "inspection.png"
            self.assertEqual(invoke(path, "--inspect", preview).stdout, "")
            self.assertGreater(cv2.imread(str(preview)).shape[0], 2 * 120)
            self.assertNotEqual(invoke(path, "--inspect", preview, check=False).returncode, 0)
            self.assertNotEqual(invoke(path, check=False).returncode, 0)


if __name__ == "__main__":
    unittest.main()
