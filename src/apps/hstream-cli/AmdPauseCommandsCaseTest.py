"""The pause, property, tone and progress cases on a stand-in program: no GPU and no recording.

AmdPauseCommandCases.py is what says, on real hardware, that a Program launch takes a pause, the desktop's
commands and its progress screen: for the AMD launcher, and for the one application in its own role. This holds
the cases themselves: to a program that plays and answers as each of the two does
(AmdPauseCommandsStandIn.py), which every case has to accept in both roles, and to the same program doing one
thing wrong, which the case named beside each fault has to refuse, for the reason named.
"""

import contextlib
from fractions import Fraction
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

RATE = Fraction(60000, 1001)
# The stand-in's recording, and its clocks: a pair every 3 ms, an output that fails after 0.6 s without a
# picture, a playback record every 50 ms in the application's role; at the recording's end the first branch of
# its sinks ends 50 ms after the last pair and the last one 250 ms after it, and a stop waits half a second
# for the pipeline's end.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 900, "pace": 0.003,
             "timeout": 0.6, "interval": 0.05, "ends": [0.05, 0.25], "stop_wait": 0.5}
START = "3"


def cases():
    spec = importlib.util.spec_from_file_location("pause_commands", Path(__file__).with_name("AmdPauseCommandCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, **more):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nPAUSE_COMMANDS_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPauseCommandsStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def archive(path, frames, audio=True):
    """The stand-in's archive is a text: how many pictures it holds."""
    told = json.loads(Path(path).read_text())
    assert told["frames"] == frames, ("the archive's pictures", str(path), told["frames"], frames)


def level(path, index):
    return json.loads(Path(path).read_text())["levels"][index]


def drawn(first, second, index):
    """How far one picture of two of the stand-in's archives differs: by the players' drawing where one has it
    and the other has not, and by what an archive says of itself."""
    one, other = (json.loads(Path(path).read_text()) for path in (first, second))
    return 400 * (bool(one["drawn"][index]) != bool(other["drawn"][index])) + abs(one["unsteady"] - other["unsteady"])


def main():
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    # The cases' waits, short: the long pause still outlasts the stand-in's output clock.
    pace = module.Pace(quiet=0.3, long_stop=1.0, settle=0.3, key_quiet=0.3, acknowledge=0.4, patience=30,
                       tail=0.5, end_wait=2.0, tries=3)
    with tempfile.TemporaryDirectory(prefix="pause-commands-case-") as scratch:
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
        count = [0]

        def play(case, application, fault=None, **more):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), application, fault, **more)
            context = module.Context(cli, application, "twin", START, scratch / f"run-{count[0]}", rate=RATE,
                                     pace=pace, archive=archive, level=level, drawn=drawn)
            module.play_case(context, case)

        def accepted(case, application, what, fault=None, **more):
            try:
                play(case, application, fault, **more)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {str(refused)[:800]}")

        def refused(fault, case, application, *named, **more):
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

        # A program that plays and answers as each of the two does is accepted by every case.
        for case in module.CASES:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 17, "seventeen cases")
        # An application that reads its input before its first pair, as one does where the graph does not
        # wait for its first picture: the pause in the input at the launch holds the first picture.
        accepted("pause_before_first", True, "an application that reads its input before its first pair",
                 plays_first=0)

        stopped = "the run stopped answering at step"
        paused = "a pair was reported while the run was paused"
        shows_not = "the players' drawing does not show in the picture"
        for fault, case, application, named in (
                # The pause.
                ("no_acknowledgment", "pause_quit", False, (stopped,)),
                ("wrong_word", "pause_quit", False, (stopped,)),
                ("frame_after_pause", "pause_quit", False, (paused,)),
                ("frame_after_pause", "pause_long", True, (paused,)),
                ("opens_while_paused", "pause_before_first", False, ("an output wrote while the run was paused",)),
                ("pair_before_pause", "pause_before_first", False, ("a pair was reported before the pause was taken",)),
                # An output whose clock runs through the stop: only a stop longer than that clock tells.
                ("clock_runs", "pause_long", False, ("the status", "1")),
                ("clock_runs", "pause_long", True, ("the status", "1")),
                ("no_resume", "pause_long", False, (stopped,)),
                ("clock_runs", "pause_four", True, ("the status", "1")),
                ("copy_short", "pause_four", False, ("the archive's pictures", "stitched")),
                ("slow_acknowledgment", "pause_quit", True, ("the pause was acknowledged late",)),
                ("at_end_refuses", "pause_at_end", True, ("the acknowledgments",)),
                ("one_more", "tone_command", False, ("tone_command",)),
                ("clip_reason", "pause_twice", False, ("the clip's reason",)),
                # The stitched archive alone: the launcher settles; the application's pairs under way come
                # out, and then its cameras must be held.
                ("frame_after_pause", "pause_twice", False, (paused,)),
                ("not_held", "pause_twice", True, (paused,)),
                ("second_pause_late", "pause_twice", True, ("the run did not end at its stop",)),
                ("key_plays_on", "key_pause", True, (paused,)),
                ("key_refused", "key_pause", True, ("the key was refused",)),
                # A stop behind the key's pause, with no resume between: the run ends well all the same.
                ("key_plays_on", "key_pause_quit", True, (paused,)),
                ("key_refused", "key_pause_quit", True, ("the key was refused",)),
                ("key_stop_fails", "key_pause_quit", True, ("the status", "70")),
                # The keys between two branches' ends. A bin that drops the end a branch says again never says
                # its own: the run has to be told to end, and fails. Branches that end at once leave the keys
                # nothing to fall between, and so does a run that does not say what its bin is given: the line
                # with the sink that drops Program's pictures has to have had them there.
                ("end_lost", "key_pause_at_end", True, ("'archives', \"the run did not end by the stream's end",)),
                ("ends_at_once", "key_pause_at_end", True, ("'stitched', 'the keys did not fall between two ends",)),
                ("no_bin_lines", "key_pause_at_end", True, ("'stitched', 'the keys did not fall between two ends",)),
                ("key_refused_at_end", "key_pause_at_end", True, ("the key was refused",)),
                ("copy_short", "key_pause_at_end", True, ("the archive's pictures", "stitched")),
                ("fewer_pictures", "key_pause_at_end", False, ("the archive's pictures",)),
                ("ends_early", "key_pause_at_end", False, ("the pairs to the recording's end",)),
                ("ends_early", "key_pause_at_end", True, ("the pairs to the recording's end",)),
                # What every launch is held to.
                ("fewer_pictures", "pause_quit", False, ("the archive's pictures",)),
                ("claim_left", "pause_quit", True, ("claimed",)),
                ("leaves_a_process", "pause_desktop_quit", False, ("a process is left",)),
                ("stranger", "pause_sigint", False, ("changed in the game", "left-behind.txt")),
                ("artifact", "pause_quit", True, ("an artifact of the calibration changed", "hm_project.pto")),
                ("status", "pause_quit", False, ("the status", "3")),
                ("error_line", "pause_desktop_quit", True, ("an error",)),
                ("miopen_error", "pause_sigint", True, ("MIOpen could not keep its kernels",)),
                ("gap", "pause_quit", False, ("pause_quit",)),
                ("no_complete", "pause_quit", False, ("the last record",)),
                ("first_late", "pause_quit", True, ("pause_quit",)),
                # The commands. A program that says the other program's precision record is held to its own.
                ("others_precision", "controls", False, (stopped,)),
                ("others_precision", "controls", True, (stopped,)),
                ("batch_partial", "controls", False, ("exposure",)),
                ("set_ignored", "controls", True, ("exposure",)),
                ("text_property_shown", "controls", False, ("controls",)),
                ("drawing_not_stale", "controls", True, (stopped,)),
                ("stale_session_served", "controls", False, (stopped,)),
                ("cropper_tone_swapped", "controls", False, ("exposure",)),
                ("cropper_tone_swapped", "controls", True, ("exposure",)),
                ("unlinked", "controls", True, ("controls",)),
                ("typed_reapplied", "tone_typed", True, (stopped,)),
                ("typed_wrong_owner", "tone_typed", True, ("playcropper0",)),
                ("typed_answered", "tone_typed", False, (stopped,)),
                ("tone_flat", "tone_command", False, ("the exposure does not show in this footage",)),
                ("tone_ignored", "tone_command", True,
                 ("the exposure sent to the running graph is not the one the launch sets",)),
                # The drawing: a command that is acknowledged and draws nothing, one that is not answered, and
                # a control that is another picture.
                ("drawing_ignored", "drawing_command", False, (shows_not,)),
                ("drawing_ignored", "drawing_command", True, (shows_not,)),
                ("drawing_unanswered", "drawing_command", True, (stopped,)),
                ("unsteady_picture", "drawing_command", False, (shows_not,)),
                # The progress.
                ("record_field", "progress_records", False, ("a record's fields",)),
                ("position_falls", "progress_records", False, ("the position fell",)),
                ("past_length", "progress_records", False, ("past the length",)),
                ("reset_not_carried", "progress_records", False, (stopped,)),
                ("stale_reset_accepted", "progress_records", True, (stopped,)),
                ("records_a_pair", "progress_records", True, ("the records",)),
                ("no_notice", "progress_screen", False, ("no notice",)),
                ("screen_row_missing", "progress_screen", True, ("the screen never drew", "Stitching")),
                ("screen_not_restored", "progress_screen", False, ("the alternate screen was not left",)),
                ("screen_claim_left", "progress_screen", True, ("the interrupted run left its claim",))):
            refused(fault, case, application, *named)

        refused("opens_while_paused", "pause_before_first", True, "an output wrote while the run was paused",
                plays_first=0)
        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("pause_quit", False, "one pair more, in a run with no bound", "one_more")
        accepted("pause_quit", True, "a clip's reason, in a run with no clip", "clip_reason")
        accepted("controls", True, "an output's clock that runs, in a run that is not stopped", "clock_runs")
        accepted("key_pause", True, "a bin that drops an end said again, in a run that is stopped", "end_lost")
        # The keys between two ends where the other branch ends before the pipeline plays again, and where it
        # ends after that: the stand-in's last end 0.1 s and 0.6 s after its first, the key `r` 0.3 s after `p`.
        accepted("key_pause_at_end", True, "the other branch whole while the pipeline waits", ends=[0.05, 0.15])
        accepted("key_pause_at_end", True, "the other branch whole after the pipeline plays again", ends=[0.05, 0.65])
        # Four archives that are whole in one moment: the keys fall between no two ends of that line in any of
        # its three launches, which the case does not ask of it; the line with the sink that drops Program's
        # pictures still has them there, and is still held to its end.
        accepted("key_pause_at_end", True, "the four archives whole in one moment", ends_of_archives=[0.05, 0.05])
        refused("end_lost", "key_pause_at_end", True, "'stitched', \"the run did not end by the stream's end",
                ends_of_archives=[0.05, 0.05])
        # A case that is none.
        for none in ("pause_none", "none"):
            try:
                play(none, False)
            except AssertionError as error:
                expect("no such case" in str(error), f"{none}: refused as no case: {error}")
            else:
                expect(False, f"{none}: refused as no case")

    # A launch that has ended when its case comes to stop it cannot stand still: the act says so as an
    # expectation of the case, and the launch's own object has the status the act's wait took.
    ended = subprocess.Popen([sys.executable, "-c", "raise SystemExit(7)"])
    os.waitid(os.P_PID, ended.pid, os.WEXITED | os.WNOWAIT)
    try:
        module.stand_still(0)(ended, None)
    except AssertionError as error:
        expect("the launch had ended when it was to stand still" in str(error) and ended.poll() == 7,
               f"a launch that has ended cannot stand still, and its status is kept: {error}, {ended.poll()}")
    else:
        expect(False, "a launch that has ended cannot stand still")
    ended.wait()

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = module.lifecycle().left_by_a_killed_test(
        Path(__file__).with_name("AmdPauseCommandCases.py"), "cases.play(args, env, patience=120)")
    expect(not left, f"a launch whose test is killed ends with it: left {left}")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
