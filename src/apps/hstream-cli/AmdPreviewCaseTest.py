"""The preview cases on a stand-in program: no GPU and no recording.

AmdPreviewCases.py is what says, on real hardware, that a Program launch with a preview answers the desktop's
protocol, draws what it is asked to show, keeps the source's pace and gives each picture its own sound: for the
AMD launcher, and for the one application in its own role. This holds the cases themselves: to a program that
plays and answers as each of the two does (AmdPreviewStandIn.py), which every case has to accept in both roles,
and to the same program doing one thing wrong, which the case named beside each fault has to refuse, for the
reason named.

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
CANVAS, CAMERA, SAMPLE_RATE = (12348, 3258), (5312, 2988), 48000
# The stand-in's recording, and its clock: a pair every millisecond where the run is not paced.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2400, "pace": 0.001,
             "canvas": list(CANVAS), "camera": list(CAMERA), "sample_rate": SAMPLE_RATE}
START = "3"
# How late the operator of one row is with a launch's first command: more than twice the fifth of a second that
# lies between the two ends of the stand-in's stream at the most.
LATE = 0.5


def cases():
    spec = importlib.util.spec_from_file_location("preview_cases", Path(__file__).with_name("AmdPreviewCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, **more):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(RECORDING, application=application, fault=fault, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nPREVIEW_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPreviewStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def archive(path, frames, audio=True):
    """The stand-in's archive is a text: how many pictures it holds, and how long they last."""
    told = json.loads(Path(path).read_text())
    assert told["frames"] == frames, ("the archive's pictures", str(path), told["frames"], frames)
    return told["video"]


def packets(path):
    """The sound of the stand-in's archive: its stream, and its packets."""
    told = json.loads(Path(path).read_text())
    return told["audio"], told["packets"]


def main():
    module = cases()
    harness = module.lifecycle()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="preview-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings, an inventory, the two journals, artifacts, the
        # rink mask and a reviewed rink map.
        state = scratch / "games" / "twin" / "_hockeymon"
        state.mkdir(parents=True)
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n"
            "hstream_ui:\n  stitching_calibration:\n    status: complete\n    rink_mask_status: complete\n")
        (state / "manifest.json").write_text("{}\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_canvas_provenance",
                     "stitching_generation_id", "rink_mask_0.png", "rink-map.yaml", "s.png"):
            (state / name).write_text(name + "\n")
        (scratch / "games" / "twin" / "a.mp4").write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        os.environ.pop("HSTREAM_AMD_TEST_MODEL_CACHE", None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]
        reads = module.Reads(canvas=lambda: CANVAS, camera=lambda: CAMERA, sound=lambda: (SAMPLE_RATE, Fraction(0)),
                             mapping=module.lifecycle().paced_mapping_log, packets=packets)

        def play(case, application, fault=None, in_step=True, **more):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), application, fault, **more)
            # The launches a case allows it for are read in step; `in_step` False is a program's context.
            context = module.preview_context(cli, application, "twin", START, scratch / f"run-{count[0]}", rate=RATE,
                                             patience=60, archive=archive, reads=reads, in_step=in_step)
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
        expect(len(module.CASES) == 13, "thirteen cases")
        # An application that reads its input before its first pair is accepted as one that reads it later.
        accepted("preview_window", True, "an application that reads its input before its first pair", plays_first=0)
        # An application whose Program output says its map before the launch's channel is armed, or after.
        accepted("preview_rink_map", True, "an application whose first picture is converted before its channel is armed",
                 map_first=True)
        # An application that answers a seek before the new place's first pair, as the launcher does, or far
        # into the new place, is accepted as one that answers eight pairs in: the cases take the answer and
        # the selection's `ready` in whichever order.
        for pairs in (0, 1, 30):
            accepted("preview_protocol", True, "an application that answers a seek %d pairs into the new place" % pairs,
                     answer_in=pairs)
        accepted("paced_audio", True, "an application that answers a seek before the new place's first pair",
                 answer_in=0)

        stopped = "the preview stopped answering at step"
        answers = "the channels' answers are not the steps' own"
        for fault, case, application, named in (
                # The keys between two branches' ends under a preview with the sink that discards. A bin that
                # drops the end a branch says again never says its own: the run has to be told to end, and
                # fails. Branches that end at once leave the keys nothing to fall between, and so does a run
                # that does not say what its bin is given.
                ("end_lost", "key_pause_at_end", True, ("did not end by the stream's end",)),
                ("ends_at_once", "key_pause_at_end", True, ("did not fall between two ends",)),
                ("no_bin_lines", "key_pause_at_end", True, ("did not fall between two ends",)),
                ("no_complete", "key_pause_at_end", False, ("the last record",)),
                # A stand-in that takes no word of how far it is read, and plays on: both ends of a run that
                # plays out have come before it takes a key, and a run that is sent the protocol is over
                # before it takes a command.
                ("out_of_step", "key_pause_at_end", True, ("did not fall between two ends",)),
                ("out_of_step", "preview_protocol", False, (stopped,)),
                ("out_of_step", "preview_protocol", True, (stopped,)),
                # The selection's answers: an answer that comes before the one it follows, one that is
                # missing, one under another request, and one too many.
                ("ready_first", "preview_protocol", False, (stopped,)),
                ("ready_first", "preview_start", True, (stopped,)),
                ("no_deactivated", "preview_protocol", True, (stopped,)),
                ("no_deactivated", "preview_rink_map", False, (stopped,)),
                ("old_request", "preview_start", False, (stopped,)),
                ("old_request", "preview_protocol", True, (stopped,)),
                ("extra_ready", "preview_protocol", False, (answers,)),
                ("extra_ready", "preview_protocol", True, (answers,)),
                ("no_runtime", "preview_protocol", False, (stopped,)),
                ("no_runtime", "preview_start", True, (stopped,)),
                # A request that is not newer served, and a channel without a window shown.
                ("stale_served", "preview_protocol", False, (stopped,)),
                ("unavailable_shown", "preview_protocol", True, (stopped,)),
                # The layers: an older selection applied, the Rink layer's mask said twice or never.
                ("stale_layers_applied", "preview_protocol", True, (stopped,)),
                ("mask_twice", "preview_protocol", True, ("did not say once",)),
                ("mask_never", "preview_protocol", False, ("did not say once",)),
                # A mute that reaches no branch in a run that plays sound.
                ("mute_no_branch", "preview_protocol", False, (stopped,)),
                ("mute_no_branch", "preview_protocol", True, (stopped,)),
                # A channel's size that is not the budget's.
                ("wrong_size", "preview_protocol", False, ("the sizes",)),
                ("wrong_size", "preview_start", True, ("the sizes",)),
                # A channel that draws while it is hidden.
                ("draws_hidden", "preview_start", False, ("Program, never shown",)),
                ("draws_hidden", "preview_start", True, ("Program, never shown",)),
                ("camera_draws_hidden", "preview_start", True, ("the camera's channel, never selected",)),
                # The rink map: said after the picture is answered, twice, or not for a run's one picture.
                ("map_late", "preview_rink_map", False, (stopped,)),
                ("map_before_armed", "preview_rink_map", False, (stopped,)),
                ("map_twice", "preview_rink_map", True, ("the maps drawn",)),
                ("one_pair_no_map", "preview_rink_map", False, ("the first picture's map",)),
                # A window without channels that a request hides, or that answers after its first pair.
                ("window_hidden", "preview_window", False, ("the window drew nothing or was cleared",)),
                ("window_hidden", "preview_window", True, ("the window drew nothing or was cleared",)),
                ("window_answers_late", "preview_window", False, ("a request was answered after the first pair",)),
                # What a run says of its draws at its end: a line that is missing, and a shown channel that
                # drew nothing.
                ("no_drawn_record", "preview_rink_map", True, ("the draws",)),
                ("no_drawn_record", "preview_protocol", False, ("the draws",)),
                ("drawn_zero", "preview_protocol", True, ("a channel that was shown drew nothing",)),
                ("drawn_zero", "preview_start", False, ("Stitched, selected, drew nothing",)),
                # A window that stops drawing behind its first picture.
                ("drawn_one", "preview_window", False, ("the window drew fewer pictures than the run's pairs",)),
                ("drawn_one", "preview_window", True, ("the window drew fewer pictures than the run's pairs",)),
                ("drawn_one", "key_pause_at_end", True, ("the window drew fewer pictures than the run's pairs",)),
                # A window that draws three pictures it has no pair for.
                ("drawn_three_more", "preview_window", False,
                 ("the window drew more than two pictures beyond the run's pairs",)),
                ("drawn_three_more", "key_pause_at_end", True,
                 ("the window drew more than two pictures beyond the run's pairs",)),
                # An application that answers a window without channels with the launcher's records.
                ("window_records", "preview_window", True, (answers,)),
                # A paced run that plays ahead of its source, and one whose sound's device refuses a resume.
                ("plays_ahead", "preview_realtime", False, ("the run played ahead of the source by",)),
                ("plays_ahead", "preview_realtime", True, ("the run played ahead of the source by",)),
                ("refused_resume", "preview_realtime", True, ("the status", "1")),
                # The key that makes the application's pipeline wait: a run that goes on reporting pairs while
                # it should wait, one whose pictures are all late after the wait and come at once, and a
                # launcher that says nothing of a key it has not.
                ("key_plays_on", "key_pause_paced", True, ("a pair was reported while the run was paused",)),
                ("key_late_pictures", "key_pause_paced", True, ("the run played ahead of the source by",)),
                ("key_unanswered", "key_pause_paced", False, (stopped,)),
                # A preview beside the four archives: an archive that lacks the run's last picture, a run
                # that goes on while it is paused, and a preview that drew nothing.
                ("copy_short", "preview_archives", True, ("the archive's pictures",)),
                ("copy_short", "preview_archives", False, ("the archive's pictures",)),
                ("fewer_pictures", "preview_archives", False, ("the archive's pictures",)),
                ("no_drawn_record", "preview_archives", True, ("the draws",)),
                # A launch that names the stitcher's word for each frame's camera pair and leaves another
                # game than the same launch without it; and one that leaves a file of its own in either.
                ("pairs_rewrite", "frame_pairs", True, ("the two launches left other games", "config.yaml")),
                ("stranger", "frame_pairs", False, ("changed in the game", "left-behind.txt")),
                # A paced preview given the nearest sample, a seek that lands on another pair, and an archive
                # beside a paced preview that holds other sound than one made alone.
                ("nearest_sample", "paced_audio", False, ("a picture's own audio did not let it through",)),
                ("nearest_sample", "paced_audio", True, ("a picture's own audio did not let it through",)),
                ("seek_elsewhere", "paced_audio", False, ("the seek landed on another pair",)),
                ("seek_elsewhere", "paced_audio", True, ("the seek landed on another pair",)),
                # A seek that is never answered, and a selection that is not ready again for the place a
                # seek came to.
                ("seek_unanswered", "preview_protocol", True, (stopped,)),
                ("seek_no_ready", "preview_protocol", False, (stopped,)),
                ("seek_no_ready", "preview_protocol", True, (stopped,)),
                ("archive_covering", "paced_audio", False, ("does not end before its pictures",)),
                ("archive_packets", "paced_audio", True, ("does not hold the audio of one made alone",)),
                ("fewer_pictures", "paced_audio", True, ("the archive's pictures",)),
                ("one_more", "paced_audio", False, ("not six pairs from the short place",)),
                ("last_picture_unmapped", "paced_audio", True, ("the run that starts on the short place",)),
                ("one_more", "preview_rink_map", True, ("the one-pair run",)),
                # A seek under the desktop's channels: one that is taken with no channel shown by the
                # application, or refused there by the launcher; a channel that is not shown answering for
                # the new place; the shown one not answering; a seek that lands elsewhere, and one that is
                # never answered.
                ("hidden_seek_taken", "seek_render", True, (stopped,)),
                ("hidden_seek_refused", "seek_render", False, (stopped,)),
                ("seek_extra_ready", "seek_render", False, (answers,)),
                ("seek_extra_ready", "seek_render", True, (answers,)),
                ("seek_no_ready", "seek_render", True, (stopped,)),
                ("seek_elsewhere", "seek_render", False, ("the seek landed on another pair",)),
                ("seek_unanswered", "seek_render", True, (stopped,)),
                # A paced preview across a seek: pairs of the new place that come at once, and a seek that
                # lands elsewhere. (A window that does not draw the new place is below, with the paced runs
                # that stop answering.)
                ("ahead_after_seek", "seek_paced", False, ("the run played ahead of the source by",)),
                ("ahead_after_seek", "seek_paced", True, ("the run played ahead of the source by",)),
                ("seek_elsewhere", "seek_paced", True, ("the seek landed on another pair",)),
                # The desktop's seek check: a picture that stands between two captures, a capture whose time
                # goes on counting behind a seek, one without a picture, one under another request, a seek
                # that lands elsewhere, and a run that plays ahead behind one.
                ("capture_stands", "desktop_seeks", True, ("the picture did not advance between two captures",)),
                ("capture_stands", "desktop_seeks", False, ("the picture did not advance between two captures",)),
                ("capture_carries_on", "desktop_seeks", False, ("a capture behind a seek is not of the new timeline",)),
                ("capture_carries_on", "desktop_seeks", True, ("a capture behind a seek is not of the new timeline",)),
                ("capture_unavailable", "desktop_seeks", True, ("a capture has no picture",)),
                ("capture_old_request", "desktop_seeks", True,
                 ("a capture is not under the request that showed the channel",)),
                ("seek_elsewhere", "desktop_seeks", True, ("the seek landed on another pair",)),
                ("ahead_after_seek", "desktop_seeks", True, ("the run played ahead of the source by",)),
                # What every launch is held to.
                ("status", "preview_start", False, ("the status", "3")),
                ("error_line", "preview_window", True, ("an error",)),
                ("miopen_error", "preview_start", True, ("MIOpen could not keep its kernels",)),
                ("gap", "preview_window", False, ("the pairs do not count from nought",)),
                ("restarts", "preview_start", False, ("the run's timelines",)),
                ("pair_skipped", "preview_window", True, ("a pair is not one period after the one before it",)),
                ("no_complete", "preview_start", False, ("the last record",)),
                ("first_late", "preview_window", True, ("the first pair",)),
                ("claim_left", "preview_start", True, ("claimed",)),
                ("leaves_a_process", "preview_window", False, ("a process is left",)),
                ("stranger", "preview_start", False, ("changed in the game", "left-behind.txt"))):
            refused(fault, case, application, *named)

        # A paced run whose seek is never answered, or whose shown channel is not ready again behind one,
        # plays on at the source's pace to its recording's end before its case can say that the preview
        # stopped answering: on a recording that ends soon behind the seek, so that the run does.
        for fault, case, application, pairs in (("seek_unanswered", "paced_audio", True, 300),
                                               ("seek_no_ready", "paced_audio", True, 300),
                                               ("seek_no_ready", "seek_paced", False, 450),
                                               ("seek_no_ready", "desktop_seeks", False, 800)):
            refused(fault, case, application, stopped, pairs=pairs)

        # A jump back that goes forward, on a recording long enough for the run to play on to its last step:
        # it is refused for where its answer stands, not for a run that ran out of recording.
        for application in (False, True):
            refused("jump_forward", "desktop_seeks", application, "the jump back did not go back ten seconds",
                    pairs=4800)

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
        plain = heard("preview_protocol", False)
        expect(plain[:1] == [in_step + "="] and not marks(plain),
               f"a launch made with a program's context is sent no word of how far it is read: {plain[:6]}")
        # The launch's own account says which of its lines asked for its first command: what that line made
        # the case send stands in the launch's input behind the word that the line before it is read, and
        # before the word that the line itself is. A play that says a line is read before it sends what the
        # line asked for fails here: its stand-in is let go before the command is in.
        with harness.late_operator(module.commands()) as launches:
            marked = heard("preview_protocol", True)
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
        other = heard("preview_start", True)
        expect(other[:1] == [in_step + "="] and not marks(other),
               f"a stand-in's launch of a case that does not allow it is not read in step: {other[:6]}")
        # A stand-in stands. The application's key `p`, which the first of the two ends is answered with, is
        # sent LATE seconds after the line that said that end, which is longer than the stand-in's two ends
        # are apart: the case accepts the run all the same, because the second end stood back until the key
        # was in. A stand-in that does not stand has had both ends by then, in every launch the case tries,
        # and the case refuses it.
        with harness.late_operator(module.commands(), LATE):
            accepted("key_pause_at_end", True,
                     "a key that comes later than the stand-in's two ends are apart falls between them")

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("preview_start", False, "a mute that reaches no branch, in a run that is not muted", "mute_no_branch")
        accepted("preview_protocol", True, "a map said twice, in a run without the map", "map_twice")
        accepted("preview_window", False, "a camera that draws while hidden, in a window without channels",
                 "camera_draws_hidden")
        accepted("preview_rink_map", True, "an archive's packets, in a run without an archive", "archive_packets")
        accepted("key_pause_paced", False, "pictures late after a wait, in the launcher's role, which has no wait",
                 "key_late_pictures")
        accepted("frame_pairs", False, "a game written again for the stitcher's word, in the launcher's role, whose "
                 "line does not name it", "pairs_rewrite")
        # A case that is none.
        for none in ("preview_none", "none"):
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
