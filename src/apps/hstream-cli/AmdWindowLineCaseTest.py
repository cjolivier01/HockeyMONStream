"""The cases of the main window's lines on a stand-in program: no GPU, no game's recording and no desktop.

AmdWindowLineCases.py is what says, on real hardware, that a line the desktop's main window writes for a
calibrated game plays, by the AMD launcher and by the one application in its own role, and that the
application refuses a line whose synchronization method or stitch precision would make its configurator
calibrate the game again. This holds the cases themselves: to a program that takes each line as each of the
two does (AmdWindowLineStandIn.py), which every case has to accept in both roles, and to the same program
doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.
"""

import contextlib
from fractions import Fraction
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import sys
import tempfile

RATE = Fraction(60000, 1001)
# The stand-in's recording from a launch's start, and its clock: a pair every 2 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "pairs": 1500, "pace": 0.002}
START = "3"
# The frame the twin's rink mask keeps, by its name in the game's store.
KEPT = "c" * 64


def cases():
    spec = importlib.util.spec_from_file_location("window_cases", Path(__file__).with_name("AmdWindowLineCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def baseline():
    """The repository's baseline, among this test's data."""
    here = Path(__file__).resolve()
    for root in [Path(os.environ.get("TEST_SRCDIR", "")) / os.environ.get("TEST_WORKSPACE", "_main"), *here.parents]:
        path = root / "configs" / "baseline.yaml"
        if path.is_file():
            return path
    raise AssertionError("the baseline is not among the test's data")


def program(directory, name, application, structural, fault=None, mode=None):
    """A launcher for the stand-in in one role, with one fault or none; `mode` makes it the finalizer."""
    told = dict(RECORDING, application=application, fault=fault, structural=str(structural))
    path = directory / name
    path.write_text("#!/bin/sh\nWINDOW_LINE_STAND_IN={} exec {} -B {} {}\"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdWindowLineStandIn.py"))), (mode + " ") if mode else ""))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="window-line-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases and the stand-in read it: settings with the game's own method and a
        # reference that is not the baseline's, a rink mask of a selected time that keeps its frame at ten bits,
        # an inventory and artifacts.
        state = scratch / "games" / "twin" / "_hockeymon"
        (state / "rink-mask-input" / KEPT).mkdir(parents=True)
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n"
            "stitching: {sync_method: audio, stitch_frame_time: '00:04:30'}\n"
            "rink:\n  mask_frame: {selection: '-00:00:01', input_id: " + KEPT + "}\n"
            "hstream_ui:\n  camera_controls: {Zoom_In_Aggressiveness: 100}\n"
            "  stitching_calibration: {status: complete, rink_mask_status: complete}\n")
        (state / "rink-mask-input" / KEPT / "manifest.yaml").write_text("version: 1\nformat: half4-bits\n")
        (state / "manifest.json").write_text("{}\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_canvas_provenance",
                     "stitching_generation_id", "rink_mask_0.png"):
            (state / name).write_text(name + "\n")
        (scratch / "games" / "twin" / "a.mp4").write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HM_CONFIG_ROOT",
                     "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"):
            os.environ.pop(name, None)
        structural = scratch / "configs" / "ds_hockey_app_config.yaml"
        structural.parent.mkdir()
        structural.write_text("application: {}\n")
        shutil.copy(baseline(), structural.parent / "baseline.yaml")
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, finalizer_fault=None):
            count[0] += 1
            role = "one" if application else "launcher"
            tag = "%s-%s-%d" % (role, fault or finalizer_fault or "plays", count[0])
            context = module.rest.Context(
                program(programs, tag, application, structural, fault), application, "twin", START,
                scratch / ("run-%d" % count[0]), rate=RATE, patience=60, structural=structural,
                finalizer=program(programs, tag + "-finalizer", application, structural, finalizer_fault, "--finalize"))
            context.answers_of_the_window = module.ANSWERS[context.role]
            # The cases print one line a launch; a twin's are not this test's output.
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(context, case)

        def accepted(case, application, what):
            try:
                play(case, application)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:900]))

        def refused(fault, case, application, *named, **more):
            role = "the one application" if application else "the launcher"
            try:
                # A refused run is printed whole by its case: not here, where it is expected.
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:600]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault or more, role, case))

        # A program that takes the window's lines as each of the two does is accepted by every case.
        for case in module.CASES:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 9, "nine cases")

        # The lines the cases build are the window's for the twin's game: the game's own method, its reference
        # behind the method's word on Program's line and left out of the stitched line, the older control's
        # value, and the kept frame's precision read.
        context = module.rest.Context(
            program(programs, "read", True, structural), True, "twin", START, scratch / "read", rate=RATE,
            structural=structural)
        line = module.Line(context, "read")
        words = line.words(line.play())
        at = words.index("--options=stitching.sync_method=audio")
        expect(words[at + 1] == "--stitch-frame-time=00:04:30",
               "the game's reference stands behind the method: %s" % words)
        expect("--start-time=00:00:03" in words and "--options=rink.camera.zoom_in_aggressiveness=100" in words,
               "the start as the window writes it, and the older control's value: %s" % words)
        stitched = line.words(line.play(calibration_mode=True))
        expect(not any(word.startswith("--stitch-frame-time=") for word in stitched) and "--show" not in stitched
               and not any("pipeline.hmstitcher.show" in word for word in stitched),
               "the stitched line without its reference and without what is held back: %s" % stitched)
        expect(line.kept == "half4-bits" and line.method == "audio", "the kept frame and the method are read")
        environment = line.environment(line.play())
        expect(environment["HSTREAM_AMD_PREVIEW_OFFSCREEN"] == "1"
               and environment["HSTREAM_PROJECTION_CROP_FLOW"] == "1"
               and environment["HM_CONFIG_ROOT"] == str(structural.parent) and "ALSA_CONFIG_PATH" in environment
               and environment["HSTREAM_UI_PREVIEW_RINK_MAP"] == "1",
               "the window's environment, with no window to draw into: %s" % sorted(environment))
        expect(module.window_time("3") == "00:00:03" and module.window_time("3725.25") == "01:02:05.250",
               "a start as the window writes one")
        line.case.close()

        both = (False, True)
        for fault, case, roles, named in (
                # A line that plays.
                ("status", "nothing", both, ("the status",)),
                ("status", "default_play", both, ("the status",)),
                ("gap", "nothing", both, ("the pairs",)),
                ("late_first", "render_off", both, ("the first pair",)),
                ("last_other_count", "nothing", both, ("the last record",)),
                ("claim_left", "nothing", both, ("claimed",)),
                ("writes_an_artifact", "nothing", both, ("an artifact of the calibration changed",)),
                ("never_ready", "stitched", both, ("the preview's first picture",)),
                ("other_request", "default_play", both, ("the preview's first picture",)),
                ("ready_twice", "stitched", both, ("the preview's first picture",)),
                ("ready_unshown", "render_off", both, ("a channel that is not shown said a picture",)),
                ("refuses_all", "default_play", both, ("the line was refused",)),
                ("refuses_all", "stitched", both, ("the line was refused",)),
                ("refuses_all", "exports_alone", both, ("the line was refused",)),
                # A line the application refuses and the launcher plays.
                ("launcher_refuses", "another_method", (False,), ("the line was refused",)),
                ("launcher_refuses", "another_precision", (False,), ("the line was refused",)),
                ("method_plays", "another_method", (True,), ("the status of a refused launch",)),
                ("method_words", "another_method", (True,), ("the refusal",)),
                ("method_status", "another_method", (True,), ("the status of a refused launch",)),
                ("method_claims", "another_method", (True,), ("claimed, or a process is left",)),
                ("method_writes", "another_method", (True,), ("the refused launch changed the game",)),
                ("method_makes", "another_method", (True,), ("a refused launch made its output directory",)),
                ("precision_plays", "another_precision", (True,), ("the status of a refused launch",)),
                ("precision_words", "another_precision", (True,), ("the refusal",)),
                ("precision_writes", "another_precision", (True,), ("the refused launch changed the game",)),
                # The box moved to the kept frame's own precision is opened by both.
                ("refuses_moved", "moved_precision", both, ("the line was refused",)),
                # The stitched archive under the window's structural file: the launcher ends the launch for the
                # filter, and the application plays.
                ("filter_plays", "paced_exports", (False,), ("the status of a launch that ends for the filter",)),
                ("filter_status", "paced_exports", (False,), ("the status of a launch that ends for the filter",)),
                ("filter_words", "paced_exports", (False,), ("the program's words for the filter",)),
                ("filter_pair", "paced_exports", (False,), ("a pair was played",)),
                ("filter_claim_left", "paced_exports", (False,), ("claimed, or a process is left",)),
                ("filter_writes", "paced_exports", (False,), ("an artifact of the calibration changed",)),
                ("filter_by_the_application", "paced_exports", (True,), ("the status",))):
            for application in roles:
                refused(fault, case, application, *named)
        # What the finalizer of a managed run does wrong.
        for fault, case, named in (
                ("receipt_state", "default_play", ("the receipt",)),
                ("work_left", "exports_alone", ("the receipt",)),
                ("receipt_kind", "default_play", ("the receipt's kind",)),
                ("no_recording", "default_play", ("the recording",)),
                ("no_sidecar", "exports_alone", ("a sidecar an archive",)),
                ("archive_missing", "exports_alone", ("the archives",))):
            for application in both:
                refused(None, case, application, *named, finalizer_fault=fault)

    print("%d cases played" % count[0], flush=True)
    if failures:
        print("%d FAILED" % len(failures), flush=True)
        return 1
    print("every expectation of the window's lines' cases holds against the stand-in", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
