"""The lifecycle harness's stitched playback case, on a stand-in program: no GPU and no recording.

`stitched_playback_case` is what says that a stitched playback of a saved game into the sink that discards
played, on real hardware: for the AMD launcher, and for the one application held to the launcher. This holds
the case itself: to a program that plays as the two do (AmdStitchedPlaybackStandIn.py), which every case has
to accept in both roles, and to the same program doing one thing wrong, which the case named beside each
fault has to refuse.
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
# The recording: its pair 0 a little after nought, thirty-odd seconds of pairs.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2000, "pace": 0.003}
START = "3"


def harness():
    spec = importlib.util.spec_from_file_location(
        "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault)
    path = directory / name
    path.write_text("#!/bin/sh\nSTITCHED_PLAYBACK_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdStitchedPlaybackStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    lifecycle = harness()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="stitched-playback-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the case reads it: settings, an inventory, the two journals, artifacts.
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
        programs = scratch / "programs"
        programs.mkdir()
        launcher = program(programs, "launcher", application=False)
        one = program(programs, "one", application=True)
        count = [0]

        def play(case, cli, against=None):
            count[0] += 1
            lifecycle.stitched_playback_case(
                cli, "twin", START, scratch / f"run-{count[0]}", case, launcher=against, rate=RATE,
                line_end_after=0.8)

        def accepted(case, cli, against, what):
            try:
                play(case, cli, against)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {refused}")

        def refused(case, cli, against, what, *named):
            try:
                play(case, cli, against)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named), f"{what}: {case} refuses it for {named}: {said[:300]}")
            else:
                expect(False, f"{what}: {case} refuses it")

        # A program that plays as a playback does is accepted by every case, in both roles.
        for case in lifecycle.STITCHED_PLAYBACK_CASES:
            accepted(case, launcher, None, "the launcher's role")
            accepted(case, one, launcher, "the one application's role")
        expect(len(lifecycle.STITCHED_PLAYBACK_CASES) == 8, "eight cases")

        # One thing wrong, in the launcher's role: the case named refuses it, for the reason named.
        bounded, quit = "stitched_playback_bounded", "stitched_playback_quit"
        for fault, case, named in (
                ("one_more", bounded, ("17",)),
                ("one_less", bounded, ("15",)),
                ("one_more", "stitched_playback_one", ()),
                ("one_more", "stitched_playback_whole_periods", ()),
                ("one_more", "stitched_playback_clip", ()),
                ("gap", bounded, ()),
                ("complete_wrong", bounded, ("HSTREAM_AMD_COMPLETE frames=17",)),
                ("no_complete", bounded, ()),
                ("two_complete", quit, ()),
                ("track", bounded, ("track-observations=5",)),
                ("status", bounded, ("3",)),
                ("error_line", bounded, ()),
                ("first_late", bounded, ()),
                ("first_late", "stitched_playback_source_end", ()),
                ("period", bounded, ()),
                ("claim_left", bounded, ("claimed",)),
                ("artifact", bounded, ("an artifact of the calibration changed", "hm_project.pto")),
                ("stranger", quit, ("changed in the game", "left-behind.txt")),
                ("ends_at_q", "stitched_playback_quit_split", ("no pair between the q and its line's end",)),
                ("leaves_a_process", bounded, ("a process is left",)),
                ("clip_no_reason", "stitched_playback_clip", ()),
                ("reason_always", bounded, ("HSTREAM_CLIP_RESULT",))):
            refused(case, program(programs, "launcher-" + fault, False, fault), None, fault, *named)
        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted(quit, program(programs, "launcher-one_more-quit", False, "one_more"), None, "one pair more, unbounded")
        accepted(bounded, program(programs, "launcher-ends_at_q-bounded", False, "ends_at_q"), None,
                 "a q taken at once, in a run that is sent none")

        # One thing wrong in the one application's role, beside a launcher that plays.
        for fault, case, named in (
                ("no_mode", bounded, ("HSTREAM_PIPELINE_MODE",)),
                ("no_bound_line", bounded, ()),
                ("calibration_record", bounded, ("a calibration's record",)),
                ("shifted", bounded, ("the one application against the launcher",)),
                ("one_more", bounded, ()),
                ("stranger", bounded, ("changed in the game",))):
            refused(case, program(programs, "one-" + fault, True, fault), launcher, fault, *named)
        # And a launcher that is wrong beside an application that plays is refused too.
        refused(bounded, one, program(programs, "launcher-shifted", False, "shifted"), "a launcher half a period off",
                "the one application against the launcher")

        # The settings as another document, written by the application's role.
        changing = programs / "one-settings"
        changing.write_text("#!/bin/sh\necho 'changed: true' >> \"$HM_GAME_DIR/twin/_hockeymon/config.yaml\"\n"
                            f"exec {shlex.quote(one)} \"$@\"\n")
        changing.chmod(0o755)
        refused(bounded, str(changing), launcher, "settings changed", "the settings are another document")
        # The launcher's role may change them.
        changing_launcher = programs / "launcher-settings"
        changing_launcher.write_text(
            "#!/bin/sh\necho 'changed: true' >> \"$HM_GAME_DIR/twin/_hockeymon/config.yaml\"\n"
            f"exec {shlex.quote(launcher)} \"$@\"\n")
        changing_launcher.chmod(0o755)
        accepted(bounded, str(changing_launcher), None, "the launcher's role changes the settings")

        # A case that is none.
        refused("stitched_playback_none", launcher, None, "no such case", "no such case")

        # The game the application's configurator invalidates: the one application's ninth case.
        def stale(cli, what, *named):
            count[0] += 1
            try:
                lifecycle.stitched_playback_stale_case(cli, "twin", START, scratch / f"run-{count[0]}")
            except AssertionError as error:
                said = str(error)
                expect(bool(named) and all(word in said for word in named),
                       f"{what}: the stale game's case refuses it for {named}: {said[:300]}")
            else:
                expect(not named, f"{what}: the stale game's case refuses it")

        stale(one, "a program that invalidates the game and refuses the calibration")
        for fault, named in (("stale_plays", ("the status", "0")),
                             ("stale_status", ("the status", "3")),
                             ("stale_silent", ("the refusal's words",)),
                             ("stale_claim", ("claimed",)),
                             ("stale_keeps_mask", ("gone from the game",)),
                             ("stale_stranger", ("new in the game", "left-behind.txt")),
                             ("stale_other_key", ("a key of the settings", "changed")),
                             ("stale_complete", ("the saved calibration's state", "complete"))):
            stale(program(programs, "one-" + fault, True, fault), fault, *named)

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
