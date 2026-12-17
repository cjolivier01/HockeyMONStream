#!/usr/bin/env python3
import tempfile
import unittest
from pathlib import Path
from dataclasses import replace

from compare_panorama_detections import Detection, DetectorRun, compare, expected_run, read_report


class DetectorAcceptanceTest(unittest.TestCase):
    def test_raw_report_binds_pixels_and_counts(self):
        digest = "a" * 64
        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "boxes.tsv"
            row = f"frame\t0\t1\t{digest}\n"
            obj = "box\t0\t0\t0.75\t0\t0\t8\t8\n"
            header = "run-v1\tmigraphx\t" + "b" * 64 + "\t" + "c" * 64 + "\t2\t0\t0.25\t0.5\t300\t0\t-\t-\n"
            expected = DetectorRun("migraphx", "b" * 64, "c" * 64, 2, 0, .25, .5, 300, 0, None, None)
            report.write_text(header + row + obj)
            self.assertEqual(len(read_report(report, {0: digest}, expected)[0]), 1)
            with self.assertRaises(ValueError):
                read_report(report, {0: "b" * 64}, expected)
            for invalid in (row, row + row + obj, row + obj.replace("0.75", "nan"), obj):
                report.write_text(header + invalid)
                with self.assertRaises(ValueError):
                    read_report(report, {0: digest}, expected)

    def test_report_rejects_wrong_run_even_on_identical_pixels(self):
        config = {
            "pretrained-assets": [{"property": "onnx-file", "sha256": "b" * 64},
                                  {"property": "labelfile-path", "sha256": "c" * 64}],
            "property": {"network-mode": 2, "interval": 0, "batch-size": 2},
            "class-attrs-all": {"pre-cluster-threshold": .25, "nms-iou-threshold": .5, "topk": 300},
        }
        expected = expected_run(config, 1, "tensorrt")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "boxes.tsv"
            frame = "frame\t0\t0\t" + "a" * 64 + "\n"
            fields = ["run-v1", "tensorrt", "b" * 64, "c" * 64, "2", "0", ".25", ".5", "300", "1", ".2", ".5"]
            header = "\t".join(fields) + "\n"
            path.write_text(header + frame)
            self.assertEqual(read_report(path, {0: "a" * 64}, expected), {0: []})
            for key, wrong in dict(backend="migraphx", model="d" * 64, labels="e" * 64, precision=0,
                                   interval=1, confidence=.3, nms_iou=.4, topk=200, mode=0,
                                   overlap=.25, merge_iou=.75).items():
                with self.subTest(field=key), self.assertRaises(ValueError):
                    read_report(path, {0: "a" * 64}, replace(expected, **{key: wrong}))
            for bad in (frame, header + frame + header, header.replace(".25", "nan") + frame):
                path.write_text(bad)
                with self.assertRaises(ValueError):
                    read_report(path, {0: "a" * 64}, expected)
        config["property"]["network-mode"] = 0
        fp32 = expected_run(config, 1, "tensorrt")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fp32.tsv"
            fp32_header = header.replace("\t2\t0\t", "\t0\t0\t", 1)
            path.write_text(fp32_header + frame)
            with self.assertRaises(ValueError):
                read_report(path, {0: "a" * 64}, fp32)
            path.write_text(fp32_header.replace("tensorrt", "tensorrt-fp32-no-tf32") + frame)
            self.assertEqual(read_report(path, {0: "a" * 64}, fp32), {0: []})
            with self.assertRaises(ValueError):
                read_report(path, {0: "a" * 64}, expected)
            defaults = expected_run(config, 1, "tensorrt", native_fp32_defaults=True)
            with self.assertRaises(ValueError):
                read_report(path, {0: "a" * 64}, defaults)
            path.write_text(fp32_header.replace("tensorrt", "tensorrt-fp32-default-b2") + frame)
            self.assertEqual(read_report(path, {0: "a" * 64}, defaults), {0: []})
            with self.assertRaises(ValueError):
                read_report(path, {0: "a" * 64}, fp32)
            config["property"]["batch-size"] = 1
            with self.assertRaises(ValueError):
                read_report(path, {0: "a" * 64}, expected_run(config, 1, "tensorrt", native_fp32_defaults=True))
        for mode in (1, 3):
            config["property"]["network-mode"] = mode
            with self.assertRaises(ValueError):
                expected_run(config, 1, "tensorrt")
        config["property"]["network-mode"] = 2
        del config["pretrained-assets"][0]
        with self.assertRaises(ValueError):
            expected_run(config, 1, "tensorrt")

    def test_low_memory_reference_binds_batch_workspace_and_candidate_precision(self):
        config = {
            "pretrained-assets": [{"property": "onnx-file", "sha256": "b" * 64},
                                  {"property": "labelfile-path", "sha256": "c" * 64}],
            "property": {"network-mode": 0, "interval": 0},
            "class-attrs-all": {"pre-cluster-threshold": .25, "nms-iou-threshold": .5, "topk": 300},
        }
        for mode, batch in ((0, 1), (1, 2)):
            for amd_precision in (0, 2):
                with self.subTest(mode=mode, amd_precision=amd_precision):
                    config["property"]["network-mode"] = amd_precision
                    ref = expected_run(config, mode, "tensorrt", low_memory_reference=True)
                    amd = expected_run(config, mode, "migraphx")
                    self.assertEqual(ref, replace(amd, backend=f"tensorrt-low-fp16-b{batch}-ws64", precision=2))
                    self.assertEqual(amd.precision, amd_precision)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "low.tsv"
            ref = expected_run(config, 1, "tensorrt", low_memory_reference=True)
            frame = "frame\t0\t0\t" + "a" * 64 + "\n"
            header = "\t".join(("run-v1", ref.backend, ref.model, ref.labels, "2", "0", ".25", ".5", "300",
                                "1", ".2", ".5")) + "\n"
            path.write_text(header + frame)
            self.assertEqual(read_report(path, {0: "a" * 64}, ref), {0: []})
            for wrong in ("tensorrt", "tensorrt-low-fp16-b1-ws64", "tensorrt-low-fp16-b2-ws128"):
                path.write_text(header.replace(ref.backend, wrong) + frame)
                with self.assertRaises(ValueError):
                    read_report(path, {0: "a" * 64}, ref)

    def test_goalie_scope_keeps_empty_frames_and_rejects_an_absent_class(self):
        goalie = Detection("1", 0, 0, 10, 10, .8)
        player = Detection("0", 20, 0, 30, 10, .75)
        reference = {0: [goalie, player], 1: [player]}
        candidate = {0: [goalie], 1: [goalie]}
        scoped = compare(reference, candidate, .25, class_id=1)
        self.assertEqual((scoped["reference_boxes"], scoped["matched"], scoped["extra"]), (1, 1, 1))
        self.assertEqual(scoped["empty_frame_mismatches"], 1)
        self.assertFalse(scoped["passed"])
        self.assertTrue(compare(reference, reference, .25, class_id=1)["passed"])
        self.assertFalse(compare(reference, reference, .25, class_id=2)["passed"])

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
