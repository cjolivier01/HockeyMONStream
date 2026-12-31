"""The stitched preview's cases on a stand-in program: no GPU and no recording.

AmdStitchedPreviewCases.py is what says, on real hardware, that a stitched playback with the render sink shows
its panorama, answers the desktop's protocol on its own channels, plays its sound, does not play ahead of its
source at normal speed, is paused and sought: for the AMD launcher, and for the one application in its own
role. This holds the cases themselves: to a program that plays and answers as each of the two does
(AmdStitchedPreviewStandIn.py), which every case has to accept in both roles, and to the same program doing one
thing wrong, which the case named beside each fault has to refuse, for the reason named.

The stand-in plays a second of video in sixty thousandths of a second where a device takes a second, so a
launch whose commands follow one another's answers, and one whose keys have to fall between two ends, is read in
step (AmdPauseCommandCases.py, play): the stand-in stands behind each line until its case has read it. Only a
stand-in's launch is: the context this test makes says so, a program's does not, and rows below hold what each
is sent.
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
CANVAS, CAMERAS = (12348, 3258), ((5312, 2988), (5312, 2986))
# The stand-in's recording, and its clock: a pair every millisecond where the run is not paced.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2400, "pace": 0.001,
             "canvas": list(CANVAS), "cameras": [list(camera) for camera in CAMERAS]}
START = "3"
# How late the operator of one row is with a launch's first command: more than twice the fifth of a second that
# lies between the two ends of the stand-in's stream at the most.
LATE = 0.5


def cases():
    spec = importlib.util.spec_from_file_location(
        "stitched_preview_cases", Path(__file__).with_name("AmdStitchedPreviewCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, **more):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nSTITCHED_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdStitchedPreviewStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    harness = module.lifecycle()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="stitched-preview-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings, an inventory, the two journals, artifacts and
        # the rink mask.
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
        os.environ.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]
        reads = module.Reads(canvas=lambda: CANVAS, camera=lambda: CAMERAS[0], second_camera=lambda: CAMERAS[1],
                             sound=lambda: (48000, Fraction(0)), mapping=None, packets=None)

        def play(case, application, fault=None, in_step=True, **more):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), application, fault, **more)
            # The launches a case allows it for are read in step; `in_step` False is a program's context.
            context = module.stitched_context(cli, application, "twin", START, scratch / f"run-{count[0]}", rate=RATE,
                                              patience=60, reads=reads, in_step=in_step)
            # The waits of the case that plays to the recording's end, short: the stand-in's recording ends
            # half a second on, and a run that has to be told to end is told after two seconds.
            context.pace = context.pace._replace(tail=0.5, end_wait=2.0)
            # A case prints what it found: the test prints its own lines.
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(context, case)

        def accepted(case, application, what, fault=None, **more):
            try:
                with contextlib.redirect_stderr(io.StringIO()) as printed:
                    play(case, application, fault, **more)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {str(refused)[:1500]}")
                print(printed.getvalue()[-3000:], flush=True)

        def refused(fault, case, application, *named, **more):
            role = "the one application" if application else "the launcher"
            try:
                # A refused run is printed whole by its case: not here, where it is expected.
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       f"{fault} in {role}'s role: {case} refuses it for {named}: {said[:700]}")
            else:
                expect(False, f"{fault} in {role}'s role: {case} refuses it")

        # A program that plays and answers as each of the two does is accepted by every case.
        for case in module.CASES:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 9, "nine cases")
        # An application that reads its input before its first pair is accepted as one that reads it later.
        accepted("stitched_window", True, "an application that reads its input before its first pair", plays_first=0)
        # An application that answers a seek before the new place's first pair, as the launcher does, or far
        # into the new place, is accepted as one that answers eight pairs in.
        for pairs in (0, 1, 30):
            accepted("stitched_desktop_seeks", True,
                     "an application that answers a seek %d pairs into the new place" % pairs, answer_in=pairs)

        stopped = "the preview stopped answering at step"
        answers = "the channels' answers are not the steps' own"
        for fault, case, application, named in (
                # The keys between two branches' ends under the monitor with the sink that discards. A bin
                # that drops the end a branch says again never says its own: the run has to be told to end.
                # Branches that end at once leave the keys nothing to fall between, and so does a run that
                # does not say what its bin is given.
                ("end_lost", "stitched_key_pause_at_end", True, ("did not end by the stream's end",)),
                ("ends_at_once", "stitched_key_pause_at_end", True, ("did not fall between two ends",)),
                ("no_bin_lines", "stitched_key_pause_at_end", True, ("did not fall between two ends",)),
                ("tracks", "stitched_key_pause_at_end", False, ("the last record of a stage without a tracker",)),
                # A stand-in that takes no word of how far it is read, and plays on: both ends of a run that
                # plays out have come before it takes a key, and a run that is sent the protocol is over
                # before it takes a command.
                ("out_of_step", "stitched_key_pause_at_end", True, ("did not fall between two ends",)),
                ("out_of_step", "stitched_protocol", False, (stopped,)),
                ("out_of_step", "stitched_protocol", True, (stopped,)),
                # What each program says of the stage: the launcher's record of the monitor's size, missing or
                # said by the application; the application's record of the stage, missing or said by the
                # launcher; and a track observed on a stage without a tracker.
                ("no_size", "stitched_window", False, ("the monitor's size",)),
                ("size_said", "stitched_protocol", True, ("the monitor's size",)),
                ("no_stage", "stitched_window", True, ("the stage's record",)),
                ("stage_said", "stitched_discard", False, ("the stage's record",)),
                ("tracks", "stitched_window", False, ("the last record of a stage without a tracker",)),
                ("tracks", "stitched_protocol", True, ("the last record of a stage without a tracker",)),
                # A bounded run that holds a pair too many.
                ("one_more", "stitched_window", True, ("the bounded run's pairs",)),
                ("one_more", "stitched_discard", False, ("the bounded run's pairs",)),
                # The selection's answers: an answer that comes before the one it follows, one that is
                # missing, one under another request, one too many, a request that is not newer served.
                ("ready_first", "stitched_protocol", False, (stopped,)),
                ("ready_first", "stitched_protocol", True, (stopped,)),
                ("no_deactivated", "stitched_protocol", True, (stopped,)),
                ("old_request", "stitched_protocol", False, (stopped,)),
                ("old_request", "stitched_pause", True, (stopped,)),
                ("extra_ready", "stitched_protocol", False, (answers,)),
                ("extra_ready", "stitched_protocol", True, (answers,)),
                ("no_runtime", "stitched_protocol", False, (stopped,)),
                ("stale_served", "stitched_protocol", True, (stopped,)),
                # The layers: an older selection applied.
                ("stale_layers_applied", "stitched_protocol", False, (stopped,)),
                # A mute that reaches no branch in a run that plays sound.
                ("mute_no_branch", "stitched_protocol", False, (stopped,)),
                ("mute_no_branch", "stitched_realtime", True, (stopped,)),
                # A channel's size that is not the budget's.
                ("wrong_size", "stitched_protocol", False, ("the sizes",)),
                ("wrong_size", "stitched_protocol", True, ("the sizes",)),
                # The monitor's own size that is not the budget's: the launcher says it in its record, and the
                # monitor's channel in its answers.
                ("monitor_size", "stitched_window", False, ("the monitor's size",)),
                ("monitor_size", "stitched_protocol", True, ("the sizes",)),
                # The captures: `main` answered as the other program answers it, or without a picture; a
                # channel the stage has not, refused in the other program's words; a hidden camera with a
                # picture.
                ("main_other", "stitched_protocol", False, ("main is not the same window",)),
                ("main_other", "stitched_protocol", True, ("main has an identity",)),
                ("main_no_picture", "stitched_protocol", True, ("the capture of main",)),
                ("program_other", "stitched_protocol", False, ("the capture of a channel the stage has not",)),
                ("program_other", "stitched_protocol", True, ("the capture of a channel the stage has not",)),
                ("hidden_captured", "stitched_protocol", True, ("the capture of a hidden camera",)),
                ("capture_old_request", "stitched_protocol", False, ("the capture of Stitched",)),
                # The process's pause: a run that goes on while it should stand, a paused window that goes on
                # to another picture, a pause that is acknowledged later than a desktop waits for it, a resume
                # that is never acknowledged.
                ("pause_plays_on", "stitched_protocol", False, ("a pair was reported while the run was paused",)),
                ("pause_plays_on", "stitched_pause", True, ("a pair was reported while the run was paused",)),
                ("paused_changes", "stitched_pause", False, ("a paused run changed its picture",)),
                ("paused_changes", "stitched_pause", True, ("a paused run changed its picture",)),
                ("pause_late", "stitched_pause", False, ("the pause was acknowledged late",)),
                ("no_resumed", "stitched_pause", True, (stopped,)),
                ("no_resumed", "stitched_realtime", False, (stopped,)),
                # A window without channels that a request hides, or that answers after its first pair, and
                # an application that answers it with the launcher's records.
                ("window_hidden", "stitched_window", False, ("the named window drew nothing or was cleared",)),
                ("window_hidden", "stitched_window", True, ("the named window drew nothing or was cleared",)),
                ("window_answers_late", "stitched_window", False, ("a request was answered after the first pair",)),
                ("window_records", "stitched_window", True, (answers,)),
                ("window_cleared", "stitched_window", True, ("the window drew nothing or was cleared",)),
                # What a run says of its draws at its end: a line that is missing, and a monitor that drew
                # nothing.
                ("no_drawn_record", "stitched_protocol", False, ("the draws",)),
                ("no_drawn_record", "stitched_realtime", True, ("the draws",)),
                ("drawn_zero", "stitched_protocol", True, ("a channel that was shown drew nothing",)),
                ("drawn_zero", "stitched_discard", False, ("the monitor beside the sink that discards",)),
                # A monitor that stops drawing behind its first picture.
                ("drawn_one", "stitched_window", False, ("the window drew fewer pictures than the run's pairs",)),
                ("drawn_one", "stitched_window", True, ("the window drew fewer pictures than the run's pairs",)),
                ("drawn_one", "stitched_key_pause_at_end", True,
                 ("the window drew fewer pictures than the run's pairs",)),
                # A monitor that draws three pictures it has no pair for.
                ("drawn_three_more", "stitched_window", True,
                 ("the window drew more than two pictures beyond the run's pairs",)),
                ("drawn_three_more", "stitched_key_pause_at_end", False,
                 ("the window drew more than two pictures beyond the run's pairs",)),
                # A paced run that plays ahead of its source, and one whose sound's device refuses a resume.
                ("plays_ahead", "stitched_realtime", False, ("the run played ahead of the source by",)),
                ("plays_ahead", "stitched_realtime", True, ("the run played ahead of the source by",)),
                ("refused_resume", "stitched_realtime", True, ("the status", "1")),
                # The key that makes the application's pipeline wait: a run that goes on reporting pairs while
                # it should wait, one whose pictures are all late after the wait and come at once, and a
                # launcher that says nothing of a key it has not.
                ("key_plays_on", "stitched_key_pause_paced", True, ("a pair was reported while the run was paused",)),
                ("key_late_pictures", "stitched_key_pause_paced", True, ("the run played ahead of the source by",)),
                ("key_unanswered", "stitched_key_pause_paced", False, (stopped,)),
                # A run that does not stop at its stop.
                ("plays_on_after_stop", "stitched_discard", False, ("not stopped",)),
                ("plays_on_after_stop", "stitched_discard", True, ("not stopped",)),
                # The desktop's seek check: a picture that stands between two captures, a capture whose time
                # goes on counting behind a seek, one without a picture, one under another request, a seek
                # that lands elsewhere, one that is acknowledged at another place than it was asked for, a run
                # that plays ahead behind one, and a seek that is never answered.
                ("capture_stands", "stitched_desktop_seeks", True,
                 ("the picture did not advance between two captures",)),
                ("capture_stands", "stitched_desktop_seeks", False,
                 ("the picture did not advance between two captures",)),
                ("capture_carries_on", "stitched_desktop_seeks", False,
                 ("a capture behind a seek is not of the new timeline",)),
                ("capture_carries_on", "stitched_desktop_seeks", True,
                 ("a capture behind a seek is not of the new timeline",)),
                ("capture_unavailable", "stitched_desktop_seeks", True, ("a capture has no picture",)),
                ("capture_old_request", "stitched_desktop_seeks", True,
                 ("a capture is not under the request that showed the channel",)),
                ("seek_elsewhere", "stitched_desktop_seeks", True, ("the seek landed on another pair",)),
                ("seek_said_elsewhere", "stitched_desktop_seeks", True,
                 ("the seek at the resume was acknowledged at another place",)),
                ("ahead_after_seek", "stitched_desktop_seeks", True, ("the run played ahead of the source by",)),
                ("ahead_after_seek", "stitched_desktop_seeks", False, ("the run played ahead of the source by",)),
                ("seek_unanswered", "stitched_desktop_seeks", True, (stopped,)),
                # The desktop's Rink checkbox: a run that says it prepared a map, and one that says it drew
                # one, in either role.
                ("map_said", "stitched_rink_map", False, ("a word of a rink map",)),
                ("map_said", "stitched_rink_map", True, ("a word of a rink map",)),
                ("map_drawn", "stitched_rink_map", False, ("a word of a rink map",)),
                ("map_drawn", "stitched_rink_map", True, ("a word of a rink map",)),
                # What every launch is held to.
                ("status", "stitched_window", False, ("the status", "3")),
                ("error_line", "stitched_window", True, ("an error",)),
                ("miopen_error", "stitched_discard", True, ("MIOpen could not keep its kernels",)),
                ("gap", "stitched_window", False, ("the pairs do not count from nought",)),
                ("restarts", "stitched_discard", False, ("the run's timelines",)),
                ("pair_skipped", "stitched_window", True, ("a pair is not one period after the one before it",)),
                ("no_complete", "stitched_pause", False, ("the last record",)),
                ("first_late", "stitched_window", True, ("the first pair",)),
                ("claim_left", "stitched_discard", True, ("claimed",)),
                ("leaves_a_process", "stitched_window", False, ("a process is left",)),
                ("stranger", "stitched_pause", False, ("changed in the game", "left-behind.txt"))):
            refused(fault, case, application, *named)

        # A paced run whose shown channel is not ready again behind a seek plays on at the source's pace to
        # its recording's end before its case can say that the preview stopped answering: on a recording that
        # ends soon behind the seek, so that the run does.
        refused("seek_no_ready", "stitched_desktop_seeks", False, stopped, pairs=900)
        refused("seek_no_ready", "stitched_desktop_seeks", True, stopped, pairs=900)
        # A jump back that goes forward, on a recording long enough for the run to play on to its last step:
        # it is refused for where its answer stands, not for a run that ran out of recording.
        for application in (False, True):
            refused("jump_forward", "stitched_desktop_seeks", application,
                    "the jump back did not go back ten seconds", pairs=4800)

        # Only a stand-in's launch is read in step, and only where its case allows it. What a launch found in
        # its environment and in its input, kept by the stand-in: a launch made with a program's context is
        # sent no word of how far it is read; a stand-in's is, each command behind the word for the line
        # before the one that asked for it; and a stand-in's launch of a case that does not allow it is played
        # as a program's. The case's verdict is not asked here: a run that is not read in step can be over
        # before its commands are in. A stand-in that kept nothing is a failed expectation of the row that
        # reads it.
        def heard(case, in_step):
            kept = scratch / ("heard-%d" % count[0])
            with contextlib.suppress(AssertionError), contextlib.redirect_stderr(io.StringIO()):
                play(case, True, in_step=in_step, input=str(kept))
            return kept.read_text().splitlines() if kept.exists() else []

        def marks(lines):
            return [line for line in lines if line.startswith("#")]

        in_step = module.commands().IN_STEP
        plain = heard("stitched_protocol", False)
        expect(plain[:1] == [in_step + "="] and not marks(plain),
               f"a launch made with a program's context is sent no word of how far it is read: {plain[:6]}")
        # The launch's own account says which of its lines asked for its first command: what that line made
        # the case send stands in the launch's input behind the word that the line before it is read, and
        # before the word that the line itself is. A play that says a line is read before it sends what the
        # line asked for fails here: its stand-in is let go before the command is in.
        with harness.late_operator(module.commands()) as launches:
            marked = heard("stitched_protocol", True)
        expect(marked[:1] == [in_step + "=1"] and marks(marked) and all(
            line.startswith("#read ") for line in marks(marked)),
               f"a stand-in's launch that its case allows is read in step: {marked[:6]}")
        asked = next((launch.run.taken[launch.command][1] for launch in launches
                      if launch.command is not None and len(launch.run.taken) > launch.command), 0)
        before, behind = "#read %d" % (asked - 1) if asked > 1 else in_step + "=1", "#read %d" % asked
        low = marked.index(before) if before in marked else len(marked)
        high = marked.index(behind) if behind in marked else 0
        expect(asked > 0 and low + 1 < high and not marks(marked[low + 1:high]),
               f"what the launch's line {asked} asked for stands behind the word that line {asked - 1} is read "
               f"and before the word that line {asked} is: {marked[:asked + 4]}")
        other = heard("stitched_window", True)
        expect(other[:1] == [in_step + "="] and not marks(other),
               f"a stand-in's launch of a case that does not allow it is not read in step: {other[:6]}")
        # A stand-in stands. The application's key `p`, which the first of the two ends is answered with, is
        # sent LATE seconds after the line that said that end, which is longer than the stand-in's two ends
        # are apart: the case accepts the run all the same, because the second end stood back until the key
        # was in. A stand-in that does not stand has had both ends by then, in every launch the case tries,
        # and the case refuses it.
        with harness.late_operator(module.commands(), LATE):
            accepted("stitched_key_pause_at_end", True,
                     "a key that comes later than the stand-in's two ends are apart falls between them")

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("stitched_window", False, "a mute that reaches no branch, in a run that is not muted",
                 "mute_no_branch")
        accepted("stitched_discard", True, "a capture of main answered otherwise, in a run without a capture",
                 "main_other")
        accepted("stitched_key_pause_paced", False,
                 "pictures late after a wait, in the launcher's role, which has no wait", "key_late_pictures")
        accepted("stitched_realtime", True, "a window that answers its requests late, under the desktop's channels",
                 "window_answers_late")
        accepted("stitched_window", False, "a run that would say a map, where none is asked for", "map_said")
        accepted("stitched_protocol", True, "a run that would draw a map, where none is asked for", "map_drawn")
        # A case that is none.
        for none in ("stitched_none", "preview_protocol"):
            try:
                play(none, False)
            except AssertionError as error:
                expect("no such case" in str(error), f"{none}: refused as no case: {error}")
            else:
                expect(False, f"{none}: refused as no case")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
