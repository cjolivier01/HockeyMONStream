#!/usr/bin/env python3
import tempfile
import unittest
from pathlib import Path

from compare_panorama_detections import Detection, compare, read_report


class DetectorAcceptanceTest(unittest.TestCase):
    def test_raw_report_binds_pixels_and_counts(self):
        digest = "a" * 64
        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "boxes.tsv"
            row = f"frame\t0\t1\t{digest}\n"
            obj = "box\t0\t0\t0.75\t0\t0\t8\t8\n"
            report.write_text(row + obj)
            self.assertEqual(len(read_report(report, {0: digest})[0]), 1)
            with self.assertRaises(ValueError):
                read_report(report, {0: "b" * 64})
            for invalid in (row, row + row + obj, row + obj.replace("0.75", "nan"), obj):
                report.write_text(invalid)
                with self.assertRaises(ValueError):
                    read_report(report, {0: digest})

    def test_pooled_tolerance_and_unmatched_limits(self):
        boxes = [Detection("0", i * 20, 0, i * 20 + 10, 10, .75) for i in range(100)]
        def passed(candidate):
            return compare({0: boxes, 1: []}, {0: candidate, 1: []}, .25)["passed"]
        self.assertTrue(passed(boxes))
        self.assertFalse(passed(boxes[:-1]))  # One missing box is far above threshold.
        near = Detection("0", 2500, 0, 2510, 10, .26)
        self.assertTrue(passed(boxes + [near]))
        self.assertFalse(passed(boxes + [near, near]))
        self.assertFalse(compare({0: boxes, 1: []}, {0: boxes, 1: [near]}, .25)["passed"])
        displaced = [Detection("0", b.left + 1, 0, b.right + 1, 10, .75) for b in boxes]
        self.assertTrue(passed(displaced[:1] + boxes[1:]))
        self.assertFalse(passed(displaced[:2] + boxes[2:]))
        self.assertFalse(passed([Detection("1", 0, 0, 10, 10, .75)] + boxes[1:]))


if __name__ == "__main__":
    unittest.main()
