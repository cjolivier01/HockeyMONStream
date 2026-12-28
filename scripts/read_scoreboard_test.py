#!/usr/bin/env python3
"""Exercise the file reader with independently drawn digits and lossless video."""

import base64
import contextlib
from copy import deepcopy
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import av
import cv2
import numpy as np
import read_scoreboard
import scoreboard_digits
from read_scoreboard import Board, frames_to_read, geometry_points, inspect_image
from scoreboard_digits import Layout, read_candidates, read_fields, shifted_display
from scoreboard_registration import clock_offset, clock_registration, field_offsets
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


# The game clock, two scores, a penalty row that is drawn off its boxes, and
# one near the bottom edge. Two tenths formats end in a lamp of one pixel:
# they read only at the exact offset, the game clock's and the lower row's.
ROWS = {
    "schema": "hstream-scoreboard-layout-v1",
    "name": "rows",
    "size": [240, 176],
    "clock_registration_radius": 12,
    "fields": {
        "game_clock": {
            "mm:ss": {"digits": [[x, 5, 24, 44] for x in (8, 38, 78, 108)], "dots": [[68, 16, 4, 4], [68, 36, 4, 4]]}
        },
        "home_score": {"number": {"digits": [[150, 5, 24, 44], [180, 5, 24, 44]]}},
        "away_score": {"number": {"digits": [[140, 62, 32, 48], [176, 62, 32, 48]]}},
        "away_penalty_2_clock": {"s.t": {"digits": [[78, 5, 24, 44], [108, 5, 24, 44]], "dots": [[104, 52, 1, 1]]}},
        "home_penalty_1_clock": {
            "m:ss": {"digits": [[x, 66, 24, 44] for x in (8, 48, 78)], "dots": [[36, 78, 4, 4], [36, 98, 4, 4]]}
        },
        "away_penalty_1_clock": {
            "m:ss": {
                "digits": [[x, 128, 24, 44] for x in (130, 170, 200)],
                "dots": [[158, 140, 4, 4], [158, 166, 4, 4]],
            },
            "s.t": {"digits": [[170, 128, 24, 44], [200, 128, 24, 44]], "dots": [[196, 174, 1, 1]]},
        },
    },
}


def rows_image():
    board = np.full((176, 240, 3), 10, np.uint8)

    def numeral(x, y, value):
        draw(board, (x, y, 24, 44), SYMBOLS[value])

    def fill(x, y, w, h, level):
        board[y : y + h, x : x + w] = level

    for x, value in zip((8, 38, 78, 108), (1, 2, 3, 4)):
        numeral(x, 5, value)
    fill(68, 16, 4, 4, 230)
    fill(68, 36, 4, 4, 230)
    fill(104, 52, 1, 1, 235)
    # The score is 7. A post stands in front of its unlit tens digit, and the 7
    # glows into it. The light under the cell is no part of its brightness: only
    # the samples taken lower than the cell's centre see it.
    numeral(180, 5, 7)
    fill(152, 0, 4, 58, 75)
    fill(171, 9, 3, 37, 60)
    fill(158, 49, 13, 3, 230)
    # The upper row is 5 pixels right of its boxes and 3 below them.
    for x, value in zip((13, 53, 83), (1, 2, 3)):
        numeral(x, 69, value)
    fill(41, 81, 4, 4, 230)
    fill(41, 101, 4, 4, 230)
    # The lower row's colon is dark. What shows of its lamps, 4 pixels off, is too dim to follow.
    numeral(170, 128, 2)
    numeral(200, 128, 3)
    fill(162, 140, 4, 4, 50)
    fill(162, 166, 4, 4, 50)
    fill(196, 174, 1, 1, 235)
    return board


def displays(fields):
    return {name: value["display"] if isinstance(value, dict) else value for name, value in fields.items()}


def ticking_board(frame):
    """A frame of a recording at 60 frames a second.

    The clock counts 12:35, 12:34, 12:33, a second each, and the away score goes from 3 to 4 a
    second and a half in. For five frames from a change the digit shows both numerals: 5 with 4,
    and 4 with 3, read 9.
    """
    second = frame // 60
    last = 5 - second
    board = board_image(f"123{last}")
    if second and frame % 60 < 5:
        draw(board, CELLS[3], SYMBOLS[last + 1])
    away = SPEC["fields"]["away_score"]["number"]["digits"][0]
    board[5:49, 225:249] = 10
    draw(board, away, SYMBOLS[3 if frame < 90 else 4])
    if 90 <= frame < 95:
        draw(board, away, SYMBOLS[3])
    return board


def write_video(path, boards):
    """A lossless recording of these boards at 60 frames a second."""
    with av.open(str(path), "w") as output:
        stream = output.add_stream("ffv1", rate=60)
        codec = stream.codec_context
        codec.height, codec.width = boards[0].shape[:2]
        codec.pix_fmt = "bgr0"
        for pts, board in enumerate(boards):
            frame = av.VideoFrame.from_ndarray(board, format="bgr24")
            frame.pts = pts
            for packet in stream.encode(frame):
                output.mux(packet)
        for packet in stream.encode():
            output.mux(packet)


def read_recording(path, layout, per_second):
    """The records the reader prints for a file that holds the whole board, and how many frames it read.

    The filter is given each read of a video, and nothing at a frame that is published without one.
    A still is published as it reads, without the filter.
    """
    args = SimpleNamespace(input=path, layout=layout, geometry=None, per_second=per_second, inspect=None)
    output = io.StringIO()
    counted = mock.patch.object(read_scoreboard, "read_candidates", wraps=read_scoreboard.read_candidates)
    push = read_scoreboard.ReadingFilter.push
    given = mock.patch.object(read_scoreboard.ReadingFilter, "push", autospec=True, side_effect=push)
    with counted as read, given as pushed, contextlib.redirect_stdout(output):
        read_scoreboard.run(args)
    if pushed.call_count != (read.call_count if per_second else 0):
        raise AssertionError(f"the filter was given {pushed.call_count} reads of {read.call_count}")
    return [json.loads(line) for line in output.getvalue().splitlines()], read.call_count


class ScoreboardTest(unittest.TestCase):
    def setUp(self):
        self.layout = Layout.parse(SPEC)

    def test_dim_digit_left_of_a_lit_one_is_blank(self):
        cell = [1, 1, 7, 11]
        score = [[x, 1, 7, 11] for x in (1, 10, 19)]
        clock = [[x, 1, 7, 11] for x in (30, 40, 52, 62)]
        colon, point = [[49, 3, 1, 2], [49, 8, 1, 2]], [49, 10, 1, 2]
        fields = {
            "home_score": {"number": {"digits": score}},
            "game_clock": {
                "ss.t": {"digits": clock[:3], "dots": [point], "blank_digits": clock[3:]},
                "mm:ss": {"digits": clock, "dots": colon},
            },
        }
        layout = Layout.parse({**SPEC, "size": [100, 40], "fields": fields})
        blank, unknown = ("", 0), None

        def read(name, boxes, cells, lit=()):
            # What a field reads when its cells hold these numerals and strengths: one for both lights,
            # or one in the light the cell is read by and one in the camera's.
            cells = {tuple(box): (glyph, (given[0], given[-1])) for box, (glyph, *given) in zip(boxes, cells)}
            lamps = set(map(tuple, lit))
            with (
                mock.patch.object(scoreboard_digits, "digit", lambda image, box, original=None, dead="": cells[box]),
                mock.patch.object(scoreboard_digits, "lit_dot", lambda image, box: box in lamps),
            ):
                return displays(read_fields(np.zeros((40, 100, 3), np.uint8), layout))[name]

        def home(*cells):
            return read("home_score", score + clock, [*cells, *[blank] * 4])

        # Under half of the next numeral an unknown cell is blank. At half it is not.
        self.assertEqual(home(blank, (unknown, 49), ("7", 100)), 7)
        self.assertIsNone(home(blank, (unknown, 51), ("7", 100)))
        self.assertIsNone(home(blank, (unknown, 50), ("7", 100)))
        self.assertEqual(home(blank, (unknown, 0), ("7", 1)), 7)
        # The neighbour's glow read as a 1, and a lit 1.
        self.assertEqual(home(blank, ("1", 30), ("5", 200)), 5)
        self.assertEqual(home(blank, ("1", 180), ("5", 200)), 15)
        # Each dim cell is compared with the next numeral, also past a cell that is blank.
        self.assertEqual(home((unknown, 10), (unknown, 20), ("7", 100)), 7)
        self.assertEqual(home((unknown, 30), blank, ("7", 100)), 7)
        self.assertIsNone(home((unknown, 10), (unknown, 60), ("7", 100)))
        self.assertEqual(home(("1", 60), ("5", 100), ("5", 200)), 155)
        self.assertIsNone(home(("1", 60), (unknown, 100), ("5", 200)))
        # Only leading cells: after a lit digit nothing is changed, however dim.
        self.assertEqual(home(("5", 200), ("1", 10), ("7", 100)), 517)
        # The last digit is never changed, however dim.
        self.assertEqual(home(blank, ("5", 200), ("1", 10)), 51)
        self.assertIsNone(home(blank, ("5", 200), (unknown, 10)))
        # Nothing to compare with: no numeral to the right.
        self.assertIsNone(home((unknown, 0), (unknown, 0), (unknown, 0)))
        self.assertIsNone(home(("3", 10), blank, blank))
        # A board of red LEDs: a clear lit digit is 226 by its red light and 79 in the camera's, and
        # one under a white reflection 39 and 196. Under half in both lights a cell is blank, and in
        # neither it stays.
        self.assertEqual(home(blank, ("1", 20, 10), ("8", 226, 79)), 8)
        self.assertEqual(home(blank, ("1", 39, 196), ("8", 39, 196)), 18)
        # Under half in one light alone it is unknown, whatever it reads: the reflection is across
        # this digit, or across the next.
        self.assertIsNone(home(blank, ("1", 39, 196), ("8", 226, 79)))
        self.assertIsNone(home(blank, ("1", 226, 79), ("8", 39, 196)))
        self.assertIsNone(home(blank, (unknown, 49, 50), ("7", 100)))
        self.assertIsNone(home(blank, (unknown, 50, 49), ("7", 100)))
        self.assertEqual(home(blank, (unknown, 49, 49), ("7", 100)), 7)
        # Nothing left of such a digit is read past it.
        self.assertIsNone(home((unknown, 10), ("1", 39, 196), ("8", 226, 79)))

        def game(*cells, lit):
            return read("game_clock", clock + score, [*cells, *[blank] * 3], lit)

        # Minutes and seconds: only the colon is lit. The last digit stays, though
        # the tenths format, which is not showing, would take it for its unused one.
        self.assertEqual(game(("1", 200), ("2", 200), ("3", 200), ("4", 20), lit=colon), "12:34")
        self.assertEqual(game((unknown, 20), ("2", 200), ("3", 200), ("4", 200), lit=colon), "2:34")
        # With every lamp lit both formats read, each from its own view of the
        # cells: what the tenths format takes for its unused digit is still the
        # last digit of the minutes and seconds.
        self.assertIsNone(game(("1", 200), ("2", 200), ("3", 200), ("4", 20), lit=[*colon, point]))
        # Tenths: the unused digit is blank under half of the dimmest numeral.
        tenths = (("4", 200), ("5", 200), ("3", 100))
        self.assertEqual(game(*tenths, (unknown, 49), lit=[point]), "45.3")
        self.assertIsNone(game(*tenths, (unknown, 50), lit=[point]))
        self.assertEqual(game(*tenths, ("1", 20), lit=[point]), "45.3")
        self.assertIsNone(game(*tenths, ("8", 200), lit=[point]))
        self.assertIsNone(game(("4", 200), ("5", 200), ("3", 90), (unknown, 49), lit=[point]))
        # A leading cell that the rule made blank is no numeral to compare with.
        self.assertEqual(game(("1", 10), ("5", 200), ("3", 200), (unknown, 8), lit=[point]), "5.3")
        self.assertIsNone(game((unknown, 200), (unknown, 200), (unknown, 200), (unknown, 0), lit=[point]))
        # In both lights, each with its own dimmest numeral: the 5 at 90 by the light the cells are
        # read by, the 3 at 80 in the camera's.
        tenths = (("4", 200, 100), ("5", 90, 200), ("3", 100, 80))
        self.assertEqual(game(*tenths, (unknown, 44, 39), lit=[point]), "45.3")
        self.assertIsNone(game(*tenths, (unknown, 45, 39), lit=[point]))
        self.assertIsNone(game(*tenths, (unknown, 44, 40), lit=[point]))

        # The strength is the brightest segment of the cell as it is, in whole
        # units, before the dark of its holes is taken off. A board that is not
        # of red LEDs has one light, and both strengths are that.
        image = np.full((40, 100, 3), 40, np.uint8)
        self.assertEqual(scoreboard_digits.digit(image, cell), ("", (6, 6)))
        image[1:12, 1:8] = (41, 100, 240)
        self.assertEqual(scoreboard_digits.digit(image, cell), ("", (91, 91)))
        image[:] = 255
        self.assertEqual(scoreboard_digits.digit(image, cell), ("", (255, 255)))

    def test_field_follows_its_own_colon(self):
        layout = Layout.parse(ROWS)
        board = rows_image()
        expected = {
            "game_clock": "12:34",
            "home_score": 7,
            "away_score": None,
            "away_penalty_2_clock": "3.4",
            "home_penalty_1_clock": "1:23",
            "away_penalty_1_clock": "2.3",
        }
        self.assertEqual(clock_offset(board, layout), (0, 0))
        offsets = {"home_penalty_1_clock": (5, 3), "away_penalty_1_clock": (0, 0)}
        self.assertEqual(field_offsets(board, layout, (0, 0)), offsets)
        self.assertEqual(displays(read_fields(board, layout)), expected)
        # The whole board 6 pixels right: the upper row is then 11 from its boxes,
        # farther than a row looks for its colon, and 5 from the game clock's offset.
        right = cv2.warpAffine(board, np.float32([[1, 0, 6], [0, 1, 0]]), (240, 176))
        self.assertEqual(clock_offset(right, layout), (6, 0))
        offsets = {"home_penalty_1_clock": (11, 3), "away_penalty_1_clock": (6, 0)}
        self.assertEqual(field_offsets(right, layout, (6, 0)), offsets)
        self.assertEqual(displays(read_fields(right, layout)), expected)
        # A lit tens digit is as bright as the 7 and stays.
        seventeen = board.copy()
        draw(seventeen, (150, 5, 24, 44), SYMBOLS[1])
        self.assertEqual(displays(read_fields(seventeen, layout)), {**expected, "home_score": 17})
        # Haze over both score cells. The post is 0.65 of the 7 as the camera sees
        # them and under half of it once the haze is taken off: it is not blank.
        # A post under half of the 7 as the camera sees them is.
        for post, score in ((134, None), (113, 7)):
            hazy = board.copy()
            hazy[0:58, 146:208] = 101
            hazy[0:58, 152:156] = post
            draw(hazy, (180, 5, 24, 44), SYMBOLS[7])
            self.assertEqual(read_fields(hazy, layout)["home_score"], score, post)
        # Cells of 32 x 48 are read as they are. A 7 of brightness 77.2 beside one
        # bar of 38.7, which is 39 and not under half of 77, and beside one of 38.4.
        for bar, score in ((100, None), (99, 7)):
            exact = board.copy()
            exact[64:70, 148:164] = (99, 99, bar)
            for x, y, w, h in ((184, 64, 16, 6), (199, 71, 6, 12), (199, 89, 6, 14)):
                exact[y : y + h, x : x + w] = (140, 140, 141)
            self.assertEqual(read_fields(exact, layout)["away_score"], score, bar)

        # The lower row's colon is 8 pixels below its boxes, and its lower lamp
        # past the bottom edge: only the last row shows its light. No translation
        # that keeps the lamp's cell on the board finds it.
        clipped = board.copy()
        clipped[140:170, 162:166] = 10
        clipped[148:152, 158:162] = 230
        clipped[175:176, 158:162] = 230
        self.assertEqual(field_offsets(clipped, layout, (0, 0))["away_penalty_1_clock"], (0, 0))
        self.assertEqual(displays(read_fields(clipped, layout)), expected)
        # On a board four rows taller the lamp is whole, and the row follows it.
        taller = Layout.parse({**ROWS, "size": [240, 180]})
        below = cv2.copyMakeBorder(clipped, 0, 4, 0, 0, cv2.BORDER_CONSTANT, value=(10, 10, 10))
        below[174:178, 158:162] = 230
        self.assertEqual(field_offsets(below, taller, (0, 0))["away_penalty_1_clock"], (0, 8))

        def colons(*places):
            # The upper row's colon alone, as lamps of 5 x 5 centred this far from where its cells are sampled.
            image = np.full((176, 240, 3), 10, np.uint8)
            for dx, dy in places:
                for y in (78, 98):
                    image[y - 1 + dy : y + 4 + dy, 35 + dx : 40 + dx] = 230
            return field_offsets(image, layout, (0, 0))["home_penalty_1_clock"]

        # A row looks 8 pixels around the game clock's offset for its colon and no farther. Lamps of
        # 5 x 5 that are 12 pixels away reach one pixel into their cells there, which is not a colon.
        for place, found in (
            ((8, -8), (8, -8)),
            ((-8, 8), (-8, 8)),
            ((12, 0), (0, 0)),
            ((13, 0), (0, 0)),
            ((0, -13), (0, 0)),
        ):
            self.assertEqual(colons(place), found, place)
        # Of two colons as bright, the nearer. At the same distance, the upper, then the left.
        self.assertEqual(colons((-7, 0), (6, 0)), (6, 0))
        self.assertEqual(colons((0, 4), (0, -4)), (0, -4))
        self.assertEqual(colons((4, 0), (-4, 0)), (-4, 0))
        self.assertEqual(colons((-4, 3), (4, -3)), (4, -3))
        # A colon with one lamp dark is not followed.
        one = np.full((176, 240, 3), 10, np.uint8)
        one[80:85, 37:42] = 230
        self.assertEqual(field_offsets(one, layout, (0, 0))["home_penalty_1_clock"], (0, 0))

        def lower(places, at, pin=(235, 235, 235)):
            # The lower row alone with its numerals and its lamp of one pixel drawn
            # at `at`: it reads 1.7 only where the row's offset is exactly `at`.
            image = board.copy()
            image[114:176, 122:240] = 10
            for dx, dy in places:
                for y in (141, 167):
                    image[y - 2 + dy : y + 3 + dy, 157 + dx : 162 + dx] = 230
            draw(image, (170 + at[0], 128 + at[1], 24, 44), SYMBOLS[1])
            draw(image, (200 + at[0], 128 + at[1], 24, 44), SYMBOLS[7])
            image[174 + at[1], 196 + at[0]] = pin
            return image

        for found, others in (
            ((8, -8), ()),
            ((-8, -8), ()),
            ((0, 0), ((-12, 0),)),
            ((0, 0), ((-13, 0),)),
            ((6, 0), ((-7, 0),)),
            ((4, -3), ((-4, 3),)),
            ((-4, 0), ((4, 0),)),
        ):
            image = lower((found, *others) if found != (0, 0) else others, found)
            self.assertEqual(field_offsets(image, layout, (0, 0))["away_penalty_1_clock"], found)
            self.assertEqual(displays(read_fields(image, layout))["away_penalty_1_clock"], "1.7", found)
        # A red board keeps only red light for its digits. The colon is found
        # before that, like the game clock's: white lamps move the row.
        red = Layout.parse({**ROWS, "illumination": "red"})
        white_colon = lower(((5, -3),), (5, -3), pin=(0, 0, 240))
        self.assertEqual(displays(read_fields(white_colon, red))["away_penalty_1_clock"], "1.7")
        # A game clock with no lamp to register on, only an implicit decimal: a row
        # looks for its colon 8 pixels around its saved cells, and the score stays in place.
        cells = ROWS["fields"]["game_clock"]["mm:ss"]
        implicit = {"implicit_decimal": True, "digits": cells["digits"][:3], "dark_dots": cells["dots"]}
        implicit["blank_digits"] = cells["digits"][3:]
        still = Layout.parse({**ROWS, "fields": {**ROWS["fields"], "game_clock": {"ss.t": implicit}}})
        image = lower(((-8, -8),), (-8, -8))
        self.assertEqual(clock_offset(image, still), (0, 0))
        fields = displays(read_fields(image, still))
        self.assertEqual((fields["away_penalty_1_clock"], fields["home_score"]), ("1.7", 7))

        # Without a radius or without a game clock no field re-centres.
        plain = {key: value for key, value in ROWS.items() if key != "clock_registration_radius"}
        self.assertEqual(field_offsets(board, Layout.parse(plain), (0, 0)), {})
        self.assertIsNone(read_fields(board, Layout.parse(plain))["home_penalty_1_clock"])
        rows = {name: fmt for name, fmt in ROWS["fields"].items() if name != "game_clock"}
        self.assertEqual(field_offsets(board, Layout.parse({**ROWS, "fields": rows}), (0, 0)), {})
        # Eight fields follow a colon of their own, in the order of the layout. A ninth stays with the game clock.
        nine = {f"home_penalty_{n}_clock": ROWS["fields"]["home_penalty_1_clock"] for n in (9, 1, 2, 3, 4, 5, 6, 7, 8)}
        many = Layout.parse({**ROWS, "fields": {**nine, "game_clock": ROWS["fields"]["game_clock"]}})
        self.assertEqual(list(field_offsets(board, many, (0, 0))), list(nine)[:8])
        fields = read_fields(board, many)
        self.assertEqual(fields["home_penalty_7_clock"]["display"], "1:23")
        self.assertIsNone(fields["home_penalty_8_clock"])
        # A field with two colons follows the one of its first format.
        longer = {"digits": [[x, 116, 24, 44] for x in (8, 46, 84, 122)], "dots": [[40, 120, 4, 4], [40, 140, 4, 4]]}
        row = {**ROWS["fields"]["home_penalty_1_clock"], "mm:ss": longer}
        fields = {"game_clock": ROWS["fields"]["game_clock"], "home_penalty_1_clock": row}
        two = Layout.parse({**ROWS, "fields": fields})
        image = np.full((176, 240, 3), 10, np.uint8)
        for x, y, dx, dy in ((36, 78, 3, -2), (36, 98, 3, -2), (40, 120, -6, 5), (40, 140, -6, 5)):
            image[y - 1 + dy : y + 4 + dy, x - 1 + dx : x + 4 + dx] = 230
        self.assertEqual(field_offsets(image, two, (0, 0)), {"home_penalty_1_clock": (3, -2)})

        # The first clock digit is dark. A board 9 pixels left puts its cell at
        # the left edge. One pixel more and the cell has left the board: it is
        # unknown then, not blank, and so is the clock.
        dark = board.copy()
        dark[5:49, 8:32] = 10
        for shift, clock in ((9, "2:34"), (10, None)):
            left = cv2.warpAffine(dark, np.float32([[1, 0, -shift], [0, 1, 0]]), (240, 176))
            self.assertEqual(clock_offset(left, layout), (1 - shift, 0))
            fields = displays(read_fields(left, layout))
            self.assertEqual((fields["game_clock"], fields["home_score"]), (clock, 7), shift)

    def test_game_clock_registration_preserves_other_fields(self):
        layout = Layout.parse({**SPEC, "clock_registration_radius": 12})
        for dx, dy in ((9, 5), (-6, -2)):
            board = cv2.warpAffine(board_image(), np.float32([[1, 0, dx], [0, 1, dy]]), tuple(SIZE))
            ox, oy = clock_offset(board, layout)
            self.assertLessEqual(max(abs(ox - dx), abs(oy - dy)), 1)
            fields = read_fields(board, layout)
            self.assertEqual(fields["game_clock"]["display"], "9:43")
            self.assertEqual(fields["home_score"], 12)

        nominal = board_image(dots=[])
        self.assertEqual(clock_offset(nominal, layout), (0, 0))
        self.assertEqual(read_fields(nominal, layout)["period"], 3)
        for value in (True, -1, 33, 3.5, "12"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                Layout.parse({**SPEC, "clock_registration_radius": value})

        # Out-of-frame cells affect only their own format. A dark separator
        # outside the frame is unknown, even if its lit digit cells fit.
        edited = deepcopy(SPEC)
        edited["fields"]["game_clock"]["ss.t"]["dark_dots"] = [[0, 55, 4, 4]]
        layout = Layout.parse(edited)
        moved = cv2.warpAffine(board_image("136 ", DOTS[1:]), np.float32([[1, 0, -3], [0, 1, 0]]), tuple(SIZE))
        fields = read_fields(moved, layout, offset=(-3, 0))
        self.assertIsNone(fields["game_clock"])
        self.assertEqual(fields["home_score"], 12)

    def test_registration_rejects_competing_lamps_and_partial_colon(self):
        layout = Layout.parse({**SPEC, "clock_registration_radius": 12})
        shift = np.float32([[1, 0, 9], [0, 1, 4]])
        tenths = cv2.warpAffine(board_image("136 ", DOTS[1:]), shift, tuple(SIZE))
        self.assertEqual(read_fields(tenths, layout)["game_clock"]["display"], "13.6")

        partial = cv2.warpAffine(board_image(" 943", DOTS[1:]), shift, tuple(SIZE))
        self.assertEqual(clock_offset(partial, layout), (0, 0))
        self.assertIsNone(read_fields(partial, layout)["game_clock"])

        duplicate = np.full((SIZE[1], SIZE[0], 3), 10, np.uint8)
        for dx in (-9, 9):
            for x, y, w, h in DOTS:
                duplicate[y : y + h, x + dx : x + dx + w] = 235
        self.assertEqual(clock_offset(duplicate, layout), (0, 0))

    def test_registration_says_whether_it_found_the_lamps(self):
        # An offset of none is what the registration gives when it found the game clock's lamps on
        # their cells, and also when it accepted no place for them. A flag tells the two apart.
        clock = {"digits": [[x, 5, 24, 44] for x in (8, 38, 78, 108)], "dots": [[68, 16, 4, 4], [68, 36, 4, 4]]}
        row = {"digits": [[x, 66, 24, 44] for x in (8, 48, 78)], "dots": [[36, 78, 4, 4], [36, 98, 4, 4]]}
        fields = {
            "game_clock": {"mm:ss": clock},
            "home_score": {"number": {"digits": [[150, 5, 24, 44], [180, 5, 24, 44]]}},
            "home_penalty_1_clock": {"m:ss": row},
        }
        spec = {**SPEC, "size": [240, 120], "clock_registration_radius": 12, "fields": fields}
        layout = Layout.parse(spec)

        def lamps(image, x, level=230):
            image[16:20, x : x + 4] = image[36:40, x : x + 4] = level

        # The clock shows 12:34 and the score 7. The row shows 1:23, 3 pixels right of its boxes and 2 below them.
        dark = np.full((120, 240, 3), 10, np.uint8)
        for x, value in zip((8, 38, 78, 108), (1, 2, 3, 4)):
            draw(dark, (x, 5, 24, 44), SYMBOLS[value])
        draw(dark, (180, 5, 24, 44), SYMBOLS[7])
        for x, value in zip((11, 51, 81), (1, 2, 3)):
            draw(dark, (x, 68, 24, 44), SYMBOLS[value])
        dark[80:84, 39:43] = dark[100:104, 39:43] = 230
        board = dark.copy()
        lamps(board, 68)
        # The lamps on their cells: found, at no offset.
        self.assertEqual(clock_registration(board, layout), ((0, 0), True))
        self.assertEqual(field_offsets(board, layout, (0, 0)), {"home_penalty_1_clock": (3, 2)})
        read = displays(read_fields(board, layout))
        self.assertEqual((read["game_clock"], read["home_penalty_1_clock"]), ("12:34", "1:23"))
        # The whole board 5 pixels right and 3 down: found there, and the row with it.
        moved = cv2.warpAffine(board, np.float32([[1, 0, 5], [0, 1, 3]]), (240, 120))
        self.assertEqual(clock_registration(moved, layout), ((5, 3), True))
        self.assertEqual(clock_offset(moved, layout), (5, 3))
        self.assertEqual(field_offsets(moved, layout, (5, 3)), {"home_penalty_1_clock": (8, 5)})
        read = displays(read_fields(moved, layout))
        self.assertEqual((read["game_clock"], read["home_score"]), ("12:34", 7))
        # No lamp lit: not found. The cells stay where the layout has them, and the row looks around its own.
        self.assertEqual(clock_registration(dark, layout), ((0, 0), False))
        self.assertEqual(field_offsets(dark, layout, (0, 0)), {"home_penalty_1_clock": (3, 2)})
        read = displays(read_fields(dark, layout))
        self.assertEqual((read["home_score"], read["home_penalty_1_clock"]), (7, "1:23"))
        # Two colons as bright and nothing else, 9 pixels either side of the cells: neither is the board's place.
        rivals = np.full((120, 240, 3), 10, np.uint8)
        lamps(rivals, 59)
        lamps(rivals, 77)
        self.assertEqual(clock_registration(rivals, layout), ((0, 0), False))
        # One of them dimmer by a quarter is no rival: the brighter one is found.
        lamps(rivals, 59, 199)
        self.assertEqual(clock_registration(rivals, layout), ((9, 0), True))
        # A game clock that has no lamp to register on, only an implicit decimal: not found, and the row
        # still follows its colon.
        implicit = {"implicit_decimal": True, "digits": clock["digits"][:3], "dark_dots": clock["dots"]}
        implicit["blank_digits"] = clock["digits"][3:]
        lampless = Layout.parse({**spec, "fields": {**fields, "game_clock": {"ss.t": implicit}}})
        self.assertEqual(clock_registration(board, lampless), ((0, 0), False))
        self.assertEqual(field_offsets(board, lampless, (0, 0)), {"home_penalty_1_clock": (3, 2)})
        # Without a radius, and without a game clock, nothing is looked for: not found.
        plain = Layout.parse({key: value for key, value in spec.items() if key != "clock_registration_radius"})
        self.assertEqual(clock_registration(moved, plain), ((0, 0), False))
        self.assertIsNone(read_fields(moved, plain)["game_clock"])
        rows = Layout.parse({**spec, "fields": {name: value for name, value in fields.items() if name != "game_clock"}})
        self.assertEqual(clock_registration(board, rows), ((0, 0), False))

    def test_registration_keeps_lamps_and_cells_on_the_board(self):
        size, score, lamp = [110, 58], [5, 5, 24, 44], [72, 39, 4, 4]
        clock = [[44, 5, 24, 44], [80, 5, 24, 44]]

        def layout(radius, **tenths):
            fields = {
                "home_score": {"number": {"digits": [score]}},
                "game_clock": {"s.t": {"digits": clock, "dots": [lamp], **tenths}},
            }
            return Layout.parse({**SPEC, "size": size, "clock_registration_radius": radius, "fields": fields})

        def board(lamp_x, lamp_y, digits=""):
            image = np.full((size[1], size[0], 3), 10, np.uint8)
            draw(image, score, SYMBOLS[9])
            for box, char in zip(clock, digits):
                draw(image, box, SYMBOLS[int(char)])
            image[lamp_y : lamp_y + 4, lamp_x : lamp_x + 4] = 230
            return image

        # A lamp 11 pixels from its cell moves the board. It does not when that
        # shift takes the format's spare digit past the right edge.
        displaced = board(83, 39)
        self.assertEqual(clock_offset(displaced, layout(12)), (11, 0))
        guarded = layout(12, blank_digits=[[104, 3, 6, 40]])
        self.assertEqual(clock_offset(displaced, guarded), (0, 0))
        self.assertEqual(read_fields(displaced, guarded)["home_score"], 9)
        # Of four equal positions for one lamp, the nearest to the saved cell.
        self.assertEqual(clock_offset(board(61, 34), layout(12)), (-10, -4))
        # The same at every edge: a lamp 11 pixels from its cell places the board, at the nearer of its
        # two equal centres. It does not when that translation takes a spare digit of the format over
        # the edge. Every spare digit of a format is kept on the board, not only its first.
        inside = [40, 12, 6, 30]
        for at, offset, spare in (
            ((83, 39), (11, 0), [104, 3, 6, 40]),
            ((61, 39), (-10, 0), [2, 3, 6, 40]),
            ((72, 28), (0, -10), [100, 2, 6, 40]),
            ((72, 50), (0, 11), [100, 16, 6, 40]),
        ):
            image = board(*at)
            self.assertEqual(clock_registration(image, layout(12)), (offset, True), spare)
            self.assertEqual(clock_registration(image, layout(12, blank_digits=[inside])), (offset, True), spare)
            self.assertEqual(clock_registration(image, layout(12, blank_digits=[spare])), ((0, 0), False), spare)
            both = layout(12, blank_digits=[inside, spare])
            self.assertEqual(clock_registration(image, both), ((0, 0), False), spare)

        # A colon is followed up to an edge. Four rows farther one of its lamps has left the board: only
        # its last row still shows, and no translation that keeps that lamp's cell on the board finds the
        # colon. The upper lamp is the first of the two, the lower the second.
        def colon(y):
            cells = {"digits": [[x, 10, 12, 22] for x in (4, 18, 40, 54)], "dots": [[32, y, 4, 5], [32, y + 20, 4, 5]]}
            fields = {"game_clock": {"mm:ss": cells}}
            return Layout.parse({**SPEC, "size": size, "clock_registration_radius": 12, "fields": fields})

        def pair(y):
            image = np.full((size[1], size[0], 3), 10, np.uint8)
            for top in (y, y + 20):
                image[max(0, top) : top + 5, 32:36] = 230
            return image

        for y, drawn, found in ((6, 0, (0, -6)), (6, -4, None), (27, 33, (0, 6)), (27, 37, None)):
            expected = (found, True) if found else ((0, 0), False)
            self.assertEqual(clock_registration(pair(drawn), colon(y)), expected, (y, drawn))

        # A lamp is followed to each edge of the board and not across it. One
        # pixel over the edge it is found at the last position on the board.
        # Three pixels over, a single row or column is left and it is no lamp.
        small = {"game_clock": {"s.t": {"digits": [[2, 2, 3, 5], [8, 2, 3, 5]], "dots": [[28, 23, 4, 4]]}}}
        small = Layout.parse({**SPEC, "size": [60, 50], "clock_registration_radius": 32, "fields": small})
        for dx, dy in ((-28, 0), (28, 0), (0, -23), (0, 23)):
            for over, expected in ((0, (dx, dy)), (1, (dx, dy)), (3, (0, 0))):
                image = np.full((50, 60, 3), 10, np.uint8)
                x, y = 28 + dx + over * np.sign(dx), 23 + dy + over * np.sign(dy)
                image[max(0, y) : y + 4, max(0, x) : x + 4] = 230
                self.assertEqual(clock_offset(image, small), expected, (dx, dy, over))
        # Cut off by the bottom edge, a lamp leaves an independent score in place.
        clipped = board(72, 56)
        self.assertEqual(clock_offset(clipped, layout(20)), (0, 0))
        self.assertEqual(read_fields(clipped, layout(20))["home_score"], 9)

        # A shifted cell may touch an edge of the board and not cross it.
        number = layout(12).fields["home_score"][0]
        for offset in ((-5, -5), (81, 9)):
            self.assertIsNotNone(shifted_display(number, offset, tuple(size)), offset)
        for offset in ((-6, 0), (0, -6), (82, 0), (0, 10)):
            self.assertIsNone(shifted_display(number, offset, tuple(size)), offset)
        # The last clock digit fits after a shift of 6 pixels. After 7 it has
        # left the board and only the clock is unknown.
        for shift, expected in ((6, "8.0"), (7, None)):
            moved = cv2.warpAffine(board(72, 39, "80"), np.float32([[1, 0, shift], [0, 1, 0]]), tuple(size))
            self.assertEqual(clock_offset(moved, layout(12)), (shift, 0))
            fields = read_fields(moved, layout(12))
            self.assertEqual(fields["game_clock"] and fields["game_clock"]["display"], expected)
            self.assertEqual(fields["home_score"], 9)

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

    ABSENT = object()

    def dead_profile(self, clock=ABSENT, number=ABSENT):
        """SPEC's home penalty clock and home score alone, each with these dead segments where given."""
        row = SPEC["fields"]["home_penalty_1_clock"]["m:ss"]
        score = SPEC["fields"]["home_score"]["number"]
        fields = {
            "home_penalty_1_clock": {"m:ss": row if clock is self.ABSENT else {**row, "dead_segments": clock}},
            "home_score": {"number": score if number is self.ABSENT else {**score, "dead_segments": number}},
        }
        return {**SPEC, "fields": fields}

    def test_dead_segments_of_a_layout(self):
        """A layout names the segments of a digit that never light: one string of the letters a to g for
        each digit box."""
        absent, profile = self.ABSENT, self.dead_profile

        def parse(clock=absent, number=absent):
            return Layout.parse(profile(clock, number)).fields

        # The minutes' upper left, the middle of the seconds' tens and the top of the seconds' ones.
        fields = parse(["f", "g", "a"], ["", "bdg"])
        self.assertEqual(fields["home_penalty_1_clock"][0].dead_segments, ("f", "g", "a"))
        self.assertEqual(fields["home_score"][0].dead_segments, ("", "bdg"))
        # Without the key, and with an empty string for every digit, a layout is the one it was before the key.
        self.assertEqual(parse(["", "", ""], ["", ""]), parse())
        self.assertEqual(parse()["home_score"][0].dead_segments, ())
        self.assertEqual(Layout.parse(SPEC), self.layout)
        # One entry for each digit box, each the letters a to g at most once.
        count = "Dead segments need one entry for each digit"
        letters = "Dead segments are the letters a to g, each at most once"
        dark = "Dead segments leave a numeral with no working segment"
        for entries, message in (
            (["f", "g"], count),
            (["f", "g", "a", ""], count),
            ([], count),
            ("fga", count),
            (None, count),
            ({"0": "f"}, count),
            (["h", "", ""], letters),
            (["A", "", ""], letters),
            (["a b", "", ""], letters),
            (["aa", "", ""], letters),
            (["aga", "", ""], letters),
            ([1, 2, 3], letters),
            ([["f"], "", ""], letters),
            ([None, "", ""], letters),
            # Every segment of a numeral: of 1, of 2 and of 5. Its digit would look dark.
            (["", "bc", ""], dark),
            (["", "", "abdeg"], dark),
            (["acdfg", "", ""], dark),
            (["abcdefg", "", ""], dark),
        ):
            with self.subTest(entries=entries), self.assertRaises(ValueError) as error:
                parse(entries)
            self.assertEqual(str(error.exception), "Home penalty 1 clock (m:ss): " + message)
        with self.assertRaises(ValueError) as error:
            parse(number=["a"])
        self.assertEqual(str(error.exception), "Home score (number): " + count)
        # All but two segments can be dead while every numeral still lights one of the two.
        parse(["adefg", "acdef", ""])
        # A layout moved by an offset keeps its digits' dead segments.
        moved = shifted_display(fields["home_penalty_1_clock"][0], (3, -2), tuple(SIZE))
        self.assertEqual(moved.dead_segments, ("f", "g", "a"))
        self.assertEqual(moved.digits[0], (143, 66, 24, 44))

    def test_dead_segments_beside_other_layout_rules(self):
        """The layout rules that count boxes hold as they did for a layout without the key, and refuse
        what the native parser refuses: reading_fields_test holds the same cases."""
        absent = self.ABSENT

        def refusal(spec):
            try:
                Layout.parse(spec)
            except ValueError as error:
                return str(error)
            return "accepted"

        # An implicit decimal needs its blank digit on a box of its own, whatever is dead in the digit
        # that has the box.
        boxes = [[30, 1, 7, 11], [40, 1, 7, 11], [52, 1, 7, 11], [62, 1, 7, 11]]

        def implicit(blank, dead):
            tenths = {"digits": boxes[:3], "dark_dots": [[49, 3, 1, 2], [49, 8, 1, 2]], "blank_digits": blank}
            tenths["implicit_decimal"] = True
            if dead is not absent:
                tenths["dead_segments"] = dead
            return {**SPEC, "size": [100, 40], "fields": {"game_clock": {"ss.t": tenths}}}

        separate = "Game clock (ss.t): Implicit decimal requires a separate blank digit"
        for dead in (absent, ["", "", ""], ["a", "", ""], ["", "g", ""], ["", "", "f"], ["a", "g", "f"]):
            for digit in boxes[:3]:
                self.assertEqual(refusal(implicit([digit], dead)), separate, (digit, dead))
            self.assertEqual(refusal(implicit(boxes[3:], dead)), "accepted", dead)
            self.assertEqual(refusal(implicit([boxes[3], boxes[1]], dead)), separate, dead)
            # A box is its place and its size: one pixel narrower than the first digit's, it is another box.
            self.assertEqual(refusal(implicit([[30, 1, 6, 11]], dead)), "accepted", dead)

        # How many digits a number has is refused before what is dead in them.
        def number(digits, dead):
            score = {"number": {"digits": digits, "dead_segments": dead}}
            return {**SPEC, "size": [100, 40], "fields": {"home_score": score}}

        self.assertEqual(refusal(number([], ["f"])), "Home score (number): Display has no digits")
        four = [[x, 1, 7, 11] for x in (10, 20, 30, 40)]
        self.assertEqual(refusal(number(four, ["", "", ""])), "Home score (number): Too many cells in display")

        # A box read with other dead segments is another cell of the 512 a layout may have. Each penalty
        # clock here has four formats over the same four digit boxes and three lamps: 7 cells whole, 15
        # when each format names another dead segment. 35 rows are 245 cells, or 525.
        def rows(count, dead):
            fields = {}
            for n in range(count):
                y = 2 + 12 * n
                digits = [[10 + 12 * i, y, 8, 10] for i in range(4)]
                colon, point = [[70, y + 1, 2, 2], [70, y + 6, 2, 2]], [[80, y + 8, 2, 2]]

                def fmt(boxes, dots, letter):
                    spec = {"digits": boxes, "dots": dots}
                    if dead:
                        spec["dead_segments"] = [letter] * len(boxes)
                    return spec

                formats = {"m:ss": fmt(digits[:3], colon, "a"), "mm:ss": fmt(digits, colon, "d")}
                formats.update({"s.t": fmt(digits[:2], point, "e"), "ss.t": fmt(digits[:3], point, "f")})
                fields[f"{'away' if n % 2 else 'home'}_penalty_{n // 2 + 1}_clock"] = formats
            return {**SPEC, "size": [400, 1000], "fields": fields}

        self.assertEqual(refusal(rows(35, False)), "accepted")
        self.assertEqual(refusal(rows(34, True)), "accepted")
        self.assertEqual(refusal(rows(35, True)), "layout exceeds 512 distinct cells")

    def test_layout_tool_keeps_dead_segments(self):
        """The layout tool validates the key and saves a layout with it as it was given."""
        profile = self.dead_profile
        dead = profile(["f", "g", "a"], ["", "bdg"])
        initial = empty_catalog()
        saved = save_layout(initial, revision=catalog_revision(initial), id="dead", profile=dead)
        self.assertEqual(saved["layouts"]["dead"], dead)
        row_saved = saved["layouts"]["dead"]["fields"]["home_penalty_1_clock"]["m:ss"]
        self.assertEqual(row_saved["dead_segments"], ["f", "g", "a"])
        for refused in (profile(["f", "g"]), profile(["", "bc", ""]), profile(number=["x", ""])):
            with self.assertRaises(ValueError):
                save_layout(initial, revision=catalog_revision(initial), id="dead", profile=refused)
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, HOME=directory)
            tool = [sys.executable, str(ROOT / "scoreboard_layout_tool.py")]

            def run(command, request):
                given = json.dumps(request)
                return subprocess.run([*tool, command], env=env, input=given, text=True, capture_output=True)

            request = dict(revision=catalog_revision(initial), id="dead", profile=dead)
            first = run("save", request)
            self.assertEqual(first.returncode, 0, first.stderr)
            catalog = json.loads(run("catalog", {}).stdout)
            self.assertEqual(catalog["catalog"]["layouts"]["dead"], dead)
            self.assertEqual(json.loads(first.stdout), catalog)
            refused = run("save", dict(revision=catalog["revision"], id="other", profile=profile(["bc", "", ""])))
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn("Dead segments leave a numeral with no working segment", refused.stderr)
            self.assertEqual(json.loads(run("catalog", {}).stdout), catalog)

    def test_digit_with_dead_segments_reads_as_its_class(self):
        """A cell's dead segments take no part in what is measured of it. Numerals that the working
        segments show alike read as one class: the glyph is the lowest of them, and the field has a
        value for each. reading_gpu_test holds the same boards and reads for the GPU kernel."""
        cells = [[8, 5, 24, 44], [48, 5, 24, 44], [78, 5, 24, 44]]
        lamps = [[36, 16, 4, 4], [36, 36, 4, 4]]
        name = "home_penalty_1_clock"

        def row(*dead):
            fmt = {"digits": cells, "dots": lamps, "dead_segments": list(dead)}
            return Layout.parse({**SPEC, "size": [112, 54], "fields": {name: {"m:ss": fmt}}})

        def board(values, missing):
            # The row showing these three numerals on digits where these segments never light.
            image = np.full((54, 112, 3), 10, np.uint8)
            for cell, value, dead in zip(cells, values, missing):
                draw(image, cell, [stroke for stroke in SYMBOLS[value] if stroke not in dead])
            for x, y, w, h in lamps:
                image[y : y + h, x : x + w] = 230
            return image

        def alike(value, dead):
            # The numerals a digit with these dead segments shows like this one, from the strokes drawn.
            shown = set(SYMBOLS[value]) - set(dead)
            return [other for other in range(10) if set(SYMBOLS[other]) - set(dead) == shown]

        def texts(values, dead):
            # Every text the row can be showing: one numeral of each digit's class, less seconds of 60 and more.
            classes = [alike(value, missing) for value, missing in zip(values, dead)]
            return [f"{m}:{t}{o}" for m in classes[0] for t in classes[1] if t < 6 for o in classes[2]]

        def read(layout, image):
            return [value["display"] for value in read_candidates(image, layout)[name]]

        # The Dublin Iceland home penalty clock: the minutes have no upper left stroke, the tens of the
        # seconds no middle bar, the ones no top bar. Every numeral in each position, beside 2, 4 and 5,
        # which no other numeral shows like there. Then other sets: one segment, two, and all but b, c, f.
        for dead in (("f", "g", "a"), ("b", "e", "c"), ("d", "ag", "ef"), ("adeg", "g", "adeg")):
            layout = row(*dead)
            for position in range(3):
                for value in range(10):
                    values = [2, 4, 5]
                    values[position] = value
                    image = board(values, dead)
                    what = (dead, position, value)
                    # The glyph of each cell is the lowest numeral of its class.
                    for cell, shown, missing in zip(cells, values, dead):
                        glyph, _ = scoreboard_digits.digit(image, tuple(cell), None, missing)
                        self.assertEqual(glyph, str(alike(shown, missing)[0]), what)
                    expected = texts(values, dead)
                    # More than eight texts, or none that the format allows, are no read.
                    allowed = expected if len(expected) <= scoreboard_digits.MAXIMUM_ALTERNATIVES else []
                    self.assertEqual(read(layout, image), allowed, what)
                    # One value is the field's value, and several leave it without one.
                    value_read = read_fields(image, layout)[name]
                    one = allowed[0] if len(allowed) == 1 else None
                    self.assertEqual(value_read and value_read["display"], one, what)
        dublin, plain = row("f", "g", "a"), row("", "", "")
        missing = ("f", "g", "a")
        # The same boards read without the dead segments named: a 0 without its upper left stroke is no numeral.
        self.assertEqual(read(plain, board((0, 1, 6), missing)), [])
        self.assertEqual(read(dublin, board((0, 1, 6), missing)), ["0:16"])
        sixteen = {"display": "0:16", "milliseconds": 16000}
        self.assertEqual(read_fields(board((0, 1, 6), missing), dublin)[name], sixteen)
        # And a 7 without its top bar is a 1 for a reader that does not know: 1:17 reads 1:11.
        self.assertEqual(read(plain, board((1, 1, 7), missing)), ["1:11"])
        self.assertEqual(read(dublin, board((1, 1, 7), missing)), ["1:11", "1:17"])
        # A dead segment takes no part, lit or not: with its dead strokes drawn too, each digit reads as before.
        for values in ((0, 2, 6), (4, 5, 8), (9, 3, 7)):
            self.assertEqual(read(dublin, board(values, ("", "", ""))), texts(values, missing), values)
        # Nor does a dead segment that is the brightest thing in its cell: each digit at half its light,
        # with its dead stroke at full light. The working strokes are weighed against the strongest of them.
        for values in ((0, 2, 6), (4, 5, 8), (9, 3, 7)):
            image = board(values, missing) // 2
            for cell, dead in zip(cells, missing):
                draw(image, cell, dead)
            for x, y, w, h in lamps:
                image[y : y + h, x : x + w] = 230
            self.assertEqual(read(dublin, image), texts(values, missing), values)
        # Where one colour fills the gaps of a digit, its strokes are read a second time by the colours
        # that still tell them from the gaps. That read leaves the dead segments out as well: white digits
        # on saturated red.
        for values in ((0, 2, 6), (4, 5, 8), (9, 3, 7)):
            image = board(values, missing)
            lit = (image != 10).any(axis=2)
            image[:] = (60, 60, 240)
            image[lit] = 255
            self.assertEqual(read(dublin, image), texts(values, missing), values)
        # A whole digit beside them is read by all seven: an 8 without its top bar is no numeral there.
        self.assertEqual(read(row("", "", "a"), board((8, 4, 5), ("a", "", ""))), [])
        # Not in the peak either. The middle bar alone, on a digit where it is dead, is no stroke of the
        # digit: the cell is not a numeral, and its strength is that of its working segments, which are dark.
        image = np.full((54, 112, 3), 10, np.uint8)
        cv2.line(image, (52, 27), (67, 27), (20, 160, 245), 3)
        glyph, strengths = scoreboard_digits.digit(image, tuple(cells[1]), None, "g")
        self.assertFalse(glyph)
        self.assertLess(max(strengths), 14)
        self.assertGreater(scoreboard_digits.digit(image, tuple(cells[1]))[1][0], 100)
        # On a board of red LEDs the strength in the camera's light leaves the dead segments out too.
        red = np.zeros((54, 112, 3), np.uint8)
        cv2.line(red, (52, 27), (67, 27), (30, 40, 240), 3)
        self.assertLess(max(scoreboard_digits.digit(red, tuple(cells[1]), red, "g")[1]), 14)

        # A neighbour's glow lights the two right strokes, which read as a 1. The class that holds 1 shows
        # those strokes and no other, so the glow is blank for it too: the tens of a score with no top bar,
        # which shows 1 and 7 alike, beside an 8 that stands directly right of it. With only b, c and g
        # working, 0 shows like 1 as well, and the class is named by its 0.
        def score(dead, ones):
            digits = [[4, 5, 24, 44], [ones, 5, 24, 44]]
            fields = {"home_score": {"number": {"digits": digits, "dead_segments": [dead, ""]}}}
            return digits, Layout.parse({**SPEC, "size": [64, 54], "fields": fields})

        glow = np.zeros((54, 64, 3), np.uint8)
        draw(glow, (29, 5, 24, 44), SYMBOLS[8])
        glow[10:46, 21:27] = (10, 80, 122)
        for dead in ("", "a", "adef"):
            digits, layout = score(dead, 29)
            self.assertEqual(scoreboard_digits.digit(glow, tuple(digits[0]), None, dead)[0], "", dead)
            self.assertEqual(read_candidates(glow, layout)["home_score"], [8], dead)
        # The strokes themselves, with the 8 a little farther right, are a lit digit: 18, or 78 where 7 shows like 1.
        lit = np.zeros((54, 64, 3), np.uint8)
        draw(lit, (4, 5, 24, 44), SYMBOLS[1])
        draw(lit, (34, 5, 24, 44), SYMBOLS[8])
        self.assertEqual(read_candidates(lit, score("", 34)[1])["home_score"], [18])
        self.assertEqual(read_candidates(lit, score("a", 34)[1])["home_score"], [18, 78])
        self.assertEqual(read_candidates(lit, score("adef", 34)[1])["home_score"], [8, 18, 78])
        self.assertIsNone(read_fields(lit, score("a", 34)[1])["home_score"])

        # A number: with a, d, e and g dead a 5 is a 6, a 1 is a 3 or a 7, and a 0 is a 4, an 8 or a 9.
        # A leading zero is no part of a number, and more than eight values are no read.
        pair = [[4, 5, 24, 44], [34, 5, 24, 44]]
        fields = {"home_score": {"number": {"digits": pair, "dead_segments": ["adeg", "adeg"]}}}
        both = Layout.parse({**SPEC, "size": [64, 54], "fields": fields})

        def number(tens, ones):
            image = np.zeros((54, 64, 3), np.uint8)
            for cell, value in zip(pair, (tens, ones)):
                if value is not None:
                    draw(image, cell, [stroke for stroke in SYMBOLS[value] if stroke not in "adeg"])
            return read_candidates(image, both)["home_score"]

        self.assertEqual(number(None, 5), [5, 6])
        self.assertEqual(number(None, 1), [1, 3, 7])
        self.assertEqual(number(0, 5), [5, 6, 45, 46, 85, 86, 95, 96])
        self.assertEqual(number(1, 1), [])
        self.assertEqual(number(0, 1), [])

    def test_recording_carries_a_value_through_its_alternatives(self):
        """A read that a digit with dead segments leaves between several values counts for the one the
        clock's run allows: the value its reads confirmed, or the second after it. It starts nothing."""
        cells = [[8, 5, 24, 44], [48, 5, 24, 44], [78, 5, 24, 44]]
        lamps = [[36, 16, 4, 4], [36, 36, 4, 4]]
        name = "home_penalty_1_clock"
        spec = {
            **SPEC,
            "size": [112, 54],
            "fields": {name: {"m:ss": {"digits": cells, "dots": lamps, "dead_segments": ["f", "g", "a"]}}},
        }

        def board(text):
            # The row showing this clock on digits without their dead segments.
            image = np.full((54, 112, 3), 10, np.uint8)
            for cell, char, dead in zip(cells, text.replace(":", ""), ("f", "g", "a")):
                draw(image, cell, [stroke for stroke in SYMBOLS[int(char)] if stroke not in dead])
            for x, y, w, h in lamps:
                image[y : y + h, x : x + w] = 230
            return image

        def shown(records):
            return [record["fields"][name] and record["fields"][name]["display"] for record in records]

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            layout = root / "layout.json"
            layout.write_text(json.dumps(spec))
            # A still is published as it reads: 1:17 is 1:11 or 1:17 there, and no value.
            for text, expected in (("1:18", "1:18"), ("1:17", None), ("3:00", None), ("0:16", "0:16")):
                still = root / f"still-{text.replace(':', '')}.png"
                cv2.imwrite(str(still), board(text))
                records, _ = read_recording(still, layout, None)
                self.assertEqual(shown(records), [expected], text)
                self.assertEqual(list(records[0]["fields"]), [name])
            # The clock counts 1:18, 1:17, 1:16, half a second, a second and half a second. The reads of
            # 1:17 count for it as the second after the confirmed 1:18, and then as the value they repeat.
            counting = root / "counting.mkv"
            write_video(counting, [board("1:18")] * 30 + [board("1:17")] * 60 + [board("1:16")] * 30)
            records, reads = read_recording(counting, layout, 10)
            self.assertEqual(reads, 20)
            self.assertEqual(shown(records), ["1:18"] * 5 + ["1:17"] * 10 + ["1:16"] * 5)
            self.assertEqual(records[7]["fields"][name], {"display": "1:17", "milliseconds": 77000})
            # A recording that begins at 1:17 has no value until 1:16 was read twice.
            late = root / "late.mkv"
            write_video(late, [board("1:17")] * 60 + [board("1:16")] * 30)
            records, _ = read_recording(late, layout, 10)
            self.assertEqual(shown(records), [None] * 11 + ["1:16"] * 4)
            # A clock set from 1:18 to 1:11 shows the same picture as 1:17: nothing tells the two apart
            # until it counts on, and 1:10 does not follow the 1:17 it was taken for.
            reset = root / "reset.mkv"
            write_video(reset, [board("1:18")] * 30 + [board("1:11")] * 60 + [board("1:10")] * 30)
            records, _ = read_recording(reset, layout, 10)
            self.assertEqual(shown(records), ["1:18"] * 5 + ["1:17"] * 10 + ["1:17", "1:10", "1:10", "1:10", "1:10"])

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

    def test_red_board_compares_digits_by_their_red_light_and_by_the_cameras(self):
        # A board of red LEDs is read by its red light alone. A white reflection takes most of a lit
        # segment's red light and adds to what the camera sees, so there a cell has two strengths,
        # by its red light and in the camera's. A leading digit is blank only when both put it under
        # half of the next numeral. When they disagree a reflection lies across one of the two
        # digits, and the digit is unknown.
        led = (30, 40, 240)
        red = {**SPEC, "illumination": "red"}

        def score(ones):
            cells = [[4, 5, 24, 44], [ones, 5, 24, 44]]
            fields = {"home_score": {"number": {"digits": cells}}}
            return cells, Layout.parse({**red, "size": [64, 54], "fields": fields})

        def reflect(image, x, y, w, h):
            # The rink glass reflects white light across this part of the board.
            part = image[y : y + h, x : x + w]
            np.maximum(part, 215, out=part)

        def read(image, layout):
            # The score, and the numeral and the two strengths of its tens cell and of its ones cell.
            digit, cells = scoreboard_digits.digit, []
            with mock.patch.object(scoreboard_digits, "digit", lambda *args: cells.append(digit(*args)) or cells[-1]):
                return read_fields(image, layout)["home_score"], cells

        # The score is 18.
        cells, layout = score(34)

        def eighteen():
            board = np.zeros((54, 64, 3), np.uint8)
            draw(board, cells[0], SYMBOLS[1], led)
            draw(board, cells[1], SYMBOLS[8], led)
            return board

        self.assertEqual(read(eighteen(), layout)[0], 18)
        # The reflection lies across the 8. In the camera's light the clear 1 is under half of the 8,
        # and by its red light it is the brighter of the two: it is not known to be unlit, and the
        # score is not 8.
        board = eighteen()
        reflect(board, 31, 0, 33, 54)
        value, ((tens, (tens_red, tens_seen)), (ones, (ones_red, ones_seen))) = read(board, layout)
        self.assertEqual((tens, ones), ("1", "8"))
        self.assertGreater(tens_red, ones_red)
        self.assertLess(2 * tens_seen, ones_seen)
        self.assertIsNone(value)
        # The reflection lies across the 1. By its red light the 1 is under half of the 8, and in the
        # camera's light it is the brighter of the two: the score is not 8 here either.
        board = eighteen()
        reflect(board, 0, 0, 31, 54)
        value, ((tens, (tens_red, tens_seen)), (ones, (ones_red, ones_seen))) = read(board, layout)
        self.assertEqual((tens, ones), ("1", "8"))
        self.assertLess(2 * tens_red, ones_red)
        self.assertGreater(tens_seen, ones_seen)
        self.assertIsNone(value)
        # The reflection lies across both digits: each is as bright as the other in either light.
        board = eighteen()
        reflect(board, 0, 0, 64, 54)
        self.assertEqual(read(board, layout)[0], 18)
        # The score is 8. Its unlit tens digit shows a faint red 1, a ninth as bright: it is blank, as on any board.
        faint = np.zeros((54, 64, 3), np.uint8)
        draw(faint, cells[0], SYMBOLS[1], (10, 13, 80))
        draw(faint, cells[1], SYMBOLS[8], led)
        value, (tens, ones) = read(faint, layout)
        self.assertEqual((tens[0], value), ("1", 8))
        # White light just right of that cell and just under it is no part of its brightness: only a
        # sample taken right of the cell's centre or under it sees it.
        reflect(faint, 28, 0, 2, 54)
        reflect(faint, 0, 49, 28, 2)
        self.assertEqual(read(faint, layout)[0], 8)
        # The 8 stands directly right of the tens cell, and red light in that cell rises toward it:
        # glow, which reads as a 1 and is blank. A white reflection in the cell is none of that light.
        cells, layout = score(29)
        glow = np.zeros((54, 64, 3), np.uint8)
        draw(glow, cells[1], SYMBOLS[8], led)
        glow[10:46, 21:27] = (30, 40, 120)
        reflect(glow, 16, 0, 5, 54)
        value, (tens, ones) = read(glow, layout)
        self.assertEqual((tens[0], value), ("", 8))

        # A red board that its game clock's lamp places: a score, and a clock of which only the lamp shows.
        fields = {
            "game_clock": {"s.t": {"digits": [[84, 5, 24, 44], [112, 5, 24, 44]], "dots": [[110, 52, 5, 5]]}},
            "home_score": {"number": {"digits": [[4, 5, 24, 44], [34, 5, 24, 44]]}},
        }
        placing = Layout.parse({**red, "size": [140, 60], "clock_registration_radius": 12, "fields": fields})

        def moved(dx):
            # The lamp and an 8 in the ones cell, this far right of their cells.
            image = np.zeros((60, 140, 3), np.uint8)
            draw(image, (34 + dx, 5, 24, 44), SYMBOLS[8], led)
            image[52:57, 110 + dx : 115 + dx] = led
            return image

        # The board is 8 pixels right, with the faint 1 in its tens cell. A reflection lies where the
        # layout has that cell and not where it is read: both strengths are measured where the cells
        # are read.
        right = moved(8)
        draw(right, (12, 5, 24, 44), SYMBOLS[1], (10, 13, 80))
        reflect(right, 4, 0, 7, 60)
        self.assertEqual(clock_registration(right, placing), ((8, 0), True))
        self.assertEqual(read_fields(right, placing)["home_score"], 8)
        # The board 4 pixels left puts the dark tens cell at the left edge. One pixel more and the cell
        # has left the board: it is unknown then, not blank.
        for dx, value in ((-4, 8), (-5, None)):
            self.assertEqual(clock_registration(moved(dx), placing), ((dx, 0), True))
            self.assertEqual(read_fields(moved(dx), placing)["home_score"], value, dx)

        # A clock that shows minutes and seconds or tenths. Its separators are read by their red light too.
        fields = {"game_clock": SPEC["fields"]["game_clock"]}
        layout = Layout.parse({**red, "size": [140, 54], "fields": fields})

        def shows(text, dots):
            image = np.zeros((54, 140, 3), np.uint8)
            for cell, char in zip(CELLS, text):
                if char != " ":
                    draw(image, cell, SYMBOLS[int(char)], led)
            for x, y, w, h in dots:
                image[y : y + h, x : x + w] = led
            return image

        # A reflection across a lit colon and what is around it: both lamps are still lit.
        colon = shows("1234", DOTS)
        reflect(colon, 61, 0, 12, 54)
        self.assertEqual(read_fields(colon, layout)["game_clock"]["display"], "12:34")
        # A reflection across the second digit of the clock: its first digit is not known to be unlit,
        # and the clock is not 2:34.
        second = shows("1234", DOTS)
        reflect(second, 35, 0, 27, 54)
        self.assertIsNone(read_fields(second, layout)["game_clock"])
        # A reflection across the upper lamp while the clock shows tenths: that lamp is still dark.
        tenths = shows("453 ", DOTS[1:])
        reflect(tenths, 61, 0, 12, 30)
        self.assertEqual(read_fields(tenths, layout)["game_clock"]["display"], "45.3")

    def test_strength_is_that_of_the_strongest_segment(self):
        # A cell's strength is the brightness of its strongest segment, whichever of the seven that
        # is, in the light the cell is read by and in the camera's. One cell of 32 x 48, which is
        # read as it is, and each segment's part of it as left, top, right and bottom.
        fields = {"home_score": {"number": {"digits": [[4, 4, 32, 48]]}}}
        plain = Layout.parse({**SPEC, "size": [40, 56], "fields": fields})
        red = Layout.parse({**SPEC, "illumination": "red", "size": [40, 56], "fields": fields})

        def strengths(image, layout):
            digit, cells = scoreboard_digits.digit, []
            with mock.patch.object(scoreboard_digits, "digit", lambda *args: cells.append(digit(*args)) or cells[-1]):
                read_fields(image, layout)
            return [given for _, given in cells]

        segments = ((10, 0, 22, 10), (19, 11, 32, 18), (19, 30, 32, 38), (10, 38, 22, 48), (0, 30, 13, 38))
        segments += ((0, 11, 13, 18), (10, 18, 22, 30))
        for left, top, right, bottom in segments:
            part = np.s_[4 + top : 4 + bottom, 4 + left : 4 + right]
            # Gray of 200 is 157 bright, in the one light a board that is not red has.
            image = np.zeros((56, 40, 3), np.uint8)
            image[part] = 200
            self.assertEqual(strengths(image, plain), [(157, 157)], (left, top))
            # A red LED is 226 bright by its red light and 79 in the camera's.
            image[part] = (30, 40, 240)
            self.assertEqual(strengths(image, red), [(226, 79)], (left, top))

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
            fields = read_fields(board_image(), self.layout)
            self.assertEqual(json.loads(preview.stdout), {"fields": fields, "offset": [0, 0]})
            # The editor draws the board where the tool says its lamps are.
            moved = cv2.warpAffine(board_image(), np.float32([[1, 0, 9], [0, 1, 5]]), tuple(SIZE))
            image = cv2.imencode(".png", moved)[1].tobytes()
            aligned = {**SPEC, "clock_registration_radius": 12}
            preview = run("preview", {"profile": aligned, "image": base64.b64encode(image).decode()})
            self.assertEqual(preview.returncode, 0, preview.stderr)
            preview = json.loads(preview.stdout)
            self.assertLessEqual(max(abs(preview["offset"][0] - 9), abs(preview["offset"][1] - 5)), 1)
            self.assertEqual(preview["fields"]["game_clock"]["display"], "9:43")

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
        for name in (
            "eagles",
            "city-national",
            "dublin-iceland",
            "vallco",
            "blaine-super-rink-1",
            "sharks-ice",
            "sharks-ice-fremont",
            "all-seasons-red",
        ):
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

    def test_sharks_ice_layouts_are_regular_and_read_drawn_boards(self):
        """Each display has one digit size and one pitch, and a board drawn in the boxes reads as drawn."""

        def paint(board, box, number):
            x, y, width, height = box
            tile = np.zeros((44, 24, 3), np.uint8)
            draw(tile, (0, 0, 24, 44), SYMBOLS[number])
            board[y : y + height, x : x + width] = cv2.resize(tile, (width, height))

        def light(board, boxes):
            for x, y, width, height in boxes:
                board[y : y + height, x : x + width] = 230

        for name in ("sharks-ice", "sharks-ice-fremont"):
            spec = json.loads((ROOT.parent / "configs" / "scoreboard-layouts" / (name + ".json")).read_text())
            layout = Layout.parse(spec)
            fields = spec["fields"]
            self.assertEqual(
                set(fields),
                {"home_score", "away_score", "period", "game_clock"}
                | {f"{side}_penalty_{row}_clock" for side in ("home", "away") for row in (1, 2)},
                name,
            )
            # Neither camera held still: the search around the clock's lamps that follows the board is 24 pixels.
            self.assertEqual(spec["clock_registration_radius"], 24, name)
            minutes, tenths = fields["game_clock"]["mm:ss"], fields["game_clock"]["ss.t"]
            clock = minutes["digits"]
            self.assertEqual({tuple(box[1:]) for box in clock}, {tuple(clock[0][1:])}, name)
            pitch = clock[1][0] - clock[0][0]
            self.assertEqual(clock[3][0] - clock[2][0], pitch, name)
            # The separator lamps stand between the second and the third digit.
            self.assertGreater(clock[2][0] - clock[1][0], pitch, name)
            for x, _, width, _ in minutes["dots"] + tenths["dots"]:
                self.assertTrue(clock[1][0] + clock[1][2] <= x and x + width <= clock[2][0], name)
            # The clock's lamp boxes as measured: the two colon lamps, then the decimal lamp. San Jose's decimal lamp
            # is dim. With every lamp 7 wide the strokes of the digit beside it passed for a colon, and one frame in
            # seven of sharks-14-p1's last minute did not register; with these boxes it is one in sixty-six.
            lamps = {
                "sharks-ice": [[406, 24, 6, 15], [403, 60, 6, 15], [405, 73, 9, 15]],
                "sharks-ice-fremont": [[396, 23, 7, 15], [395, 59, 7, 15], [396, 71, 7, 15]],
            }[name]
            self.assertEqual(minutes["dots"] + tenths["dots"], lamps, name)
            self.assertEqual(tenths["digits"], clock[:3], name)
            self.assertEqual(tenths["blank_digits"], clock[3:], name)
            scores = [fields[side + "_score"]["number"]["digits"] for side in ("home", "away")]
            # No score reached 10 in either game, so neither tens digit was seen lit. Each is a box of the ones
            # digit's size to its left: 47 away in Fremont, whose window leaves a digit room from 44 to 49 away,
            # and 58 away in San Jose, whose wider window could hold a digit from 50 to 67 away.
            tens_pitch = {"sharks-ice": 58, "sharks-ice-fremont": 47}[name]
            for tens, ones in scores:
                self.assertEqual(tens[1:], ones[1:], name)
                self.assertEqual(ones[0] - tens[0], tens_pitch, name)
                self.assertGreaterEqual(ones[0] - tens[0], ones[2], name)
            self.assertEqual(scores[0][1][1:], scores[1][1][1:], name)
            self.assertEqual(len(fields["period"]["number"]["digits"]), 1, name)
            rows = {
                (side, row): fields[f"{side}_penalty_{row}_clock"]["m:ss"]
                for side in ("home", "away")
                for row in (1, 2)
            }
            first = rows["home", 1]["digits"]
            for (side, row), fmt in rows.items():
                digits = fmt["digits"]
                self.assertEqual({tuple(box[2:]) for box in digits}, {tuple(first[0][2:])}, (name, side, row))
                self.assertEqual(len({box[1] for box in digits}), 1, (name, side, row))
                self.assertEqual(
                    [digits[1][0] - digits[0][0], digits[2][0] - digits[1][0]],
                    [first[1][0] - first[0][0], first[2][0] - first[1][0]],
                    (name, side, row),
                )
                self.assertEqual({tuple(dot[2:]) for dot in fmt["dots"]}, {tuple(rows["home", 1]["dots"][0][2:])}, name)
            step = rows["home", 2]["digits"][0][1] - first[0][1]
            for side in ("home", "away"):
                upper, lower = rows[side, 1], rows[side, 2]
                for group in ("digits", "dots"):
                    moved = [[x, y + step, width, height] for x, y, width, height in upper[group]]
                    self.assertEqual(moved, lower[group], (name, side))

            board = np.zeros((spec["size"][1], spec["size"][0], 3), np.uint8)
            for box, number in zip(clock, (1, 5, 4, 3)):
                paint(board, box, number)
            light(board, minutes["dots"])
            for box, number in zip(scores[0], (1, 2)):
                paint(board, box, number)
            paint(board, scores[1][1], 7)
            paint(board, fields["period"]["number"]["digits"][0], 2)
            for key, value in ((("home", 1), (1, 2, 8)), (("away", 2), (0, 0, 9))):
                for box, number in zip(rows[key]["digits"], value):
                    paint(board, box, number)
                light(board, rows[key]["dots"])
            read = read_fields(board, layout)
            self.assertEqual(
                {key: value["display"] if isinstance(value, dict) else value for key, value in read.items()},
                {
                    "home_score": 12,
                    "away_score": 7,
                    "period": 2,
                    "game_clock": "15:43",
                    "home_penalty_1_clock": "1:28",
                    "home_penalty_2_clock": None,
                    "away_penalty_1_clock": None,
                    "away_penalty_2_clock": "0:09",
                },
                name,
            )
            self.assertEqual(read["game_clock"]["milliseconds"], 943000, name)
            # The last minute: three digits, the decimal lamp, and the fourth position dark.
            board = np.zeros_like(board)
            for box, number in zip(clock, (3, 0, 6)):
                paint(board, box, number)
            light(board, tenths["dots"])
            for tens, ones in scores:
                paint(board, tens, 1)
                paint(board, ones, 0)
            read = read_fields(board, layout)
            self.assertEqual(read["game_clock"], {"display": "30.6", "milliseconds": 30600}, name)
            self.assertEqual((read["home_score"], read["away_score"], read["period"]), (10, 10, None), name)
            # San Jose's tens digit may stand beside the ones (50 away) or at the window's left edge (67); 62 is
            # between the two. A 1 to a 7 drawn at any of the three reads in the one box. Fremont's narrower window
            # has it against the ones (44 away) or at its left edge (49), and every numeral reads at both.
            places, numbers = ((50, 62, 67), range(1, 8)) if name == "sharks-ice" else ((44, 49), range(1, 10))
            for side, (tens, ones) in zip(("home", "away"), scores):
                for pitch in places:
                    for number in numbers:
                        board = np.zeros_like(board)
                        paint(board, [ones[0] - pitch] + ones[1:], number)
                        paint(board, ones, 4)
                        self.assertEqual(read_fields(board, layout)[side + "_score"], 10 * number + 4, (pitch, number))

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

    def test_dublin_iceland_layout_is_regular_and_reads_drawn_boards(self):
        """Each display has one digit size and one pitch, and a red board drawn in the boxes reads as drawn."""
        spec = json.loads((ROOT.parent / "configs/scoreboard-layouts/dublin-iceland.json").read_text())
        layout = Layout.parse(spec)
        fields = spec["fields"]
        clocks = {"game_clock", "away_penalty_1_clock", "home_penalty_1_clock"}
        self.assertEqual(set(fields), {"away_score", "home_score", "period"} | clocks)
        self.assertEqual(spec["illumination"], "red")
        # The last minute shows no lamp, and a digit's stroke 10 pixels from the colon passes for one.
        self.assertEqual(spec["clock_registration_radius"], 3)
        # One size and one pitch still hold for a display that is moved or resized as a whole. These are
        # the places measured on the board of tv-14-1-p1: each display's first digit box, the steps to
        # its next digits and its lamps, then the two places the tenths format needs dark.
        self.assertEqual((spec["name"], spec["size"]), ("Dublin Iceland", [576, 134]))
        measured = {
            "away_score": ([111, 47, 36, 52], [41], []),
            "home_score": ([387, 45, 36, 52], [41], []),
            "period": ([328, 79, 27, 44], [], []),
            "game_clock": ([209, 15, 30, 52], [35, 48, 35], [[280, 26, 7, 7], [279, 48, 7, 7]]),
            "away_penalty_1_clock": ([13, 17, 23, 39], [35, 25], [[40, 27, 5, 5], [40, 42, 5, 5]]),
            "home_penalty_1_clock": ([479, 16, 23, 39], [35, 25], [[506, 26, 5, 5], [506, 41, 5, 5]]),
        }
        for name, formats in fields.items():
            first = next(iter(formats.values()))
            digits = first["digits"]
            steps = [right[0] - left[0] for left, right in zip(digits, digits[1:])]
            self.assertEqual((digits[0], steps, first.get("dots", [])), measured.get(name), name)
        self.assertEqual(fields["game_clock"]["ss.t"]["dark_dots"], [[283, 27, 3, 5], [283, 49, 3, 5]])
        minutes, tenths = fields["game_clock"]["mm:ss"], fields["game_clock"]["ss.t"]
        clock = minutes["digits"]
        self.assertEqual({tuple(box[1:]) for box in clock}, {tuple(clock[0][1:])})
        pitch = clock[1][0] - clock[0][0]
        self.assertEqual(clock[3][0] - clock[2][0], pitch)
        self.assertGreaterEqual(pitch, clock[0][2])
        # The colon stands between the second and the third digit.
        self.assertGreater(clock[2][0] - clock[1][0], pitch)
        gap = (clock[1][0] + clock[1][2], clock[2][0])
        self.assertEqual({tuple(dot[2:]) for dot in minutes["dots"]}, {tuple(minutes["dots"][0][2:])})
        # One lamp above the other: the colon leans by a pixel.
        self.assertLessEqual(abs(minutes["dots"][0][0] - minutes["dots"][1][0]), 1)
        # In the last minute the first three positions hold seconds and tenths, the colon is dark and
        # the fourth position is blank. The two places that must be dark lie in the colon's gap and in
        # the lamps' rows, and are narrower than a lamp: a digit's glow from one side does not light them.
        self.assertEqual(tenths["digits"], clock[:3])
        self.assertEqual(tenths["blank_digits"], clock[3:])
        self.assertEqual((tenths["dots"], tenths["implicit_decimal"]), ([], True))
        self.assertEqual({tuple(dot[2:]) for dot in tenths["dark_dots"]}, {tuple(tenths["dark_dots"][0][2:])})
        for lamp, dark in zip(minutes["dots"], tenths["dark_dots"], strict=True):
            for x, y, width, height in (lamp, dark):
                self.assertTrue(gap[0] <= x and x + width <= gap[1], (lamp, dark))
            self.assertTrue(lamp[1] <= dark[1] and dark[1] + dark[3] <= lamp[1] + lamp[3], (lamp, dark))
            self.assertLess(dark[2], lamp[2], (lamp, dark))
        scores = {side: fields[side + "_score"]["number"]["digits"] for side in ("home", "away")}
        for tens, ones in scores.values():
            # The tens position is one pitch to the left of the ones, in the same box.
            self.assertEqual(tens[1:], ones[1:])
            self.assertEqual(ones[0] - tens[0], scores["home"][1][0] - scores["home"][0][0])
            self.assertGreaterEqual(ones[0] - tens[0], ones[2])
        self.assertEqual(scores["home"][1][2:], scores["away"][1][2:])
        self.assertEqual(len(fields["period"]["number"]["digits"]), 1)
        row = fields["away_penalty_1_clock"]["m:ss"]
        home_row = fields["home_penalty_1_clock"]["m:ss"]
        for penalty in (row, home_row):
            self.assertEqual({tuple(box[1:]) for box in penalty["digits"]}, {tuple(penalty["digits"][0][1:])})
            lamps = penalty["dots"]
            self.assertEqual({(dot[0], *dot[2:]) for dot in lamps}, {(lamps[0][0], *lamps[0][2:])})
            for x, _, width, _ in lamps:
                first, second = penalty["digits"][:2]
                self.assertTrue(first[0] + first[2] <= x and x + width <= second[0])
        # The two rows are one lattice: the same boxes and lamps, each at its own place on the board.
        def lattice(penalty):
            x, y = penalty["digits"][0][:2]
            return [[box[0] - x, box[1] - y, *box[2:]] for box in penalty["digits"] + penalty["dots"]]

        self.assertEqual(lattice(row), lattice(home_row))
        # Three segments of the home penalty clock never light: the upper left of its minutes, the middle
        # of its seconds' tens and the top of its seconds' ones. The away row was never seen lit.
        self.assertEqual(home_row["dead_segments"], ["f", "g", "a"])
        self.assertNotIn("dead_segments", row)
        self.assertEqual([fmt.dead_segments for fmt in layout.fields["home_penalty_1_clock"]], [("f", "g", "a")])

        led = (30, 40, 240)

        def paint(board, box, number, dead=""):
            # A numeral in a box, less the segments that never light there.
            x, y, width, height = box
            tile = np.zeros((44, 24, 3), np.uint8)
            draw(tile, (0, 0, 24, 44), [stroke for stroke in SYMBOLS[number] if stroke not in dead], led)
            board[y : y + height, x : x + width] = cv2.resize(tile, (width, height))

        def light(board, boxes):
            # A lamp a pixel smaller than its box all round, so that it is brightest at one place.
            for x, y, width, height in boxes:
                board[y + 1 : y + height - 1, x + 1 : x + width - 1] = (104, 124, 253)

        def shown(read):
            return {key: value["display"] if isinstance(value, dict) else value for key, value in read.items()}

        board = np.zeros((spec["size"][1], spec["size"][0], 3), np.uint8)
        for box, number in zip(clock, (1, 5, 4, 3)):
            paint(board, box, number)
        light(board, minutes["dots"])
        for box, number in zip(scores["home"], (1, 2)):
            paint(board, box, number)
        paint(board, scores["away"][1], 7)
        paint(board, fields["period"]["number"]["digits"][0], 2)
        for box, number in zip(row["digits"], (1, 2, 8)):
            paint(board, box, number)
        light(board, row["dots"])
        # The home penalty clock shows 0:16 as the board does: a 0 without its upper left stroke, a 1, and a
        # 6 without its top bar.
        for box, number, dead in zip(home_row["digits"], (0, 1, 6), home_row["dead_segments"]):
            paint(board, box, number, dead)
        light(board, home_row["dots"])
        drawn = {"home_score": 12, "away_score": 7, "period": 2, "game_clock": "15:43", "away_penalty_1_clock": "1:28"}
        drawn["home_penalty_1_clock"] = "0:16"
        self.assertEqual(shown(read_fields(board, layout)), drawn)
        self.assertEqual(read_fields(board, layout)["game_clock"]["milliseconds"], 943000)
        # A board that sits 3 pixels from the boxes is followed by its colon.
        for dx, dy in ((3, -2), (-3, 3)):
            moved = cv2.warpAffine(board, np.float32([[1, 0, dx], [0, 1, dy]]), tuple(spec["size"]))
            self.assertEqual(clock_offset(moved, layout), (dx, dy))
            self.assertEqual(shown(read_fields(moved, layout)), drawn, (dx, dy))
        # Single-digit minutes leave the first position dark, and a dark penalty row reads nothing.
        single = np.zeros_like(board)
        for box, number in zip(clock[1:], (8, 0, 7)):
            paint(single, box, number)
        light(single, minutes["dots"])
        for _, ones in scores.values():
            paint(single, ones, 0)
        dark = {"home_score": 0, "away_score": 0, "period": None, "game_clock": "8:07", "away_penalty_1_clock": None}
        dark["home_penalty_1_clock"] = None
        self.assertEqual(shown(read_fields(single, layout)), dark)
        # The last minute: seconds and tenths with no lamp, read where the boxes are.
        last_minute = (
            ((3, 0, 6), {"display": "30.6", "milliseconds": 30600}),
            ((None, 9, 5), {"display": "9.5", "milliseconds": 9500}),
        )
        for digits, expected in last_minute:
            last = np.zeros_like(board)
            for box, number in zip(clock, digits):
                if number is not None:
                    paint(last, box, number)
            for tens, ones in scores.values():
                paint(last, tens, 1)
                paint(last, ones, 0)
            read = read_fields(last, layout)
            self.assertEqual(read["game_clock"], expected)
            self.assertEqual((read["home_score"], read["away_score"], read["period"]), (10, 10, None))
            self.assertEqual(clock_registration(last, layout), ((0, 0), False))

        # Every numeral in each position of the home penalty clock, drawn without the position's dead
        # segment, beside numerals that no other shows like there. The read is every clock the digits can
        # be showing: one where no numeral looks like another, or the alternatives the reader's filter
        # chooses between. The minutes show 3 and 9 alike, the tens 0 and 8, the ones 1 and 7, and a clock
        # has no 80 seconds.
        def home_penalty(values, dead):
            image = np.zeros_like(board)
            for box, number, missing in zip(home_row["digits"], values, dead):
                paint(image, box, number, missing)
            light(image, home_row["dots"])
            return image

        def alike(value, dead):
            lit = set(SYMBOLS[value]) - set(dead)
            return [other for other in range(10) if set(SYMBOLS[other]) - set(dead) == lit]

        dead = home_row["dead_segments"]
        seen = set()
        for position in range(3):
            for value in range(10):
                values = [2, 4, 5]
                values[position] = value
                classes = [alike(number, missing) for number, missing in zip(values, dead)]
                expected = [f"{m}:{t}{o}" for m in classes[0] for t in classes[1] if t < 6 for o in classes[2]]
                read = read_candidates(home_penalty(values, dead), layout)["home_penalty_1_clock"]
                self.assertEqual([value["display"] for value in read], expected, values)
                seen.add(tuple(expected))
        self.assertIn(("3:45", "9:45"), seen)
        self.assertIn(("2:41", "2:47"), seen)
        self.assertIn(("2:05",), seen)
        self.assertIn((), seen)
        # Without the dead segments named the same pictures read nothing, or another clock: 2:17 reads 2:11.
        named = {**home_row, "dead_segments": ["", "", ""]}
        whole = Layout.parse({**spec, "fields": {**fields, "home_penalty_1_clock": {"m:ss": named}}})
        self.assertEqual(shown(read_fields(home_penalty((0, 1, 6), dead), whole))["home_penalty_1_clock"], None)
        self.assertEqual(shown(read_fields(home_penalty((2, 1, 7), dead), whole))["home_penalty_1_clock"], "2:11")
        self.assertEqual(shown(read_fields(home_penalty((2, 1, 7), dead), layout))["home_penalty_1_clock"], None)

    def test_all_seasons_red_layout_is_regular_and_reads_drawn_boards(self):
        """Each display has one digit size and one pitch, three weak segments are named, and a red board
        drawn in the boxes reads as drawn."""
        spec = json.loads((ROOT.parent / "configs/scoreboard-layouts/all-seasons-red.json").read_text())
        layout = Layout.parse(spec)
        fields = spec["fields"]
        # The board has a penalty clock a side. The home one is not in the file: in ccmwi-littleton-hawks-1 the
        # board's protective screen shows as stripes across it, and of the 210 boards it was lit on it read one
        # right and three as another value.
        self.assertEqual(set(fields), {"home_score", "away_score", "period", "game_clock", "away_penalty_1_clock"})
        self.assertEqual((spec["name"], spec["size"], spec["illumination"]), ("All Seasons Red", [651, 174], "red"))
        # The lamps were found up to 7 pixels from the file's place during the game. From a radius of 11 on, a
        # spot on the tenths digit's left stroke competes with the decimal lamp and the lamps are not found.
        self.assertEqual(spec["clock_registration_radius"], 10)
        # The places measured on the board of ccmwi-littleton-hawks-1: each display's first digit box, the
        # steps to its next digits, and its lamps.
        measured = {
            "home_score": ([135, 56, 33, 65], [47], []),
            "away_score": ([442, 56, 33, 65], [47], []),
            "period": ([377, 97, 26, 50], [], []),
            "game_clock": ([249, 12, 30, 66], [38, 53, 38], [[323, 29, 7, 8], [323, 56, 7, 8]]),
            "away_penalty_1_clock": ([543, 16, 21, 48], [40, 25], [[570, 27, 7, 8], [570, 48, 7, 8]]),
        }
        for name, formats in fields.items():
            first = next(iter(formats.values()))
            digits = first["digits"]
            steps = [right[0] - left[0] for left, right in zip(digits, digits[1:])]
            self.assertEqual((digits[0], steps, first.get("dots", [])), measured.get(name), name)
        minutes, tenths = fields["game_clock"]["mm:ss"], fields["game_clock"]["ss.t"]
        clock = minutes["digits"]
        self.assertEqual({tuple(box[1:]) for box in clock}, {tuple(clock[0][1:])})
        pitch = clock[1][0] - clock[0][0]
        self.assertEqual(clock[3][0] - clock[2][0], pitch)
        self.assertGreaterEqual(pitch, clock[0][2])
        # The colon stands between the second and the third digit, and the decimal point under it.
        self.assertGreater(clock[2][0] - clock[1][0], pitch)
        lamps = minutes["dots"] + tenths["dots"]
        self.assertEqual(tenths["dots"], [[323, 68, 7, 8]])
        self.assertEqual({(x, width, height) for x, _, width, height in lamps}, {(323, 7, 8)})
        for x, _, width, _ in lamps:
            self.assertTrue(clock[1][0] + clock[1][2] <= x and x + width <= clock[2][0])
        self.assertTrue(lamps[0][1] + lamps[0][3] <= lamps[1][1] and lamps[1][1] + lamps[1][3] <= lamps[2][1])
        # In the last minute the first three positions hold seconds and tenths and the fourth is dark.
        self.assertEqual(tenths["digits"], clock[:3])
        self.assertEqual(tenths["blank_digits"], clock[3:])
        self.assertNotIn("dark_dots", tenths)
        scores = {side: fields[side + "_score"]["number"]["digits"] for side in ("home", "away")}
        for tens, ones in scores.values():
            # No score reached 10: the tens position is one step to the left of the ones, in the same box.
            self.assertEqual(tens[1:], ones[1:])
            self.assertEqual(ones[0] - tens[0], 47)
            self.assertGreaterEqual(ones[0] - tens[0], ones[2])
        self.assertEqual(scores["home"][1][1:], scores["away"][1][1:])
        self.assertEqual(len(fields["period"]["number"]["digits"]), 1)
        row = fields["away_penalty_1_clock"]["m:ss"]
        self.assertEqual({tuple(box[1:]) for box in row["digits"]}, {tuple(row["digits"][0][1:])})
        self.assertEqual({(dot[0], *dot[2:]) for dot in row["dots"]}, {(row["dots"][0][0], *row["dots"][0][2:])})
        for x, _, width, _ in row["dots"]:
            self.assertTrue(row["digits"][0][0] + row["digits"][0][2] <= x and x + width <= row["digits"][1][0])
        # Three segments light weakly: the top of the home score and the upper left of the away score at about
        # half the light of the rest, which is where the reader decides between lit and unlit, and the upper
        # right of the clock's second digit at about 0.3 of it, which reads as unlit. They are named dead, and
        # each digit is read by the others.
        self.assertEqual(minutes["dead_segments"], ["", "b", "", ""])
        self.assertEqual(tenths["dead_segments"], ["", "b", ""])
        self.assertEqual(fields["home_score"]["number"]["dead_segments"], ["", "a"])
        self.assertEqual(fields["away_score"]["number"]["dead_segments"], ["", "f"])
        self.assertNotIn("dead_segments", row)
        self.assertNotIn("dead_segments", fields["period"]["number"])

        led = (30, 40, 240)

        def paint(board, box, number, dim="", level=0.0):
            # A numeral in a box. The strokes named in `dim` are drawn at `level` of the others' pixel values.
            # The reader measures light, the square of a pixel value: such a stroke shows level squared of it.
            x, y, width, height = box
            tile = np.zeros((44, 24, 3), np.uint8)
            draw(tile, (0, 0, 24, 44), [stroke for stroke in SYMBOLS[number] if stroke not in dim], led)
            if level:
                weak = tuple(int(channel * level) for channel in led)
                draw(tile, (0, 0, 24, 44), [stroke for stroke in SYMBOLS[number] if stroke in dim], weak)
            board[y : y + height, x : x + width] = cv2.resize(tile, (width, height))

        def light(board, boxes):
            # A lamp of 5 by 5 pixels about the place the reader measures a lamp box at, so that it is
            # brightest at one place: a box of even height has no middle row.
            for x, y, width, height in boxes:
                cx, cy = x + (width - 1) // 2, y + (height - 1) // 2
                board[cy - 2 : cy + 3, cx - 2 : cx + 3] = (104, 124, 253)

        def shown(read):
            return {key: value["display"] if isinstance(value, dict) else value for key, value in read.items()}

        def texts(board, name, read_with=layout):
            return [
                value["display"] if isinstance(value, dict) else value
                for value in read_candidates(board, read_with)[name]
            ]

        size = (spec["size"][1], spec["size"][0], 3)
        board = np.zeros(size, np.uint8)
        # 12:47, 4 to 2 in the second period, and 1:24 of an away penalty. The clock's weak stroke is drawn at
        # 0.7 of the others' pixel values, half their light: named, it takes no part, whatever it shows.
        for box, number, dim in zip(clock, (1, 2, 4, 7), ("", "b", "", "")):
            paint(board, box, number, dim, 0.7)
        light(board, minutes["dots"])
        paint(board, scores["home"][1], 4)
        paint(board, scores["away"][1], 2)
        paint(board, fields["period"]["number"]["digits"][0], 2)
        for box, number in zip(row["digits"], (1, 2, 4)):
            paint(board, box, number)
        light(board, row["dots"])
        drawn = {"home_score": 4, "away_score": 2, "period": 2, "game_clock": "12:47", "away_penalty_1_clock": "1:24"}
        self.assertEqual(shown(read_fields(board, layout)), drawn)
        self.assertEqual(read_fields(board, layout)["game_clock"]["milliseconds"], 767000)
        # The file reads by the digits' red light. A reflection as bright in the camera's light as the LEDs,
        # across the two strokes a 2 lacks, makes the period an 8 for a copy of the file that reads by the
        # camera's light, and leaves it a 2 for the file.
        glare = board.copy()
        x, y, width, height = fields["period"]["number"]["digits"][0]
        tile = np.zeros((44, 24, 3), np.uint8)
        draw(tile, (0, 0, 24, 44), SYMBOLS[2], led)
        draw(tile, (0, 0, 24, 44), [stroke for stroke in SYMBOLS[8] if stroke not in SYMBOLS[2]], (142, 142, 142))
        glare[y : y + height, x : x + width] = cv2.resize(tile, (width, height))
        by_camera = Layout.parse({key: value for key, value in spec.items() if key != "illumination"})
        self.assertEqual(read_fields(glare, layout)["period"], 2)
        self.assertEqual(read_fields(glare, by_camera)["period"], 8)
        # The board swayed from 7 pixels left of the file's place to 7 right of it: the clock's colon follows.
        for dx, dy in ((7, -3), (-7, 4)):
            moved = cv2.warpAffine(board, np.float32([[1, 0, dx], [0, 1, dy]]), tuple(spec["size"]))
            self.assertEqual(clock_offset(moved, layout), (dx, dy))
            self.assertEqual(shown(read_fields(moved, layout)), drawn, (dx, dy))
        # Under ten minutes the first position is dark, and a dark penalty row reads nothing.
        single = np.zeros(size, np.uint8)
        for box, number in zip(clock[1:], (7, 0, 8)):
            paint(single, box, number)
        light(single, minutes["dots"])
        for _, ones in scores.values():
            paint(single, ones, 0)
        paint(single, fields["period"]["number"]["digits"][0], 1)
        dark = {"home_score": 0, "away_score": 0, "period": 1, "game_clock": "7:08", "away_penalty_1_clock": None}
        self.assertEqual(shown(read_fields(single, layout)), dark)

        # The clock's second digit without its upper right stroke shows a 9 as a 5 and an 8 as a 6. A still
        # is left between the two, at whatever brightness the stroke is drawn; every other numeral is one read.
        def clock_board(digits, lamps, level):
            image = np.zeros(size, np.uint8)
            for box, number, dim in zip(clock, digits, ("", "b", "", "")):
                if number is not None:
                    paint(image, box, number, dim, level)
            light(image, lamps)
            return image

        alike = {0: ["0"], 1: ["1"], 2: ["2"], 3: ["3"], 4: ["4"], 5: ["5", "9"], 6: ["6", "8"], 7: ["7"]}
        alike.update({8: ["6", "8"], 9: ["5", "9"]})
        for number, numerals in alike.items():
            for level in (0.0, 0.7, 1.0):
                read = texts(clock_board((None, number, 3, 0), minutes["dots"], level), "game_clock")
                self.assertEqual(read, [f"{numeral}:30" for numeral in numerals], (number, level))
        self.assertEqual(texts(clock_board((1, 5, 0, 0), minutes["dots"], 0.0), "game_clock"), ["15:00", "19:00"])
        # The last minute: seconds and tenths with the decimal point lit and the fourth position dark. Its
        # second digit is the seconds' ones, with the same weak stroke.
        for digits, expected in (((3, 0, 6), ["30.6"]), ((None, 7, 5), ["7.5"]), ((4, 9, 9), ["45.9", "49.9"])):
            for level in (0.0, 0.7):
                last = clock_board(digits, tenths["dots"], level)
                self.assertEqual(texts(last, "game_clock"), expected, (digits, level))
                self.assertEqual(clock_registration(last, layout), ((0, 0), True))
        self.assertEqual(
            read_fields(clock_board((3, 0, 6), tenths["dots"], 0.7), layout)["game_clock"]["milliseconds"], 30600
        )
        # Without the stroke named the reader has to decide it: lit from half of the digit's brightest
        # stroke, unlit up to 0.44 of it. A 9 whose stroke shows 0.56 of the others' light (0.75 of their pixel
        # values) reads 9, at 0.46 nothing, and at a quarter, which is about what this board's stroke shows,
        # or at none, 5: a wrong clock. Named, each of them is left between 5 and 9.
        whole = {**minutes, "dead_segments": ["", "", "", ""]}
        plain = Layout.parse({**spec, "fields": {**fields, "game_clock": {"mm:ss": whole}}})
        for level, unnamed in ((0.75, ["9:30"]), (0.68, []), (0.5, ["5:30"]), (0.0, ["5:30"])):
            nine = clock_board((None, 9, 3, 0), minutes["dots"], level)
            self.assertEqual(texts(nine, "game_clock", plain), unnamed, level)
            self.assertEqual(texts(nine, "game_clock"), ["5:30", "9:30"], level)

        # A score's ones digit, with its weak segment at half the light and at none. Without its top bar a 7
        # is a 1 on the home side; without its upper left stroke a 9 is a 3 on the away side. Those two pairs
        # are left between their numerals, and a number publishes nothing from that. Every other numeral reads.
        def score_board(side, number, level, tens=None):
            image = np.zeros(size, np.uint8)
            weak = fields[side + "_score"]["number"]["dead_segments"][1]
            paint(image, scores[side][1], number, weak, level)
            if tens is not None:
                paint(image, scores[side][0], tens)
            return image

        pairs = {"home": {1: [1, 7], 7: [1, 7]}, "away": {3: [3, 9], 9: [3, 9]}}
        for side in ("home", "away"):
            for number in range(10):
                for level in (0.0, 0.7, 1.0):
                    read = texts(score_board(side, number, level), side + "_score")
                    self.assertEqual(read, pairs[side].get(number, [number]), (side, number, level))
        # With the top bar not named, a home 7 reads 7 with its bar at 0.56 of the others' light, nothing at
        # 0.46, and 1 at 0.36 or with no bar. The board's bar showed 0.36 to 0.72: its 7 would be all three.
        unnamed = {"digits": scores["home"], "dead_segments": ["", ""]}
        plain = Layout.parse({**spec, "fields": {**fields, "home_score": {"number": unnamed}}})
        for level, read in ((0.75, [7]), (0.68, []), (0.6, [1]), (0.0, [1])):
            seven = score_board("home", 7, level)
            self.assertEqual(texts(seven, "home_score", plain), read, level)
            self.assertEqual(texts(seven, "home_score"), [1, 7], level)
        # Neither tens digit was seen lit. A numeral drawn in the box, and from 6 pixels left of it to 5
        # right, reads beside the ones digit: the box holds a tens digit that stands 42 to 53 from the ones.
        for side, (tens, ones) in scores.items():
            for shift in (-6, 0, 5):
                for number in (1, 2, 4):
                    image = score_board(side, 0, 0.7)
                    paint(image, [tens[0] + shift] + tens[1:], number)
                    self.assertEqual(texts(image, side + "_score"), [10 * number], (side, shift, number))
        # The penalty row follows its own colon: drawn 2 pixels from its boxes it reads the same.
        penalty = np.zeros(size, np.uint8)
        for box, number in zip(clock, (1, 2, 4, 7)):
            paint(penalty, box, number)
        light(penalty, minutes["dots"])
        for box, number in zip(row["digits"], (0, 5, 9)):
            paint(penalty, [box[0] + 2, box[1] - 2] + box[2:], number)
        light(penalty, [[x + 2, y - 2, width, height] for x, y, width, height in row["dots"]])
        self.assertEqual(texts(penalty, "away_penalty_1_clock"), ["0:59"])
        self.assertEqual(field_offsets(penalty, layout, (0, 0)), {"away_penalty_1_clock": (2, -2)})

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
        due = [(0, frames[0]), (66733333, frames[3]), (1034366666, frames[4]), (1067733333, frames[5])]
        # Twenty readings a second are due 50 ms apart. A frame at which one is due is published, and is
        # not read for that.
        read = list(frames_to_read(frames, 20, tuple(SIZE), lambda time_ns: False))
        self.assertEqual(read, [(time_ns, True, False, picture) for time_ns, picture in due])
        # The filter is asked about every frame, once: a frame whose timestamp repeats is not read again.
        asked = []
        read = list(frames_to_read(frames, 20, tuple(SIZE), lambda time_ns: asked.append(time_ns) or True))
        self.assertEqual(
            read,
            [(0, True, True, frames[0]), (33366666, False, True, frames[1]), *[(t, True, True, f) for t, f in due[1:]]],
        )
        self.assertEqual(asked, [0, 33366666, 66733333, 1034366666, 1067733333])
        # A rate at or above the recording's publishes at every frame of these, whose times are
        # exact, once for a repeated timestamp too. They are 30000/1001 a second: 30 a second is due
        # every 33,333,333 ns, a little less than a frame.
        for per_second in (30, 1000):
            every = list(frames_to_read(frames, per_second, tuple(SIZE), lambda time_ns: False))
            self.assertEqual(
                [(time_ns, due) for time_ns, due, _, _ in every],
                [(time_ns, True) for time_ns in (0, 33366666, 66733333, 1034366666, 1067733333)],
                per_second,
            )
        # One below it does not: 29 a second is due every 34,482,758 ns, and the second frame comes sooner.
        below = [time_ns for time_ns, _, _, _ in frames_to_read(frames, 29, tuple(SIZE), lambda time_ns: False)]
        self.assertEqual(below, [0, 66733333, 1034366666, 1067733333])
        # The step is 1 s / rate in whole nanoseconds, rounded down, as a frame's time is: 60 a second is
        # due at every frame of a recording at 60 whose times are exact, 16,666,666 ns after its first.
        sixty = [SimpleNamespace(**{**vars(frame(0)), "pts": pts, "time_base": Fraction(1, 60)}) for pts in range(120)]
        every = list(frames_to_read(sixty[:7], 60, tuple(SIZE), lambda time_ns: False))
        self.assertEqual([time_ns for time_ns, _, _, _ in every], [pts * 10**9 // 60 for pts in range(7)])
        # 30 a second is due 33,333,333 ns apart, at every other frame of that recording. A step kept in
        # whole milliseconds would be a frame early by frame 99.
        other = [time_ns for time_ns, _, _, _ in frames_to_read(sixty, 30, tuple(SIZE), lambda time_ns: False)]
        self.assertEqual(other, [pts * 10**9 // 60 for pts in range(0, 120, 2)])
        # A reading is due at its time and not a nanosecond before it, and one a second is due a whole
        # second after the first: the frame a nanosecond short of that is passed by.
        edge = [
            SimpleNamespace(**{**vars(frame(0)), "pts": pts, "time_base": Fraction(1, 10**9)})
            for pts in (0, 999_999_999, 1_000_000_000)
        ]
        due = [time_ns for time_ns, _, _, _ in frames_to_read(edge, 1, tuple(SIZE), lambda time_ns: False)]
        self.assertEqual(due, [0, 1_000_000_000])
        for change in ({"pts": 0}, {"pts": None}, {"is_corrupt": True}, {"height": 121}):
            invalid = frame(14)
            invalid.__dict__.update(change)
            with self.assertRaises(ValueError):
                list(frames_to_read([*frames[:2], invalid], 1, tuple(SIZE), lambda time_ns: False))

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

            result = invoke("--per-second", 2, path)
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
            # Without a layout an inspection saves the rectified board of the first frame alone.
            clean = root / "clean.png"
            command = [sys.executable, str(ROOT / "read_scoreboard.py"), "--geometry", str(geometry), str(path)]
            subprocess.run([*command, "--inspect", str(clean)], capture_output=True, text=True, check=True)
            self.assertLess(cv2.imread(str(clean)).shape[0], 2 * 120)
            # A video needs a rate: a whole number from 1 to 1000, as in Program. A still takes none.
            for rate in (None, 0, 1001, "1.5"):
                refused = invoke(*(() if rate is None else ("--per-second", rate)), path, check=False)
                self.assertNotEqual(refused.returncode, 0, rate)
                self.assertIn("--per-second", refused.stderr, rate)
            self.assertEqual(len(invoke("--per-second", 1000, path).stdout.splitlines()), 5)
            refused = invoke("--per-second", 2, still, check=False)
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn("only to video", refused.stderr)

    def test_recording_publishes_what_its_reads_agree_on(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            layout = root / "layout.json"
            layout.write_text(json.dumps(SPEC))
            # A still is published as it reads: the 9 that a changing digit shows.
            for frame, field, shown in (
                (60, "game_clock", "12:39"),
                (120, "game_clock", "12:39"),
                (90, "away_score", 9),
            ):
                still = root / f"frame-{frame}.png"
                cv2.imwrite(str(still), ticking_board(frame))
                records, reads = read_recording(still, layout, None)
                self.assertEqual(
                    (displays(records[0]["fields"])[field], records[0]["time_ns"], reads), (shown, None, 1)
                )
            ticking = root / "ticking.mkv"
            write_video(ticking, [ticking_board(frame) for frame in range(150)])
            published = {}
            for per_second in (10, 4, 1, 100):
                # Away from the game's last minute a frame is read every 100 ms, whatever the rate: a
                # frame is not read for being due. A hundred a second, due 10 ms apart, publish at every
                # frame: no two frames are that close.
                records, read = read_recording(ticking, layout, per_second)
                self.assertEqual(read, 25, per_second)
                due = range(0, 150, max(1, 60 // per_second))
                # The container keeps a frame's time to the millisecond, and some frames come 16 ms
                # after the one before: 60 readings a second, due 16,666,666 ns apart, would pass them by.
                times = [round(frame * 1000 / 60) * 10**6 for frame in due]
                self.assertEqual([r["time_ns"] for r in records], times, per_second)
                published[per_second] = {record["time_ns"]: record["fields"] for record in records}
                for frame, record in zip(due, records):
                    # The frame of a change reads 9 and publishes the value before it, and so do the frames up
                    # to the next read. That read gives the new clock, one second down, and the new score once
                    # a second read 100 ms later agrees.
                    second = frame // 60
                    fields = displays(record["fields"])
                    clock = f"12:3{5 - second + (second > 0 and frame % 60 < 6)}"
                    self.assertEqual(fields["game_clock"], clock, (per_second, frame))
                    self.assertEqual(fields["away_score"], 3 if frame < 102 else 4, (per_second, frame))
                    self.assertEqual((fields["home_score"], fields["period"]), (12, 3))
                # The first sample is published as it reads, in the layout's order.
                first = read_fields(ticking_board(0), self.layout)
                self.assertEqual(records[0], {**records[0], "layout": "test", "time_ns": 0, "fields": first})
                self.assertEqual(list(records[0]["fields"]), list(first))
                self.assertEqual(first["game_clock"], {"display": "12:35", "milliseconds": 755000})
            # Every rate publishes the same reading at a frame they share.
            for per_second in (10, 4, 1):
                for time_ns, fields in published[per_second].items():
                    self.assertEqual(fields, published[100][time_ns], (per_second, time_ns))
            # While the game clock shows tenths every frame is read. A read of a clock above 1:01 ends that.
            tenths = root / "tenths.mkv"
            boards = [
                board_image("453 ", DOTS[1:]) if 30 <= frame < 92 else board_image("1235") for frame in range(120)
            ]
            write_video(tenths, boards)
            records, read = read_recording(tenths, layout, 10)
            self.assertEqual(read, 5 + 63 + 4)
            for frame, record in zip(range(0, 120, 6), records, strict=True):
                # 12:35 stays for 260 ms after the read at frame 24 confirmed it. The clock stands at 45.3
                # once 14 reads in a row show it over 200 ms, at frame 43. Between the two it is unknown.
                # 12:35 is back once two reads 100 ms apart agree, at frame 102.
                clock = displays(record["fields"])["game_clock"]
                expected = "12:35" if frame < 42 or frame >= 102 else None if frame == 42 else "45.3"
                self.assertEqual(clock, expected, frame)
            self.assertEqual(records[8]["fields"]["game_clock"], {"display": "45.3", "milliseconds": 45300})
            # A reading holds what the filter gives at its frame's own time, and the filter is given the
            # same reads whatever the rate. These rates are due between two frames of that recording: each
            # publishes, at a frame it shares with a rate that publishes every frame, the same reading.
            every, _ = read_recording(tenths, layout, 1000)
            self.assertEqual(len(every), 120)
            every = {record["time_ns"]: record["fields"] for record in every}
            for per_second in (10, 59, 29, 7):
                some, read = read_recording(tenths, layout, per_second)
                self.assertEqual(read, 5 + 63 + 4, per_second)
                self.assertLess(len(some), 120, per_second)
                for record in some:
                    self.assertEqual(record["fields"], every[record["time_ns"]], (per_second, record["time_ns"]))
            # The board goes dark after two reads. A number stays for one second after the read that
            # confirmed it and a clock for 260 ms. Then the field is unknown.
            dark = root / "dark.mkv"
            write_video(dark, [ticking_board(0)] * 12 + [np.full_like(ticking_board(0), 10)] * 61)
            records, _ = read_recording(dark, layout, 10)
            for frame, record in zip(range(0, 73, 6), records, strict=True):
                fields = displays(record["fields"])
                self.assertEqual(fields["game_clock"], "12:35" if frame <= 18 else None, frame)
                self.assertEqual(fields["home_score"], 12 if frame <= 66 else None, frame)
                self.assertIsNone(fields["home_penalty_1_clock"])
            # A layout that follows the game clock's lamps, with its lamps where the drawn colon is found:
            # a board on its own cells is found at no offset.
            lamps = [[66, 16, 4, 4], [66, 36, 4, 4]]
            formats = {
                "mm:ss": {"digits": CELLS, "dots": lamps},
                "ss.t": {"digits": CELLS[:3], "dots": lamps[1:], "dark_dots": lamps[:1], "blank_digits": CELLS[3:]},
            }
            spec = {**SPEC, "clock_registration_radius": 12, "fields": {**SPEC["fields"], "game_clock": formats}}
            self.assertEqual(clock_registration(ticking_board(0), Layout.parse(spec)), ((0, 0), True))
            registered = root / "registered.json"
            registered.write_text(json.dumps(spec))

            def moved(board, shift):
                return cv2.warpAffine(board, np.float32([[1, 0, shift[0]], [0, 1, shift[1]]]), tuple(SIZE))

            def published(name, boards):
                # The away score and the game clock of each sample of a recording of these boards.
                path = root / f"{name}.mkv"
                write_video(path, boards)
                records, _ = read_recording(path, registered, 10)
                fields = [displays(record["fields"]) for record in records]
                return [record["away_score"] for record in fields], [record["game_clock"] for record in fields]

            # A read taken when the board is more than 3 pixels from where the read before found it counts
            # only for what it repeats: the camera was bumped, and the board smears. Here it repeats
            # nothing and counts for nothing: the score changes with the move, and the value before it was
            # a first read, which no read had confirmed. Moved 6 pixels across or down, its second read is
            # the first that counts and the third confirms it. Moved 2 pixels each way, the second does.
            # Each read is taken where the board is found.
            scored = ticking_board(0)
            scored[5:49, 225:249] = 10
            draw(scored, SPEC["fields"]["away_score"]["number"]["digits"][0], SYMBOLS[4])
            for shift, scores in (((6, 0), [3, 3, 3, 4]), ((0, 6), [3, 3, 3, 4]), ((2, 2), [3, 3, 4, 4])):
                boards = [ticking_board(0)] * 6 + [moved(scored, shift)] * 13
                self.assertEqual(published(f"moved-{shift[0]}-{shift[1]}", boards), (scores, ["12:35"] * 4), shift)
            # A read that does not find the game clock's lamps is taken at the layout's own cells. It counts
            # for nothing once the lamps have put the board more than 3 pixels from there, across or down.
            # The clock goes dark here, and the score changes where the layout has it. Last found 6 pixels
            # away, the board gives no value again and the first read's runs out. Last found 2 pixels away
            # each way, its reads count.
            unlit = board_image("    ", [])
            unlit[5:49, 225:249] = 10
            draw(unlit, SPEC["fields"]["away_score"]["number"]["digits"][0], SYMBOLS[4])
            clocks = ["12:35", "12:35", "12:35", None]
            for shift, scores in (((6, 0), [3, 3, 3, None]), ((0, 6), [3, 3, 3, None]), ((2, 2), [3, 3, 4, 4])):
                boards = [moved(ticking_board(0), shift)] * 6 + [unlit] * 13
                self.assertEqual(published(f"unlit-{shift[0]}-{shift[1]}", boards), (scores, clocks), shift)
            # Lamps found on their own cells say where the board is like any other place. Found 6 pixels
            # away and then on its cells, the board has moved: its first read there repeats nothing either
            # and counts for nothing, the second gives the new score and the third confirms it.
            boards = [moved(ticking_board(0), (6, 0))] * 6 + [scored] * 13
            self.assertEqual(published("returned", boards), ([3, 3, 3, 4], ["12:35"] * 4))

    def test_inspection_marks_a_row_where_it_is_read(self):
        # The upper row is drawn 5 pixels right of its boxes and 3 below them, and read there.
        layout = Layout.parse(ROWS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "inspection.png"
            inspect_image(path, rows_image(), layout)
            marked = cv2.imread(str(path))[176:352, :240]
        # The fifth field's colour: on the right edge of its first digit's box where the row is, and
        # nowhere on the left edge of the box as the layout has it.
        colour = (marked == (100, 255, 100)).all(axis=2)
        self.assertEqual(colour[69:113, 13 + 23].sum(), 44)
        self.assertEqual(colour[66:110, 8].sum(), 0)


if __name__ == "__main__":
    unittest.main()
