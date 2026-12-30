"""The lifecycle harness's Program cases into the sink that discards, on a stand-in program: no GPU and no
recording.

`program_fake_case` is what says that Program of a saved game into `FAKE` played, on real hardware: for the AMD
launcher, and for the one application held to the launcher under one compiled detector. This holds the cases
themselves: to a program that plays as the two do (AmdProgramFakeStandIn.py), which every case has to accept
in both roles, and to the same program doing one thing wrong, which the case named beside each fault has to
refuse. The stand-in's numbers depend on the bytes of the compiled detector it loaded, so the two roles agree
only because both ask the model cache for one key, and the application finds what the launcher compiled.
"""

from fractions import Fraction
import importlib.util
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

RATE = Fraction(60000, 1001)
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2000, "pace": 0.003}
START = "3"
# The name both programs give their compiled detector in the model cache, and another.
KEY, ANOTHER_KEY = "a" * 64, "b" * 64


def harness():
    spec = importlib.util.spec_from_file_location(
        "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, key=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault, key=key or KEY,
                schema=str(Path("src/libs/recording/schema.sql").resolve()))
    path = directory / name
    path.write_text("#!/bin/sh\nPROGRAM_FAKE_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdProgramFakeStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    lifecycle = harness()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="program-fake-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings, an inventory, the two journals, artifacts.
        state = scratch / "games" / "twin" / "_hockeymon"
        state.mkdir(parents=True)
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n"
            "hstream_ui:\n  stitching_calibration:\n    status: complete\n    rink_mask_status: complete\n")
        (state / "manifest.json").write_text("{}\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_canvas_provenance",
                     "stitching_generation_id", "rink_mask_0.png", "s.png"):
            (state / name).write_text(name + "\n")
        (scratch / "games" / "twin" / "a.mp4").write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        os.environ.pop("HSTREAM_AMD_TEST_MODEL_CACHE", None)
        programs = scratch / "programs"
        programs.mkdir()
        launcher = program(programs, "launcher", application=False)
        one = program(programs, "one", application=True)
        count = [0]

        def play(case, cli, against=None):
            count[0] += 1
            lifecycle.program_fake_case(cli, "twin", START, scratch / f"run-{count[0]}", case, launcher=against,
                                        rate=RATE)

        def accepted(case, cli, against, what):
            try:
                play(case, cli, against)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {str(refused)[:600]}")

        def refused(case, cli, against, what, *named):
            try:
                play(case, cli, against)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named), f"{what}: {case} refuses it for {named}: {said[:400]}")
            else:
                expect(False, f"{what}: {case} refuses it")

        # A program that plays as Program does is accepted by every case, in both roles. In the application's
        # role the two programs name their detector by one key, and the application finds the launcher's.
        for case in lifecycle.PROGRAM_FAKE_CASES:
            accepted(case, launcher, None, "the launcher's role")
            accepted(case, one, launcher, "the one application's role")
        expect(len(lifecycle.PROGRAM_FAKE_CASES) == 3, "three cases")

        # One thing wrong, in the launcher's role: the case named refuses it, for the reason named.
        bounded, quit = "program_fake_bounded", "program_fake_quit"
        for fault, case, named in (
                ("one_more", bounded, ("121",)),
                ("gap", bounded, ()),
                ("complete_wrong", bounded, ("HSTREAM_AMD_COMPLETE frames=121",)),
                ("no_complete", bounded, ()),
                ("track", bounded, ("track-observations=124",)),
                ("status", bounded, ("3",)),
                ("error_line", bounded, ()),
                ("miopen_error", bounded, ("MIOpen could not keep its kernels",)),
                ("claim_left", bounded, ("claimed",)),
                ("artifact", bounded, ("an artifact of the calibration changed", "hm_project.pto")),
                ("stranger", quit, ("changed in the game", "left-behind.txt")),
                ("tracker_file", bounded, ("changed in the game", "hstream-runtime")),
                ("leaves_a_process", bounded, ("a process is left",)),
                ("no_recording", bounded, ("the recordings",)),
                ("two_recordings", bounded, ("the recordings",)),
                ("incomplete", bounded, ("the recording's run",)),
                ("outcome", quit, ("the recording's run", "failed")),
                ("fewer_samples", bounded, ("the samples",)),
                ("sample_time", bounded, ("the samples' times",)),
                ("no_program_rectangle", bounded, ("the program rectangles",)),
                ("no_tracks", bounded, ("no track in the recording",))):
            refused(case, program(programs, "launcher-" + fault, False, fault), None, fault, *named)
        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted(quit, program(programs, "launcher-one_more-quit", False, "one_more"), None, "one pair more, unbounded")

        # One thing wrong in the one application's role, beside a launcher that plays.
        against = "the one application's recording against the launcher's"
        for fault, case, named in (
                ("calibration_record", bounded, ("a calibration's record",)),
                ("rectangle", bounded, (against, "program:")),
                ("detection", bounded, (against, "detections:")),
                ("sample_time", bounded, ("the samples' times",)),
                ("compiles_its_own", bounded, ("the application's detector was not the launcher's compiled one",)),
                ("one_more", bounded, ()),
                ("stranger", bounded, ("changed in the game",))):
            refused(case, program(programs, "one-" + fault, True, fault), launcher, fault, *named)
        # An application that names its detector by a key of its own compiles its own: every case refuses it,
        # a stopped run's too, which compares no recording.
        for case in lifecycle.PROGRAM_FAKE_CASES:
            refused(case, program(programs, "one-own-key-" + case, True, key=ANOTHER_KEY), launcher,
                    "a key of the application's own", "the application's detector was not the launcher's compiled one",
                    ANOTHER_KEY)
        # Two recordings that hold one run are a recording and its copy, which say equal of anything: the
        # comparison refuses them, and the case with it.
        refused(bounded, program(programs, "one-same_run", True, "same_run"),
                program(programs, "launcher-same_run", False, "same_run"), "same_run", against, "hold one run")
        # A stopped run is not compared: the two programs stop at pairs of their own.
        accepted(quit, program(programs, "one-rectangle-quit", True, "rectangle"), launcher,
                 "a rectangle off in a run that is stopped")
        # A case that is none.
        refused("program_fake_none", launcher, None, "no such case", "no such case")

        # The launch a side would refuse, refused before the game is claimed: the one application's fourth
        # case.
        def turned_down(cli, what, *named):
            count[0] += 1
            try:
                lifecycle.program_fake_refused_case(cli, "twin", START, scratch / f"run-{count[0]}")
            except AssertionError as error:
                said = str(error)
                expect(bool(named) and all(word in said for word in named),
                       f"{what}: the refused launch's case refuses it for {named}: {said[:300]}")
            else:
                expect(not named, f"{what}: the refused launch's case refuses it")

        turned_down(one, "a program that refuses the launch before the game is claimed")
        for fault, named in (("refused_plays", ("the status", "0")),
                             ("refused_late", ("the status", "13")),
                             ("refused_status", ("the status", "0")),
                             ("refused_silent", ("the refusal's words",)),
                             ("refused_asks_cache", ("the model cache was asked",)),
                             ("refused_claim", ("claimed",)),
                             ("refused_stranger", ("changed in the game", "left-behind.txt"))):
            turned_down(program(programs, "one-" + fault, True, fault), fault, *named)

        # The game the application's configurator invalidates, on Program's line: the fifth case.
        def stale(cli, what, *named):
            count[0] += 1
            try:
                run = scratch / f"run-{count[0]}"
                lifecycle.stitched_playback_stale_case(
                    cli, "twin", START, run, "program_fake_stale", stage=(),
                    extra=(lifecycle.PROGRAM_FAKE_DETECTOR,
                           "--options=runtime.amd.model_cache.directory=" + str(lifecycle.program_fake_cache(run))))
            except AssertionError as error:
                said = str(error)
                expect(bool(named) and all(word in said for word in named),
                       f"{what}: the stale game's case refuses it for {named}: {said[:300]}")
            else:
                expect(not named, f"{what}: the stale game's case refuses it")

        stale(one, "a program that invalidates the game and whose calibration then ends")
        stale(program(programs, "one-stale_plays", True, "stale_plays"), "stale_plays", "the status", "0")
        stale(program(programs, "one-stale_asks_cache", True, "stale_asks_cache"), "stale_asks_cache",
              "the model cache was asked")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
