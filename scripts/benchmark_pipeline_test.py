#!/usr/bin/env python3
import io
import re
import unittest

from rich.console import Console

import benchmark_pipeline as pipeline

DETECTION = [pipeline.stage("DEC", "nvidia", count=2), pipeline.stage("STITCH", "nvidia"),
             pipeline.stage("DETECT", "nvidia", "hockey-roles · FP16", role="measured")]
BASELINE = DETECTION[:2] + [pipeline.stage("DETECT", "nvidia", role="off")]


def drawn(renderable, color=False, width=120):
    stream = io.StringIO()
    Console(file=stream, force_terminal=color, color_system="standard" if color else None, no_color=not color,
            width=width).print(renderable)
    return stream.getvalue()


class PipelineTest(unittest.TestCase):
    def test_a_stage_names_its_engine_per_backend(self):
        self.assertEqual((DETECTION[0].label, DETECTION[0].note), ("DEC ×2", "NVDEC"))
        self.assertEqual(DETECTION[2].note, "TensorRT · hockey-roles · FP16")
        self.assertEqual(pipeline.stage("DEC", "amd").note, "VA-API")
        self.assertEqual(pipeline.stage("STITCH", "amd", "Alpha · minimize on").note, "HIP · Alpha · minimize on")
        self.assertEqual(pipeline.stage("DETECT", "amd").note, "MIGraphX")
        self.assertEqual(pipeline.stage("DETECT", "amd", "anything", role="off").note, "off")
        self.assertEqual(pipeline.stage("DEC", "other", count=3).label, "DEC ×3")

    def test_stages_a_benchmark_has_no_part_in_are_named(self):
        self.assertEqual(pipeline.not_run(DETECTION), ["TRACK", "CROP", "ENC"])
        self.assertEqual(pipeline.not_run(BASELINE), ["TRACK", "CROP", "ENC"])  # Off is still this benchmark's.
        self.assertEqual(pipeline.not_run(DETECTION[:1]), ["STITCH", "DETECT", "TRACK", "CROP", "ENC"])
        self.assertEqual(pipeline.not_run([pipeline.stage(name, "nvidia") for name in pipeline.STAGES]), [])

    def test_one_line_brackets_the_measured_stage_and_names_it_when_off(self):
        self.assertEqual(pipeline.line(DETECTION).plain,
                         "DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ [DETECT (TensorRT · hockey-roles · FP16)] ━▶ discard"
                         " · not run: TRACK, CROP, ENC")
        # Switched off, the stage leaves the chain and is still named: it is the benchmark's own.
        self.assertEqual(pipeline.line(BASELINE).plain,
                         "DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ discard · off: DETECT · not run: TRACK, CROP, ENC")
        self.assertEqual(pipeline.line(DETECTION[:2], "INT8 sample stills").plain,
                         "DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ INT8 sample stills · not run: DETECT, TRACK, CROP, ENC")
        everything = [pipeline.stage(name, "nvidia") for name in pipeline.STAGES]
        self.assertTrue(pipeline.line(everything).plain.endswith("ENC ━▶ discard"))
        # A stream without the arrow's characters gets ASCII ones.
        for encoding in ("latin-1", "ascii", "no-such-encoding", None):
            text = pipeline.line(DETECTION, encoding=encoding).plain
            self.assertEqual(text, "DEC x2 (NVDEC) -> STITCH (CUDA) -> [DETECT (TensorRT, hockey-roles, FP16)] -> "
                                   "discard, not run: TRACK, CROP, ENC")
            text.encode("ascii")
            self.assertEqual(pipeline.line(BASELINE, encoding=encoding).plain,
                             "DEC x2 (NVDEC) -> STITCH (CUDA) -> discard, off: DETECT, not run: TRACK, CROP, ENC")
        self.assertIn("━▶", pipeline.line(DETECTION, encoding="UTF-8").plain)
        self.assertEqual(pipeline.marks("utf-8"), ("━▶", " · ", "×"))
        self.assertEqual(pipeline.marks("cp1252"), ("->", ", ", "x"))

    def test_the_measured_stage_has_a_colour_of_its_own(self):
        colours = {name: re.search(r"\033\[([\d;]+)m[\[]?" + name, drawn(pipeline.line(DETECTION), color=True))[1]
                   for name in ("DEC", "STITCH", "DETECT")}
        self.assertEqual(colours["DEC"], colours["STITCH"])
        self.assertNotEqual(colours["DETECT"], colours["DEC"])
        self.assertNotIn("\033", drawn(pipeline.line(DETECTION)))

    def test_diagram_draws_a_box_per_stage_and_keeps_an_off_stage_in_its_place(self):
        text = drawn(pipeline.diagram(DETECTION))
        lines = text.splitlines()
        self.assertEqual(len(lines), 5)
        self.assertRegex(lines[1], r"│ DEC ×2 │ ━▶ │ STITCH │ ━▶ ┃ +DETECT +┃ ━▶ discard")
        self.assertRegex(lines[2], r"│ NVDEC  │    │  CUDA  │    ┃ TensorRT · hockey-roles · FP16 ┃")
        self.assertEqual(lines[4], "not run: TRACK, CROP, ENC")
        # The measured stage's box is drawn heavier than the others, with or without colour.
        self.assertEqual((lines[0].count("╭"), lines[0].count("┏")), (2, 1))
        off = drawn(pipeline.diagram(BASELINE)).splitlines()
        self.assertRegex(off[1], r"│ DEC ×2 │ ━▶ │ STITCH │ ━▶ │ DETECT │ ━▶ discard")
        self.assertRegex(off[2], r"│ NVDEC  │    │  CUDA  │    │  off   │")
        self.assertEqual((off[0].count("╭"), off[0].count("┏")), (3, 0))
        # In colour the off stage is dimmed and the measured one is not the others' colour.
        coloured = drawn(pipeline.diagram(BASELINE), color=True)
        self.assertRegex(coloured, r"\033\[2m[^\033]*DETECT")
        self.assertRegex(drawn(pipeline.diagram(DETECTION), color=True), r"\033\[1;35m[^\033]*DETECT")
        self.assertRegex(drawn(pipeline.diagram(DETECTION), color=True), r"\033\[1;36m[^\033]*STITCH")
        # A benchmark that runs every Program stage has nothing to list underneath.
        everything = [pipeline.stage(name, "nvidia") for name in pipeline.STAGES]
        self.assertNotIn("not run", drawn(pipeline.diagram(everything), width=200))

    def test_diagram_falls_back_to_the_line_where_boxes_do_not_fit(self):
        narrow = drawn(pipeline.diagram(DETECTION, width=60), width=200)
        self.assertEqual(narrow.strip(), pipeline.line(DETECTION).plain)
        self.assertIn("┏", drawn(pipeline.diagram(DETECTION, width=80)))
        self.assertIn("┏", drawn(pipeline.diagram(DETECTION, width=None)))
        # The boxes of this pipeline are 73 columns wide with their sink: they are drawn where
        # they fit to the column, and the estimate is the width they really take.
        boxes = drawn(pipeline.diagram(DETECTION, width=73), width=73).splitlines()
        self.assertEqual((max(len(row.rstrip()) for row in boxes[:4]), boxes[1].rstrip()[-7:]), (73, "discard"))
        self.assertEqual(drawn(pipeline.diagram(DETECTION, width=72), width=200).strip(), pipeline.line(DETECTION).plain)
        # A longer sink needs its own room.
        stills = "INT8 sample stills"
        self.assertIn("╭", drawn(pipeline.diagram(DETECTION[:2], stills, width=46), width=46))
        self.assertEqual(drawn(pipeline.diagram(DETECTION[:2], stills, width=45), width=200).strip(),
                         pipeline.line(DETECTION[:2], stills).plain)
        # The fallback keeps the stream's encoding and names a stage that is off.
        self.assertEqual(drawn(pipeline.diagram(BASELINE, width=30, encoding="ascii"), width=200).strip(),
                         "DEC x2 (NVDEC) -> STITCH (CUDA) -> discard, off: DETECT, not run: TRACK, CROP, ENC")

    def test_diagram_draws_ascii_arrows_on_a_stream_without_the_arrow(self):
        for encoding in ("latin-1", "ascii", None):
            text = drawn(pipeline.diagram(DETECTION, encoding=encoding))
            self.assertNotIn("━▶", text)
            self.assertNotIn("×", text)
            self.assertRegex(text.splitlines()[1], r"DEC x2 . -> . STITCH . -> . +DETECT +. -> discard")
            self.assertIn("TensorRT, hockey-roles, FP16", text)
        self.assertIn("━▶", drawn(pipeline.diagram(DETECTION, encoding="utf-8")))


if __name__ == "__main__":
    unittest.main()
