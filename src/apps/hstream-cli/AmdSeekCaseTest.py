"""The seek cases on a stand-in program: no GPU and no recording.

AmdSeekCases.py is what says, on real hardware, what a Program launch does with a seek: for the AMD launcher,
and for the one application in its own role. This holds the cases themselves: to a program that plays and
answers as each of the two does (AmdSeekStandIn.py), which every case of a role has to accept, and to the same
program doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.

The stand-in's run is a tenth of a second where a device's is seconds, so a launch whose command has to find
the run where a line left it is read in step (AmdSeekCases.py, play): the stand-in stands behind each line
until its case has read it. Only a stand-in's launch is: the context this test makes says so, a program's
does not, and rows below hold what each is sent.
"""

import contextlib
from fractions import Fraction
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

RATE = Fraction(60000, 1001)
# The stand-in's recording: 900 pairs, the first a little after a whole period, and a pair every 2 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 900, "pace": 0.002,
             "interval": 0.05}
START = "3"
# How late the operator of one row is with a launch's first command: several times what the stand-in's run of
# half a second of video lasts (thirty pairs at RECORDING's pace, behind a tenth of a second).
LATE = 0.5


def cases():
    spec = importlib.util.spec_from_file_location("seeks", Path(__file__).with_name("AmdSeekCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, **more):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nSEEK_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdSeekStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def telemetry(database):
    """The stand-in's database is a text: whether it is complete, how it ended, and its samples."""
    told = json.loads(Path(database).read_text())
    return told["complete"], told["outcome"], told["samples"]


def archive(path, frames):
    """The stand-in's archive is a text: how many pictures it holds."""
    told = json.loads(Path(path).read_text())
    assert told["frames"] == frames, ("the archive's pictures", str(path), told["frames"], frames)


def board(directory, start):
    """The settings of a recorded scoreboard camera, which the stand-in is handed and does not read."""
    settings = Path(directory) / "scoreboard-camera.yaml"
    settings.write_text("{}\n")
    return settings


def main():
    module = cases()
    harness = module.lifecycle()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="seek-case-") as scratch:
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
        os.environ.pop("HSTREAM_AMD_TEST_LOGS", None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, patience=30, launcher=False, in_step=True, **more):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), application, fault, **more)
            # A launcher beside the one application: the stand-in in the launcher's role, with no fault.
            beside = program(programs, "beside-%d" % count[0], False) if launcher else None
            # The launches a case allows it for are read in step; `in_step` False is a program's context.
            context = module.Context(cli, application, "twin", START, scratch / f"run-{count[0]}", rate=RATE,
                                     patience=patience, reads=module.Reads(telemetry, archive, board),
                                     launcher=beside, in_step=in_step)
            module.play_case(context, case)

        def accepted(case, application, what, fault=None, **more):
            try:
                with contextlib.redirect_stderr(io.StringIO()) as printed:
                    play(case, application, fault, **more)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {str(refused)[:800]}\n{printed.getvalue()[-1500:]}")

        def refused(fault, case, application, *named, **more):
            """The case refuses the program that has the fault, for what is named. `more` reaches the
            launch: a patience, a launcher beside the application, what the stand-in is told."""
            role = "the one application" if application else "the launcher"
            try:
                # A refused run is printed whole by its case: not here, where it is expected.
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       f"{fault} in {role}'s role: {case} refuses it for {named}: {said[:500]}")
            else:
                expect(False, f"{fault} in {role}'s role: {case} refuses it")

        # A program that plays and answers as each of the two does is accepted by every case of its role.
        for case in module.cases_of(False):
            accepted(case, False, "the launcher's role")
        for case in module.cases_of(True):
            accepted(case, True, "the one application's role")
        expect(len(module.cases_of(False)) == 15 and len(module.cases_of(True)) == 13, "fifteen cases, and thirteen")
        # Beside the one application the recording's length is the launcher's to say: with one named, the
        # case asks it, and plays the same.
        accepted("start_at_end", True, "the one application with a launcher beside it", launcher=True)
        # The application reads its input once its pipeline plays, before its first pair or behind it:
        # the one case that sends a seek with the launch takes both orders.
        accepted("seek_recording", True, "an application that reads its input from the start", plays_first=0)
        accepted("seek_at_launch", True, "an application that reads its input before its first pair", plays_first=0)
        accepted("seek_at_launch", True, "an application that reads its input behind its fifth pair", plays_first=5)
        # The application stops its sources some time behind the stop it reads: the pairs that come out
        # until then are played, however many there are.
        accepted("seek_then_quit", True, "an application that shows five pairs of the new place behind a stop",
                 stop_pairs=5)
        accepted("quit_at_launch", True, "an application that plays four pairs before its sources are stopped",
                 first_pairs=4)

        stopped = "the run stopped answering at step"
        for fault, case, application, named in (
                # The runs of pairs.
                ("old_frame_after_seek", "seek_discard", False, ("a pair off its place",)),
                ("old_frame_after_seek", "seek_twenty", True, ("a pair off its place",)),
                ("count_goes_on", "seek_discard", False, ("the runs of pairs",)),
                ("count_goes_on", "seek_stale", True, ("the runs of pairs",)),
                ("lands_early", "seek_discard", False, ("the start",)),
                ("lands_early", "seek_discard", True, ("the pair after the first seek",)),
                ("lands_early", "seek_twenty", False, ("the pair after seek 1",)),
                ("lands_early", "seek_clip", True, ("the pair after the seek",)),
                ("gap", "seek_stale", False, ("the pairs do not count from nought",)),
                ("first_late", "seek_paused", True, ("the first pair",)),
                # The answers.
                ("no_answer", "seek_discard", False, (stopped,)),
                ("no_answer", "seek_twenty", True, (stopped,)),
                ("two_answers", "seek_discard", True, ("the answers",)),
                ("two_answers", "seek_twenty", False, ("the answers",)),
                ("position_off", "seek_discard", False, ("the start",)),
                ("position_off", "seek_discard", True, ("a place past the run",)),
                ("position_off", "seek_twenty", True, ("the place seek 1 names",)),
                ("position_off", "seek_clip", False, ("the answer's place",)),
                ("answer_late", "seek_discard", False, ("an answer after its run of pairs",)),
                ("second_taken", "seek_discard", True, ("the second of two seeks in one write",)),
                ("stale_carried", "seek_stale", False, (stopped,)),
                ("stale_refused", "seek_stale", True, (stopped,)),
                ("phases_missing", "seek_discard", True, ("the seeks' own records",)),
                ("phases_missing", "seek_stale", True, ("the seeks' own records",)),
                # A seek that is refused.
                ("refusal_word", "seek_recording", False, (stopped,)),
                ("refusal_word", "seek_archive", True, (stopped,)),
                ("refusal_word", "seek_paused", False, (stopped,)),
                ("refusal_word", "seek_discard", False, ("a place past the run",)),
                ("refused_moves", "seek_recording", False, ("the runs of pairs",)),
                ("refused_moves", "seek_recording", True, ("the runs of pairs",)),
                ("refused_moves", "seek_archive", False, ("the runs of pairs",)),
                # A stand-in that takes no word of how far it is read, and plays on: its run, and the stretch
                # a seek is sent in, is over before the seek is in.
                ("out_of_step", "seek_recording", False, (stopped,)),
                ("out_of_step", "seek_recording", True, (stopped,)),
                ("out_of_step", "seek_archive", True, (stopped,)),
                ("out_of_step", "seek_discard", False, (stopped,)),
                ("out_of_step", "seek_discard", True, (stopped,)),
                ("paused_seek_taken", "seek_paused", False, (stopped,)),
                ("paused_seek_taken", "seek_paused", True, (stopped,)),
                ("paused_no_reason", "seek_paused", True, ("why a seek is refused while the process is paused",)),
                ("paused_reason_twice", "seek_paused", True, ("why a seek is refused while the process is paused",)),
                ("paused_reason_said", "seek_paused", False, ("why a seek is refused while the process is paused",)),
                # A seek that is in the input at the launch.
                ("at_launch_late", "seek_at_launch", False, ("the run was not moved before its first pair",)),
                ("no_answer", "seek_at_launch", False, ("the answers under generation 1",)),
                ("lands_early", "seek_at_launch", False, ("the pair after the seek",)),
                ("lands_early", "seek_at_launch", True, ("the pair after the seek",)),
                ("position_off", "seek_at_launch", True, ("the place the answer names",)),
                ("position_off", "seek_at_launch", False, ("the place the answer names",)),
                ("phases_missing", "seek_at_launch", True, ("the seeks' own records",)),
                # A pause sent behind a seek.
                ("pause_behind_taken", "seek_then_pause", True, (stopped,)),
                ("pause_behind_refused", "seek_then_pause", False, (stopped,)),
                ("no_answer", "seek_then_pause", True, (stopped,)),
                ("lands_early", "seek_then_pause", False, ("the pair after the seek",)),
                ("lands_early", "seek_then_pause", True, ("the pair after the seek",)),
                ("phases_missing", "seek_then_pause", True, ("the seeks' own records",)),
                ("recording_short", "seek_recording", False, ("the recording",)),
                ("recording_incomplete", "seek_recording", True, ("the recording",)),
                ("recording_short", "seek_camera", True, ("the recording",)),
                ("archive_short", "seek_archive", False, ("the archive's pictures",)),
                # The limit and the clip.
                ("limit_ignored", "seek_discard", False, ("the limit",)),
                ("limit_ignored", "seek_discard", True, ("the limit",)),
                ("clip_past", "seek_clip", False, ("the clip's last place",)),
                ("limit_ignored", "seek_clip", True, ("the clip's last place",)),
                ("no_clip_result", "seek_clip", False, ("the moved run's clip result",)),
                ("no_clip_result", "seek_clip", True, ("the moved run's clip result",)),
                # The camera.
                ("tracker_silent", "seek_camera", False, (stopped,)),
                ("tracker_silent", "seek_camera", True, (stopped,)),
                ("tracker_wrong_reason", "seek_camera", False, (stopped,)),
                ("tracker_wrong_reason", "seek_camera", True, (stopped,)),
                # The recording's end, which is the launcher's own.
                ("pause_taken_at_end", "seek_end", False, ("a run at the recording's end took a pause",)),
                ("pause_taken_at_end", "seek_last_pair", False, ("a run at the recording's end took a pause",)),
                ("position_off", "seek_last_pair", False, ("the seek did not find the last pair",)),
                ("lands_early", "seek_last_pair", False, ("the first pair",)),
                # What every launch is held to.
                ("wrong_last_record", "seek_discard", False, ("the last record",)),
                ("wrong_last_record", "seek_twenty", True, ("the last record",)),
                ("claim_left", "seek_stale", True, ("claimed",)),
                ("leaves_a_process", "seek_recording", False, ("a process is left",)),
                ("status", "seek_archive", False, ("the status", "3")),
                ("error_line", "seek_paused", True, ("an error",)),
                ("miopen_error", "seek_twenty", False, ("MIOpen could not keep its kernels",)),
                # A start where the recording has no pair.
                ("start_ends_clean", "start_at_end", False, ("the words",)),
                ("start_ends_clean", "start_at_end", True, ("the words",)),
                ("start_other_words", "start_at_end", False, ("the words",)),
                ("start_other_words", "start_at_end", True, ("the words",)),
                ("start_other_status", "start_at_end", False, ("the status",)),
                ("start_other_status", "start_at_end", True, ("the status",)),
                ("start_plays", "start_at_end", False, ("a start with no pair played",)),
                ("start_plays", "start_at_end", True, ("a start with no pair played",)),
                ("claim_left", "start_at_end", True, ("claimed",)),
                ("leaves_a_process", "start_at_end", False, ("a process is left",)),
                # A stop before the first pair.
                ("quit_no_record", "quit_at_launch", True, ("the last record",)),
                ("quit_no_record", "quit_at_launch", False, ("the last record",)),
                ("quit_waits", "quit_at_launch", True, ("the stream's end did not come",)),
                ("quit_waits", "quit_at_launch", False, ("the stream's end did not come",)),
                ("quit_other_word", "quit_at_launch", True, ("the program's word",)),
                ("quit_other_word", "quit_at_launch", False, ("the program's word",)),
                ("quit_other_pairs", "quit_at_launch", True, ("the pairs of a run stopped before its first pair",)),
                ("quit_other_pairs", "quit_at_launch", False, ("the pairs of a run stopped before its first pair",)),
                ("wrong_last_record", "quit_at_launch", True, ("the last record",)),
                ("status", "quit_at_launch", False, ("the status", "3")),
                ("claim_left", "quit_at_launch", False, ("claimed",)),
                ("leaves_a_process", "quit_at_launch", True, ("a process is left",)),
                ("cancel_clean", "quit_at_launch", False, ("a Program launch given its stop", "the words")),
                # A stop behind a seek.
                ("stopped_seek_answered", "seek_then_quit", True, ("the answer of a seek that a stop came behind",)),
                ("stopped_seek_no_pair", "seek_then_quit", True, ("the runs of pairs",)),
                ("stopped_seek_reads_on", "seek_then_quit", False, ("the runs of pairs",)),
                ("stopped_seek_two_pairs", "seek_then_quit", False, ("the pairs of the new place",)),
                ("stopped_seek_waits", "seek_then_quit", True, ("the stream's end did not come",)),
                ("old_frame_after_seek", "seek_then_quit", True, ("a pair off its place",)),
                ("old_frame_after_seek", "seek_then_quit", False, ("a pair off its place",)),
                ("no_answer", "seek_then_quit", False, ("the answers",)),
                ("lands_early", "seek_then_quit", False, ("the pair after the seek",)),
                ("lands_early", "seek_then_quit", True, ("the pair after the seek",)),
                ("wrong_last_record", "seek_then_quit", True, ("the last record",)),
                ("phases_missing", "seek_then_quit", True, ("the seeks' own records",)),
                ("claim_left", "seek_then_quit", True, ("claimed",))):
            refused(fault, case, application, *named)
        # The application's pairs behind a stop are open in their number and in nothing else: among several
        # the count leaves none out, each lies one period behind the one before it, the last record counts
        # them all, and a seek that a stop came with is not answered as carried out. The pairs of a stopped
        # start are one run of pairs, whose count does not start again, from the launch's start.
        for fault, case, named, more in (
                ("stopped_seek_gap", "seek_then_quit", ("the pairs do not count from nought",), dict(stop_pairs=4)),
                ("stopped_seek_skips", "seek_then_quit", ("a pair off its place",), dict(stop_pairs=4)),
                ("stopped_seek_disorder", "seek_then_quit", ("a pair off its place",), dict(stop_pairs=4)),
                ("wrong_last_record", "seek_then_quit", ("the last record",), dict(stop_pairs=4)),
                ("stopped_seek_answered", "seek_then_quit", ("the answer of a seek that a stop came behind",),
                 dict(stop_pairs=4)),
                ("gap", "quit_at_launch", ("the pairs do not count from nought",), dict(first_pairs=6)),
                ("wrong_last_record", "quit_at_launch", ("the last record",), dict(first_pairs=4)),
                ("quit_counts_again", "quit_at_launch", ("the runs of pairs",), dict(first_pairs=4)),
                ("first_late", "quit_at_launch", ("the first pair",), dict(first_pairs=4))):
            refused(fault, case, True, *named, **more)
        # A jump that is read before the first pair and carried out all the same.
        refused("jump_at_launch_taken", "seek_at_launch", True, "a jump before the first pair", plays_first=0)
        # A start with no pair that neither plays nor ends, as a source did that queued an end which never
        # left it: the case gives it its patience, here three seconds, and refuses it.
        refused("start_stands_still", "start_at_end", True, "no end", patience=3)
        refused("start_stands_still", "start_at_end", False, "no end", patience=3)

        # Only a stand-in's launch is read in step, and only where its case allows it. What a launch found in
        # its environment and in its input, kept by the stand-in: a launch made with a program's context is
        # sent no word of how far it is read; a stand-in's is, and its seek finds the run at its second pair;
        # and a stand-in's launch of a case that does not allow it is played as a program's. The case's
        # verdict is not asked here: a run that is not read in step can be over before its seek is in. A
        # stand-in that kept nothing is a failed expectation of the row that reads it.
        def heard(case, in_step):
            kept = scratch / ("heard-%d" % count[0])
            with contextlib.suppress(AssertionError), contextlib.redirect_stderr(io.StringIO()), \
                    contextlib.redirect_stdout(io.StringIO()):
                play(case, True, in_step=in_step, input=str(kept))
            return kept.read_text().splitlines() if kept.exists() else []

        def marks(lines):
            return [line for line in lines if line.startswith("#")]

        plain = heard("seek_recording", False)
        expect(plain[:1] == [module.IN_STEP + "="] and not marks(plain),
               f"a launch made with a program's context is sent no word of how far it is read: {plain[:6]}")
        # The launch's own account says which of its lines asked for the seek (the second pair's): the seek
        # stands in the launch's input behind the word that the line before that one is read, and before the
        # word that the line itself is. A play that says a line is read before it sends what the line asked
        # for fails here: its stand-in is let go before the command is in.
        with harness.late_operator(module) as launches:
            marked = heard("seek_recording", True)
        expect(marked[:1] == [module.IN_STEP + "=1"] and marks(marked) and all(
            line.startswith("#read ") for line in marks(marked)),
               f"a stand-in's launch that its case allows is read in step: {marked[:6]}")
        seek = "@seek 50000000 1"
        asked = next((launch.run.taken[launch.command][1] for launch in launches
                      if launch.command is not None and len(launch.run.taken) > launch.command), 0)
        at = marked.index(seek) if seek in marked else 0
        expect(asked > 1 and at > 1 and marked[at - 1:at + 2] == ["#read %d" % (asked - 1), seek, "#read %d" % asked],
               f"the seek, which the launch's line {asked} asked for, stands behind the word that line "
               f"{asked - 1} is read and before the word that line {asked} is: {marked[:asked + 4]}")
        other = heard("seek_stale", True)
        expect(other[:1] == [module.IN_STEP + "="] and not marks(other),
               f"a stand-in's launch of a case that does not allow it is not read in step: {other[:6]}")
        # A stand-in stands. The seek is sent LATE seconds after the line that asked for it, which is longer
        # than the stand-in's whole run lasts: the case accepts the run all the same, in both roles, because
        # the run stood at its second pair until the seek was in. A stand-in that does not stand has played
        # to its end by then, and its case refuses it.
        with harness.late_operator(module, LATE):
            for application in (False, True):
                accepted("seek_recording", application,
                         "a seek that comes later than the stand-in's run lasts finds the run at the line that "
                         "asked for it")

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("seek_recording", False, "a clip's result, in a run with no clip", "no_clip_result")
        accepted("seek_paused", True, "a seek's phases, in a run whose seek is refused", "phases_missing")
        accepted("seek_archive", False, "a stale seek carried out, in a run with one seek", "stale_carried")
        accepted("seek_end", False, "a camera that says nothing, in a run that does not read it", "tracker_silent")
        # A case that is none, and the launcher's own cases in the application's role.
        for none, application, words in (("seek_none", False, "no such case"), ("none", True, "no such case"),
                                         ("seek_end", True, "the launcher's own case"),
                                         ("seek_last_pair", True, "the launcher's own case")):
            try:
                play(none, application)
            except AssertionError as error:
                expect(words in str(error), f"{none}: refused as {words}: {error}")
            else:
                expect(False, f"{none}: refused as {words}")

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = module.lifecycle().left_by_a_killed_test(
        Path(__file__).with_name("AmdSeekCases.py"), "cases.play(args, env, patience=120)")
    expect(not left, f"a launch whose test is killed ends with it: left {left}")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
