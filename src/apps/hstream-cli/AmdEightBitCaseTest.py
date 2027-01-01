"""The eight-bit cases on a stand-in program: no GPU, no game's recording.

AmdEightBitCases.py is what says, on real hardware, that a game the application's configurator resolves to an
eight-bit stitch is played by the AMD launcher at ten bits and by the one application at eight, with the same
pairs, and what each does with the frame the game's rink mask keeps. This holds the cases themselves: to a
program that takes each line as each of the two does (AmdEightBitStandIn.py), which every case has to accept
in both roles and for both ways a game comes to eight bits, and to the same program doing one thing wrong,
which the case named beside each fault has to refuse, for the reason named.
"""

import contextlib
from fractions import Fraction
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

RATE = Fraction(60000, 1001)
# The stand-in's recording: a pair every 2 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "pace": 0.002}
START = "3"


def cases():
    spec = importlib.util.spec_from_file_location("eight_bit_cases", Path(__file__).with_name("AmdEightBitCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, camera_bits, fault=None):
    """A launcher for the stand-in in one role, with the depth of the game's cameras and one fault or none."""
    told = dict(RECORDING, application=application, camera_bits=camera_bits, fault=fault)
    path = directory / name
    path.write_text("#!/bin/sh\nEIGHT_BIT_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdEightBitStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def stream(path):
    """The stand-in's archive is a text: what a whole one says of itself."""
    told = json.loads(Path(path).read_text())
    assert told.get("whole"), ("the archive is not whole", str(path))
    return dict(frames=told["frames"], codec=told["codec"], pix_fmt=told["pix_fmt"])


def main():
    module = cases()
    lists = module.lists()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    pace = lists.Pace(quiet=0.3, end_wait=2.0, patience=30)
    with tempfile.TemporaryDirectory(prefix="eight-bit-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings that name the frame the rink mask keeps, the
        # store with that frame at ten bits, an inventory, the two journals, artifacts.
        state = scratch / "games" / "twin" / "_hockeymon"
        state.mkdir(parents=True)
        manifest = "version: 1\nformat: half4-bits\npayload: {bytes: 8, sha256: '%s'}\n" % ("0" * 64)
        kept = hashlib.sha256(manifest.encode()).hexdigest()
        (state / "rink-mask-input" / kept).mkdir(parents=True)
        (state / "rink-mask-input" / kept / "manifest.yaml").write_text(manifest)
        (state / "rink-mask-input" / kept / "input.tiff").write_bytes(b"a frame\n")
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n"
            "hstream_ui:\n  stitching_calibration:\n    status: complete\n    rink_mask_status: complete\n"
            # A line a desktop recorded names the precision's key as text, as a real game's settings do: it
            # is no setting of the stitcher's.
            "  recorded_line:\n    - --options=pipeline.hmstitcher.properties.high-bit-depth=auto\n"
            "pipeline:\n  hmplaycropper:\n    show-scoreboard: 0\n"
            "rink:\n  stitched_output_generation: an-output\n"
            "  mask_frame: {selection: '-00:00:01', input_id: %s}\n" % kept)
        (state / "manifest.json").write_text("{}\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_generation_id",
                     "rink_mask_0.png", "s.png"):
            (state / name).write_text(name + "\n")
        for name in ("a.mp4", "b.mp4"):
            (scratch / "games" / "twin" / name).write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        os.environ.pop("HSTREAM_AMD_TEST_MODEL_CACHE", None)
        os.environ.pop("HSTREAM_AMD_TEST_LOGS", None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, cameras, fault=None):
            """One case by one role, on a game of ten-bit cameras whose copy gets the box off or, with
            `cameras`, of eight-bit ones."""
            count[0] += 1
            tag = "%s-%s-%d" % ("one" if application else "launcher", fault or "plays", count[0])
            cli = program(programs, tag, application, 8 if cameras else 10, fault)
            reads = lists.Reads(clip=None, same=None, levels=None, canvas=None, pictures=None)
            directory = scratch / tag
            directory.mkdir()
            context = module.prepare(
                lists.Context(cli, application, "twin", START, directory, rate=RATE, pace=pace, reads=reads),
                cameras, stream=stream)
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                module.play_case(context, case)
            return json.loads(said.getvalue().strip().splitlines()[-1])

        def refused(fault, case, application, cameras, *named):
            what = "%s, %s, %s, %s" % (fault, case, "the application" if application else "the launcher",
                                       "eight-bit cameras" if cameras else "the box off")
            try:
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, cameras, fault)
            except AssertionError as error:
                expect(any(word in str(error) for word in named), "%s is refused for %s: %s" % (
                    what, " or ".join(named), str(error)[:400]))
            else:
                expect(False, "%s is accepted" % what)

        both = (False, True)
        # Every case, by both roles, for both ways a game comes to eight bits.
        for cameras in both:
            for application in both:
                for case in module.CASES:
                    if cameras and case == "word":
                        continue
                    try:
                        told = play(case, application, cameras)
                    except AssertionError as error:
                        expect(False, "%s by %s, %s: %s" % (case, "the application" if application else "the launcher",
                                                            "eight-bit cameras" if cameras else "the box off",
                                                            str(error)[:600]))
                        continue
                    expect(told["case"] == case and told["role"] == ("one" if application else "launcher")
                           and told["how"] == ("cameras" if cameras else "box"), "the case's line: %s" % told)
                    if case == "program":
                        expect(told["made_again"] == ("rgba8" if application else None)
                               and told["kept"] == ("rgba8" if application else "half4-bits") and told["frames"] == 16,
                               "Program: what each role makes of the mask and keeps: %s" % told)
                    if case == "stitched_archive":
                        expect(told["played"] == (not application), "the stitched archive: %s" % told)
                    if case == "word":
                        expect(told["program_played"] == (not application), "the line's own word: %s" % told)
                    if case == "turned":
                        expect(told["answer"] == ("drops" if application else "leaves") and told["angle"] == 2,
                               "the turned panorama: %s" % told)
        # The word is no case of a game of eight-bit cameras.
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                play("word", True, True)
        except AssertionError as error:
            expect("ten-bit cameras" in str(error), "the word on eight-bit cameras: %s" % str(error)[:200])
        else:
            expect(False, "the word is played on a game of eight-bit cameras")

        one, launcher = (True,), (False,)
        # How the game comes to eight bits: the box off, eight-bit cameras, or each.
        box, eight, either = (False,), (True,), (False, True)
        for fault, case, roles, cameras, named in (
                # A launch that plays.
                ("status", "stitched", both, either, ("the status",)),
                ("status", "program", both, either, ("the status",)),
                ("gap", "stitched", both, box, ("the pairs do not count from nought",)),
                ("short", "program", both, box, ("the launch's pairs",)),
                ("late", "stitched", both, eight, ("the first pair",)),
                ("last_other_count", "archive", both, box, ("the last record",)),
                ("claim_left", "preview", both, box, ("claimed",)),
                ("other_record", "stitched", both, either, ("the precision's record",)),
                ("other_record", "program", both, box, ("the precision's record",)),
                # The application on a game of eight-bit cameras says the cameras' own precision is ten bits.
                ("auto_ten", "stitched", one, eight, ("the precision's record",)),
                ("auto_ten", "program", one, eight, ("the precision's record",)),
                ("uneven", "stitched", both, box, ("a pair is not one period after the one before it",)),
                ("uneven", "program", both, eight, ("a pair is not one period after the one before it",)),
                ("process_left", "stitched", both, box, ("a process is left",)),
                ("process_left", "program", both, eight, ("a process is left",)),
                # The frame the game's mask keeps.
                ("stitched_replaces", "stitched", both, either, ("the stitched playback changed the kept frame",)),
                ("stitched_replaces", "word", both, box, ("the stitched playback changed the kept frame",)),
                ("launcher_again", "program", launcher, either, ("the mask's records in a launch that makes none",)),
                ("launcher_again", "archive", launcher, box, ("the mask's records in a launch that makes none",)),
                ("no_again", "program", one, either, ("the word that the mask is made again",)),
                ("no_again", "archive", one, box, ("the word that the mask is made again",)),
                ("no_again", "preview", one, eight, ("the word that the mask is made again",)),
                ("again_unsaid", "program", one, box, ("the word that the mask is made again",)),
                ("again_other_format", "program", one, eight, ("the word that the mask is made again",)),
                ("again_always", "program", one, either, ("the mask's records in a launch that makes none",)),
                ("mask_twice", "program", one, box, ("the calibration's records",)),
                ("mask_failed", "preview", one, box, ("a failed record",)),
                ("no_restart", "archive", one, eight, ("the calibration's records",)),
                ("pair_before_mask", "program", one, box, ("a pair before the mask was made",)),
                ("keeps_frame", "program", one, either, ("the frame the game keeps once its mask is made again",)),
                ("keeps_both", "program", one, box, ("the frame the game keeps once its mask is made again",)),
                # A stitched playback at another rotation than the saved output's.
                ("turned_keeps", "turned", one, either, ("the turned playback left the saved output",)),
                ("turned_drops", "turned", launcher, either, ("the turned playback changed the game's saved output",)),
                ("status", "turned", both, box, ("the status",)),
                ("other_record", "turned", both, eight, ("the precision's record",)),
                # An archive.
                ("archive_short", "archive", both, box, ("the archive's pictures",)),
                ("archive_eight", "archive", both, eight, ("the archive's stream",)),
                ("archive_short", "stitched_archive", launcher, either, ("an archive's pictures",)),
                ("preview_writes", "preview", both, box, ("an archive was written",)),
                # The stitched archive at eight bits, by the application.
                ("stitched_archive_plays", "stitched_archive", one, either, ("the status of a refused launch",)),
                ("stitched_archive_words", "stitched_archive", one, either, ("the refusal",)),
                ("stitched_archive_status", "stitched_archive", one, box, ("the status of a refused launch",)),
                ("stitched_archive_claims", "stitched_archive", one, box, ("claimed, or a process is left",)),
                ("stitched_archive_writes", "stitched_archive", one, eight, ("the refused launch changed the game",)),
                ("stitched_archive_makes", "stitched_archive", one, box, ("the refused launch wrote an output",)),
                # Eight bits by the line's own word over a frame kept at ten, by the application.
                ("word_plays", "word", one, box, ("the status of a refused launch",)),
                ("word_words", "word", one, box, ("the refusal",)),
                ("word_claims", "word", one, box, ("claimed, or a process is left",)),
                ("word_writes", "word", one, box, ("the refused launch changed the game",))):
            for application in roles:
                for of_the_cameras in cameras:
                    refused(fault, case, application, of_the_cameras, *named)

    print("%d failed" % len(failures) if failures else "every case played and every fault refused")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
