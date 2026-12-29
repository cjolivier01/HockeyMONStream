#!/usr/bin/env python3
"""Hold the four tables under src/libs/shifts/testdata to the script that makes them.

Each table has to be, byte for byte, what shift_reader_fixtures.py writes today. What the script cannot make
again in a test comes from the table itself and nothing else does: the two Pillow versions and the runtime
its head names, and what the released model read. Where a Pillow is installed, the column of the resize
table that such a Pillow makes is held to Pillow itself.
"""
import re
import unittest
from pathlib import Path

import shift_reader_fixtures as fixtures

try:
    import numpy as np
except ImportError:
    np = None
try:
    import PIL
    from PIL import Image
except ImportError:
    PIL = None

TABLES = Path(__file__).absolute().parent.parent / "src/libs/shifts/testdata"


def table(name):
    return (TABLES / name).read_text()


class DecodeTable(unittest.TestCase):
    def test_table_is_what_the_script_writes(self):
        self.assertEqual(table("shift_reader_decode.inc"), fixtures.decode_table())

    def test_decode(self):
        spelled = [[-20.0] * fixtures.TOKENS for _ in range(fixtures.POSITIONS)]
        spelled[0][2] = spelled[1][8] = spelled[2][0] = 9.0
        text, confidence, kept = fixtures.decode(spelled)
        self.assertEqual(text, "17")
        self.assertAlmostEqual(confidence, 1.0, places=6)
        self.assertEqual(kept, (9.0, 9.0))
        spelled[1][8] = -20.0
        spelled[1][0] = 9.0
        self.assertEqual(fixtures.decode(spelled)[0], "1")
        spelled[0][2] = float("inf")
        text, confidence, kept = fixtures.decode(spelled)
        self.assertEqual((text, confidence), ("", 0.0))
        self.assertTrue(all(value != value for value in kept))

    def test_every_case_is_far_from_a_rounding_edge(self):
        counted = 0
        for name, fill, entries, _ in fixtures.DECODE_CASES:
            logits = fixtures.decode_logits(fill, entries)
            text = fixtures.decode(logits)[0]
            if text:
                counted += 1
                self.assertGreater(fixtures.decode_margin(logits, text), fixtures.DECODE_MARGIN, name)
        self.assertEqual(len(fixtures.DECODE_CASES), 24)
        self.assertEqual(counted, 14)

    def test_literals_read_back(self):
        for value, text in ((9.5, "9.5"), (-1000.0, "-1000.0"), (3.0e38, "3e+38"), (0.25, "0.25"), (0.0, "0.0")):
            self.assertEqual(fixtures.float_literal(fixtures.to_float32(value)), text)


class StandInTable(unittest.TestCase):
    def test_table_is_what_the_script_writes(self):
        self.assertEqual(table("shift_reader_stand_in.inc"), fixtures.stand_in_table())

    def test_the_graphs_differ_as_their_names_say(self):
        reader = fixtures.stand_in_model()
        self.assertIn(b"image", reader)
        self.assertIn(b"logits", reader)
        self.assertNotIn(b"logits", fixtures.stand_in_model(output_name="answers"))
        self.assertNotIn(b"image", fixtures.stand_in_model(input_name="picture"))
        self.assertNotEqual(reader, fixtures.stand_in_model(tokens=fixtures.TOKENS - 1))
        self.assertNotEqual(reader, fixtures.stand_in_model(answers=1))
        self.assertNotEqual(reader, fixtures.stand_in_model(row=31))
        self.assertEqual(len(fixtures.STAND_INS), 6)
        self.assertEqual(len({fixtures.stand_in_model(**changes) for _, changes, _ in fixtures.STAND_INS}),
                         len(fixtures.STAND_INS))


@unittest.skipIf(np is None, "the written-out resize needs NumPy")
class ResizeTable(unittest.TestCase):
    def test_table_is_what_the_script_writes(self):
        text = table("shift_reader_resize.inc")
        versions = re.search(r"^// Pillow (\S+) made the first hash of each case, Pillow (\S+) the second\.$", text,
                             re.MULTILINE)
        self.assertIsNotNone(versions)
        newer, older = versions.groups()
        self.assertEqual(fixtures.order_of(newer), fixtures.ORDER_PILLOW)
        self.assertEqual(fixtures.order_of(older), fixtures.ORDER_HORIZONTAL)
        self.assertEqual(text, fixtures.resize_table(fixtures.resize_document(newer), fixtures.resize_document(older)))

    def test_the_two_orders(self):
        cases = re.findall(r"^SHIFT_READER_RESIZE_CASE\((\d+), (\d+), (\d+), (\d+), ([01]), (0x[0-9a-f]{16})u, "
                           r"(0x[0-9a-f]{16})u, \"([0-9a-f]+)\"\)$", table("shift_reader_resize.inc"), re.MULTILINE)
        self.assertEqual(len(cases), 152)
        differ = [case for case in cases if case[5] != case[6]]
        self.assertEqual(len(differ), 55)
        for _, _, width, height, vertical, _, _, _ in differ:
            self.assertEqual(vertical, "1")
            self.assertTrue(fixtures.vertical_first(int(width), int(height)))
        self.assertTrue(fixtures.vertical_first(140, 57))
        self.assertFalse(fixtures.vertical_first(140, 56))
        self.assertFalse(fixtures.vertical_first(70, 32))

    @unittest.skipIf(PIL is None, "Pillow is not installed")
    def test_the_installed_pillow_makes_its_column(self):
        """Pillow itself, on every picture of the table: the column a Pillow of this version makes."""
        order = fixtures.order_of(PIL.__version__)
        column = 5 if order == fixtures.ORDER_PILLOW else 6
        cases = re.findall(r"^SHIFT_READER_RESIZE_CASE\((\d+), (\d+), (\d+), (\d+), ([01]), (0x[0-9a-f]{16})u, "
                           r"(0x[0-9a-f]{16})u, \"([0-9a-f]+)\"\)$", table("shift_reader_resize.inc"), re.MULTILINE)
        self.assertEqual(len(cases), 152)
        for case in cases:
            kind, seed, width, height = (int(value) for value in case[:4])
            picture = fixtures.formula_image(kind, width, height, seed)
            made = np.asarray(Image.fromarray(picture).resize((fixtures.OUT_W, fixtures.OUT_H), Image.BICUBIC))
            self.assertEqual(f"0x{fixtures.fnv1a64(made.tobytes()):016x}", case[column], case[:4])
        print(f"Pillow {PIL.__version__} makes the column of the {'newer' if column == 5 else 'older'} order")

    def test_a_pass_rounds_to_eight_bits(self):
        blocks = fixtures.formula_image(1, 37, 29, 9)
        across = fixtures.pass_horizontal(blocks, fixtures.OUT_W)
        self.assertEqual(across.dtype, np.uint8)
        self.assertEqual(across.shape, (29, fixtures.OUT_W, 3))
        self.assertEqual(int(across.min()), 0)
        self.assertEqual(int(across.max()), 255)
        first, count, taps = fixtures.axis_coefficients(37, fixtures.OUT_W)
        for position in range(fixtures.OUT_W):
            self.assertLessEqual(abs(sum(taps[position]) - (1 << fixtures.PRECISION_BITS)), 64)
            self.assertLessEqual(first[position] + count[position], 37)


@unittest.skipIf(np is None, "drawing needs NumPy")
class SmokeTable(unittest.TestCase):
    def test_table_is_what_the_script_writes(self):
        text = table("shift_reader_smoke.inc")
        runtime = re.search(r"^//   The confidence is what (.+) gave on 4 threads;", text, re.MULTILINE)
        self.assertIsNotNone(runtime)
        reads = [(read, float(confidence)) for read, confidence in
                 re.findall(r'"([0-9]*)", ([0-9.]+)f\)$', text, re.MULTILINE)]
        self.assertEqual(len(reads), len(fixtures.SMOKE_PICTURES))
        self.assertEqual(text, fixtures.smoke_table(reads, runtime.group(1)))

    def test_every_number_is_read_as_drawn(self):
        text = table("shift_reader_smoke.inc")
        rows = re.findall(r'^SHIFT_READER_SMOKE\("([0-9]+)", .*, "([0-9]*)", ([0-9.]+)f\)$', text, re.MULTILINE)
        self.assertEqual(len(rows), 8)
        for drawn, read, confidence in rows:
            self.assertEqual(drawn, read)
            self.assertGreater(float(confidence), 0.65)

    def test_drawing(self):
        picture = fixtures.draw("1", 2, 3, (9, 8, 7), (1, 2, 3))
        self.assertEqual(picture.shape, (2 * 3 + 2 * 7, 2 * 3 + 2 * 5, 3))
        self.assertEqual(picture[0, 0].tolist(), [1, 2, 3])
        # The top row of the digit 1 is its middle dot alone.
        self.assertEqual(picture[3, 3 + 2 * 2].tolist(), [9, 8, 7])
        self.assertEqual(picture[3, 3].tolist(), [1, 2, 3])


if __name__ == "__main__":
    unittest.main()
